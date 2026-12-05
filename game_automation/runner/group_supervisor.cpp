#include "group_supervisor.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QLockFile>
#include <QProcess>
#include <QSet>
#include <QThread>
#include <map>

#include "console_output.h"
#include "game_automation/capability/input/input_backend.h"
#include "game_automation/common/json_io.h"
#include "game_types.h"
#include "result_writer.h"
#include "run_support.h"
#include "worker_job.h"

namespace GameTest {
namespace {
void send(QProcess &process, const QJsonObject &message) {
  process.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
}
QString invocation(const QJsonObject &event) {
  return event["runId"].toString() + '\n' + event["attemptId"].toString();
}
struct Active {
  QJsonObject started;
  qint64 deadline = 0;
  qint64 attemptDeadline = 0;
  bool entry = false;
};
}  // namespace
void waitForGroupStart() {
  QElapsedTimer clock;
  clock.start();
  QByteArray line;
  while (clock.elapsed() < 10000) {
    DWORD available = 0, received = 0;
    if (!PeekNamedPipe(GetStdHandle(STD_INPUT_HANDLE), nullptr, 0, nullptr, &available, nullptr))
      throw Error(ExitCancelled, "cancelled", "Group parent disconnected before start");
    if (!available) {
      QThread::msleep(5);
      continue;
    }
    char value;
    if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), &value, 1, &received, nullptr) || received != 1)
      throw Error(ExitCancelled, "cancelled", "Missing group handshake");
    if (value == '\n') {
      const auto message = QJsonDocument::fromJson(line).object();
      if (message["type"] != "start")
        throw Error(ExitPackage, "protocol", "Expected group start handshake");
      return;
    }
    line += value;
    if (line.size() > 4096) throw Error(ExitPackage, "protocol", "Group handshake exceeds quota");
  }
  throw Error(ExitTimeout, "timeout", "Group start deadline reached");
}

int superviseLaneGroup(const RunOptions &options, const QString &root, const QString &runId,
                       const QJsonArray &plan, std::atomic_bool &cancelled) {
  QDir().mkpath(root);
  ResultWriter writer(runId, {});
  QMap<QString, QJsonObject> planned;
  QStringList planIds;
  std::map<QString, std::unique_ptr<QLockFile>> leases;
  QSet<QString> failedLeases;
  QSet<QString> denied;
  // 组进程由外层统一持有传输锁与附加身份锁，子 lane 不再次竞争同一把锁。
  for (const auto &value : plan) {
    const auto task = value.toObject();
    planned[task["taskId"].toString()] = task;
    planIds << task["taskId"].toString();
    const auto paths =
        options.image.isEmpty() ? resourceLeasePaths(task["source"].toObject()) : QStringList();
    for (const auto &path : paths) {
      if (failedLeases.contains(path)) {
        denied.insert(task["targetId"].toString());
        continue;
      }
      if (leases.count(path)) continue;
      auto lease = std::make_unique<QLockFile>(path);
      lease->setStaleLockTime(0);
      if (!lease->tryLock()) {
        failedLeases.insert(path);
        denied.insert(task["targetId"].toString());
      } else
        leases[path] = std::move(lease);
    }
  }
  // 固化任务与策略后再启动子进程；拒绝的目标随控制请求传递，不能漏跑或假成功。
  const QString request = QDir(root).filePath("group-request.json");
  ResultWriter::save(request, {{"runId", runId}, {"tasks", plan}});
  const QString gatePath = QDir(root).filePath("gate-policy.json");
  ResultWriter::save(gatePath, options.gates);
  QString parametersPath;
  if (!options.parameterOverrides.isEmpty()) {
    parametersPath = QDir(root).filePath("run-parameters.json");
    ResultWriter::save(parametersPath, options.parameterOverrides);
  }
  QString baselinePath;
  if (!options.baseline.isEmpty()) {
    baselinePath = QDir(root).filePath("baseline.json");
    ResultWriter::save(baselinePath, options.baseline);
  }
  QJsonArray allAttempts, groupHistory;
  QJsonObject finalSummary;
  QByteArray controlInput;
  int forcedAggregate = 0;
  for (int generation = 0; generation < 2; ++generation) {
    QProcess process;
    process.setProgram(QCoreApplication::applicationFilePath());
    QStringList args{"--run",
                     options.directory,
                     "--multi",
                     "--targets",
                     options.targets,
                     "--output",
                     options.output,
                     "--repeat",
                     QString::number(options.repeat),
                     "--lane-group-worker",
                     "--group-root",
                     root,
                     "--run-id",
                     runId,
                     "--group-generation",
                     QString::number(generation),
                     "--control-stdin"};
    if (!parametersPath.isEmpty()) args << "--params" << parametersPath;
    if (!denied.isEmpty()) args << "--group-denied" << denied.values().join(',');
    if (options.allowInput) args << "--allow-input";
    if (options.useVm) args << "--vm";
    if (!options.image.isEmpty()) args << "--image" << options.image;
    if (!options.modelsRoot.isEmpty()) args << "--models-root" << options.modelsRoot;
    if (!baselinePath.isEmpty())
      args << (options.rerunFailed || generation > 0 ? "--rerun-failed" : "--baseline")
           << baselinePath;
    if (options.rerunFailed && generation == 0)
      args << "--rerun-policy" << rerunPolicyName(options.rerunPolicy);
    process.setArguments(args);
    QElapsedTimer clock;
    clock.start();
    QHash<QString, Active> active;
    QMap<QString, QJsonObject> completed;
    QMap<QString, QJsonObject> pressed;
    QMap<QString, QJsonObject> sources;
    QSet<QString> terminal;
    QSet<QString> entered;
    QString culprit;
    QString failureMessage;
    int forced = 0;
    qint64 stoppingAt = -1, lastProgress = 0;
    QByteArray pending;
    QJsonObject childSummary;
    QFile diagnostics(QDir(root).filePath(QString("group-%1.stderr.log").arg(generation)));
    if (!diagnostics.open(QIODevice::WriteOnly))
      throw Error(ExitInternal, "protocol", "Cannot open group diagnostics");
    try {
      WorkerJob job;
      process.start();
      if (!process.waitForStarted(10000))
        throw Error(ExitInternal, "worker_crash", "Cannot start lane group");
      job.attach(process.processId());
      send(process, {{"type", "start"}});
      writer.event("groupStarted", {{"pid", process.processId()}, {"generation", generation}});
      while (true) {
        process.waitForReadyRead(10);
        if (options.readControl) pollRunControl(controlInput, cancelled);
        const auto errors = process.readAllStandardError();
        if (diagnostics.size() < 4 * 1024 * 1024) diagnostics.write(errors.left(65536));
        pending += process.readAllStandardOutput();
        qsizetype newline;
        while ((newline = pending.indexOf('\n')) >= 0) {
          if (newline > 65536)
            throw Error(ExitInternal, "protocol", "Lane group event exceeds quota");
          QJsonParseError parse;
          const auto document = QJsonDocument::fromJson(pending.left(newline), &parse);
          pending.remove(0, newline + 1);
          if (parse.error != QJsonParseError::NoError || !document.isObject())
            throw Error(ExitInternal, "protocol", "Invalid lane group event");
          const auto event = document.object();
          if (event["protocolVersion"].toInt() != kProtocolVersion)
            throw Error(ExitInternal, "protocol", "Invalid group protocol version");
          lastProgress = clock.elapsed();
          const QString type = event["type"].toString();
          const QString key = invocation(event);
          if (type == "workerStarted") {
            const auto budgets = event["timeouts"].toObject();
            active[key] = {event, clock.elapsed() + budgets.value("startup").toInt(10000),
                           clock.elapsed() + budgets.value("attempt").toInt(60000), false};
            sources[key] = event["source"].toObject();
          } else if (type == "worker") {
            const auto detail = event["event"].toObject();
            auto found = active.find(invocation(detail));
            if (found != active.end() && detail["type"] == "phase") {
              if (detail["name"] == "entry" && detail["state"] == "started") {
                found->entry = true;
                entered.insert(detail["taskId"].toString());
              }
              const QString phase = detail["name"].toString();
              found->deadline =
                  detail["state"] == "started"
                      ? clock.elapsed() + found->started["timeouts"].toObject().value(phase).toInt(
                                              phase == "entry" ? 30000 : 10000)
                      : found->attemptDeadline;
            } else if (detail["type"] == "result")
              active.remove(invocation(detail));
          } else if (type == "inputState") {
            const auto source = sources.value(key);
            auto backend = createInputBackend(source);
            const auto command = event["command"].toObject();
            const QString state = key + '\n' + backend->stateKey(command);
            if (command["down"].toBool())
              pressed[state] = QJsonObject{{"source", source}, {"command", command}};
            else
              pressed.remove(state);
            send(process, {{"type", "inputAck"},
                           {"runId", event["runId"]},
                           {"attemptId", event["attemptId"]},
                           {"ticket", event["ticket"]}});
            continue;
          } else if (type == "attempt") {
            completed[event["attemptId"].toString()] = event;
            if (event["taskTerminal"].toBool()) terminal.insert(event["taskId"].toString());
          } else if (type == "summary") {
            QString error;
            if (!readJsonObject(event["summaryPath"].toString(), 32 * 1024 * 1024, &childSummary,
                                &error))
              throw Error(ExitInternal, "protocol", error);
            continue;
          }
          publishConsoleEvent(event);
        }
        if (pending.size() > 65536)
          throw Error(ExitInternal, "protocol", "Lane group partial event exceeds quota");
        if (process.state() == QProcess::NotRunning) break;
        if (stoppingAt < 0) {
          for (const auto &lane : active)
            if (clock.elapsed() >= std::min(lane.deadline, lane.attemptDeadline)) {
              forced = ExitTimeout;
              culprit = lane.started["taskId"].toString();
              failureMessage = "Lane native/phase deadline reached";
              break;
            }
          if (active.isEmpty() && clock.elapsed() - lastProgress > 120000) {
            forced = ExitTimeout;
            failureMessage = "Lane group preparation/idle deadline reached";
          }
          if (cancelled) {
            forced = ExitCancelled;
            failureMessage = "Cancelled by parent";
          }
          if (forced) {
            stoppingAt = clock.elapsed();
            send(process, {{"type", "cancel"}});
            writer.event("runState", {{"state", "cancelling"}});
          }
        }
        if (stoppingAt >= 0 && clock.elapsed() - stoppingAt >= 500) {
          process.kill();
          process.waitForFinished(2000);
        }
      }
      if (!forced && (process.exitStatus() != QProcess::NormalExit || childSummary.isEmpty() ||
                      !pending.trimmed().isEmpty() ||
                      process.exitCode() != childSummary["exitCode"].toInt(-1))) {
        forced = ExitInternal;
        failureMessage = "Lane group exited without a complete summary";
      }
    } catch (const Error &error) {
      forced = error.code;
      failureMessage = error.message;
      if (process.state() != QProcess::NotRunning) {
        process.kill();
        process.waitForFinished(2000);
      }
    }
    // 设备租约由父进程持有到补发完成，避免组进程死亡后的释放与其他 runner 竞争。
    QElapsedTimer releaseClock;
    releaseClock.start();
    bool releaseFailed = false;
    for (const auto &held : pressed) {
      try {
        if (releaseClock.elapsed() >= 5000)
          throw Error(ExitInternal, "recovery", "Group input release budget exceeded");
        auto source = held["source"].toObject();
        if (source["type"] == "vm") {
          auto vm = source["vm"].toObject();
          vm["timeoutMs"] = 1000;
          source["vm"] = vm;
        }
        auto command = held["command"].toObject();
        command["down"] = false;
        createInputBackend(source)->send(command);
      } catch (const Error &error) {
        forced = ExitInternal;
        releaseFailed = true;
        failureMessage = error.message;
      }
    }
    if (!childSummary.isEmpty()) {
      for (const auto &value : childSummary["attempts"].toArray())
        completed[value.toObject()["attemptId"].toString()] = value.toObject();
      finalSummary = childSummary;
      forcedAggregate = aggregateCode(forcedAggregate, childSummary["exitCode"].toInt());
      if (finalSummary.contains("detectorPool")) {
        auto pool = finalSummary["detectorPool"].toObject();
        pool["scope"] = "completedGroup";
        pool["generation"] = generation;
        finalSummary["detectorPool"] = pool;
      }
    }
    for (auto value : completed) {
      for (const auto &field : {"type", "seq", "protocolVersion"}) value.remove(field);
      allAttempts.append(value);
    }
    if (!forced) break;
    forcedAggregate = aggregateCode(forcedAggregate, forced);
    groupHistory.append(QJsonObject{{"generation", generation},
                                    {"code", forced},
                                    {"message", failureMessage},
                                    {"culpritTaskId", culprit}});
    QSet<QString> resume;
    for (auto it = planned.begin(); it != planned.end(); ++it) {
      bool done = terminal.contains(it.key());
      QJsonObject latest;
      for (const auto &value : allAttempts)
        if (value.toObject()["taskId"] == it.key()) latest = value.toObject();
      if (!latest.isEmpty() && latest["status"] != "cancelled" && done) continue;
      if (!cancelled && it.key() != culprit) resume.insert(it.key());
      if (!latest.isEmpty() && latest["taskTerminal"].toBool()) continue;
      const QString physical = it.key() + QString("|group-stop-%1").arg(generation);
      const QString folder = QString::fromLatin1(
          QCryptographicHash::hash(physical.toUtf8(), QCryptographicHash::Sha256).toHex().left(24));
      const QString directory = QDir(root).filePath("group-interruptions/" + folder);
      const int code =
          cancelled ? ExitCancelled : (it.key() == culprit ? ExitTimeout : ExitInternal);
      auto result =
          ResultWriter(runId, physical, it.key())
              .result(it.value()["caseId"].toString(), 1, code,
                      {{"kind", code == ExitTimeout
                                    ? "timeout"
                                    : (code == ExitCancelled ? "cancelled" : "group_interrupted")},
                       {"message", failureMessage}},
                      0);
      for (const auto &field : {"targetId", "profile", "round", "packageKey", "gameId", "caseType"})
        result[field] = it.value()[field];
      result["executed"] = entered.contains(it.key());
      result["identitySource"] = "package";
      result["logicalCaseId"] = it.value()["caseId"];
      result["resultDirectory"] = directory;
      result["taskTerminal"] = true;
      ResultWriter::save(QDir(directory).filePath("result.json"), result);
      allAttempts.append(result);
      writer.event("attempt", result);
    }
    // 未确认输入释放时不重启组，避免旧按键状态进入新的执行环境。
    if (cancelled || releaseFailed || generation > 0 || resume.isEmpty()) break;
    QJsonArray resumeAttempts;
    for (const auto &value : allAttempts)
      if (resume.contains(value.toObject()["taskId"].toString())) resumeAttempts.append(value);
    baselinePath = QDir(root).filePath("group-restart-selection.json");
    ResultWriter::save(baselinePath, {{"resultSchemaVersion", kResultVersion},
                                      {"runId", runId},
                                      {"attempts", resumeAttempts},
                                      {"tasks", buildTaskResults(resumeAttempts)}});
    writer.event("groupRestart", {{"generation", generation + 1}, {"selected", resume.size()}});
  }
  int code = forcedAggregate;
  QJsonObject counts;
  for (const auto &value : allAttempts) {
    const auto item = value.toObject();
    code = aggregateCode(code, item["exitCode"].toInt());
    const QString status = item["status"].toString();
    counts[status] = counts[status].toInt() + 1;
  }
  const auto gates = evaluateGates(options.gates, allAttempts, planIds);
  if (!gates["passed"].toBool()) code = aggregateCode(code, ExitAssertion);
  finalSummary["resultSchemaVersion"] = kResultVersion;
  finalSummary["runId"] = runId;
  finalSummary["exitCode"] = code;
  finalSummary["status"] = statusFor(code);
  finalSummary["attempts"] = allAttempts;
  finalSummary["tasks"] = buildTaskResults(allAttempts);
  finalSummary["plan"] = QJsonArray::fromStringList(planIds);
  finalSummary["gates"] = gates;
  finalSummary["gatePolicy"] = options.gates;
  finalSummary["runOptions"] = describeRunOptions(options);
  finalSummary["counts"] = counts;
  finalSummary["resultDirectory"] = root;
  finalSummary["executionMode"] = "in_process_lanes";
  // 最终计划始终保存原始选择，不能被最后一次组重启的子集替代。
  ResultWriter::save(QDir(root).filePath("run-plan.json"), {{"schemaVersion", 1},
                                                            {"runId", runId},
                                                            {"executionMode", "in_process_lanes"},
                                                            {"tasks", plan}});
  finalSummary["supervision"] =
      QJsonObject{{"mode", "group_worker"}, {"groupFailures", groupHistory}, {"restartLimit", 1}};
  if (!options.baseline.isEmpty())
    finalSummary["comparison"] =
        compareRuns(options.baseline, allAttempts, finalSummary["runOptions"].toObject());
  ResultWriter::save(QDir(root).filePath("summary.json"), finalSummary);
  writeRunHtml(QDir(root).filePath("report.html"), finalSummary);
  writer.event("summary", {{"exitCode", code},
                           {"status", statusFor(code)},
                           {"attemptCount", allAttempts.size()},
                           {"resultDirectory", root},
                           {"summaryPath", QDir(root).filePath("summary.json")}});
  return code;
}
}  // namespace GameTest

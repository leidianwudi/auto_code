#include "worker_supervisor.h"

#include <windows.h>

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QProcess>
#include <QSet>
#include <QStandardPaths>
#include <QThread>
#include <QUuid>
#include <memory>
#include <optional>

#include "case_package.h"
#include "console_output.h"
#include "game_automation/capability/api_contract.h"
#include "game_automation/capability/input/input_backend.h"
#include "game_automation/capability/input/send_input.h"
#include "game_automation/common/json_io.h"
#include "game_types.h"
#include "protocol_keys.h"
#include "result_writer.h"
#include "run_support.h"

namespace GameTest {
/// @brief 用 Job Object 看护本次 worker，不将外部启动的游戏纳入强杀范围。
class WorkerJob {
public:
  WorkerJob() {
    m_job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!m_job ||
        !SetInformationJobObject(m_job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
      throw Error(ExitInternal, "capability", "Cannot create worker Job Object");
  }
  ~WorkerJob() {
    if (m_job) CloseHandle(m_job);
  }
  /// @brief 子进程等待 start 回执，加入 Job 前不会执行脚本或派生任务。
  void attach(qint64 pid) {
    HANDLE process = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, DWORD(pid));
    const bool assigned = process && AssignProcessToJobObject(m_job, process);
    if (process) CloseHandle(process);
    if (!assigned) throw Error(ExitInternal, "capability", "Cannot assign worker to Job Object");
  }

private:
  HANDLE m_job = nullptr;
};

/// @brief 向独立控制线程发送有界 JSONL，不依赖脚本主线程事件循环。
static void control(QProcess &process, const QJsonObject &message) {
  process.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
}

/// @brief 执行一个 worker，异常时补写结果并释放已登记输入。
static QJsonObject attempt(const RunOptions &options, const CasePackage &package,
                           const QString &runId, const QString &attemptId, int number,
                           const QString &directory, bool recovery, std::atomic_bool &cancelled) {
  ResultWriter writer(runId, attemptId);
  const QString caseId = package.gameId + "." + package.id;
  QDir().mkpath(directory);
  ResultWriter::save(QDir(directory).filePath("scheduled.json"),
                     {{"caseId", caseId}, {"attemptId", attemptId}, {"state", "scheduled"}});
  QProcess process;
  process.setProgram(QCoreApplication::applicationFilePath());
  QStringList args{"--worker", package.root,   "--output", directory,   "--run-id",
                   runId,      "--attempt-id", attemptId,  "--attempt", QString::number(number)};
  if (options.allowInput && !options.probe) args << "--allow-input";
  if (options.useVm) args << "--vm";
  if (!options.image.isEmpty())
    args << "--image" << package.resolve(package.config["source"].toObject()["path"].toString());
  if (!options.modelsRoot.isEmpty()) args << "--models-root" << options.modelsRoot;
  if (recovery) args << "--recovery-only";
  process.setArguments(args);
  QElapsedTimer clock;
  clock.start();
  QByteArray pending;
  QMap<QString, QJsonObject> pressed;
  QJsonObject final;
  QJsonObject failure;
  int code = 0;
  int forcedCode = 0;
  qint64 cancelAt = -1;
  qint64 lastSequence = 0;
  qint64 phaseDeadline = 0;
  QString phaseName;
  QJsonObject primaryFailure;
  int observedFailureCode = 0;
  bool started = false;
  bool entryStarted = false;
  QByteArray parentControl;
  QFile events(QDir(directory).filePath("events.jsonl"));
  QFile diagnostics(QDir(directory).filePath("stderr.log"));
  if (!events.open(QIODevice::WriteOnly) || !diagnostics.open(QIODevice::WriteOnly))
    throw Error(ExitInternal, "protocol", "Cannot open attempt event/diagnostic logs");
  const int hardLimit = package.timeout("attempt", 60000);
  const int grace = package.timeout("cancelGrace", 500);
  const int startup = package.timeout("startup", 10000);
  const QString sourceType = package.config["source"].toObject()["type"].toString();
  std::unique_ptr<InputBackend> releaseBackend;
  if (sourceType == "vm") {
    auto releaseSource = package.config["source"].toObject();
    auto vm = releaseSource["vm"].toObject();
    vm["timeoutMs"] = 1000;
    releaseSource["vm"] = vm;
    releaseBackend = createInputBackend(releaseSource);
  }
  try {
    WorkerJob job;
    process.start();
    if (!process.waitForStarted(startup))
      throw Error(ExitInternal, "worker_crash", "Worker failed to start: " + process.errorString());
    job.attach(process.processId());
    writer.event(Protocol::kWorkerStarted, {{"pid", process.processId()},
                                            {"caseId", caseId},
                                            {Protocol::kResultDirectory, directory}});
    // 消费全部数据后才判断进程结束，保留崩溃前的最后一行及结果。
    while (true) {
      process.waitForReadyRead(10);
      if (options.readControl) pollRunControl(parentControl, cancelled);
      const auto errorBytes = process.readAllStandardError();
      if (diagnostics.size() < 4 * 1024 * 1024) diagnostics.write(errorBytes.left(65536));
      pending += process.readAllStandardOutput();
      qsizetype newline = 0;
      while ((newline = pending.indexOf('\n')) >= 0) {
        if (newline > 65536) throw Error(ExitInternal, "protocol", "Worker line exceeds quota");
        const QByteArray line = pending.left(newline);
        pending.remove(0, newline + 1);
        QJsonParseError parse;
        const auto doc = QJsonDocument::fromJson(line, &parse);
        const auto event = doc.object();
        const qint64 sequence = qint64(event["seq"].toDouble());
        if (parse.error != QJsonParseError::NoError || !doc.isObject() ||
            event["protocolVersion"].toInt() != kProtocolVersion || event["runId"] != runId ||
            event["attemptId"] != attemptId || sequence <= lastSequence)
          throw Error(ExitInternal, "protocol", "Invalid worker event or identifiers");
        lastSequence = sequence;
        if (events.size() < 16 * 1024 * 1024) events.write(line + '\n');
        if (event["type"] == Protocol::kPhase) {
          phaseName = event["name"].toString();
          if (phaseName == "entry" && event["state"] == "started") entryStarted = true;
          if (event["state"] == "started")
            phaseDeadline =
                clock.elapsed() + package.timeout(phaseName, phaseName == "entry" ? 30000 : 10000);
          else {
            phaseDeadline = 0;
            observedFailureCode = aggregateCode(observedFailureCode, event["exitCode"].toInt());
            if (event["exitCode"].toInt() != 0 && primaryFailure.isEmpty())
              primaryFailure = event["failure"].toObject();
          }
        }
        if (event["type"] == "ready") {
          if (started) throw Error(ExitInternal, "protocol", "Duplicate ready event");
          started = true;
          control(process, {{"type", "start"}});
        } else if (event["type"] == "inputState") {
          auto command = event["command"].toObject();
          const QString key = NativeInput::stateKey(command);
          if (command["down"].toBool())
            pressed[key] = command;
          else
            pressed.remove(key);
          control(process, {{"type", "inputAck"}, {"ticket", event["ticket"]}});
        } else if (event["type"] == "result") {
          final = event;
        } else if (event["type"] == Protocol::kLog || event["type"] == Protocol::kPhase ||
                   event["type"] == Protocol::kArtifact || event["type"] == Protocol::kStep ||
                   event["type"] == Protocol::kObservation) {
          writer.event(Protocol::kWorker, {{"event", event}});
        }
      }
      if (pending.size() > 65536)
        throw Error(ExitInternal, "protocol", "Worker partial line exceeds quota");
      if (process.state() == QProcess::NotRunning) break;
      const bool expired = clock.elapsed() >= hardLimit ||
                           (!started && clock.elapsed() >= startup) ||
                           (phaseDeadline > 0 && clock.elapsed() >= phaseDeadline);
      if ((cancelled || expired) && cancelAt < 0) {
        forcedCode = expired ? 3 : 7;
        cancelAt = clock.elapsed();
        control(process, {{"type", Protocol::kCancel}});
      }
      if (process.state() == QProcess::NotRunning) break;
      if (cancelAt >= 0 && clock.elapsed() - cancelAt >= grace) {
        process.kill();
        process.waitForFinished(2000);
      }
    }
    if (forcedCode != 0) {
      code = aggregateCode(observedFailureCode, forcedCode);
      failure = {{"kind", forcedCode == 3 ? "timeout" : "cancelled"},
                 {"message", forcedCode == 3 ? "Attempt deadline reached" : "Cancelled by parent"}};
    } else if (process.exitStatus() != QProcess::NormalExit) {
      code = 6;
      failure = {{"kind", "worker_crash"}, {"message", "Worker terminated abnormally"}};
    } else if (final.isEmpty() && process.exitCode() != 0) {
      code = 6;
      failure = {{"kind", "worker_crash"}, {"message", "Worker exited without final result"}};
    } else if (!pending.trimmed().isEmpty() || final.isEmpty() || process.exitCode() < 0 ||
               process.exitCode() > 7 || final["exitCode"].toInt(-1) != process.exitCode()) {
      code = 6;
      failure = {{"kind", "protocol"},
                 {"message", "Missing, partial or inconsistent final result"}};
    } else {
      code = process.exitCode();
    }
  } catch (const Error &error) {
    code = error.code;
    failure = {{"kind", error.kind}, {"message", error.message}};
    if (process.state() != QProcess::NotRunning) {
      process.kill();
      process.waitForFinished(2000);
    }
  }
  QElapsedTimer releaseClock;
  releaseClock.start();
  for (auto command : std::as_const(pressed)) {
    command["down"] = false;
    try {
      if (releaseClock.elapsed() > 5000)
        throw Error(ExitInternal, "recovery",
                    "Input release budget exceeded; target requires recovery");
      if (releaseBackend)
        releaseBackend->send(command);
      else
        NativeInput::send(command);
    } catch (const Error &error) {
      code = 6;
      failure = {{"kind", "recovery"}, {"message", error.message}};
      if (releaseClock.elapsed() > 5000) break;
    }
  }
  if (!failure.isEmpty()) final = writer.result(caseId, number, code, failure, clock.elapsed());
  // 协议传输字段不进入持久化结果 schema。
  for (const auto &key : {"protocolVersion", "seq", "type"}) final.remove(key);
  if (!failure.isEmpty() && !primaryFailure.isEmpty()) {
    final["failure"] = primaryFailure;
    final["termination"] = failure;
    if (phaseName == "teardown") final["cleanupFailure"] = failure;
  }
  QJsonObject snapshot;
  QString snapshotError;
  readJsonObject(QDir(package.root).filePath("run-snapshot.json"), 4 * 1024 * 1024, &snapshot,
                 &snapshotError);
  for (const auto &key : {"failure", "cleanupFailure", "termination"}) {
    auto detail = final[key].toObject();
    const QString file = detail["file"].toString();
    for (const auto &value : snapshot["files"].toArray()) {
      const auto dependency = value.toObject();
      if (QDir(package.root)
              .filePath(dependency["path"].toString())
              .compare(file, Qt::CaseInsensitive) == 0) {
        detail["snapshotFile"] = file;
        detail["file"] = dependency["source"];
        final[key] = detail;
        break;
      }
    }
  }
  final["executed"] = entryStarted;
  final["gameId"] = package.gameId;
  final["snapshotId"] = package.snapshotId;
  final[Protocol::kResultDirectory] = directory;
  ResultWriter::save(QDir(directory).filePath("result.json"), final);
  return final;
}

int runSuite(const RunOptions &options, std::atomic_bool &cancelled, QJsonObject *summaryOut) {
  const QStringList paths = CasePackage::discover(options.directory);
  if (qint64(paths.size()) * options.repeat > 10000)
    throw Error(ExitPackage, "package", "Suite exceeds 10000 scheduled cases");
  const QString runId = QDateTime::currentDateTimeUtc().toString("yyyyMMddTHHmmsszzz") + "-" +
                        QUuid::createUuid().toString(QUuid::Id128).left(8);
  const QString root = QDir(options.output).absoluteFilePath(runId);
  ResultWriter writer(runId, {});
  QJsonArray results;
  int totalCode = 0;
  QSet<QString> unhealthyResources;
  std::unique_ptr<QLockFile> lease;
  QString currentLease;
  QSet<QString> identities;
  struct LoadedCase {
    std::optional<CasePackage> package;
    QString path;
    QJsonObject failure;
  };
  QVector<LoadedCase> loaded;
  // 单个坏包也产生结果，并继续校验其他包；重复 ID 不得覆盖已有证据。
  for (const auto &path : paths) {
    try {
      auto package = CasePackage::load(path);
      const QString identity = package.gameId + "." + package.id;
      if (identities.contains(identity.toCaseFolded()))
        throw Error(ExitPackage, "package", "Duplicate case identity: " + identity);
      identities.insert(identity.toCaseFolded());
      if (options.rerunFailed && !wasFailed(options.baseline, identity, options.targetId)) continue;
      package = freezePackage(package, QDir(root).filePath("snapshots/" + identity),
                              options.sourceOverride, options.image);
      preflightCapabilities(package, !options.image.isEmpty());
      if (options.image.isEmpty()) resourceLeasePath(package.config["source"].toObject());
      loaded.append({package, path, {}});
    } catch (const Error &error) {
      loaded.append({std::nullopt, path, {{"kind", error.kind}, {"message", error.message}}});
    }
  }
  evaluateGates(options.gates, {}, 0);
  QByteArray suiteControl;
  for (int round = 1; round <= options.repeat; ++round) {
    for (qsizetype caseIndex = 0; caseIndex < loaded.size(); ++caseIndex) {
      if (options.readControl) pollRunControl(suiteControl, cancelled);
      const auto &item = loaded[caseIndex];
      if (!item.package) {
        const QString identity = QString(".invalid.package-%1").arg(caseIndex + 1);
        const QString attemptId = QString("%1-r%2-a1").arg(identity).arg(round);
        const QString directory = QDir(root).filePath(identity + "/" + attemptId);
        auto result = ResultWriter(runId, attemptId).result(identity, 1, 4, item.failure, 0);
        result[Protocol::kResultDirectory] = directory;
        result["packagePath"] = item.path;
        result["targetId"] = options.targetId;
        result["round"] = round;
        results.append(result);
        ResultWriter::save(QDir(directory).filePath("result.json"), result);
        writer.event(Protocol::kAttempt, result);
        totalCode = aggregateCode(totalCode, 4);
        continue;
      }
      const auto package = *item.package;
      const QString caseId = package.gameId + "." + package.id;
      const QString sourceType = package.config["source"].toObject()["type"].toString();
      // 各物理目标独立健康状态；同一桌面的窗口共享资源身份。
      const bool live = options.image.isEmpty() &&
                        (sourceType == "window" || sourceType == "adb" || sourceType == "vm");
      const QString lockPath = options.image.isEmpty()
                                   ? resourceLeasePath(package.config["source"].toObject())
                                   : QString();
      bool leaseAvailable = true;
      bool healthy = !unhealthyResources.contains(lockPath);
      if (!cancelled && !package.manifest["skip"].toBool() && !lockPath.isEmpty() &&
          (!lease || currentLease != lockPath)) {
        lease.reset();
        currentLease = lockPath;
        lease = std::make_unique<QLockFile>(lockPath);
        lease->setStaleLockTime(0);
        if (!lease->tryLock()) {
          leaseAvailable = false;
          lease.reset();
          currentLease.clear();
        }
      }
      const int retries = package.manifest["retry"].toObject()["count"].toInt(0);
      for (int number = 1; number <= retries + 1; ++number) {
        const QString attemptId = QString("%1-r%2-a%3").arg(caseId).arg(round).arg(number);
        const QString directory = QDir(root).filePath(caseId + "/" + attemptId);
        QJsonObject result;
        if (!leaseAvailable) {
          result =
              ResultWriter(runId, attemptId)
                  .result(caseId, number, ExitEnvironment,
                          {{"kind", "environment"}, {"message", "Another runner owns this device"}},
                          0);
        } else if (cancelled || !healthy || package.manifest["skip"].toBool()) {
          const int code = cancelled ? 7 : 0;
          result = ResultWriter(runId, attemptId).result(caseId, number, code, {}, 0);
          if (!cancelled) result["status"] = "skipped";
          result["reason"] =
              cancelled ? "cancelled" : (!healthy ? "target_unhealthy" : "declared_skip");
          result[Protocol::kResultDirectory] = directory;
          ResultWriter::save(QDir(directory).filePath("result.json"), result);
        } else
          result = attempt(options, package, runId, attemptId, number, directory, false, cancelled);
        result["targetId"] = options.targetId;
        result["round"] = round;
        result["snapshotId"] = package.snapshotId;
        result[Protocol::kResultDirectory] = directory;
        const int code = result["exitCode"].toInt();
        totalCode = aggregateCode(totalCode, code);
        if (leaseAvailable && live && code != 0 && !result["baselineRestored"].toBool()) {
          if (!cancelled && package.manifest.contains("recovery")) {
            const auto recoveryResult = attempt(options, package, runId, attemptId + "-recovery", 1,
                                                directory + "/recovery", true, cancelled);
            result["recovery"] = QJsonObject{{"status", recoveryResult["status"]},
                                             {"failure", recoveryResult["failure"]},
                                             {"resultDirectory", directory + "/recovery"},
                                             {"attemptId", attemptId + "-recovery"}};
            healthy = recoveryResult["exitCode"].toInt() == 0;
            if (!healthy) totalCode = aggregateCode(totalCode, 6);
          } else
            healthy = false;
        }
        ResultWriter::save(QDir(directory).filePath("result.json"), result);
        writer.event(Protocol::kAttempt, result);
        results.append(result);
        if (!healthy)
          unhealthyResources.insert(lockPath);
        else
          unhealthyResources.remove(lockPath);
        const auto reasons = package.manifest["retry"].toObject()["reasons"].toArray();
        if (code == 0 || cancelled || !healthy ||
            !reasons.contains(result["failure"].toObject()["kind"]))
          break;
      }
    }
  }
  QMap<QString, QVector<int>> outcomes;
  for (const auto &value : results) {
    const auto result = value.toObject();
    if (result["status"] != "skipped" && result["status"] != "cancelled")
      outcomes[result["caseId"].toString()].append(result["exitCode"].toInt());
  }
  QJsonArray flaky;
  QJsonObject counts;
  for (const auto &value : results) {
    const QString status = value.toObject()["status"].toString();
    counts[status] = counts[status].toInt() + 1;
  }
  for (auto it = outcomes.begin(); it != outcomes.end(); ++it) {
    bool passed = false, failed = false;
    for (int outcome : it.value()) {
      passed |= outcome == 0;
      failed |= outcome != 0;
    }
    if (passed && failed) flaky.append(it.key());
  }
  struct SlowStep {
    QString caseId;
    QString name;
    double p95 = 0;
    int count = 0;
  };
  QVector<SlowStep> slowest;
  for (const auto &value : results) {
    const auto result = value.toObject();
    const auto timings = result["timings"].toObject();
    for (auto it = timings.begin(); it != timings.end(); ++it) {
      if (!it.key().startsWith("step:")) continue;
      const auto timing = it.value().toObject();
      slowest.append({result["caseId"].toString(), it.key().mid(5), timing["p95"].toDouble(),
                      timing["count"].toInt()});
      std::stable_sort(slowest.begin(), slowest.end(),
                       [](const auto &left, const auto &right) { return left.p95 > right.p95; });
      if (slowest.size() > 10) slowest.resize(10);
    }
  }
  QJsonArray slowSteps;
  for (const auto &step : slowest)
    slowSteps.append(QJsonObject{{"caseId", step.caseId},
                                 {"name", step.name},
                                 {"p95Ms", step.p95},
                                 {"count", step.count},
                                 {"scope", "attempt_last2048"}});
  QJsonObject summary{{"resultSchemaVersion", kResultVersion},
                      {"runId", runId},
                      {"exitCode", totalCode},
                      {"status", statusFor(totalCode)},
                      {"attempts", results},
                      {Protocol::kResultDirectory, root},
                      {"flakyCases", flaky},
                      {"slowestSteps", slowSteps},
                      {"counts", counts},
                      {"stdout", consoleOutputStatistics()}};
  const auto gates = evaluateGates(options.gates, results, int(loaded.size()) * options.repeat);
  if (!gates["passed"].toBool()) totalCode = aggregateCode(totalCode, ExitAssertion);
  summary["gates"] = gates;
  summary["gatePolicy"] = options.gates;
  summary["runOptions"] = describeRunOptions(options);
  summary["exitCode"] = totalCode;
  summary["status"] = statusFor(totalCode);
  if (!options.baseline.isEmpty()) summary["comparison"] = compareRuns(options.baseline, results);
  if (summaryOut) *summaryOut = summary;
  ResultWriter::save(QDir(root).filePath("summary.json"), summary);
  writeRunHtml(QDir(root).filePath("report.html"), summary);
  if (options.emitSummary)
    writer.event(Protocol::kSummary, {{"exitCode", totalCode},
                                      {"status", statusFor(totalCode)},
                                      {"attemptCount", results.size()},
                                      {Protocol::kResultDirectory, root},
                                      {"summaryPath", QDir(root).filePath("summary.json")}});
  return totalCode;
}
}  // namespace GameTest

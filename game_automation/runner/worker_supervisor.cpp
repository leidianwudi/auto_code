#include "worker_supervisor.h"

#include <windows.h>

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QThread>
#include <QUuid>
#include <algorithm>
#include <memory>
#include <optional>

#include "case_executor.h"
#include "case_package.h"
#include "console_output.h"
#include "execution_control.h"
#include "game_automation/capability/api_contract.h"
#include "game_automation/capability/input/input_backend.h"
#include "game_automation/capability/input/send_input.h"
#include "game_automation/common/json_io.h"
#include "game_automation/common/storage_identity.h"
#include "game_types.h"
#include "protocol_keys.h"
#include "result_writer.h"
#include "run_support.h"
#include "target_recovery.h"
#include "task_identity.h"
#include "worker_job.h"

namespace GameTest {
/// @brief 向独立控制线程发送有界 JSONL，不依赖脚本主线程事件循环。
static void control(QProcess &process, const QJsonObject &message) {
  process.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
}

/// @brief 各执行通道共用身份、源码映射和持久化契约。
static QJsonObject completeAttempt(QJsonObject final, const RunOptions &options,
                                   const CasePackage &package, const QString &taskId, int round,
                                   const QString &profile, const QString &packageKey,
                                   const QString &directory, bool entryStarted) {
  const QString caseId = package.gameId + "." + package.id;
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
        detail["sourceSha256"] = dependency["sourceSha256"];
        final[key] = detail;
        break;
      }
    }
  }
  final["executed"] = final["executed"].toBool() || entryStarted;
  final["gameId"] = package.gameId;
  final["caseType"] = package.manifest["caseType"].toString("business");
  final["taskId"] = taskId;
  final["targetId"] = options.targetId;
  final["round"] = round;
  final["profile"] = profile;
  final["packageKey"] = packageKey;
  final["identitySource"] = "package";
  final["logicalCaseId"] = caseId;
  final["snapshotId"] = package.snapshotId;
  final[Protocol::kResultDirectory] = directory;
  ResultWriter::save(QDir(directory).filePath("result.json"), final);
  return final;
}

/// @brief 执行一个 worker，异常时补写结果并释放已登记输入。
static QJsonObject attempt(const RunOptions &options, const CasePackage &package,
                           const QString &runId, const QString &taskId, const QString &attemptId,
                           int number, int round, const QString &profile, const QString &packageKey,
                           const QString &directory, bool recovery, std::atomic_bool &cancelled) {
  ResultWriter writer(runId, attemptId, taskId);
  const QString caseId = package.gameId + "." + package.id;
  QDir().mkpath(directory);
  ResultWriter::save(QDir(directory).filePath("scheduled.json"), {{"taskId", taskId},
                                                                  {"caseId", caseId},
                                                                  {"attemptId", attemptId},
                                                                  {"targetId", options.targetId},
                                                                  {"profile", profile},
                                                                  {"round", round},
                                                                  {"packageKey", packageKey},
                                                                  {"state", "scheduled"}});
  QProcess process;
  process.setProgram(QCoreApplication::applicationFilePath());
  QStringList args{"--worker",       package.root, "--output",  directory,
                   "--run-id",       runId,        "--task-id", taskId,
                   "--attempt-id",   attemptId,    "--attempt", QString::number(number),
                   "--control-stdin"};
  if (options.allowInput && !options.probe) args << "--allow-input";
  if (options.useVm) args << "--vm";
  if (options.debugFlow) args << "--debug-flow";
  if (!options.debugUntil.isEmpty()) args << "--debug-until" << options.debugUntil;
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
  qint64 debugPauseAt = -1, debugPausedMs = 0, debugHeartbeat = 0;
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
                                            {"taskId", taskId},
                                            {"targetId", options.targetId},
                                            {"attemptId", attemptId},
                                            {"round", round},
                                            {"profile", profile},
                                            {"packageKey", packageKey},
                                            {Protocol::kResultDirectory, directory}});
    // 消费全部数据后才判断进程结束，保留崩溃前的最后一行及结果。
    while (true) {
      process.waitForReadyRead(10);
      if (options.debugFlow)
        for (const auto &message : takeFlowDebugCommands()) {
          debugHeartbeat = clock.elapsed();
          control(process, message.toObject());
        }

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
        if (event["type"] == "debugState") {
          if (event["state"] == "paused") {
            debugPauseAt = clock.elapsed();
            debugHeartbeat = clock.elapsed();
          } else if (debugPauseAt >= 0) {
            const qint64 elapsed = clock.elapsed() - debugPauseAt;
            debugPausedMs += elapsed;
            if (phaseDeadline > 0) phaseDeadline += elapsed;
            debugPauseAt = -1;
          }
        }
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
                   event["type"] == Protocol::kObservation || event["type"] == "flowStep" ||
                   event["type"] == "debugState") {
          // 每条嵌套事件都带复合身份；并发 lane 的证据不能只靠 attemptId 关联。
          auto detail = event;
          detail["taskId"] = taskId;
          detail["targetId"] = options.targetId;
          detail["attemptId"] = attemptId;
          detail["round"] = round;
          detail["profile"] = profile;
          writer.event(Protocol::kWorker, {{"event", detail},
                                           {"taskId", taskId},
                                           {"targetId", options.targetId},
                                           {"attemptId", attemptId},
                                           {"round", round},
                                           {"profile", profile}});
        }
      }
      if (pending.size() > 65536)
        throw Error(ExitInternal, "protocol", "Worker partial line exceeds quota");
      if (process.state() == QProcess::NotRunning) break;
      const bool debugExpired = debugPauseAt >= 0 && (clock.elapsed() - debugPauseAt >= 300000 ||
                                                      clock.elapsed() - debugHeartbeat >= 15000);
      const bool expired =
          debugExpired ||
          (debugPauseAt < 0 && (clock.elapsed() - debugPausedMs >= hardLimit ||
                                (!started && clock.elapsed() >= startup) ||
                                (phaseDeadline > 0 && clock.elapsed() >= phaseDeadline)));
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
  return completeAttempt(final, options, package, taskId, round, profile, packageKey, directory,
                         entryStarted);
}

/// @brief 进程内尝试只更换执行位置；事件、输出目录和结果与独立 worker 相同。
static QJsonObject executeAttempt(const RunOptions &options, const CasePackage &package,
                                  const QString &runId, const QString &taskId,
                                  const QString &attemptId, int number, int round,
                                  const QString &profile, const QString &packageKey,
                                  const QString &directory, bool recovery,
                                  std::atomic_bool &cancelled) {
  if (!options.inProcessLane)
    return attempt(options, package, runId, taskId, attemptId, number, round, profile, packageKey,
                   directory, recovery, cancelled);
  ResultWriter writer(runId, attemptId, taskId);
  QDir().mkpath(directory);
  writer.event(Protocol::kWorkerStarted, {{"pid", QCoreApplication::applicationPid()},
                                          {"targetId", options.targetId},
                                          {"taskId", taskId},
                                          {"caseId", package.gameId + "." + package.id},
                                          {"round", round},
                                          {"profile", profile},
                                          {"packageKey", packageKey},
                                          {"source", package.config["source"]},
                                          {"timeouts", package.manifest["timeouts"]},
                                          {"resultDirectory", directory}});
  QFile events(QDir(directory).filePath("events.jsonl"));
  if (!events.open(QIODevice::WriteOnly))
    throw Error(ExitInternal, "protocol", "Cannot open attempt events");
  bool entry = false;
  QJsonObject result;
  ResultWriter::EventScope sink([&](const QJsonObject &event) {
    const QByteArray line = QJsonDocument(event).toJson(QJsonDocument::Compact) + '\n';
    if (events.size() < 16 * 1024 * 1024) events.write(line);
    const QString type = event["type"].toString();
    if (type == "phase" && event["name"] == "entry" && event["state"] == "started") entry = true;
    if (type == "result") result = event;
    if (type == "inputState")
      writer.event(type, event);
    else
      writer.event(Protocol::kWorker, {{"targetId", options.targetId}, {"event", event}});
  });
  WorkerOptions worker;
  worker.directory = package.root;
  worker.output = directory;
  worker.runId = runId;
  worker.taskId = taskId;
  worker.attemptId = attemptId;
  worker.targetId = options.targetId;
  worker.attempt = number;
  worker.allowInput = options.allowInput && !options.probe;
  worker.useVm = options.useVm;
  worker.recoveryOnly = recovery;
  worker.inProcess = true;
  worker.groupManaged = options.groupWorker;
  worker.detectorPool = options.detectorPool;
  worker.cancelled = &cancelled;
  worker.attemptTimeoutMs = package.timeout("attempt", 60000);
  worker.cleanupFunctions = false;
  const int code = executeWorker(worker);
  if (result.isEmpty())
    result = writer.result(package.gameId + "." + package.id, number, code,
                           {{"kind", "protocol"}, {"message", "Missing lane result"}}, 0);
  for (const auto &key : {"protocolVersion", "seq", "type"}) result.remove(key);
  return completeAttempt(result, options, package, taskId, round, profile, packageKey, directory,
                         entry);
}

namespace {
/// @brief 坏包修复前尽可能保留可解析的逻辑身份；失败时仍使用工作区选择键。
struct PackageIdentity {
  bool valid = false;
  QString gameId;
  QString caseId;
  QString caseType = "business";
};

PackageIdentity inspectPackageIdentity(const QString &directory) {
  QJsonObject manifest;
  QString error;
  if (!readJsonObject(QDir(directory).filePath("manifest.json"), 4 * 1024 * 1024, &manifest,
                      &error))
    return {};
  const QString gameId = manifest["gameId"].toString();
  const QString id = manifest["id"].toString();
  static const QRegularExpression safe("^[A-Za-z0-9][A-Za-z0-9_.-]{0,79}$");
  if (!safe.match(id).hasMatch() || !safe.match(gameId).hasMatch()) return {};
  const QString caseId = gameId + "." + id;
  if (gameId.endsWith('.') || id.endsWith('.') || !validStorageComponent(caseId)) return {};
  return {true, gameId, caseId, manifest["caseType"].toString("business")};
}

/// @brief 发现阶段结果；包已加载或运行前失败都在此保留身份与选中轮次。
struct PendingCase {
  std::optional<CasePackage> package;
  QString path;
  QString packageKey;
  QString caseId;
  QString logicalCaseId;
  QString gameId;
  QString profile;
  QString identitySource = "package";
  QString directoryKey;
  QString caseType = "business";
  QJsonObject failure;
  int failureCode = ExitPackage;
  QSet<int> rounds;
};
}  // namespace

int runSuite(const RunOptions &options, std::atomic_bool &cancelled, QJsonObject *summaryOut) {
  ExecutionControl controlPump(options.readControl, cancelled);
  const QStringList paths = CasePackage::discover(options.directory);
  if (!options.rerunFailed && qint64(paths.size()) * options.repeat > 10000)
    throw Error(ExitPackage, "package", "Suite exceeds 10000 scheduled cases");
  const QString runId = QDateTime::currentDateTimeUtc().toString("yyyyMMddTHHmmsszzz") + "-" +
                        QUuid::createUuid().toString(QUuid::Id128).left(8);
  const QString root = QDir(options.output).absoluteFilePath(runId);
  ResultWriter writer(runId, {});
  QElapsedTimer suiteClock;
  suiteClock.start();
  if (options.emitSummary) writer.event("runState", {{"state", "preparing"}});
  QJsonArray results;
  int totalCode = 0;
  QSet<QString> unhealthyResources;
  std::unique_ptr<ResourceLease> lease;
  QString currentLease;
  QSet<QString> identities;
  QSet<QString> mappedTaskIds;
  QVector<PendingCase> pendingCases;
  RerunSelection selection;
  if (options.rerunFailed)
    selection = buildRerunSelection(options.baseline, options.rerunPolicy, options.targetId);

  // 单个坏包也产生结果，并继续校验其他包；重复 ID 不得覆盖已有证据。
  for (const auto &path : paths) {
    PendingCase item;
    item.path = path;
    item.packageKey = packageSelectionKey(options.directory, path);
    std::optional<CasePackage> loaded;
    QString failureKind;
    QString failureMessage;
    int failureCode = ExitPackage;
    try {
      loaded = CasePackage::load(path, false);
      const QString identity = loaded->gameId + "." + loaded->id;
      if (identities.contains(identity.toCaseFolded()))
        throw Error(ExitPackage, "package", "Duplicate case identity: " + identity);
      identities.insert(identity.toCaseFolded());
    } catch (const Error &error) {
      failureKind = error.kind;
      failureMessage = error.message;
      failureCode = error.code;
      loaded.reset();
    } catch (const std::exception &error) {
      failureKind = "capability";
      failureMessage = QString::fromUtf8(error.what());
      failureCode = ExitInternal;
      loaded.reset();
    }
    if (loaded) {
      item.caseId = loaded->gameId + "." + loaded->id;
      item.logicalCaseId = item.caseId;
      item.gameId = loaded->gameId;
      item.caseType = loaded->manifest["caseType"].toString("business");
      item.profile = loaded->profile;
      item.identitySource = "package";
      item.directoryKey = item.caseId;
      {
        try {
          // 先解析目标方案和参数，再编译流程，避免用默认方案提前拒绝合法的目标覆盖。
          if (!options.profileOverride.isEmpty()) loaded->applyProfile(options.profileOverride);
          loaded->applyParameters(options.parameterOverrides);
          if (!options.debugUntil.isEmpty()) {
            bool found = false;
            for (const auto &entry : loaded->flow.sourceMap)
              if (entry.toObject()["stepId"] == options.debugUntil) found = true;
            if (!found)
              throw Error(ExitPackage, "package", "Debug target step is missing or disabled");
          }
          item.profile = loaded->profile;
        } catch (const Error &error) {
          item.failure = {{"kind", error.kind}, {"message", error.message}};
          item.failureCode = error.code;
        }
      }
      if (selection.enabled) {
        auto selected =
            selectedTasksForCase(selection, item.caseId, options.targetId, item.profile);
        if (selected.isEmpty()) {
          // 坏包修复后可能使用新的逻辑身份；仅恢复此前身份未知的任务。
          for (const auto &task : selectedTasksForPackageKey(selection, item.packageKey))
            if (task["identitySource"].toString("package") != "package") selected.append(task);
        }
        if (selected.isEmpty()) continue;
        for (const auto &task : selected) {
          item.rounds.insert(task["round"].toInt(1));
          mappedTaskIds.insert(task["taskId"].toString());
        }
      } else {
        for (int round = 1; round <= options.repeat; ++round) item.rounds.insert(round);
      }
      if (item.failure.isEmpty()) try {
          auto package = freezePackage(*loaded, QDir(root).filePath("snapshots/" + item.caseId),
                                       options.sourceOverride, options.image, &cancelled);
          preflightCapabilities(package, !options.image.isEmpty());
          if (options.image.isEmpty()) resourceLeasePath(package.config["source"].toObject());
          item.package = std::move(package);
        } catch (const Error &error) {
          item.failure = {{"kind", error.kind}, {"message", error.message}};
          item.failureCode = error.code;
        }
      pendingCases.append(std::move(item));
    } else {
      const auto identity = inspectPackageIdentity(path);
      item.caseId = invalidCaseId(item.packageKey);
      item.logicalCaseId = identity.valid ? identity.caseId : QString();
      item.gameId = identity.valid ? identity.gameId : QString();
      item.caseType = identity.valid ? identity.caseType : QStringLiteral("business");
      item.identitySource = "selection-key";
      item.directoryKey = QStringLiteral("invalid/") + item.caseId.mid(8);
      item.failure = {{"kind", failureKind}, {"message", failureMessage}};
      item.failureCode = failureCode;
      if (selection.enabled) {
        auto selected = selectedTasksForPackageKey(selection, item.packageKey);
        if (identity.valid) {
          const auto byIdentity =
              selectedTasksForCase(selection, identity.caseId, options.targetId, {});
          if (!byIdentity.isEmpty()) selected = byIdentity;
        }
        if (selected.isEmpty()) continue;
        for (const auto &task : selected) {
          item.rounds.insert(task["round"].toInt(1));
          mappedTaskIds.insert(task["taskId"].toString());
          if (item.profile.isEmpty()) item.profile = task["profile"].toString();
        }
      } else {
        for (int round = 1; round <= options.repeat; ++round) item.rounds.insert(round);
      }
      pendingCases.append(std::move(item));
    }
  }
  evaluateGates(options.gates, {}, {});
  QStringList plannedTasks;
  QJsonArray planItems;
  for (const auto &item : pendingCases) {
    auto rounds = item.rounds.values();
    std::sort(rounds.begin(), rounds.end());
    for (int round : rounds) {
      const QString taskId = taskIdentity(item.caseId, options.targetId, item.profile, round);
      plannedTasks << taskId;
      planItems.append(QJsonObject{
          {"taskId", taskId},
          {"caseId", item.caseId},
          {"targetId", options.targetId},
          {"profile", item.profile},
          {"round", round},
          {"packageKey", item.packageKey},
          {"snapshotId", item.package ? item.package->snapshotId : QString()},
          {"resource", item.package ? resourceLeasePath(item.package->config["source"].toObject())
                                    : QString()}});
    }
  }
  const qint64 discoveryMs = suiteClock.elapsed();
  ResultWriter::save(QDir(root).filePath("run-plan.json"),
                     QJsonObject{{"schemaVersion", 1},
                                 {"runId", runId},
                                 {"executionMode",
                                  options.inProcessLane ? "in_process_lanes" : "isolated_workers"},
                                 {"tasks", planItems}});
  int scheduled = plannedTasks.size();
  QString selectionError;
  if (selection.enabled && mappedTaskIds.isEmpty() &&
      (!selection.failedTasks.isEmpty() || selection.outOfScopeFailures > 0))
    selectionError =
        selection.failedTasks.isEmpty() ? "selection.target-mismatch" : "selection.unmapped";
  if (options.emitSummary) writer.event("runState", {{"state", "running"}});

  QByteArray suiteControl;
  bool cancelStateSent = false;
  for (const auto &item : pendingCases) {
    auto rounds = item.rounds.values();
    std::sort(rounds.begin(), rounds.end());
    if (!item.package) {
      for (int round : rounds) {
        const QString taskId = taskIdentity(item.caseId, options.targetId, item.profile, round);
        const QString attemptId =
            attemptIdentity(taskId, 1) + (options.groupGeneration
                                              ? QString("|group-%1").arg(options.groupGeneration)
                                              : QString());
        const QString directory =
            QDir(root).filePath(item.directoryKey + '/' + attemptDirectoryName(round, 1));
        auto result = ResultWriter(runId, attemptId, taskId)
                          .result(item.caseId, 1, item.failureCode, item.failure, 0);
        result["logicalCaseId"] = item.logicalCaseId;
        result["gameId"] = item.gameId;
        result["caseType"] = item.caseType;
        result["targetId"] = options.targetId;
        result["profile"] = item.profile;
        result["round"] = round;
        result["packageKey"] = item.packageKey;
        result["identitySource"] = item.identitySource;
        result["snapshotId"] = "";
        result["executed"] = false;
        if (result[Protocol::kResultDirectory].toString().isEmpty())
          result[Protocol::kResultDirectory] = directory;
        result["taskTerminal"] = true;
        ResultWriter::save(QDir(directory).filePath("result.json"), result);
        writer.event(Protocol::kAttempt, result);
        results.append(result);
        totalCode = aggregateCode(totalCode, item.failureCode);
      }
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
    // 健康状态按传输目标共享，实际持锁身份还包括额外物理别名锁。
    const QString leaseKey = resourceLeasePaths(package.config["source"].toObject()).join('|');
    bool leaseAvailable = !options.groupDeniedTargets.contains(options.targetId);
    bool healthy = !unhealthyResources.contains(lockPath);
    if (!options.groupWorker && !cancelled && !package.manifest["skip"].toBool() &&
        !lockPath.isEmpty() && (!lease || currentLease != leaseKey)) {
      lease.reset();
      currentLease = leaseKey;
      lease = std::make_unique<ResourceLease>(package.config["source"].toObject());
      lease->setStaleLockTime(0);
      if (!lease->tryLock()) {
        leaseAvailable = false;
        lease.reset();
        currentLease.clear();
      }
    }
    const int retries = package.manifest["retry"].toObject()["count"].toInt(0);
    for (int round : rounds) {
      if (options.emitSummary && cancelled && !cancelStateSent) {
        cancelStateSent = true;
        writer.event("runState", {{"state", "cancelling"}});
      }
      for (int number = 1; number <= retries + 1; ++number) {
        const QString taskId = taskIdentity(caseId, options.targetId, item.profile, round);
        const QString attemptId =
            attemptIdentity(taskId, number) +
            (options.groupGeneration ? QString("|group-%1").arg(options.groupGeneration)
                                     : QString());
        const QString directory =
            QDir(root).filePath(caseId + '/' + attemptDirectoryName(round, number));
        QJsonObject result;
        if (!leaseAvailable) {
          result =
              ResultWriter(runId, attemptId, taskId)
                  .result(caseId, number, ExitEnvironment,
                          {{"kind", "environment"}, {"message", "Another runner owns this device"}},
                          0);
        } else if (cancelled || !healthy || package.manifest["skip"].toBool()) {
          const int code = cancelled ? 7 : 0;
          result = ResultWriter(runId, attemptId, taskId).result(caseId, number, code, {}, 0);
          if (!cancelled) result["status"] = "skipped";
          result["reason"] =
              cancelled ? "cancelled" : (!healthy ? "target_unhealthy" : "declared_skip");
        } else {
          const auto policy = TargetRecovery::parse(
              options.targetHealth.isEmpty() ? package.manifest["targetHealth"].toObject()
                                             : options.targetHealth);
          result = runWithTargetRecovery(
              policy, directory, attemptId, cancelled,
              [&](const QString &output, const QString &physicalId, std::atomic_bool &stop) {
                return executeAttempt(options, package, runId, taskId, physicalId, number, round,
                                      item.profile, item.packageKey, output, false, stop);
              });
        }
        result["targetId"] = options.targetId;
        result["profile"] = item.profile;
        result["round"] = round;
        result["packageKey"] = item.packageKey;
        result["identitySource"] = "package";
        result["logicalCaseId"] = caseId;
        result["caseType"] = item.caseType;
        result["snapshotId"] = package.snapshotId;
        if (result[Protocol::kResultDirectory].toString().isEmpty())
          result[Protocol::kResultDirectory] = directory;
        const QString actualDirectory = result[Protocol::kResultDirectory].toString();
        const int code = result["exitCode"].toInt();
        totalCode = aggregateCode(totalCode, code);
        if (leaseAvailable && live && code != 0 && !result["baselineRestored"].toBool()) {
          if (!cancelled && package.manifest.contains("recovery")) {
            const auto recoveryResult = executeAttempt(
                options, package, runId, taskId, attemptId + "-recovery", 1, round, item.profile,
                item.packageKey, actualDirectory + "/recovery", true, cancelled);
            result["recovery"] = QJsonObject{{"status", recoveryResult["status"]},
                                             {"failure", recoveryResult["failure"]},
                                             {"resultDirectory", actualDirectory + "/recovery"},
                                             {"attemptId", attemptId + "-recovery"}};
            healthy = recoveryResult["exitCode"].toInt() == 0;
            if (!healthy) totalCode = aggregateCode(totalCode, 6);
          } else
            healthy = false;
        }
        const auto retryReasons = package.manifest["retry"].toObject()["reasons"].toArray();
        result["taskTerminal"] = code == 0 || cancelled || !healthy || number == retries + 1 ||
                                 !retryReasons.contains(result["failure"].toObject()["kind"]);
        ResultWriter::save(QDir(result["resultDirectory"].toString()).filePath("result.json"),
                           result);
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
  const auto tasks = buildTaskResults(results);
  if (options.emitSummary && cancelled && !cancelStateSent)
    writer.event("runState", {{"state", "cancelling"}});
  if (options.emitSummary) writer.event("runState", {{"state", "releasing"}});
  QStringList flakyCases;
  QSet<QString> flakySeen;
  QJsonObject counts;
  for (const auto &value : results) {
    const QString status = value.toObject()["status"].toString();
    counts[status] = counts[status].toInt() + 1;
  }
  for (const auto &value : tasks) {
    const auto task = value.toObject();
    if (!task["flaky"].toBool()) continue;
    const QString identity = task["caseId"].toString();
    if (flakySeen.contains(identity)) continue;
    flakySeen.insert(identity);
    flakyCases << identity;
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
  QJsonObject selectionInfo{{"enabled", options.rerunFailed},
                            {"policy", rerunPolicyName(options.rerunPolicy)},
                            {"selected", options.rerunFailed ? mappedTaskIds.size() : scheduled},
                            {"empty", false},
                            {"reason", ""},
                            {"unmapped", 0}};
  if (options.rerunFailed) {
    selectionInfo["baselineRunId"] = options.baseline["runId"];
    if (!selectionError.isEmpty()) {
      selectionInfo["empty"] = true;
      selectionInfo["reason"] = selectionError;
      selectionInfo["message"] =
          QString("No failed task from the baseline maps to the current workspace (%1)")
              .arg(selectionError);
    } else if (mappedTaskIds.isEmpty() && selection.failedTasks.isEmpty() &&
               selection.outOfScopeFailures == 0) {
      selectionInfo["empty"] = true;
      selectionInfo["reason"] = "baseline.no-failures";
    } else {
      selectionInfo["unmapped"] = selection.failedTasks.size() - mappedTaskIds.size();
    }
  }
  if (!selectionError.isEmpty()) totalCode = aggregateCode(totalCode, ExitPackage);
  const auto gates = evaluateGates(options.gates, results, plannedTasks);
  if (!gates["passed"].toBool()) totalCode = aggregateCode(totalCode, ExitAssertion);
  QJsonObject summary{{"resultSchemaVersion", kResultVersion},
                      {"runId", runId},
                      {"exitCode", totalCode},
                      {"status", statusFor(totalCode)},
                      {"tasks", tasks},
                      {"attempts", results},
                      {"plan", QJsonArray::fromStringList(plannedTasks)},
                      {"selection", selectionInfo},
                      {Protocol::kResultDirectory, root},
                      {"flakyCases", QJsonArray::fromStringList(flakyCases)},
                      {"slowestSteps", slowSteps},
                      {"counts", counts},
                      {"startup", QJsonObject{{"discoveryMs", discoveryMs},
                                              {"executionMs", suiteClock.elapsed() - discoveryMs},
                                              {"totalMs", suiteClock.elapsed()}}},
                      {"stdout", consoleOutputStatistics()}};
  summary["gates"] = gates;
  summary["gatePolicy"] = options.gates;
  summary["runOptions"] = describeRunOptions(options);
  summary["exitCode"] = totalCode;
  summary["status"] = statusFor(totalCode);
  if (!options.baseline.isEmpty())
    summary["comparison"] = compareRuns(options.baseline, results, describeRunOptions(options));
  if (summaryOut) *summaryOut = summary;
  ResultWriter::save(QDir(root).filePath("summary.json"), summary);
  writeRunHtml(QDir(root).filePath("report.html"), summary);
  if (selectionInfo["empty"].toBool())
    writer.event("selection.empty", {{"reason", selectionInfo["reason"]},
                                     {"policy", selectionInfo["policy"]},
                                     {"exitCode", totalCode}});
  else if (selectionInfo["unmapped"].toInt() > 0)
    writer.event("selection.warning", {{"unmapped", selectionInfo["unmapped"]},
                                       {"selected", selectionInfo["selected"]},
                                       {"policy", selectionInfo["policy"]}});
  if (options.emitSummary)
    writer.event(Protocol::kSummary, {{"exitCode", totalCode},
                                      {"status", statusFor(totalCode)},
                                      {"attemptCount", results.size()},
                                      {Protocol::kResultDirectory, root},
                                      {"summaryPath", QDir(root).filePath("summary.json")}});
  if (options.emitSummary)
    writer.event("runState", {{"state", "finished"}, {"exitCode", totalCode}});
  return totalCode;
}
}  // namespace GameTest

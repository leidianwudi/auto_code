#include "multi_runner.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QLockFile>
#include <QRegularExpression>
#include <QSet>
#include <QThread>
#include <QUuid>
#include <algorithm>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "case_executor.h"
#include "execution_control.h"
#include "group_supervisor.h"
#include "target_recovery.h"
#ifdef GAME_WITH_VISION
#include "game_automation/capability/detect/detector_pool.h"
#endif
#include "case_package.h"
#include "console_output.h"
#include "game_automation/capability/api_contract.h"
#include "game_automation/capability/util/command_runner.h"
#include "game_automation/capability/vm/vm_config.h"
#include "game_automation/common/json_io.h"
#include "game_automation/common/storage_identity.h"
#include "game_types.h"
#include "protocol_keys.h"
#include "result_writer.h"
#include "run_support.h"
#include "src/engine/function/fun_mgr.h"
#include "task_identity.h"

namespace GameTest {
namespace {
/// @brief 目标配置严格校验；未知字段和拼写错误在启动设备前失败。
void rejectUnknown(const QJsonObject &object, const QSet<QString> &allowed,
                   const QString &pointer) {
  for (auto it = object.begin(); it != object.end(); ++it)
    if (!allowed.contains(it.key()))
      throw Error(ExitPackage, "package", pointer + '/' + it.key() + ": unknown field");
}

struct Target {
  QString id;
  QString identity;
  QString profile;
  QJsonObject source;
  QJsonObject params;
  QStringList healthCommand;
  QStringList restartCommand;
  int restartAttempts = 0;
  int healthTimeoutMs = 5000;
  int healthIntervalMs = 1000;
  QString androidPackage;
  QString androidActivity;
};

QString targetId(const QJsonObject &object, qsizetype index) {
  QString id = object["id"].toString().trimmed();
  if (id.isEmpty()) id = QString("target-%1").arg(index + 1);
  static const QRegularExpression safe("^[A-Za-z0-9][A-Za-z0-9_.-]{0,63}$");
  if (!safe.match(id).hasMatch() || !validStorageComponent(id))
    throw Error(ExitPackage, "package", "Invalid target id: " + id);
  return id;
}

void validateTarget(const QJsonObject &source, const QString &id) {
  const QString type = source["type"].toString();
  if (type == "none") return;
  if (type == "adb") {
    const auto adb = source["adb"].toObject();
    if (!source["adb"].isObject() || adb["serial"].toString().trimmed().isEmpty())
      throw Error(ExitPackage, "package", "ADB target requires adb.serial: " + id);
    if (adb.contains("path") && !adb["path"].isString())
      throw Error(ExitPackage, "package", "adb.path must be a string: " + id);
    rejectUnknown(adb, {"path", "serial"}, "targets/" + id + "/adb");
    return;
  }
  if (type == "vm") {
    if (!source["vm"].isObject())
      throw Error(ExitPackage, "package", "VM target requires vm object: " + id);
    rejectUnknown(source["vm"].toObject(),
                  {"provider", "path", "name", "user", "userEnv", "password", "passwordEnv",
                   "inputCommand", "timeoutMs"},
                  "targets/" + id + "/vm");
    VmConfig::parse(source["vm"].toObject());
    return;
  }
  throw Error(ExitPackage, "package", "--multi targets support none, adb or vm only: " + id);
}

QString targetIdentity(const QJsonObject &source, const QString &id) {
  if (source["type"].toString() == "none") return "none:" + id;
  if (source["type"].toString() == "adb")
    return "adb:" + source["adb"].toObject()["serial"].toString().trimmed();
  const auto vm = source["vm"].toObject();
  return "vm:" + vm["provider"].toString().toLower() + ":" + vm["name"].toString();
}

QStringList commandList(const QJsonObject &object, const QString &key, const QString &id) {
  const auto value = object[key];
  if (value.isUndefined()) return {};
  if (!value.isArray())
    throw Error(ExitPackage, "package", "targets/" + id + "/" + key + " must be an array");
  QStringList command;
  for (const auto &part : value.toArray()) {
    if (!part.isString() || part.toString().isEmpty())
      throw Error(ExitPackage, "package",
                  "targets/" + id + "/" + key + " entries must be nonempty strings");
    command << part.toString();
  }
  return command;
}

QStringList expandTargetCommand(const QStringList &command, const Target &target) {
  QString serial;
  if (target.source["type"] == "adb") serial = target.source["adb"].toObject()["serial"].toString();
  QStringList expanded;
  for (auto part : command) {
    part.replace("{serial}", serial);
    part.replace("{device}", serial);
    part.replace("{package}", target.androidPackage);
    part.replace("{activity}", target.androidActivity);
    expanded << part;
  }
  return expanded;
}

}  // namespace

int runMulti(const RunOptions &options, std::atomic_bool &cancelled) {
  QElapsedTimer multiClock;
  multiClock.start();
  QJsonObject document;
  QString error;
  if (!readJsonObject(QFileInfo(options.targets).absoluteFilePath(), 4 * 1024 * 1024, &document,
                      &error))
    throw Error(ExitPackage, "package", error);
  rejectUnknown(document, {"targets", "concurrency", "executionMode"}, "targets.json");
  const QString executionMode = document["executionMode"].toString("isolated_workers");
  if (executionMode != "isolated_workers" && executionMode != "in_process_lanes")
    throw Error(ExitPackage, "package",
                "executionMode must be isolated_workers or in_process_lanes");
  const auto array = document["targets"].toArray();
  if (array.isEmpty())
    throw Error(ExitPackage, "package", "targets file requires a nonempty targets array");
  int concurrency = int(std::min<qsizetype>(array.size(), 64));
  if (document.contains("concurrency")) {
    const auto value = document["concurrency"];
    if (!value.isDouble() || value.toInt() < 1 || value.toInt() > 64 ||
        value.toDouble() != value.toInt())
      throw Error(ExitPackage, "package", "concurrency must be an integer 1..64");
    concurrency = value.toInt();
  }
  std::vector<Target> targets;
  QSet<QString> identities;
  QSet<QString> ids;
  for (qsizetype index = 0; index < array.size(); ++index) {
    if (!array[index].isObject())
      throw Error(ExitPackage, "package", "targets array must contain objects");
    const auto object = array[index].toObject();
    rejectUnknown(object,
                  {"id", "type", "adb", "vm", "profile", "resourceId", "healthCommand",
                   "restartCommand", "restartAttempts", "healthTimeoutMs", "healthIntervalMs",
                   "androidPackage", "androidActivity", "params"},
                  "targets[" + QString::number(index) + "]");
    Target target;
    target.id = targetId(object, index);
    if (ids.contains(target.id.toCaseFolded()))
      throw Error(ExitPackage, "package", "Duplicate target id: " + target.id);
    ids.insert(target.id.toCaseFolded());
    if (object.contains("profile") && !object["profile"].isString())
      throw Error(ExitPackage, "package", "target.profile must be a string: " + target.id);
    target.profile = object["profile"].toString().trimmed();
    if (object.contains("params") && !object["params"].isObject())
      throw Error(ExitPackage, "package", "target.params must be an object: " + target.id);
    target.params = options.parameterOverrides;
    const auto overrides = object["params"].toObject();
    for (auto it = overrides.begin(); it != overrides.end(); ++it)
      target.params[it.key()] = it.value();
    target.healthCommand = commandList(object, "healthCommand", target.id);
    target.restartCommand = commandList(object, "restartCommand", target.id);
    target.androidPackage = object["androidPackage"].toString();
    target.androidActivity = object["androidActivity"].toString();
    if (object.contains("restartAttempts") &&
        (!object["restartAttempts"].isDouble() || object["restartAttempts"].toInt(-1) < 0 ||
         object["restartAttempts"].toInt(-1) > 5 ||
         object["restartAttempts"].toDouble() != object["restartAttempts"].toInt()))
      throw Error(ExitPackage, "package", "targets/" + target.id + "/restartAttempts must be 0..5");
    target.restartAttempts =
        object.value("restartAttempts").toInt(target.restartCommand.isEmpty() ? 0 : 1);
    if (object.contains("healthTimeoutMs") &&
        (!object["healthTimeoutMs"].isDouble() || object["healthTimeoutMs"].toInt(-1) < 100 ||
         object["healthTimeoutMs"].toInt(-1) > 60000 ||
         object["healthTimeoutMs"].toDouble() != object["healthTimeoutMs"].toInt()))
      throw Error(ExitPackage, "package",
                  "targets/" + target.id + "/healthTimeoutMs must be 100..60000");
    target.healthTimeoutMs = object.value("healthTimeoutMs").toInt(5000);
    if (object.contains("healthIntervalMs") &&
        (!object["healthIntervalMs"].isDouble() || object["healthIntervalMs"].toInt(-1) < 100 ||
         object["healthIntervalMs"].toInt(-1) > 60000 ||
         object["healthIntervalMs"].toDouble() != object["healthIntervalMs"].toInt()))
      throw Error(ExitPackage, "package",
                  "targets/" + target.id + "/healthIntervalMs must be 100..60000");
    target.healthIntervalMs = object.value("healthIntervalMs").toInt(1000);
    target.source = object;
    target.source.remove("id");
    target.source.remove("profile");
    target.source.remove("params");
    target.source.remove("healthCommand");
    target.source.remove("restartCommand");
    target.source.remove("restartAttempts");
    target.source.remove("healthTimeoutMs");
    target.source.remove("healthIntervalMs");
    target.source.remove("androidPackage");
    target.source.remove("androidActivity");
    validateTarget(target.source, target.id);
    if (target.source["type"] == "adb") {
      const auto adb = target.source["adb"].toObject();
      const QString adbProgram = adb["path"].toString().isEmpty() ? "adb" : adb["path"].toString();
      const QString serial = adb["serial"].toString();
      const QString packageName = object["androidPackage"].toString();
      if (!packageName.isEmpty()) {
        if (target.healthCommand.isEmpty())
          target.healthCommand = {adbProgram, "-s", serial, "shell", "pidof", packageName};
        if (target.restartCommand.isEmpty()) {
          const QString activity = object["androidActivity"].toString();
          target.restartCommand =
              activity.isEmpty()
                  ? QStringList{adbProgram,  "-s",     serial,
                                "shell",     "monkey", "-p",
                                packageName, "-c",     "android.intent.category.LAUNCHER",
                                "1"}
                  : QStringList{adbProgram, "-s",    serial, "shell",
                                "am",       "start", "-n",   packageName + "/" + activity};
          if (!object.contains("restartAttempts")) target.restartAttempts = 1;
        }
      }
    }
    TargetRecovery::parse(
        {{"healthCommand",
          QJsonArray::fromStringList(expandTargetCommand(target.healthCommand, target))},
         {"restartCommand",
          QJsonArray::fromStringList(expandTargetCommand(target.restartCommand, target))},
         {"restartAttempts", target.restartAttempts},
         {"healthTimeoutMs", target.healthTimeoutMs},
         {"healthIntervalMs", target.healthIntervalMs}});
    target.identity = target.source["type"] == "none" ? targetIdentity(target.source, target.id)
                                                      : resourceLeasePath(target.source);
    auto locks = resourceLeasePaths(target.source);
    if (locks.isEmpty()) locks << target.identity;
    for (const auto &lock : locks) {
      if (identities.contains(lock))
        throw Error(ExitPackage, "package", "Duplicate multi target: " + target.id);
      identities.insert(lock);
    }
    targets.push_back(std::move(target));
  }
  if (qint64(targets.size()) * options.repeat > 10000)
    throw Error(ExitPackage, "package", "Multi run exceeds 10000 scheduled lanes");

  const QStringList discovered = CasePackage::discover(options.directory);
  if (discovered.size() != 1)
    throw Error(ExitPackage, "package", "--multi requires exactly one .gcase package");
  auto package = CasePackage::load(discovered.first(), false);
  const QString caseId = package.gameId + "." + package.id;
  const auto profiles = package.config["profiles"].toObject();
  for (const auto &target : targets)
    if (!target.profile.isEmpty() && !profiles.value(target.profile).isObject())
      throw Error(ExitPackage, "package",
                  "Unknown target profile: " + target.id + " / " + target.profile);
  const QString runId = options.groupWorker
                            ? options.groupRunId
                            : QDateTime::currentDateTimeUtc().toString("yyyyMMddTHHmmsszzz") + "-" +
                                  QUuid::createUuid().toString(QUuid::Id128).left(8);
  const QString root =
      options.groupWorker ? options.groupRoot : QDir(options.output).absoluteFilePath(runId);
  if (executionMode == "in_process_lanes" && !options.groupWorker) {
    QJsonArray plan;
    for (const auto &target : targets) {
      const auto selection =
          options.rerunFailed
              ? buildRerunSelection(options.baseline, options.rerunPolicy, target.id)
              : RerunSelection{};
      const QString profile = target.profile.isEmpty() ? package.profile : target.profile;
      QSet<int> rounds;
      if (options.rerunFailed) {
        for (const auto &task : selectedTasksForCase(selection, caseId, target.id, profile))
          rounds.insert(task["round"].toInt(1));
        for (const auto &task : selectedTasksForPackageKey(selection, "."))
          if (task["identitySource"].toString("package") != "package" &&
              task["targetId"].toString() == target.id)
            rounds.insert(task["round"].toInt(1));
      } else
        for (int round = 1; round <= options.repeat; ++round) rounds.insert(round);
      for (int round : rounds)
        plan.append(
            QJsonObject{{"taskId", taskIdentity(caseId, target.id, profile, round)},
                        {"caseId", caseId},
                        {"gameId", package.gameId},
                        {"caseType", package.manifest.value("caseType").toString("business")},
                        {"targetId", target.id},
                        {"profile", profile},
                        {"round", round},
                        {"packageKey", "."},
                        {"source", target.source}});
    }
    return superviseLaneGroup(options, root, runId, plan, cancelled);
  }
  ExecutionControl controlPump(options.readControl, cancelled);
  RunOptions laneBase = options;
#ifdef GAME_WITH_VISION
  if (executionMode == "in_process_lanes")
    laneBase.detectorPool = std::make_shared<DetectorPool>(concurrency);
#endif
  evaluateGates(options.gates, {}, {});
  ResultWriter writer(runId, {});
  writer.event("runState", {{"state", "preparing"}});
  QJsonArray outerPlan;
  for (const auto &target : targets)
    outerPlan.append(QJsonObject{{"targetId", target.id},
                                 {"profile", target.profile},
                                 {"type", target.source["type"]},
                                 {"resource", target.identity},
                                 {"planPath", QString()}});
  ResultWriter::save(QDir(root).filePath("run-plan.json"),
                     QJsonObject{{"schemaVersion", 1},
                                 {"runId", runId},
                                 {"executionMode", executionMode},
                                 {"concurrency", concurrency},
                                 {"targets", outerPlan}});
  std::vector<QJsonObject> summaries(targets.size());
  const int workers = std::min<int>(concurrency, int(targets.size()));
  std::vector<std::thread> threads;
  // 先串行创建共享 lane 根，避免并发 mkpath 在相同父路径上竞争。
  QDir().mkpath(QDir(root).filePath("lanes"));
  for (const auto &target : targets) QDir().mkpath(QDir(root).filePath("lanes/" + target.id));
  std::atomic<size_t> next{0};
  std::atomic_int finished{0};
  // 两种模式共用调度和生命周期；原生故障分别由单 worker 或外层组 supervisor 兜底。
  for (int thread = 0; thread < workers; ++thread)
    threads.emplace_back([&] {
      for (;;) {
        const size_t index = next.fetch_add(1);
        if (index >= targets.size()) break;
        const auto &target = targets[index];
        RunOptions lane = laneBase;
        lane.inProcessLane = executionMode == "in_process_lanes";
        lane.targetHealth = QJsonObject{
            {"healthCommand",
             QJsonArray::fromStringList(expandTargetCommand(target.healthCommand, target))},
            {"restartCommand",
             QJsonArray::fromStringList(expandTargetCommand(target.restartCommand, target))},
            {"restartAttempts", target.restartAttempts},
            {"healthTimeoutMs", target.healthTimeoutMs},
            {"healthIntervalMs", target.healthIntervalMs}};
        lane.directory = package.root;
        lane.output = QDir(root).filePath("lanes/" + target.id);
        lane.targetId = target.id;
        lane.sourceOverride = target.source["type"] == "none" &&
                                      package.config["source"].toObject()["type"] == "image"
                                  ? package.config["source"].toObject()
                                  : target.source;
        lane.profileOverride = target.profile;
        lane.parameterOverrides = target.params;
        lane.readControl = false;
        lane.emitSummary = false;
        lane.gates = {};
        try {
          runSuite(lane, cancelled, &summaries[index]);
        } catch (const std::exception &exception) {
          QJsonArray attempts;
          int code = ExitInternal;
          QString kind = "capability";
          QString message = QString::fromUtf8(exception.what());
          if (const auto *error = dynamic_cast<const Error *>(&exception)) {
            code = error->code;
            kind = error->kind;
            message = error->message;
          }
          if (kind == "selection.empty") {
            summaries[index] = QJsonObject{
                {"attempts", QJsonArray()},
                {"tasks", QJsonArray()},
                {"plan", QJsonArray()},
                {"exitCode", code},
                {"selection", QJsonObject{{"enabled", true},
                                          {"policy", rerunPolicyName(options.rerunPolicy)},
                                          {"selected", 0},
                                          {"empty", true},
                                          {"reason", "selection.unmapped"},
                                          {"message", message}}}};
            continue;
          }
          const QString profile =
              target.profile.isEmpty() ? package.config["profile"].toString() : target.profile;
          const QString packageKey = packageSelectionKey(options.directory, package.root);
          for (int round = 1; round <= options.repeat; ++round) {
            const QString taskId = taskIdentity(caseId, target.id, profile, round);
            const QString attemptId = attemptIdentity(taskId, 1);
            const QString directory =
                QDir(root).filePath("errors/" + target.id + '/' + attemptDirectoryName(round, 1));
            auto result = ResultWriter(runId, attemptId, taskId)
                              .result(caseId, 1, cancelled ? ExitCancelled : code,
                                      {{"kind", kind}, {"message", message}}, 0);
            result["gameId"] = package.gameId;
            result["caseType"] = package.manifest["caseType"].toString("business");
            result["targetId"] = target.id;
            result["profile"] = profile;
            result["round"] = round;
            result["packageKey"] = packageKey;
            result["identitySource"] = "package";
            result["logicalCaseId"] = caseId;
            result["snapshotId"] = package.snapshotId;
            result["executed"] = false;
            result[Protocol::kResultDirectory] = directory;
            ResultWriter::save(QDir(directory).filePath("result.json"), result);
            writer.event(Protocol::kAttempt, result);
            attempts.append(result);
          }
          QJsonArray attemptPlan;
          for (const auto &attempt : attempts)
            attemptPlan.append(attempt.toObject()["taskId"].toString());
          summaries[index] = QJsonObject{
              {"attempts", attempts},
              {"tasks", buildTaskResults(attempts)},
              {"plan", attemptPlan},
              {"exitCode", code},
              {"selection", QJsonObject{{"enabled", false},
                                        {"policy", rerunPolicyName(options.rerunPolicy)},
                                        {"selected", attempts.size()}}}};
        }
      }
      ++finished;
    });
  QByteArray control;
  bool cancelStateSent = false;
  writer.event("runState", {{"state", "running"}});
  while (finished.load() < workers) {
    if (cancelled && !cancelStateSent) {
      cancelStateSent = true;
      writer.event("runState", {{"state", "cancelling"}});
    }
    QThread::msleep(10);
  }
  for (auto &thread : threads) thread.join();
  if (executionMode == "in_process_lanes") FunMgr::cleanup();
  QJsonArray results, tasks, targetIds, flaky, slowSteps;
  QStringList plannedTasks;
  QJsonObject counts;
  int totalCode = 0;
  int selectedTasks = 0;
  for (size_t index = 0; index < summaries.size(); ++index) {
    targetIds.append(targets[index].id);
    const auto &summary = summaries[index];
    auto targetPlan = outerPlan[int(index)].toObject();
    const QString planPath = QDir(summary["resultDirectory"].toString()).filePath("run-plan.json");
    if (QFileInfo::exists(planPath)) targetPlan["planPath"] = planPath;
    outerPlan[int(index)] = targetPlan;
    for (const auto &value : summary["attempts"].toArray()) {
      results.append(value);
      const QString status = value.toObject()["status"].toString();
      counts[status] = counts[status].toInt() + 1;
    }
    for (const auto &value : summary["tasks"].toArray()) tasks.append(value);
    for (const auto &value : summary["plan"].toArray()) plannedTasks.append(value.toString());
    for (const auto &value : summary["flakyCases"].toArray())
      flaky.append(targets[index].id + "/" + value.toString());
    for (const auto &value : summary["slowestSteps"].toArray()) {
      auto step = value.toObject();
      step["targetId"] = targets[index].id;
      slowSteps.append(step);
    }
    totalCode = aggregateCode(totalCode, summary["exitCode"].toInt());
    if (options.rerunFailed) selectedTasks += summary["selection"].toObject()["selected"].toInt();
  }
  ResultWriter::save(QDir(root).filePath("run-plan.json"), {{"schemaVersion", 1},
                                                            {"runId", runId},
                                                            {"executionMode", executionMode},
                                                            {"concurrency", concurrency},
                                                            {"targets", outerPlan}});
  const int scheduled = plannedTasks.size();
  RerunSelection globalSelection;
  int globalFailures = 0;
  if (options.rerunFailed) {
    globalSelection = buildRerunSelection(options.baseline, options.rerunPolicy, {});
    globalFailures = globalSelection.failedTasks.size() + globalSelection.outOfScopeFailures;
  }
  QJsonObject selectionInfo{{"enabled", options.rerunFailed},
                            {"policy", rerunPolicyName(options.rerunPolicy)},
                            {"selected", options.rerunFailed ? selectedTasks : scheduled},
                            {"empty", false},
                            {"reason", ""},
                            {"unmapped", 0}};
  QString selectionError;
  if (options.rerunFailed) {
    selectionInfo["baselineRunId"] = options.baseline["runId"];
    selectionInfo["unmapped"] = std::max(0, globalFailures - selectedTasks);
    if (selectedTasks == 0 && globalFailures > 0) {
      selectionError = globalSelection.failedTasks.isEmpty() ? "selection.target-mismatch"
                                                             : "selection.unmapped";
      selectionInfo["empty"] = true;
      selectionInfo["reason"] = selectionError;
      selectionInfo["message"] =
          QString("No failed task from the baseline maps to the selected targets (%1)")
              .arg(selectionError);
    } else if (selectedTasks == 0) {
      selectionInfo["empty"] = true;
      selectionInfo["reason"] = "baseline.no-failures";
    }
  }
  if (!selectionError.isEmpty()) totalCode = aggregateCode(totalCode, ExitPackage);
  const auto gates = evaluateGates(options.gates, results, plannedTasks);
  if (!gates["passed"].toBool()) totalCode = aggregateCode(totalCode, ExitAssertion);
  if (cancelled) totalCode = aggregateCode(totalCode, ExitCancelled);
  QJsonObject summary{{"resultSchemaVersion", kResultVersion},
                      {"runId", runId},
                      {"exitCode", totalCode},
                      {"status", statusFor(totalCode)},
                      {"tasks", tasks},
                      {"attempts", results},
                      {"plan", QJsonArray::fromStringList(plannedTasks)},
                      {"selection", selectionInfo},
                      {Protocol::kResultDirectory, root},
                      {"counts", counts},
                      {"concurrency", workers},
                      {"targets", targetIds},
                      {"executionMode", executionMode},
                      {"gates", gates},
                      {"flakyCases", flaky},
                      {"slowestSteps", slowSteps},
                      {"startup", QJsonObject{{"totalMs", multiClock.elapsed()}}},
                      {"stdout", consoleOutputStatistics()}};
  summary["gatePolicy"] = options.gates;
  summary["runOptions"] = describeRunOptions(options);
  if (!options.baseline.isEmpty()) {
    auto currentOptions = describeRunOptions(options);
    currentOptions["executionMode"] = executionMode;
    summary["comparison"] = compareRuns(options.baseline, results, currentOptions);
  }
  writer.event("runState", {{"state", "releasing"}});
#ifdef GAME_WITH_VISION
  if (laneBase.detectorPool) summary["detectorPool"] = laneBase.detectorPool->statistics();
#endif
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
  writer.event(Protocol::kSummary, {{"exitCode", totalCode},
                                    {"status", statusFor(totalCode)},
                                    {"attemptCount", results.size()},
                                    {Protocol::kResultDirectory, root},
                                    {"summaryPath", QDir(root).filePath("summary.json")}});
  writer.event("runState", {{"state", "finished"}, {"exitCode", totalCode}});
  return totalCode;
}
}  // namespace GameTest

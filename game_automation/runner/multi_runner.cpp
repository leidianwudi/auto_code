#include "multi_runner.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <QThread>
#include <QUuid>
#include <algorithm>
#include <mutex>
#include <thread>
#include <vector>

#include "case_package.h"
#include "console_output.h"
#include "game_automation/capability/vm/vm_config.h"
#include "game_automation/common/json_io.h"
#include "game_automation/common/storage_identity.h"
#include "game_types.h"
#include "protocol_keys.h"
#include "result_writer.h"
#include "run_support.h"

namespace GameTest {
namespace {
struct Target {
  QString id;
  QString identity;
  QJsonObject source;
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
    return;
  }
  if (type == "vm") {
    if (!source["vm"].isObject())
      throw Error(ExitPackage, "package", "VM target requires vm object: " + id);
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
}  // namespace

int runMulti(const RunOptions &options, std::atomic_bool &cancelled) {
  QJsonObject document;
  QString error;
  if (!readJsonObject(QFileInfo(options.targets).absoluteFilePath(), 4 * 1024 * 1024, &document,
                      &error))
    throw Error(ExitPackage, "package", error);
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
    Target target;
    target.id = targetId(object, index);
    if (ids.contains(target.id.toCaseFolded()))
      throw Error(ExitPackage, "package", "Duplicate target id: " + target.id);
    ids.insert(target.id.toCaseFolded());
    target.source = object;
    target.source.remove("id");
    validateTarget(target.source, target.id);
    target.identity = target.source["type"] == "none" ? targetIdentity(target.source, target.id)
                                                      : resourceLeasePath(target.source);
    if (identities.contains(target.identity.toCaseFolded()))
      throw Error(ExitPackage, "package", "Duplicate multi target: " + target.id);
    identities.insert(target.identity.toCaseFolded());
    targets.push_back(std::move(target));
  }
  if (qint64(targets.size()) * options.repeat > 10000)
    throw Error(ExitPackage, "package", "Multi run exceeds 10000 scheduled lanes");

  const QStringList discovered = CasePackage::discover(options.directory);
  if (discovered.size() != 1)
    throw Error(ExitPackage, "package", "--multi requires exactly one .gcase package");
  auto package = CasePackage::load(discovered.first());
  const QString caseId = package.gameId + "." + package.id;
  const QString runId = QDateTime::currentDateTimeUtc().toString("yyyyMMddTHHmmsszzz") + "-" +
                        QUuid::createUuid().toString(QUuid::Id128).left(8);
  const QString root = QDir(options.output).absoluteFilePath(runId);
  package = freezePackage(package, QDir(root).filePath("snapshot"));
  evaluateGates(options.gates, {}, 0);
  ResultWriter writer(runId, {});
  std::vector<QJsonObject> summaries(targets.size());
  std::atomic<size_t> next{0};
  std::atomic_int finished{0};
  const int workers = std::min<int>(concurrency, int(targets.size()));
  std::vector<std::thread> threads;
  // 每路复用串行看护：独立 worker、Job、阶段预算、恢复和重试，原生阻塞不会卡住线程回收。
  for (int thread = 0; thread < workers; ++thread)
    threads.emplace_back([&] {
      for (;;) {
        const size_t index = next.fetch_add(1);
        if (index >= targets.size()) break;
        const auto &target = targets[index];
        RunOptions lane = options;
        lane.directory = package.root;
        lane.output = QDir(root).filePath("lanes/" + target.id);
        lane.targetId = target.id;
        lane.sourceOverride = target.source;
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
          for (int round = 1; round <= options.repeat; ++round) {
            const QString attemptId = target.id + QString("-r%1-a1").arg(round);
            const QString directory = QDir(root).filePath("errors/" + attemptId);
            auto result = ResultWriter(runId, attemptId)
                              .result(caseId, 1, cancelled ? ExitCancelled : code,
                                      {{"kind", kind}, {"message", message}}, 0);
            result["targetId"] = target.id;
            result["round"] = round;
            result["snapshotId"] = package.snapshotId;
            result[Protocol::kResultDirectory] = directory;
            ResultWriter::save(QDir(directory).filePath("result.json"), result);
            writer.event(Protocol::kAttempt, result);
            attempts.append(result);
          }
          summaries[index] = QJsonObject{{"attempts", attempts}, {"exitCode", code}};
        }
      }
      ++finished;
    });
  QByteArray control;
  while (finished.load() < workers) {
    pollRunControl(control, cancelled);
    QThread::msleep(10);
  }
  for (auto &thread : threads) thread.join();
  QJsonArray results, targetIds, flaky, slowSteps;
  QJsonObject counts;
  int totalCode = 0;
  int scheduled = 0;
  for (size_t index = 0; index < summaries.size(); ++index) {
    targetIds.append(targets[index].id);
    const auto &summary = summaries[index];
    for (const auto &value : summary["attempts"].toArray()) {
      results.append(value);
      const QString status = value.toObject()["status"].toString();
      counts[status] = counts[status].toInt() + 1;
    }
    for (const auto &value : summary["flakyCases"].toArray())
      flaky.append(targets[index].id + "/" + value.toString());
    for (const auto &value : summary["slowestSteps"].toArray()) {
      auto step = value.toObject();
      step["targetId"] = targets[index].id;
      slowSteps.append(step);
    }
    totalCode = aggregateCode(totalCode, summary["exitCode"].toInt());
    if (!options.rerunFailed || wasFailed(options.baseline, caseId, targets[index].id))
      scheduled += options.repeat;
  }
  const auto gates = evaluateGates(options.gates, results, scheduled);
  if (!gates["passed"].toBool()) totalCode = aggregateCode(totalCode, ExitAssertion);
  if (cancelled) totalCode = aggregateCode(totalCode, ExitCancelled);
  QJsonObject summary{{"resultSchemaVersion", kResultVersion},
                      {"runId", runId},
                      {"exitCode", totalCode},
                      {"status", statusFor(totalCode)},
                      {"attempts", results},
                      {Protocol::kResultDirectory, root},
                      {"counts", counts},
                      {"concurrency", workers},
                      {"targets", targetIds},
                      {"executionMode", "isolated_workers"},
                      {"gates", gates},
                      {"flakyCases", flaky},
                      {"slowestSteps", slowSteps},
                      {"stdout", consoleOutputStatistics()}};
  summary["gatePolicy"] = options.gates;
  summary["runOptions"] = describeRunOptions(options);
  if (!options.baseline.isEmpty()) summary["comparison"] = compareRuns(options.baseline, results);
  ResultWriter::save(QDir(root).filePath("summary.json"), summary);
  writeRunHtml(QDir(root).filePath("report.html"), summary);
  writer.event(Protocol::kSummary, {{"exitCode", totalCode},
                                    {"status", statusFor(totalCode)},
                                    {"attemptCount", results.size()},
                                    {Protocol::kResultDirectory, root},
                                    {"summaryPath", QDir(root).filePath("summary.json")}});
  return totalCode;
}
}  // namespace GameTest

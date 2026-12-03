#include "multi_runner.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>
#include <algorithm>
#include <mutex>
#include <thread>
#include <vector>

#include "case_executor.h"
#include "case_package.h"
#include "console_output.h"
#include "game_automation/capability/vm/vm_config.h"
#include "game_automation/common/json_io.h"
#include "game_types.h"
#include "protocol_keys.h"
#include "result_writer.h"
#include "src/engine/function/fun_mgr.h"

#ifdef GAME_WITH_VISION
#include "game_automation/capability/detect/detector_onnx.h"
#include "game_automation/capability/game_context.h"
#endif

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
  if (!safe.match(id).hasMatch())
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
  int concurrency = array.size();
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
    target.identity = targetIdentity(target.source, target.id);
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
  ResultWriter writer(runId, {});

#ifdef GAME_WITH_VISION
  std::shared_ptr<DetectorOnnx> sharedDetector;
  if (!package.config.value("detector").toObject().isEmpty()) {
    auto detectorPackage = package;
    const auto live = std::find_if(targets.begin(), targets.end(), [](const Target &target) {
      return target.source["type"].toString() != "none";
    });
    detectorPackage.config["source"] =
        live != targets.end() ? live->source : targets.front().source;
    sharedDetector = std::make_shared<DetectorOnnx>(detectorPackage);
    // 以标定尺寸的黑帧预热一次，所有 lane 复用同一会话时不再单独 warmup。
    const auto calibration = package.config.value("calibration").toObject();
    const int width = calibration["width"].toInt();
    const int height = calibration["height"].toInt();
    if (width > 0 && height > 0) {
      Frame warm;
      warm.width = width;
      warm.height = height;
      warm.bgra = QByteArray(qsizetype(width) * height * 4, '\0');
      sharedDetector->run(warm, {});
    }
  }
#endif

  std::mutex resultMutex;
  QJsonArray results;
  auto appendResult = [&](const QJsonObject &result) {
    std::lock_guard lock(resultMutex);
    results.append(result);
  };

  for (int round = 1; round <= options.repeat && !cancelled; ++round) {
    std::atomic<size_t> next{0};
    auto runLane = [&](size_t index) {
      const auto &target = targets[index];
      auto lanePackage = package;
      lanePackage.config["source"] = target.source;
      if (cancelled || lanePackage.manifest["skip"].toBool()) {
        const QString attemptId = QString("%1-%2-r%3-a1").arg(caseId, target.id).arg(round);
        const QString directory =
            QDir(root).filePath(caseId + "/" + target.id + "/" + QString("r%1-a1").arg(round));
        auto result = ResultWriter(runId, attemptId).result(caseId, 1, cancelled ? 7 : 0, {}, 0);
        if (!cancelled) {
          result["status"] = "skipped";
          result["reason"] = "declared_skip";
        }
        result[Protocol::kResultDirectory] = directory;
        ResultWriter::save(QDir(directory).filePath("result.json"), result);
        writer.event(Protocol::kAttempt, result);
        appendResult(result);
        return;
      }
      const int retries = lanePackage.manifest["retry"].toObject()["count"].toInt(0);
      const auto reasons = lanePackage.manifest["retry"].toObject()["reasons"].toArray();
      for (int number = 1; number <= retries + 1 && !cancelled; ++number) {
        const QString attemptId =
            QString("%1-%2-r%3-a%4").arg(caseId, target.id).arg(round).arg(number);
        const QString directory = QDir(root).filePath(
            caseId + "/" + target.id + "/" + QString("r%1-a%2").arg(round).arg(number));
        QDir().mkpath(directory);
        LaneOptions lane;
        lane.package = lanePackage;
        lane.output = directory;
        lane.runId = runId;
        lane.attemptId = attemptId;
        lane.attempt = number;
        lane.allowInput = options.allowInput;
        lane.useVm = options.useVm;
#ifdef GAME_WITH_VISION
        if (sharedDetector)
          lane.configure = [sharedDetector](GameContext &context) {
            context.setSharedDetector(sharedDetector);
          };
#endif
        QJsonObject result;
        try {
          result = executeLane(lane, cancelled);
        } catch (const std::exception &exception) {
          result = ResultWriter(runId, attemptId)
                       .result(caseId, number, 6,
                               {{"kind", "capability"},
                                {"message", QString::fromUtf8(exception.what())}},
                               0);
          ResultWriter::save(QDir(directory).filePath("result.json"), result);
          ResultWriter(runId, attemptId).event("result", result);
        }
        result[Protocol::kResultDirectory] = directory;
        writer.event(Protocol::kAttempt, result);
        appendResult(result);
        if (result["exitCode"].toInt() == 0) break;
        if (!reasons.contains(result["failure"].toObject()["kind"])) break;
      }
    };
    const int workers = std::min<int>(concurrency, int(targets.size()));
    std::vector<std::thread> threads;
    threads.reserve(size_t(workers));
    for (int index = 0; index < workers; ++index)
      threads.emplace_back([&] {
        for (;;) {
          const size_t index = next.fetch_add(1);
          if (index >= targets.size() || cancelled) break;
          runLane(index);
        }
      });
    for (auto &thread : threads) thread.join();
  }

  int totalCode = 0;
  QJsonObject counts;
  for (const auto &value : results) {
    const auto result = value.toObject();
    totalCode = aggregateCode(totalCode, result["exitCode"].toInt());
    const QString status = result["status"].toString();
    counts[status] = counts[status].toInt() + 1;
  }
  if (cancelled) totalCode = aggregateCode(totalCode, 7);
  QJsonArray targetIds;
  for (const auto &target : targets) targetIds.append(target.id);
  QJsonObject summary{{"resultSchemaVersion", kResultVersion},
                      {"runId", runId},
                      {"exitCode", totalCode},
                      {"status", statusFor(totalCode)},
                      {"attempts", results},
                      {Protocol::kResultDirectory, root},
                      {"counts", counts},
                      {"concurrency", concurrency},
                      {"targets", targetIds},
                      {"stdout", consoleOutputStatistics()}};
  ResultWriter::save(QDir(root).filePath("summary.json"), summary);
  writer.event(Protocol::kSummary, {{"exitCode", totalCode},
                                    {"status", statusFor(totalCode)},
                                    {"attemptCount", results.size()},
                                    {Protocol::kResultDirectory, root},
                                    {"summaryPath", QDir(root).filePath("summary.json")}});
  FunMgr::cleanup();
  return totalCode;
}
}  // namespace GameTest

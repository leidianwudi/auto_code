#include "game_context.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QThread>
#include <algorithm>

#include "api_contract.h"

#ifdef GAME_WITH_VISION
#include <mutex>
#include <opencv2/imgproc.hpp>

#include "detect/detector_onnx.h"
#include "detect/detector_pool.h"

#endif

#include "game_automation/runner/game_types.h"
#include "game_automation/runner/protocol_keys.h"
#include "screen/image_codec.h"

namespace GameTest {
GameContext::GameContext(CasePackage value, QString directory, ResultWriter &events)
    : package(std::move(value)), output(std::move(directory)), writer(events) {
  timer.start();
}
GameContext::~GameContext() = default;

void GameContext::initialize(const QString &imageOverride) {
  preflightCapabilities(package, !imageOverride.isEmpty());
  live = false;
  m_imagePath.clear();
  screen.reset();
  m_input.reset();
  const auto source = package.config["source"].toObject();
  const QString type = source["type"].toString();
  if (!imageOverride.isEmpty())
    m_imagePath = imageOverride;
  else if (type == "image")
    m_imagePath = package.resolve(source["path"].toString());
  else if (type == "window" || type == "adb" || type == "vm") {
    live = true;
    screen = createCaptureBackend(source);
    m_input = createInputBackend(source);
  } else if (type != "none")
    throw Error(ExitPackage, "package", "source.type must be none, image, window, adb or vm");
  if (live) {
    QJsonObject target;
    if (type == "adb")
      target = source["adb"].toObject();
    else if (type == "vm")
      target = source["vm"].toObject();
    else
      target = package.manifest["target"].toObject();
    const auto info = screen->bind(target);
    const auto guards = package.manifest["guards"].toObject();
    for (const auto &dimension : {"w", "h"})
      if (guards.contains(dimension) && guards[dimension].toInt() != info[dimension].toInt())
        throw Error(ExitEnvironment, "environment",
                    "Client size does not match guard: " + QString(dimension));
    if (guards.contains("dpiScale") &&
        std::abs(guards["dpiScale"].toDouble() - info["dpiScale"].toDouble()) > 0.01)
      throw Error(ExitEnvironment, "environment", "DPI does not match configured profile");
  }
  environment["profile"] = package.config.value("profile");
  if (screen) environment["captureBackend"] = screen->name();
  if (!m_imagePath.isEmpty() || live) capture();
#ifdef GAME_WITH_VISION
  if (!package.config.value("detector").toObject().isEmpty()) {
    QElapsedTimer loadClock;
    loadClock.start();
    auto detectorPackage = package;
    if (!live) detectorPackage.config["source"] = QJsonObject{{"type", "image"}};
    if (detectorPool) {
      const auto prepared =
          detectorPool->run(detectorPackage, frame, {}, [this] { checkpoint(); }, true);
      recordTiming("queueWait", prepared["queueWaitMs"].toDouble());
    } else {
      const bool loaded = !m_detector;
      if (!m_detector) m_detector = std::make_unique<DetectorOnnx>(detectorPackage);
      const int warmups = package.config["detector"].toObject().value("warmupRuns").toInt(3);
      if (warmups < 0 || warmups > 50)
        throw Error(ExitPackage, "package", "warmupRuns must be 0..50");
      for (int index = 0; index < (loaded ? warmups : 0); ++index) {
        checkpoint();
        m_detector->run(frame, {});
      }
    }
    recordTiming("modelLoad", loadClock.nsecsElapsed() / 1e6);
    capture();
  }
#endif
}

bool GameContext::reloadOffline(CasePackage value, const QString &image) {
  // 模型身份包含运行时选项和磁盘版本；仅阈值、类别、ROI 调整不重建 GPU 会话。
  auto config = value.config.value("detector").toObject();
  QJsonObject identity;
  for (const auto &key : {"model", "ep", "deviceId", "deviceName", "inputSize", "allowCpuNodes"})
    identity[key] = config.value(key);
  const auto references = value.manifest.value("models").toObject();
  identity["models"] = references;
  const QString root = QString::fromUtf8(qgetenv("GAME_TEST_MODELS_ROOT"));
  identity["root"] = root;
  for (const auto &reference : references) {
    const QString directory = QDir(root).filePath(reference.toObject().value("id").toString());
    QJsonArray files;
    for (const auto &file : QDir(directory).entryInfoList(QDir::Files, QDir::Name))
      files.append(QJsonObject{{"name", file.fileName()},
                               {"size", file.size()},
                               {"modified", file.lastModified().toMSecsSinceEpoch()}});
    identity[directory] = files;
  }
  const QByteArray key = QJsonDocument(identity).toJson(QJsonDocument::Compact);
  const bool reused = !m_modelIdentity.isEmpty() && key == m_modelIdentity;
#ifdef GAME_WITH_VISION
  if (!reused)
    m_detector.reset();
  else if (m_detector)
    m_detector->reconfigure(value);
#endif
  m_modelIdentity = key;
  package = std::move(value);
  // 试跑不执行脚本、不绑定窗口、不保留图片缓存，永远不具备真实输入权限。
  package.config["source"] = QJsonObject{{"type", "image"}};
  allowInput = false;
  frame = {};
  m_assets.clear();
  m_patternKey.clear();
  m_cachedDetection = {};
  m_detectionKey.clear();
  phaseDeadline = timer.elapsed() + 30000;
  initialize(image);
  return reused;
}

void GameContext::checkpoint() const {
  if (timedOut || (phaseDeadline.load() > 0 && timer.elapsed() >= phaseDeadline.load()))
    throw Error(ExitTimeout, "timeout", "Phase deadline reached");
  if (cancelled) throw Error(ExitCancelled, "cancelled", "Execution cancelled");
}

void GameContext::pause(int milliseconds) {
  if (milliseconds < 0 || milliseconds > 3600000)
    throw Error(ExitScript, "script", "Wait must be within 0..3600000 ms");
  const auto end = timer.elapsed() + milliseconds;
  do {
    checkpoint();
    const auto remaining = end - timer.elapsed();
    if (remaining <= 0) return;
    QThread::msleep(unsigned(std::min<qint64>(10, remaining)));
  } while (true);
}

QJsonObject GameContext::capture() {
  checkpoint();
  QElapsedTimer clock;
  clock.start();
  const qint64 previousId = frame.id;
  const qint64 previousContent = frame.contentChangedAt;
  if (live)
    frame = screen->capture();
  else if (!m_imagePath.isEmpty())
    frame = decodeImageFile(m_imagePath);
  else
    throw Error(ExitEnvironment, "environment", "Case has no image source");
  const qint64 now = timer.elapsed();
  const bool changed = frame.updated || previousId == 0;
  frame.id = changed ? ++m_frameCounter : previousId;
  frame.sampledAt = now;
  frame.contentChangedAt = changed ? now : previousContent;
  frame.capturedAt = frame.contentChangedAt;
  frame.updated = changed;
  const auto calibration = package.config.value("calibration").toObject();
  if ((!calibration.isEmpty() && calibration.value("width").toInt() != frame.width) ||
      (!calibration.isEmpty() && calibration.value("height").toInt() != frame.height))
    throw Error(ExitEnvironment, "environment",
                "Frame dimensions differ from annotated calibration");
  recordTiming("capture", clock.nsecsElapsed() / 1e6);
  return {{"frameId", frame.id},
          {"w", frame.width},
          {"h", frame.height},
          {"sampledAt", frame.sampledAt},
          {"contentChangedAt", frame.contentChangedAt},
          {"capturedAt", frame.capturedAt},
          {"updated", frame.updated},
          {"source", live ? "live" : "image"},
          {"costMs", clock.nsecsElapsed() / 1e6}};
}

QJsonObject GameContext::findTemplate(const QJsonObject &args, bool all) {
  checkpoint();
  if (frame.bgra.isEmpty())
    throw Error(ExitScript, "script", "capture is required before matching");
#ifndef GAME_WITH_VISION
  Q_UNUSED(args);
  Q_UNUSED(all);
  throw Error(ExitEnvironment, "environment", "Vision backend is not included in this build");
#else
  QElapsedTimer clock;
  clock.start();
  const QString name = args["name"].toString();
  const auto templates = package.config["templates"].toObject();
  if (!templates.contains(name)) throw Error(ExitScript, "script", "Unknown template: " + name);
  const auto config = templates[name].toObject();
  const QString roiName = args["roi"].toString(config["roi"].toString());
  cv::Rect region(0, 0, frame.width, frame.height);
  if (!roiName.isEmpty()) {
    const auto rois = package.config["rois"].toObject();
    if (!rois.contains(roiName)) throw Error(ExitScript, "script", "Unknown ROI: " + roiName);
    const auto roi = rois[roiName].toObject();
    region = {roi["x"].toInt(), roi["y"].toInt(), roi["w"].toInt(), roi["h"].toInt()};
  }
  if (region.width <= 0 || region.height <= 0 || region.x < 0 || region.y < 0 ||
      region.x + region.width > frame.width || region.y + region.height > frame.height)
    throw Error(ExitPackage, "package", "ROI is outside client image");
  Frame asset = m_assets.image(package.resolve(config["path"].toString()));
  // 待搜索尺度：显式 scales 数组（0.1..4，最多 16 档）或单一 scale 参数。
  // 多尺度用于分辨率适配的兜底搜索，取全档最高分；findAll 仅支持单尺度。
  QVector<double> scales;
  if (args.contains("scales")) {
    if (all)
      throw Error(ExitScript, "script",
                  "scales applies to single-match search; findAll uses scale");
    const auto requested = args["scales"].toArray();
    if (requested.isEmpty() || requested.size() > 16)
      throw Error(ExitScript, "script", "scales must contain 1..16 values");
    for (const auto &value : requested) {
      const double scale = value.toDouble();
      if (!std::isfinite(scale) || scale < 0.1 || scale > 4)
        throw Error(ExitScript, "script", "scales must be within 0.1..4");
      scales.append(scale);
    }
  } else {
    const double scale = args["scale"].toDouble(config["scale"].toDouble(1));
    if (!std::isfinite(scale) || scale < 0.1 || scale > 4)
      throw Error(ExitScript, "script", "Template scale must be within 0.1..4");
    scales.append(scale);
  }
  const double threshold = args["threshold"].toDouble(config["threshold"].toDouble(0.9));
  if (threshold < 0 || threshold > 1) throw Error(ExitScript, "script", "threshold must be 0..1");
  cv::Mat image(frame.height, frame.width, CV_8UC4, frame.bgra.data());
  cv::Mat target(asset.height, asset.width, CV_8UC4, asset.bgra.data());
  cv::cvtColor(image(region), m_templateGray, cv::COLOR_BGRA2GRAY);
  const int limit = all ? std::clamp(args["maxCount"].toInt(20), 1, 50) : 1;
  QJsonArray items;
  double best = 0;
  double bestScale = scales.first();
  cv::Rect bestRect;
  for (const double scale : scales) {
    // pattern 逐尺度重建进复用缓冲；模板+尺度不变时复用常量校验结果。
    cv::cvtColor(target, m_templatePattern, cv::COLOR_BGRA2GRAY);
    if (scale != 1)
      cv::resize(m_templatePattern, m_templatePattern, {}, scale, scale, cv::INTER_AREA);
    if (m_templatePattern.cols > m_templateGray.cols ||
        m_templatePattern.rows > m_templateGray.rows) {
      if (scales.size() == 1) throw Error(ExitPackage, "package", "Template is larger than ROI");
      continue;  // 多尺度扫描跳过放不下该模板的档位，其余尺度仍可命中
    }
    const QString patternKey = config["path"].toString() + "@" + QString::number(scale);
    if (patternKey != m_patternKey) {
      cv::Scalar mean, deviation;
      cv::meanStdDev(m_templatePattern, mean, deviation);
      if (deviation[0] < 0.01)
        throw Error(ExitPackage, "package", "Constant templates are unsupported");
      m_patternKey = patternKey;
    }
    cv::matchTemplate(m_templateGray, m_templatePattern, m_templateScores, cv::TM_CCOEFF_NORMED);
    if (all) {
      for (int index = 0; index < limit && items.size() < limit; ++index) {
        checkpoint();
        double score = 0;
        cv::Point point;
        cv::minMaxLoc(m_templateScores, nullptr, &score, nullptr, &point);
        if (items.isEmpty()) best = score;  // 原 findAll 语义：conf 报告首个（最高分）位置
        if (score < threshold) break;
        items.append(QJsonObject{{"x", point.x + region.x},
                                 {"y", point.y + region.y},
                                 {"w", m_templatePattern.cols},
                                 {"h", m_templatePattern.rows},
                                 {"conf", score}});
        const cv::Rect suppress =
            cv::Rect(point.x - m_templatePattern.cols / 2, point.y - m_templatePattern.rows / 2,
                     m_templatePattern.cols, m_templatePattern.rows) &
            cv::Rect(0, 0, m_templateScores.cols, m_templateScores.rows);
        m_templateScores(suppress).setTo(-1);
      }
    } else {
      checkpoint();
      double score = 0;
      cv::Point point;
      cv::minMaxLoc(m_templateScores, nullptr, &score, nullptr, &point);
      if (score > best) {
        best = score;
        bestScale = scale;
        bestRect = {point.x, point.y, m_templatePattern.cols, m_templatePattern.rows};
      }
    }
  }
  if (!all && best >= threshold)
    items.append(QJsonObject{{"x", bestRect.x + region.x},
                             {"y", bestRect.y + region.y},
                             {"w", bestRect.width},
                             {"h", bestRect.height},
                             {"conf", best}});
  QJsonObject result{
      {"found", !items.isEmpty()},
      {"items", items},
      {"conf", best},
      {"name", name},
      {"frameId", frame.id},
      {"ageMs", timer.elapsed() - (frame.sampledAt > 0 ? frame.sampledAt : frame.capturedAt)},
      {"costMs", clock.nsecsElapsed() / 1e6}};
  if (scales.size() > 1) result["scale"] = bestScale;
  if (!items.isEmpty()) {
    const auto first = items.first().toObject();
    for (auto it = first.begin(); it != first.end(); ++it) result[it.key()] = it.value();
  }
  recordTiming("template", clock.nsecsElapsed() / 1e6);
  latestObservation =
      QJsonObject{{"kind", "template"},
                  {"args", args},
                  {"result", result},
                  {"roi", package.config["rois"].toObject().value(roiName)},
                  {"effectiveConfig", QJsonObject{{"threshold", threshold}, {"template", config}}}};
  return result;
#endif
}

QJsonObject GameContext::detect(const QJsonObject &args, bool cached) {
  checkpoint();
#ifndef GAME_WITH_VISION
  Q_UNUSED(args);
  Q_UNUSED(cached);
  throw Error(ExitEnvironment, "environment", "Vision backend is not included in this build");
#else
  if (frame.bgra.isEmpty()) throw Error(ExitScript, "script", "capture is required before detect");
  const qint64 maxAge = args["maxAgeMs"].toInt(250);
  if (maxAge < 0 ||
      timer.elapsed() - (frame.sampledAt > 0 ? frame.sampledAt : frame.capturedAt) > maxAge)
    throw Error(ExitScript, "script", "Detection frame is stale; capture again");
  QJsonObject key{{"frameId", frame.id}, {"args", args}, {"config", package.config["detector"]}};
  const QByteArray encoded = QJsonDocument(key).toJson(QJsonDocument::Compact);
  if (cached && encoded == m_detectionKey) {
    auto result = m_cachedDetection;
    result["cached"] = true;
    result["costMs"] = 0;
    result["ageMs"] = timer.elapsed() - (frame.sampledAt > 0 ? frame.sampledAt : frame.capturedAt);
    latestObservation = QJsonObject{{"kind", "detect"}, {"args", args}, {"result", result}};
    return result;
  }
  QJsonObject result;
  if (detectorPool) {
    auto detectorPackage = package;
    if (!live) detectorPackage.config["source"] = QJsonObject{{"type", "image"}};
    // 排队期间仍检查取消与帧时效，避免等待后把过期观测用于输入决策。
    result = detectorPool->run(detectorPackage, frame, args, [this, maxAge] {
      checkpoint();
      if (timer.elapsed() - (frame.sampledAt > 0 ? frame.sampledAt : frame.capturedAt) > maxAge)
        throw Error(ExitScript, "script", "Detection frame is stale; capture again");
    });
    recordTiming("queueWait", result["queueWaitMs"].toDouble());
  } else {
    if (!m_detector) m_detector = std::make_unique<DetectorOnnx>(package);
    result = m_detector->run(frame, args);
  }
  result["cached"] = false;
  result["frameId"] = frame.id;
  result["ageMs"] = timer.elapsed() - (frame.sampledAt > 0 ? frame.sampledAt : frame.capturedAt);
  recordTiming("detect", result["costMs"].toDouble());
  recordTiming("infer", result["inferMs"].toDouble());
  for (const auto &field : {"modelVersion", "modelHash", "modelMetadataHash", "effectiveConfig",
                            "ep", "device", "inputSize"})
    environment[field] = result[field];
  m_detectionKey = encoded;
  latestObservation = QJsonObject{{"kind", "detect"}, {"args", args}, {"result", result}};
  m_cachedDetection = result;
  return result;
#endif
}

QString GameContext::evidence(const QString &tag) {
  if (frame.bgra.isEmpty()) throw Error(ExitScript, "script", "No current frame for evidence");
  if (++m_evidenceCount > 100) throw Error(ExitInternal, "capability", "Evidence quota exceeded");
  QString safe = tag;
  safe.replace(QRegularExpression("[^A-Za-z0-9_-]"), "_");
  safe = safe.left(64);
  const QString relative = QString("evidence/%1-%2.png").arg(m_evidenceCount).arg(safe);
  QDir().mkpath(QDir(output).filePath("evidence"));
  encodeImagePng(frame, QDir(output).filePath(relative));
  QJsonObject artifact{{"path", relative}, {"frameId", frame.id}, {"tag", tag.left(256)}};
  artifacts.append(artifact);
  writer.event(Protocol::kArtifact, artifact);
  return relative;
}

void GameContext::acknowledge(qint64 ticket) {
  std::lock_guard lock(m_ackMutex);
  m_ackTicket = std::max(m_ackTicket, ticket);
  m_ackCondition.notify_all();
}

void GameContext::input(QJsonObject command) {
  checkpoint();
  if (!live || !allowInput || !m_input)
    throw Error(ExitEnvironment, "environment",
                "Real input requires window/adb/vm source and --allow-input");
  m_input->validate(command);
  const auto window = screen->windowInfo(m_input->requiresForeground());
  if (window["w"].toInt() != frame.width || window["h"].toInt() != frame.height)
    throw Error(ExitEnvironment, "environment",
                "Client size changed since observation; input stopped");
  const QString key = m_input->stateKey(command);
  const bool stateful = !key.isEmpty();
  if (stateful && command["down"].toBool()) {
    const qint64 ticket = ++m_inputTicket;
    writer.event("inputState", {{"command", command}, {"ticket", ticket}});
    if (autoAcknowledgeInput) {
      acknowledge(ticket);
    } else {
      std::unique_lock lock(m_ackMutex);
      if (!m_ackCondition.wait_for(lock, std::chrono::seconds(2),
                                   [&] { return m_ackTicket >= ticket; }))
        throw Error(ExitInternal, "protocol", "Input ledger acknowledgement timed out");
    }
    m_pressed[key] = command;
  }
  screen->windowInfo(m_input->requiresForeground());
  m_input->send(command);
  if (stateful && !command["down"].toBool()) {
    m_pressed.remove(key);
    writer.event("inputState", {{"command", command}, {"ticket", 0}});
  }
  // 操作后旧帧不能用于下一次点击/推理，必须重新观测。
  frame.bgra.clear();
  m_detectionKey.clear();
}

void GameContext::releaseInputs() {
  if (!m_input) return;
  for (auto command : std::as_const(m_pressed)) {
    command["down"] = false;
    m_input->send(command);
    writer.event("inputState", {{"command", command}, {"ticket", 0}});
  }
  m_pressed.clear();
}
}  // namespace GameTest

namespace GameTest {
void GameContext::recordTiming(const QString &name, double milliseconds) {
  timings[name] = timings[name].toDouble() + milliseconds;
  auto &values = samples[name];
  auto &count = sampleCounts[name];
  if (values.size() < 2048)
    values.append(milliseconds);
  else
    values[int(count % 2048)] = milliseconds;
  ++count;
}

QJsonObject GameContext::timingSummary() const {
  QJsonObject result;
  for (auto it = samples.begin(); it != samples.end(); ++it) {
    auto values = it.value();
    if (values.isEmpty()) continue;
    std::sort(values.begin(), values.end());
    const auto percentile = [&](double fraction) {
      return values[std::min<qsizetype>(values.size() - 1,
                                        qsizetype(std::ceil(values.size() * fraction)) - 1)];
    };
    result[it.key()] = QJsonObject{{"unit", "ms"},
                                   {"window", "last2048"},
                                   {"count", sampleCounts.value(it.key())},
                                   {"sampleCount", values.size()},
                                   {"p50", percentile(0.50)},
                                   {"p95", percentile(0.95)},
                                   {"p99", percentile(0.99)},
                                   {"maxInWindow", values.last()},
                                   {"totalMs", timings[it.key()]}};
  }
  return result;
}
}  // namespace GameTest

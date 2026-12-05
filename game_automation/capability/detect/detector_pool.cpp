#include "detector_pool.h"

#include <QElapsedTimer>
#include <QJsonDocument>
#include <condition_variable>

#include "detector_onnx.h"
#include "game_automation/runner/game_types.h"

namespace GameTest {
struct DetectorPool::Entry {
  std::mutex mutex;
  std::condition_variable changed;
  bool busy = false;
  std::unique_ptr<DetectorOnnx> detector;
};
QJsonObject DetectorPool::run(const CasePackage &package, const Frame &frame,
                              const QJsonObject &args, const std::function<void()> &checkpoint,
                              bool prepareOnly) {
  const auto config = package.config["detector"].toObject();
  QJsonObject identity{
      {"reference", package.manifest["models"].toObject()[config["model"].toString()]},
      {"modelsRoot", QString::fromUtf8(qgetenv("GAME_TEST_MODELS_ROOT"))}};
  // 阈值、类别和 ROI 是请求参数，不应导致同一权重重复创建 GPU 会话。
  for (const auto &key : {"ep", "deviceId", "deviceName", "inputSize", "allowCpuNodes"})
    identity[key] = config.value(key);
  identity["live"] = package.config["source"].toObject()["type"] != "image";
  const QByteArray key = QJsonDocument(identity).toJson(QJsonDocument::Compact);
  std::shared_ptr<Entry> entry;
  {
    std::lock_guard lock(m_mutex);
    auto &slot = m_entries[key];
    if (!slot) slot = std::make_shared<Entry>();
    entry = slot;
  }
  const int waiting = ++m_waiting;
  struct Waiting {
    std::atomic_int &count;
    bool active = true;
    ~Waiting() {
      if (active) --count;
    }
  } pending{m_waiting};
  if (waiting > m_capacity)
    throw Error(ExitInternal, "inference_queue", "Detector queue capacity exceeded");
  int peak = m_peakWaiting.load();
  while (peak < waiting && !m_peakWaiting.compare_exchange_weak(peak, waiting)) {
  }
  QElapsedTimer clock;
  clock.start();
  std::unique_lock lock(entry->mutex);
  while (entry->busy) {
    checkpoint();
    entry->changed.wait_for(lock, std::chrono::milliseconds(5));
  }
  checkpoint();
  entry->busy = true;
  lock.unlock();
  --m_waiting;
  pending.active = false;
  struct Release {
    Entry &entry;
    ~Release() {
      std::lock_guard lock(entry.mutex);
      entry.busy = false;
      entry.changed.notify_one();
    }
  } release{*entry};
  const double queueMs = clock.nsecsElapsed() / 1e6;
  double loadMs = 0;
  if (!entry->detector) {
    QElapsedTimer loading;
    loading.start();
    auto detector = std::make_unique<DetectorOnnx>(package);
    const int warmups = config.value("warmupRuns").toInt(3);
    if (warmups < 0 || warmups > 50)
      throw Error(ExitPackage, "package", "warmupRuns must be 0..50");
    for (int index = 0; index < warmups; ++index) {
      checkpoint();
      detector->run(frame, {});
    }
    entry->detector = std::move(detector);
    ++m_created;
    loadMs = loading.nsecsElapsed() / 1e6;
  }
  checkpoint();
  entry->detector->reconfigure(package);
  auto result = prepareOnly ? QJsonObject() : entry->detector->run(frame, args);
  checkpoint();
  result["queueWaitMs"] = queueMs;
  result["modelLoadMs"] = loadMs;
  result["sharedSession"] = true;
  return result;
}
QJsonObject DetectorPool::statistics() const {
  return {{"sessionsCreated", m_created.load()},
          {"queueCapacity", m_capacity},
          {"peakQueued", m_peakWaiting.load()},
          {"queued", m_waiting.load()}};
}
}  // namespace GameTest

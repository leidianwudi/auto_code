#pragma once
#include <QJsonObject>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>

#include "game_automation/capability/screen/frame.h"
#include "game_automation/runner/case_package.h"

namespace GameTest {
/// @brief 一次多路运行的模型会话池；参数和 ROI 按请求切换，队列等待可取消。
class DetectorPool {
public:
  explicit DetectorPool(int capacity = 64) : m_capacity(capacity) {}
  QJsonObject run(const CasePackage &package, const Frame &frame, const QJsonObject &args,
                  const std::function<void()> &checkpoint, bool prepareOnly = false);
  /// @brief 可直接验收会话复用数量与排队峰值，不以进程数量代替模型数量。
  QJsonObject statistics() const;

private:
  struct Entry;
  int m_capacity;
  mutable std::mutex m_mutex;
  std::map<QByteArray, std::shared_ptr<Entry>> m_entries;
  std::atomic_int m_created{0};
  std::atomic_int m_waiting{0};
  std::atomic_int m_peakWaiting{0};
};
}  // namespace GameTest

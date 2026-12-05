#pragma once
#include <QJsonObject>
#include <atomic>

#include "src/engine/script/ac_debugger.h"

namespace GameTest {
class GameContext;
/// @brief 复用 AC 调试协调器，在可视化步骤边界暂停，不在 GUI 另建执行器。
class FlowDebugger {
public:
  FlowDebugger(GameContext &context, const QString &untilStep);
  /// @brief 阻塞至继续/下一步/停止；暂停时间从阶段与尝试预算扣除。
  void beforeStep(const QString &id, const QJsonObject &variables);
  /// @brief 控制线程调用；stop 必须唤醒协调器的等待条件。
  void command(const QString &command);
  bool waiting() const { return m_waiting.load(); }
  qint64 pausedMs() const { return m_pausedMs.load(); }

private:
  GameContext &m_context;
  QString m_until;
  int m_ordinal = 0;
  bool m_first = true;
  AcDebugger m_debugger;
  std::atomic_bool m_waiting{false};
  std::atomic<qint64> m_pausedMs{0};
};
}  // namespace GameTest

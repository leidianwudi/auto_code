#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <atomic>
#include <thread>

namespace GameTest {
/// @brief 顶层 stdin 消费线程投递调试命令，只有单目标调试 worker 消费。
void postFlowDebugCommand(const QJsonObject &message);
QJsonArray takeFlowDebugCommands();

class GameContext;
/// @brief 同组 lane 使用复合身份接收输入账本回执，注销先于上下文析构。
class LaneRegistration {
public:
  LaneRegistration(const QString &runId, const QString &attemptId, GameContext &context);
  ~LaneRegistration();
  LaneRegistration(const LaneRegistration &) = delete;

private:
  QString m_key;
};
/// @brief 唯一的 stdin 消费者，覆盖准备、执行及恢复，避免线程争读控制消息。
class ExecutionControl {
public:
  ExecutionControl(bool enabled, std::atomic_bool &cancelled);
  ~ExecutionControl();
  ExecutionControl(const ExecutionControl &) = delete;

private:
  std::atomic_bool m_stopping{false};
  std::thread m_thread;
};
}  // namespace GameTest

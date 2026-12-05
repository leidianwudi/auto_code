/**
 * @file execution_control.cpp
 * @brief 读取宿主控制消息，并按运行及尝试身份分发调试命令与输入确认。
 */
#include "execution_control.h"

#include <QHash>
#include <QThread>
#include <mutex>

#include "game_automation/capability/game_context.h"
#include "run_support.h"

namespace GameTest {
namespace {
std::mutex g_contextMutex;
QHash<QString, GameContext *> g_contexts;
QJsonArray g_debugCommands;
QString controlKey(const QString &runId, const QString &attemptId) {
  return runId + '\n' + attemptId;
}
}  // namespace
/// @brief 控制线程只写有界队列，调试执行由对应尝试线程消费。
void postFlowDebugCommand(const QJsonObject &message) {
  std::lock_guard lock(g_contextMutex);
  if (g_debugCommands.size() < 64) g_debugCommands.append(message);
}
QJsonArray takeFlowDebugCommands() {
  std::lock_guard lock(g_contextMutex);
  auto result = g_debugCommands;
  g_debugCommands = {};
  return result;
}
/// @brief 尝试注册与析构成对管理，避免迟到确认命中已销毁的上下文。
LaneRegistration::LaneRegistration(const QString &runId, const QString &attemptId,
                                   GameContext &context)
    : m_key(controlKey(runId, attemptId)) {
  std::lock_guard lock(g_contextMutex);
  g_contexts.insert(m_key, &context);
}
LaneRegistration::~LaneRegistration() {
  std::lock_guard lock(g_contextMutex);
  g_contexts.remove(m_key);
}
/// @brief 独立控制线程轮询管道，输入确认按 runId/attemptId 精确路由。
ExecutionControl::ExecutionControl(bool enabled, std::atomic_bool &cancelled) {
  if (!enabled) return;
  m_thread = std::thread([this, &cancelled] {
    QByteArray pending;
    while (!m_stopping) {
      pollRunControl(pending, cancelled, [](const QJsonObject &message) {
        if (message["type"] == "flowDebug") {
          postFlowDebugCommand(message);
          return;
        }
        if (message["type"] != "inputAck") return;
        std::lock_guard lock(g_contextMutex);
        auto *context = g_contexts.value(
            controlKey(message["runId"].toString(), message["attemptId"].toString()));
        if (context) context->acknowledge(qint64(message["ticket"].toDouble()));
      });
      QThread::msleep(5);
    }
  });
}
ExecutionControl::~ExecutionControl() {
  m_stopping = true;
  if (m_thread.joinable()) m_thread.join();
}
}  // namespace GameTest

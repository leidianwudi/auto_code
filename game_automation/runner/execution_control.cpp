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

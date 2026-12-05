/**
 * @file result_writer.cpp
 * @brief 统一封装 JSONL 事件、持久化证据索引和原子结果文件。
 */
#include "result_writer.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <cstdio>

#include "console_output.h"
#include "game_types.h"

namespace GameTest {
namespace {
thread_local std::function<void(const QJsonObject &)> g_eventSink;
}
/// @brief 临时替换当前线程的事件接收器，退出作用域后恢复上一层接收器。
ResultWriter::EventScope::EventScope(std::function<void(const QJsonObject &)> sink)
    : m_previous(std::move(g_eventSink)) {
  g_eventSink = std::move(sink);
}
ResultWriter::EventScope::~EventScope() { g_eventSink = std::move(m_previous); }

ResultWriter::ResultWriter(QString runId, QString attemptId, QString taskId)
    : m_runId(std::move(runId)), m_attemptId(std::move(attemptId)), m_taskId(std::move(taskId)) {}

/// @brief 在锁内补齐运行身份并发布事件，线程本地事件接收器用于组执行转发。
void ResultWriter::event(const QString &type, QJsonObject data) {
  std::lock_guard lock(m_mutex);
  data["protocolVersion"] = kProtocolVersion;
  if (!m_runId.isEmpty() || !data.contains("runId")) data["runId"] = m_runId;
  if (!m_attemptId.isEmpty() || !data.contains("attemptId")) data["attemptId"] = m_attemptId;
  if (!m_taskId.isEmpty() && !data.contains("taskId")) data["taskId"] = m_taskId;
  if (!m_targetId.isEmpty() && !data.contains("targetId")) data["targetId"] = m_targetId;
  data["seq"] = ++m_sequence;
  data["type"] = type;
  if (g_eventSink) {
    const auto sink = g_eventSink;
    EventScope direct({});
    sink(data);
  } else
    publishConsoleEvent(data);
}

void ResultWriter::save(const QString &path, const QJsonObject &result) {
  if (!QDir().mkpath(QFileInfo(path).absolutePath()))
    throw Error(ExitInternal, "protocol", "Cannot create result directory: " + path);
  QSaveFile file(path);
  const auto bytes = QJsonDocument(result).toJson(QJsonDocument::Indented);
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
    throw Error(ExitInternal, "protocol", "Cannot commit result: " + path);
}

QJsonObject ResultWriter::result(const QString &caseId, int attempt, int code,
                                 const QJsonObject &failure, qint64 durationMs) const {
  QJsonObject result{
      {"resultSchemaVersion", kResultVersion},
      {"runId", m_runId},
      {"caseId", caseId},
      {"attemptId", m_attemptId},
      {"attempt", attempt},
      {"status", statusFor(code)},
      {"exitCode", code},
      {"durationMs", durationMs},
      {"failure", failure.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(failure)},
      {"cleanupFailure", QJsonValue(QJsonValue::Null)},
      {"retried", attempt > 1}};
  if (!m_taskId.isEmpty()) result["taskId"] = m_taskId;
  return result;
}
}  // namespace GameTest

#include "result_writer.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <cstdio>

#include "console_output.h"
#include "game_types.h"

namespace GameTest {
ResultWriter::ResultWriter(QString runId, QString attemptId, QString taskId)
    : m_runId(std::move(runId)), m_attemptId(std::move(attemptId)), m_taskId(std::move(taskId)) {}

void ResultWriter::event(const QString &type, QJsonObject data) {
  std::lock_guard lock(m_mutex);
  data["protocolVersion"] = kProtocolVersion;
  if (!m_runId.isEmpty() || !data.contains("runId")) data["runId"] = m_runId;
  if (!m_attemptId.isEmpty() || !data.contains("attemptId")) data["attemptId"] = m_attemptId;
  if (!m_taskId.isEmpty() && !data.contains("taskId")) data["taskId"] = m_taskId;
  if (!m_targetId.isEmpty() && !data.contains("targetId")) data["targetId"] = m_targetId;
  data["seq"] = ++m_sequence;
  data["type"] = type;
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
  QJsonObject result{{"resultSchemaVersion", kResultVersion},
                     {"runId", m_runId},
                     {"caseId", caseId},
                     {"attemptId", m_attemptId},
                     {"attempt", attempt},
                     {"status", statusFor(code)},
                     {"exitCode", code},
                     {"durationMs", durationMs},
                     {"failure",
                      failure.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(failure)},
                     {"cleanupFailure", QJsonValue(QJsonValue::Null)},
                     {"retried", attempt > 1}};
  if (!m_taskId.isEmpty()) result["taskId"] = m_taskId;
  return result;
}
}  // namespace GameTest

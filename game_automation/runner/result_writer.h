#pragma once

#include <QJsonObject>
#include <QString>
#include <mutex>

namespace GameTest {
/// @brief 有界协议输出和原子结果写入，父进程也可为死亡 worker 补写终态。
class ResultWriter {
public:
  ResultWriter(QString runId, QString attemptId, QString taskId = {});
  /// @brief 输出一行事件，自动分配序号；并发控制回执不会交叉写入。
  void event(const QString &type, QJsonObject data = {});
  /// @brief 进程内 lane 的事件需要显式目标身份，供 UI 复合键关联。
  void setTargetId(const QString &targetId) { m_targetId = targetId; }
  /// @brief 原子替换 JSON 文件；无法提交结果属于框架错误。
  static void save(const QString &path, const QJsonObject &result);
  /// @brief 构造带公共标识的 attempt 终态。
  QJsonObject result(const QString &caseId, int attempt, int code, const QJsonObject &failure,
                     qint64 durationMs) const;

private:
  QString m_runId;
  QString m_attemptId;
  QString m_taskId;
  QString m_targetId;
  qint64 m_sequence = 0;
  std::mutex m_mutex;
};
}  // namespace GameTest

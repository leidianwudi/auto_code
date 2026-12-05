#pragma once
#include <QJsonObject>
#include <QStringList>
#include <atomic>
#include <functional>

namespace GameTest {
/// @brief 目标健康和重启策略，两种执行模式共用同一预算与停止语义。
struct TargetRecovery {
  QStringList health;
  QStringList restart;
  int attempts = 0;
  int timeoutMs = 5000;
  int intervalMs = 1000;
  static TargetRecovery parse(const QJsonObject &config);
};
using TargetAttempt =
    std::function<QJsonObject(const QString &, const QString &, std::atomic_bool &)>;
/// @brief 目标丢失后有界重启并从入口重跑，保留原始失败与物理执行目录。
QJsonObject runWithTargetRecovery(const TargetRecovery &policy, const QString &directory,
                                  const QString &attemptId, std::atomic_bool &cancelled,
                                  const TargetAttempt &execute);
}  // namespace GameTest

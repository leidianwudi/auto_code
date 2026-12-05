#pragma once

#include <QJsonObject>
#include <QString>
#include <stdexcept>

namespace GameTest {
inline constexpr char kRunnerVersion[] = "0.5.4";
inline constexpr int kProtocolVersion = 1;
inline constexpr int kCapabilityVersion = 1;
/// @brief 结果契约版本；v2 引入 taskId、任务聚合和显式重跑策略，旧 summary 不再读取。
inline constexpr int kResultVersion = 2;

/// @brief 公共退出码；runner 终态、能力异常与批量聚合共用同一张表（见 README 退出码）。
enum : int {
  ExitOk = 0,
  ExitAssertion = 1,
  ExitScript = 2,
  ExitTimeout = 3,
  ExitPackage = 4,
  ExitEnvironment = 5,
  ExitInternal = 6,
  ExitCancelled = 7,
};

/// @brief 带稳定分类的能力异常；不通过本地化文案判断退出码。
class Error : public std::runtime_error {
public:
  Error(int code, const QString &kind, const QString &message)
      : std::runtime_error(message.toUtf8().constData()),
        code(code),
        kind(kind),
        message(message) {}
  int code = 6;
  QString kind;
  QString message;
};

/// @brief 根据公共退出码生成机器可读终态。
inline QString statusFor(int code) {
  if (code == ExitOk) return QStringLiteral("passed");
  if (code == ExitAssertion) return QStringLiteral("failed");
  if (code == ExitTimeout) return QStringLiteral("timeout");
  if (code == ExitCancelled) return QStringLiteral("cancelled");
  return QStringLiteral("error");
}

/// @brief 多用例汇总保留最高优先级失败，不让取消覆盖原始错误。
inline int aggregateCode(int left, int right) {
  if (left < ExitOk || left > ExitCancelled || right < ExitOk || right > ExitCancelled)
    return ExitInternal;
  const int rank[] = {0, 2, 3, 4, 6, 5, 7, 1};
  return rank[right] > rank[left] ? right : left;
}
}  // namespace GameTest

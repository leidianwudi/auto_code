#pragma once

#include <QJsonObject>
#include <QString>
#include <stdexcept>

namespace GameTest {
inline constexpr int kProtocolVersion = 1;
inline constexpr int kCapabilityVersion = 1;
inline constexpr int kResultVersion = 1;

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
  if (code == 0) return QStringLiteral("passed");
  if (code == 1) return QStringLiteral("failed");
  if (code == 3) return QStringLiteral("timeout");
  if (code == 7) return QStringLiteral("cancelled");
  return QStringLiteral("error");
}

/// @brief 多用例汇总保留最高优先级失败，不让取消覆盖原始错误。
inline int aggregateCode(int left, int right) {
  if (left < 0 || left > 7 || right < 0 || right > 7) return 6;
  const int rank[] = {0, 2, 3, 4, 6, 5, 7, 1};
  return rank[right] > rank[left] ? right : left;
}
}  // namespace GameTest

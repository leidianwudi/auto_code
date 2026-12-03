#pragma once

#include <QJsonObject>
#include <QString>

namespace GameTest {
/// @brief 将可序列化输入描述转换为 Win32 INPUT；同一实现用于正常操作与看护释放。
class NativeInput {
public:
  /// @brief key/button down/up 和 moveRel/absolute；检查实际发送数量。
  static void send(const QJsonObject &command);
  /// @brief 在记录输入账本和移动鼠标之前校验全部描述字段。
  static void validate(const QJsonObject &command);
  /// @brief 返回输入状态键，供父子进程共同维护待释放集合。
  static QString stateKey(const QJsonObject &command);
};
}  // namespace GameTest

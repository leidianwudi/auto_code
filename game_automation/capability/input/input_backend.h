#pragma once

#include <QJsonObject>
#include <QString>
#include <memory>

namespace GameTest {
/// @brief 可替换的输入通道；窗口后端走 SendInput，ADB 后端走 adb shell input。
class InputBackend {
public:
  virtual ~InputBackend() = default;
  /// @brief 发送一条已校验的输入描述。
  virtual void send(const QJsonObject &command) = 0;
  /// @brief 在记录输入账本和移动鼠标之前校验全部描述字段。
  virtual void validate(const QJsonObject &command) = 0;
  /// @brief 非空表示有状态输入，需要账本和异常释放；无状态通道返回空。
  virtual QString stateKey(const QJsonObject &command) const = 0;
  /// @brief 发送前是否必须确认目标窗口位于前台。
  virtual bool requiresForeground() const = 0;
};

/// @brief 按 source.type 创建输入后端；window 对应 SendInput，adb 对应 adb shell input。
std::unique_ptr<InputBackend> createInputBackend(const QJsonObject &source);
}  // namespace GameTest

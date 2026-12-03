#pragma once

#include <QJsonObject>
#include <QString>
#include <memory>

#include "input_backend.h"

namespace GameTest {
/// @brief Android 输入通道；用 adb shell input 发送点击/按键，不需要窗口前台。
class AdbInput final : public InputBackend {
public:
  explicit AdbInput(QJsonObject config);
  ~AdbInput() override;
  AdbInput(const AdbInput &) = delete;
  AdbInput &operator=(const AdbInput &) = delete;
  void send(const QJsonObject &command) override;
  void validate(const QJsonObject &command) override;
  QString stateKey(const QJsonObject &command) const override;
  bool requiresForeground() const override { return false; }

private:
  struct State;
  std::unique_ptr<State> m_state;
};
}  // namespace GameTest

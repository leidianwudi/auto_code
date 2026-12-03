#pragma once

#include <QJsonObject>
#include <QString>
#include <memory>

#include "input_backend.h"

namespace GameTest {
/// @brief 虚拟机输入；VirtualBox 原生键盘，或由 vm.inputCommand 指定的访客代理命令。
class VmInput final : public InputBackend {
public:
  explicit VmInput(QJsonObject config);
  ~VmInput() override;
  VmInput(const VmInput &) = delete;
  VmInput &operator=(const VmInput &) = delete;
  void send(const QJsonObject &command) override;
  void validate(const QJsonObject &command) override;
  QString stateKey(const QJsonObject &command) const override;
  bool requiresForeground() const override { return false; }

private:
  struct State;
  std::unique_ptr<State> m_state;
};
}  // namespace GameTest

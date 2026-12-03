#pragma once

#include <QJsonObject>
#include <QString>
#include <memory>

#include "capture_backend.h"

namespace GameTest {
/// @brief 虚拟机抓帧；VirtualBox 用 screenshotpng，VMware 用 vmrun captureScreen。
class VmCapture final : public CaptureBackend {
public:
  explicit VmCapture(QJsonObject config);
  ~VmCapture() override;
  VmCapture(const VmCapture &) = delete;
  VmCapture &operator=(const VmCapture &) = delete;
  QJsonObject bind(const QJsonObject &target) override;
  Frame capture() override;
  QJsonObject windowInfo(bool requireForeground = false) const override;
  QString name() const override;

private:
  Frame captureOnce();
  struct State;
  std::unique_ptr<State> m_state;
};
}  // namespace GameTest

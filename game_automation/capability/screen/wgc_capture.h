#pragma once

#include <QJsonObject>
#include <QString>
#include <memory>

#include "capture_backend.h"

namespace GameTest {
/// @brief Windows Graphics Capture 抓帧；抓窗口内容，被其它窗口遮挡时仍可工作。
class WgcCapture final : public CaptureBackend {
public:
  WgcCapture();
  ~WgcCapture() override;
  WgcCapture(const WgcCapture &) = delete;
  WgcCapture &operator=(const WgcCapture &) = delete;
  QJsonObject bind(const QJsonObject &target) override;
  Frame capture() override;
  QJsonObject windowInfo(bool requireForeground = false) const override;
  QString name() const override;

private:
  struct State;
  std::unique_ptr<State> m_state;
};
}  // namespace GameTest

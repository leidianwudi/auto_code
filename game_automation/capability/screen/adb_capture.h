#pragma once

#include <QJsonObject>
#include <QString>
#include <memory>

#include "capture_backend.h"

namespace GameTest {
/// @brief 解析 adb shell wm size 输出；Override size 优先于 Physical size。
bool parseAdbScreenSize(const QString &text, int *width, int *height);

/// @brief Android 模拟器/设备抓帧；通过 adb screencap 获取，后台运行不受窗口遮挡影响。
class AdbCapture final : public CaptureBackend {
public:
  explicit AdbCapture(QJsonObject config);
  ~AdbCapture() override;
  AdbCapture(const AdbCapture &) = delete;
  AdbCapture &operator=(const AdbCapture &) = delete;
  QJsonObject bind(const QJsonObject &target) override;
  Frame capture() override;
  QJsonObject windowInfo(bool requireForeground = false) const override;
  QString name() const override;

private:
  struct State;
  std::unique_ptr<State> m_state;
};
}  // namespace GameTest

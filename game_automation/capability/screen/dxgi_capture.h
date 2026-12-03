#pragma once

#include <QJsonArray>
#include <QString>
#include <memory>

#include "capture_backend.h"

namespace GameTest {
/// @brief DXGI Desktop Duplication 抓帧；复制整块显示器后裁出客户区。
class DesktopCapture final : public CaptureBackend {
public:
  DesktopCapture();
  ~DesktopCapture() override;
  DesktopCapture(const DesktopCapture &) = delete;
  DesktopCapture &operator=(const DesktopCapture &) = delete;
  /// @brief 唯一绑定窗口，拒绝多匹配及当前不支持的跨屏/旋转输出。
  QJsonObject bind(const QJsonObject &target) override;
  /// @brief 更新客户区帧，静态画面超时可复用已有完整显示器图像。
  Frame capture() override;
  /// @brief 确认窗口仍为原进程，返回客户区屏幕原点。
  QJsonObject windowInfo(bool requireForeground = false) const override;
  QString name() const override;
  /// @brief 枚举与 DirectML deviceId 相同顺序的 DXGI 适配器，不创建推理会话。
  static QJsonArray adapters();

private:
  /// @brief 设备/会话失效最多重建一次，避免无限重试遮盖环境故障。
  Frame captureBounded(bool rebuilt);
  struct State;
  std::unique_ptr<State> m_state;
};
}  // namespace GameTest

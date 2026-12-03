#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <memory>

namespace GameTest {
/// @brief 拥有像素内存的帧，不将 D3D Map 临时指针带出采集调用。
struct Frame {
  int width = 0;
  int height = 0;
  QByteArray bgra;
  qint64 id = 0;
  qint64 capturedAt = 0;
  bool updated = true;
};

/// @brief 从整屏 BGRA 帧裁出客户区；越界或非法尺寸返回空帧（纯函数，可离线单测）。
Frame cropClientFrame(const Frame &desktop, int x, int y, int width, int height);

/// @brief DXGI 客户区抓帧和 WIC 图像读写；不依赖 QtGui/平台插件。
class DesktopCapture {
public:
  DesktopCapture();
  ~DesktopCapture();
  DesktopCapture(const DesktopCapture &) = delete;
  DesktopCapture &operator=(const DesktopCapture &) = delete;
  /// @brief 唯一绑定窗口，拒绝多匹配及当前不支持的跨屏/旋转输出。
  QJsonObject bind(const QJsonObject &target);
  /// @brief 更新客户区帧，静态画面超时可复用已有完整显示器图像。
  Frame capture();
  /// @brief 确认窗口仍为原进程且位于前台，返回客户区屏幕原点。
  QJsonObject windowInfo(bool requireForeground = false) const;
  /// @brief 解码指定图像为拥有内存的 BGRA 帧，支持 Unicode 路径。
  static Frame readImage(const QString &path);
  /// @brief 枚举与 DirectML deviceId 相同顺序的 DXGI 适配器，不创建推理会话。
  static QJsonArray adapters();
  /// @brief 使用 WIC 保存 PNG，证据文件与像素视图生命周期解耦。
  static void saveImage(const Frame &frame, const QString &path);

private:
  /// @brief 设备/会话失效最多重建一次，避免无限重试遮盖环境故障。
  Frame captureBounded(bool rebuilt);
  struct State;
  std::unique_ptr<State> m_state;
};
}  // namespace GameTest

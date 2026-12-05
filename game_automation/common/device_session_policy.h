#pragma once
#include <QString>

namespace GameTest {
/// @brief 外层预算覆盖连接/输入中多条有界 ADB 命令及 PNG 编解码，不能短于单条截图。
struct DeviceSessionPolicy {
  static constexpr int ReadyMs = 15000;
  static constexpr int StopMarginMs = 5000;
  static constexpr int CaptureFailureLimit = 3;
  static int requestBudget(const QString &action) {
    if (action == "connect") return 75000;
    if (action == "capture") return 25000;
    if (action == "apps") return 15000;
    return 65000;
  }
  /// @brief 帧失效要求刷新；只有传输错误能直接判定离线，资产错误不终止设备会话。
  static QString errorCategory(const QString &kind, const QString &message) {
    if (kind == "stale_frame" || kind == "geometry_changed") return "frame";
    if (kind == "device_disconnected") return "deviceLost";
    if (!kind.startsWith("command_") && kind != "environment") return "request";
    const QString text = message.toLower();
    for (const auto &marker :
         {"device offline", "no devices/emulators", "not found", "cannot connect to daemon",
          "error: closed", "transport error", "transport is closing", "device unauthorized"})
      if (text.contains(marker)) return "deviceLost";
    return "transport";
  }
};
}  // namespace GameTest

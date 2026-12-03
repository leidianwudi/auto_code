#pragma once

#include <QJsonObject>
#include <QString>

#include <windows.h>

namespace GameTest {
/// @brief 绑定并持续校验目标窗口身份；DDA 与 WGC 共用同一套窗口语义。
class WindowTarget {
public:
  WindowTarget() = default;
  ~WindowTarget();
  WindowTarget(const WindowTarget &) = delete;
  WindowTarget &operator=(const WindowTarget &) = delete;

  /// @brief 按 title/className/processId 唯一匹配一个可见、未最小化的窗口。
  void bind(const QJsonObject &target);
  /// @brief 校验进程/窗口仍有效，返回客户区屏幕坐标、尺寸与 DPI。
  QJsonObject info(bool requireForeground) const;

  HWND hwnd() const { return m_window; }
  const QJsonObject &config() const { return m_target; }

private:
  HWND m_window = nullptr;
  HANDLE m_process = nullptr;
  DWORD m_processId = 0;
  QJsonObject m_target;
};
}  // namespace GameTest

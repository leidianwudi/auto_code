#pragma once

#include <QByteArray>
#include <QtGlobal>

namespace GameTest {
/// @brief 拥有像素内存的帧，不将采集接口的临时指针带出调用。
struct Frame {
  int width = 0;
  int height = 0;
  QByteArray bgra;
  qint64 id = 0;
  /// @brief 最近一次内容变化时间；保留旧字段名供脚本读取。
  qint64 capturedAt = 0;
  /// @brief 最近一次有效采样时间，即使后端复用未变化帧也会前进。
  qint64 sampledAt = 0;
  /// @brief 最近一次像素内容变化时间。
  qint64 contentChangedAt = 0;
  bool updated = true;
};

/// @brief 从整屏 BGRA 帧裁出客户区；越界或非法尺寸返回空帧（纯函数，可离线单测）。
Frame cropClientFrame(const Frame &desktop, int x, int y, int width, int height);
}  // namespace GameTest

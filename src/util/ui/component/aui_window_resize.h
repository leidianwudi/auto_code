#pragma once
#include <QObject>
#include <QRect>
#include <QSize>

class QWidget;

/// @brief 为无边框窗口安装八方向 Qt 拖动边缘，尺寸更新不依赖 Windows 非客户区循环。
class AuiWindowResize {
public:
  static void install(QWidget *window);
  /// @brief 固定对边，按窗口最小/最大尺寸限制拖动结果，供控件与几何回归共用。
  static QRect geometry(const QRect &start, const QPoint &delta, Qt::Edges edges,
                        const QSize &minimum, const QSize &maximum);
};

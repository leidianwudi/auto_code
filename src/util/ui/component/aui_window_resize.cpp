/** @file aui_window_resize.cpp
 * @brief Qt 客户区边缘拖动；独立于 WM_NCHITTEST、SC_SIZE 和原生系统鼠标循环。
 */
#include "aui_window_resize.h"

#include <QApplication>
#include <QMouseEvent>
#include <QPointer>
#include <QTimer>
#include <QWidget>

namespace {
/// @brief 单条边缘持有一次按下快照，后续移动始终以该快照计算，避免尺寸变化累积误差。
class ResizeEdge : public QWidget {
public:
  ResizeEdge(QWidget *window, Qt::Edges edges) : QWidget(window), m_window(window), m_edges(edges) {
    setObjectName("auiResizeEdge_" + QString::number(edges.toInt()));
    setFocusPolicy(Qt::NoFocus);
    setStyleSheet(QStringLiteral("background: transparent; border: none;"));
    setCursor(edges == (Qt::TopEdge | Qt::LeftEdge) || edges == (Qt::BottomEdge | Qt::RightEdge)
                  ? Qt::SizeFDiagCursor
              : edges == (Qt::TopEdge | Qt::RightEdge) || edges == (Qt::BottomEdge | Qt::LeftEdge)
                  ? Qt::SizeBDiagCursor
              : edges.testFlag(Qt::LeftEdge) || edges.testFlag(Qt::RightEdge) ? Qt::SizeHorCursor
                                                                              : Qt::SizeVerCursor);
  }
  void cancel() {
    m_dragging = false;
    if (QWidget::mouseGrabber() == this) releaseMouse();
  }

protected:
  void mousePressEvent(QMouseEvent *event) override {
    if (event->button() != Qt::LeftButton || !m_window || m_window->isMaximized() ||
        m_window->isFullScreen())
      return;
    m_start = m_window->geometry();
    m_origin = event->globalPosition().toPoint();
    m_dragging = true;
    grabMouse();
    event->accept();
  }
  void mouseMoveEvent(QMouseEvent *event) override {
    if (!m_dragging || !m_window) return;
    if (!(event->buttons() & Qt::LeftButton)) {
      cancel();
      return;
    }
    m_window->setGeometry(AuiWindowResize::geometry(
        m_start, event->globalPosition().toPoint() - m_origin, m_edges,
        m_window->minimumSize().expandedTo(m_window->minimumSizeHint()), m_window->maximumSize()));
    event->accept();
  }
  void mouseReleaseEvent(QMouseEvent *event) override {
    if (event->button() == Qt::LeftButton) {
      cancel();
      event->accept();
    }
  }

private:
  QPointer<QWidget> m_window;
  Qt::Edges m_edges;
  QRect m_start;
  QPoint m_origin;
  bool m_dragging = false;
};

/// @brief 布局和窗口状态变化后维护命中条；弹窗、失活或隐藏立即撤销在途拖动。
class ResizeController : public QObject {
public:
  explicit ResizeController(QWidget *window) : QObject(window), m_window(window) {
    const Qt::Edges edges[]{Qt::LeftEdge,
                            Qt::RightEdge,
                            Qt::TopEdge,
                            Qt::BottomEdge,
                            Qt::TopEdge | Qt::LeftEdge,
                            Qt::TopEdge | Qt::RightEdge,
                            Qt::BottomEdge | Qt::LeftEdge,
                            Qt::BottomEdge | Qt::RightEdge};
    for (auto edge : edges) m_edges.append(new ResizeEdge(window, edge));
    window->installEventFilter(this);
    refresh();
  }

protected:
  bool eventFilter(QObject *, QEvent *event) override {
    switch (event->type()) {
      case QEvent::WindowBlocked:
      case QEvent::WindowDeactivate:
      case QEvent::Hide:
        for (auto *edge : m_edges) edge->cancel();
        break;
      case QEvent::Resize:
      case QEvent::Show:
      case QEvent::WindowStateChange:
        refresh();
        break;
      case QEvent::ChildAdded:
      case QEvent::LayoutRequest:
        if (!m_queued) {
          m_queued = true;
          QTimer::singleShot(0, this, [this] {
            m_queued = false;
            refresh();
          });
        }
        break;
      default:
        break;
    }
    return false;
  }

private:
  void refresh() {
    const int b = 5, w = m_window->width(), h = m_window->height();
    const QRect regions[]{{0, b, b, qMax(0, h - 2 * b)},
                          {w - b, b, b, qMax(0, h - 2 * b)},
                          {b, 0, qMax(0, w - 2 * b), b},
                          {b, h - b, qMax(0, w - 2 * b), b},
                          {0, 0, b, b},
                          {w - b, 0, b, b},
                          {0, h - b, b, b},
                          {w - b, h - b, b, b}};
    const bool horizontal = m_window->minimumWidth() < m_window->maximumWidth();
    const bool vertical = m_window->minimumHeight() < m_window->maximumHeight();
    const bool enabled = !m_window->isMaximized() && !m_window->isFullScreen() &&
                         !m_window->windowFlags().testFlag(Qt::MSWindowsFixedSizeDialogHint);
    for (int i = 0; i < m_edges.size(); ++i) {
      auto *edge = m_edges[i];
      edge->setGeometry(regions[i]);
      // 角落只在两个轴都可缩放时启用，单轴由相邻边条负责。
      edge->setVisible(enabled && (i < 2 ? horizontal : i < 4 ? vertical : horizontal && vertical));
      edge->raise();
    }
  }
  QWidget *m_window;
  QList<ResizeEdge *> m_edges;
  bool m_queued = false;
};
}  // namespace

void AuiWindowResize::install(QWidget *window) {
  if (!window || window->property("auiWidgetResize").toBool()) return;
  window->setProperty("auiWidgetResize", true);
  new ResizeController(window);
}

QRect AuiWindowResize::geometry(const QRect &start, const QPoint &delta, Qt::Edges edges,
                                const QSize &minimum, const QSize &maximum) {
  QRect result = start;
  const int minW = qMax(1, qMin(minimum.width(), maximum.width()));
  const int minH = qMax(1, qMin(minimum.height(), maximum.height()));
  if (edges.testFlag(Qt::LeftEdge)) {
    const int width = qBound(minW, start.width() - delta.x(), maximum.width());
    result.setLeft(start.x() + start.width() - width);
  } else if (edges.testFlag(Qt::RightEdge))
    result.setWidth(qBound(minW, start.width() + delta.x(), maximum.width()));
  if (edges.testFlag(Qt::TopEdge)) {
    const int height = qBound(minH, start.height() - delta.y(), maximum.height());
    result.setTop(start.y() + start.height() - height);
  } else if (edges.testFlag(Qt::BottomEdge))
    result.setHeight(qBound(minH, start.height() + delta.y(), maximum.height()));
  return result;
}

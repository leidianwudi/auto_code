#pragma once

#include <QBrush>
#include <QColor>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsSimpleTextItem>
#include <QGraphicsView>
#include <QMouseEvent>
#include <functional>

#include "src/util/ui/component/aui_style.h"

namespace GameTest {
/// @brief 原图坐标即场景坐标；拖框使用完整逆变换，支持缩放和平移后标注。
class ImageAnnotator : public QGraphicsView {
public:
  explicit ImageAnnotator(QWidget *parent = nullptr) : QGraphicsView(parent) {
    setScene(&m_scene);
    setTransformationAnchor(AnchorUnderMouse);
    setMinimumSize(240, 160);
  }
  /// @brief 使用独立像素数据展示图像，清空旧框和缩放。
  void setImage(const QImage &image) {
    m_observations.clear();
    m_scene.clear();
    m_rect = nullptr;
    m_dragging = false;
    m_selection = {};
    auto pixmap = QPixmap::fromImage(image);
    pixmap.setDevicePixelRatio(1);
    m_scene.addPixmap(pixmap);
    m_scene.setSceneRect(QRectF(QPointF(0, 0), image.size()));
    fitInView(m_scene.sceneRect(), Qt::KeepAspectRatio);
  }
  /// @brief 仅替换识别叠加，保留底图、缩放和人工框选。
  void clearObservations() {
    for (auto *item : m_observations) {
      m_scene.removeItem(item);
      delete item;
    }
    m_observations.clear();
  }
  /// @brief 当前归一化的原图物理像素矩形。
  QRect selection() const { return m_selection; }
  /// @brief 叠加检测或人工标注框，不改变图片与选择坐标。
  void box(const QRectF &rect) { m_scene.addRect(rect, QPen(AuiStyle::successTextColor(), 2)); }
  /// @brief 叠加识别结果：框 + 名称/置信度标签；标签越界时回落到框内。
  void box(const QRectF &rect, const QString &label, const QColor &color = QColor()) {
    const QColor stroke = color.isValid() ? color : AuiStyle::successTextColor();
    m_observations.append(m_scene.addRect(rect, QPen(stroke, 2)));
    if (label.isEmpty()) return;
    auto *text = m_scene.addSimpleText(label, font());
    m_observations.append(text);
    text->setBrush(Qt::white);
    const QRectF bounds = text->boundingRect();
    QPointF position(rect.left(), rect.top() - bounds.height() - 4);
    if (position.y() < m_scene.sceneRect().top()) position.setY(rect.top() + 2);
    if (position.x() + bounds.width() > m_scene.sceneRect().right())
      position.setX(qMax(m_scene.sceneRect().left(), rect.right() - bounds.width() - 2));
    text->setPos(position);
    text->setZValue(2);
    // 半透明底色保证浅色游戏画面上文字仍可读
    auto *background = m_scene.addRect(QRectF(position, bounds.size()).adjusted(-3, -1, 3, 1),
                                       Qt::NoPen, QBrush(QColor(0, 0, 0, 170)));
    background->setZValue(1);
    m_observations.append(background);
  }

protected:
  void mousePressEvent(QMouseEvent *event) override {
    if (event->button() != Qt::LeftButton) {
      QGraphicsView::mousePressEvent(event);
      return;
    }
    m_start = mapToScene(event->position().toPoint());
    if (!m_rect) m_rect = m_scene.addRect({}, QPen(AuiStyle::textColor(), 1));
    m_dragging = true;
  }
  void mouseMoveEvent(QMouseEvent *event) override {
    if (m_dragging)
      m_rect->setRect(QRectF(m_start, mapToScene(event->position().toPoint()))
                          .normalized()
                          .intersected(m_scene.sceneRect()));
    else
      QGraphicsView::mouseMoveEvent(event);
  }
  void mouseReleaseEvent(QMouseEvent *event) override {
    if (m_dragging && event->button() == Qt::LeftButton) {
      m_dragging = false;
      m_selection = m_rect->rect().toAlignedRect().intersected(m_scene.sceneRect().toRect());
    } else
      QGraphicsView::mouseReleaseEvent(event);
  }
  void wheelEvent(QWheelEvent *event) override {
    const double factor = event->angleDelta().y() > 0 ? 1.15 : 1 / 1.15;
    const double zoom = transform().m11() * factor;
    if (zoom > 0.02 && zoom < 20) scale(factor, factor);
    event->accept();
  }

private:
  QGraphicsScene m_scene;
  QList<QGraphicsItem *> m_observations;
  QGraphicsRectItem *m_rect = nullptr;
  QPointF m_start;
  QRect m_selection;
  bool m_dragging = false;
};
}  // namespace GameTest

#pragma once
#include <QElapsedTimer>
#include <QImage>
#include <QJsonObject>
#include <functional>

#include "image_annotator.h"

namespace GameTest {
/// @brief 操作、取点与取图使用互斥模式；所有位置由视图逆变换映射到原图。
class DeviceCanvas : public ImageAnnotator {
public:
  enum class Mode { kView, kOperate, kPoint, kRegion };
  explicit DeviceCanvas(QWidget *parent = nullptr) : ImageAnnotator(parent) {
    setMode(Mode::kView);
  }
  void setMode(Mode mode) {
    m_mode = mode;
    setDragMode(mode == Mode::kView ? ScrollHandDrag : NoDrag);
  }
  Mode mode() const { return m_mode; }
  bool interacting() const { return m_pressed; }
  void displayFrame(const QImage &image) {
    m_pressed = false;
    const bool stableGeometry = !m_bounds.isEmpty() && m_bounds.size() == image.size();
    const auto previousTransform = transform();
    const auto previousCenter = mapToScene(viewport()->rect().center());
    m_bounds = image.rect();
    setImage(image);
    if (stableGeometry) {
      setTransform(previousTransform);
      centerOn(previousCenter);
    }
  }
  std::function<void(const QString &, const QJsonObject &)> onAction;
  std::function<void(const QPoint &)> onPoint;

protected:
  void mousePressEvent(QMouseEvent *event) override {
    if (m_mode == Mode::kView) {
      m_pressed = true;
      QGraphicsView::mousePressEvent(event);
      return;
    }
    if (m_mode == Mode::kRegion) {
      m_pressed = true;
      ImageAnnotator::mousePressEvent(event);
      return;
    }
    if (event->button() != Qt::LeftButton) {
      QGraphicsView::mousePressEvent(event);
      return;
    }
    m_start = mapToScene(event->position().toPoint()).toPoint();
    m_pressed = m_bounds.contains(m_start);
    m_clock.start();
  }
  void mouseMoveEvent(QMouseEvent *event) override {
    if (m_mode == Mode::kRegion)
      ImageAnnotator::mouseMoveEvent(event);
    else
      QGraphicsView::mouseMoveEvent(event);
  }
  void mouseReleaseEvent(QMouseEvent *event) override {
    if (m_mode == Mode::kView) {
      m_pressed = false;
      QGraphicsView::mouseReleaseEvent(event);
      return;
    }
    if (m_mode == Mode::kRegion) {
      m_pressed = false;
      ImageAnnotator::mouseReleaseEvent(event);
      return;
    }
    if (!m_pressed || event->button() != Qt::LeftButton) return;
    m_pressed = false;
    const QPoint end = mapToScene(event->position().toPoint()).toPoint();
    if (!m_bounds.contains(end)) return;
    if (m_mode == Mode::kPoint) {
      if (onPoint) onPoint(end);
      return;
    }
    if (m_mode != Mode::kOperate || !onAction) return;
    const int duration = int(qBound<qint64>(qint64(100), m_clock.elapsed(), qint64(2000)));
    if ((end - m_start).manhattanLength() > 10)
      onAction("swipe", {{"x1", m_start.x()},
                         {"y1", m_start.y()},
                         {"x2", end.x()},
                         {"y2", end.y()},
                         {"durationMs", duration}});
    else if (duration >= 600)
      onAction("longPress", {{"x", end.x()}, {"y", end.y()}, {"durationMs", duration}});
    else
      onAction("click", {{"x", end.x()}, {"y", end.y()}});
  }

private:
  Mode m_mode = Mode::kView;
  QRect m_bounds;
  QPoint m_start;
  QElapsedTimer m_clock;
  bool m_pressed = false;
};
}  // namespace GameTest

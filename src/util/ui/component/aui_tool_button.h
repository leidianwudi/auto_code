#pragma once

#include <QToolButton>

/// 紧凑工具按钮统一内容边距和菜单箭头布局，保留 QToolButton 的动作、键盘和弹出行为。
class AuiToolButton : public QToolButton {
  Q_OBJECT
public:
  explicit AuiToolButton(QWidget *parent = nullptr);
  /// 按所在工具栏配置最小高度、图标尺寸和内容边距；字体增大时自动扩展高度。
  void setMetrics(int height, int iconSize = 18, int inset = 6);
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

protected:
  /// 原生样式绘制按钮状态，内容按统一的图标/文字/箭头尺寸居中排布。
  void paintEvent(QPaintEvent *event) override;

private:
  int m_height = 26;
  int m_inset = 6;
};

/// 无背景的加号按钮：不绘制悬停/按下背景框，仅 + 号本身变色（次要色 → 文字色）反馈，
/// 用于树形分组标题等窄行内的小型“新建”入口，避免背景框被行边界裁切。
class AuiPlusButton : public QToolButton {
  Q_OBJECT
public:
  explicit AuiPlusButton(QWidget *parent = nullptr);

protected:
  /// 仅绘制 + 字形，颜色随悬停变化，无任何背景。
  void paintEvent(QPaintEvent *event) override;
};

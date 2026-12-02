#include "aui_tool_button.h"

#include <QPainter>
#include <QStyle>
#include <QStyleOptionToolButton>

#include "aui_icon.h"
#include "aui_style.h"

namespace {
// 文字没有图标自带的透明边距，补偿 2px 后让字面与图标轮廓的起点更接近。
constexpr int kTextInset = 2;
constexpr int kIconSize = 18;
constexpr int kGap = 4;
constexpr int kArrowSize = 8;

bool showsText(const QToolButton *button) {
  return !button->text().isEmpty() &&
         (button->icon().isNull() || button->toolButtonStyle() != Qt::ToolButtonIconOnly);
}
bool showsIcon(const QToolButton *button) {
  return !button->icon().isNull() && button->toolButtonStyle() != Qt::ToolButtonTextOnly;
}
}  // namespace

AuiToolButton::AuiToolButton(QWidget *parent) : QToolButton(parent) {
  setProperty("auiCompactTool", true);
  setAutoRaise(true);
  setIconSize(QSize(kIconSize, kIconSize));
  setMinimumHeight(m_height);
  setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void AuiToolButton::setMetrics(int height, int iconSize, int inset) {
  m_height = qMax(16, height);
  m_inset = qMax(0, inset);
  setIconSize(QSize(qMax(8, iconSize), qMax(8, iconSize)));
  setMinimumHeight(m_height);
  updateGeometry();
  update();
}

QSize AuiToolButton::sizeHint() const {
  int width = m_inset * 2;
  if (showsIcon(this)) width += iconSize().width();
  if (showsText(this)) {
    if (showsIcon(this))
      width += kGap;
    else
      width += kTextInset;
    width += fontMetrics().size(Qt::TextShowMnemonic, text()).width();
  }
  if (menu()) width += kGap + kArrowSize;
  const int height = qMax(m_height, qMax(iconSize().height(), fontMetrics().height()) + 8);
  return QSize(qMax(height, width), height);
}

QSize AuiToolButton::minimumSizeHint() const { return sizeHint(); }

void AuiToolButton::paintEvent(QPaintEvent *event) {
  Q_UNUSED(event)
  QPainter painter(this);
  QStyleOptionToolButton frame;
  initStyleOption(&frame);
  // 仅让样式负责边框与悬停/按下/选中状态，避免原生菜单按钮再次预留箭头区域。
  frame.icon = QIcon();
  frame.text.clear();
  frame.arrowType = Qt::NoArrow;
  frame.features = QStyleOptionToolButton::None;
  frame.subControls = QStyle::SC_ToolButton;
  style()->drawComplexControl(QStyle::CC_ToolButton, &frame, &painter, this);

  const QIcon::Mode mode = isEnabled() ? QIcon::Normal : QIcon::Disabled;
  const QIcon::State state = isChecked() ? QIcon::On : QIcon::Off;
  const int contentRight = width() - m_inset - (menu() ? kGap + kArrowSize : 0);
  int left = m_inset;
  if (showsIcon(this)) {
    const QRect bounds(left, (height() - iconSize().height()) / 2, iconSize().width(),
                       iconSize().height());
    icon().paint(&painter, bounds, Qt::AlignCenter, mode, state);
    left += iconSize().width() + kGap;
  }
  if (showsText(this)) {
    if (!showsIcon(this)) left += kTextInset;
    const int available = qMax(0, contentRight - left);
    painter.setFont(font());
    painter.setPen(isEnabled() ? AuiStyle::textColor() : AuiStyle::mutedTextColor());
    int flags = Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine | Qt::TextShowMnemonic;
    if (!style()->styleHint(QStyle::SH_UnderlineShortcut, &frame, this))
      flags |= Qt::TextHideMnemonic;
    // elidedText 会把快捷键标记 & 计入宽度；完整文字放得下时直接绘制，避免误省略菜单名称。
    const QString label =
        fontMetrics().size(Qt::TextShowMnemonic, text()).width() <= available
            ? text()
            : fontMetrics().elidedText(text(), Qt::ElideRight, available, Qt::TextShowMnemonic);
    painter.drawText(QRect(left, 0, available, height()), flags, label);
  }
  if (menu()) {
    const QRect arrow(width() - m_inset - kArrowSize, (height() - kArrowSize) / 2, kArrowSize,
                      kArrowSize);
    AuiIcon::createComboBoxDownArrow().paint(&painter, arrow, Qt::AlignCenter, mode);
  }
}

AuiPlusButton::AuiPlusButton(QWidget *parent) : QToolButton(parent) {
  setAttribute(Qt::WA_Hover, true);
  setAutoRaise(true);
  // 命中区 22px，+ 字形约 11px；不设固定高度以便在窄行内垂直居中。
  setFixedSize(22, 22);
}

void AuiPlusButton::paintEvent(QPaintEvent *event) {
  Q_UNUSED(event)
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);
  const QColor color = isEnabled() && underMouse() ? AuiStyle::textColor()
                                                   : AuiStyle::mutedTextColor();
  painter.setPen(QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap));
  const double center = width() / 2.0;
  const double arm = 5.5;
  painter.drawLine(QPointF(center - arm, center), QPointF(center + arm, center));
  painter.drawLine(QPointF(center, center - arm), QPointF(center, center + arm));
}

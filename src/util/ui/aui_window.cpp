/**
 * @file aui_window.cpp
 * @brief 无边框窗口工具类实现
 */

#include "aui_window.h"

#include <QAbstractNativeEventFilter>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QSet>
#include <QSizeGrip>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWindow>

#include "component/aui_button.h"
#include "component/aui_style.h"
#include "component/aui_window_resize.h"

#ifdef Q_OS_WIN
#include <dwmapi.h>
#include <windows.h>
#include <windowsx.h>
#endif

// ════════════════════════════════════════════════════════════
//  模态遮罩事件过滤器（需在 setupFramelessDialog 之前定义）
// ════════════════════════════════════════════════════════════

namespace {

/// 已被某个模态对话框遮罩覆盖的顶层窗口集合。
/// 用于避免嵌套模态对话框时对同一窗口重复叠加遮罩，导致背景越来越暗：
/// 每当一个窗口已被遮罩，后续模态对话框不再给它新加一层，复用既有遮罩。
static QSet<QWidget *> &maskedTargetWindows() {
  static QSet<QWidget *> s_targets;
  return s_targets;
}

/// 模态遮罩事件过滤器 — 在对话框显示时自动安装遮罩，隐藏时自动移除
///
/// 安装方式：dialog->installEventFilter(new ModalOverlayHelper(dialog))
/// 生命周期：作为 dialog 的子对象，随 dialog 一起销毁
class ModalOverlayHelper : public QObject {
public:
  explicit ModalOverlayHelper(QDialog *dialog) : QObject(dialog), m_dialog(dialog) {}
  ~ModalOverlayHelper() override { release(); }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    Q_UNUSED(watched)
    if (event->type() == QEvent::Show && m_dialog->isModal() && !m_overlay) {
      m_overlay = AuiWindow::installModalOverlay(m_dialog);
    } else if (event->type() == QEvent::Hide) {
      release();
    }
    return false;
  }

private:
  /// @brief 显示资格立即撤销；对象延迟销毁，兼顾输入恢复和顶层窗口快照安全。
  void release() {
    if (m_overlay) AuiWindow::removeModalOverlay(m_overlay);
    m_overlay.clear();
  }
  QDialog *m_dialog;
  QPointer<QWidget> m_overlay;
};

}  // namespace

// ════════════════════════════════════════════════════════════
//  无边框窗口统一安装：原生命中测试（边框拉伸）
// ════════════════════════════════════════════════════════════

namespace {

/// @brief 命中计算只使用同一坐标系；固定宽/高分别禁止对应边，避免非法对角缩放。
Qt::Edges edgesAtPosition(QWidget *window, const QPoint &position, const QSize &size, int border) {
  if (!window || window->isMaximized() || window->isFullScreen() || window->isMinimized() ||
      window->windowFlags().testFlag(Qt::MSWindowsFixedSizeDialogHint) ||
      !QRect(QPoint(), size).contains(position))
    return {};
  Qt::Edges edges;
  if (window->minimumWidth() < window->maximumWidth()) {
    if (position.x() < border)
      edges |= Qt::LeftEdge;
    else if (position.x() >= size.width() - border)
      edges |= Qt::RightEdge;
  }
  if (window->minimumHeight() < window->maximumHeight()) {
    if (position.y() < border)
      edges |= Qt::TopEdge;
    else if (position.y() >= size.height() - border)
      edges |= Qt::BottomEdge;
  }
  return edges;
}

#if defined(Q_OS_WIN)
/// @brief 模态解除和句柄重建后恢复原生样式；等待 Qt 完成本轮窗口状态更新再检查。
void scheduleNativeResize(QWidget *window) {
  if (window->property("auiResizeRestoreQueued").toBool()) return;
  window->setProperty("auiResizeRestoreQueued", true);
  QTimer::singleShot(0, window, [window] {
    window->setProperty("auiResizeRestoreQueued", false);
    if (window->internalWinId()) AuiWindow::enableWin32Resize(window);
  });
}

/// @brief 全应用共享窗口交互入口，不把主窗口的原生过滤器生命周期绑定到临时对话框。
class NativeResizeFilter : public QObject, public QAbstractNativeEventFilter {
public:
  explicit NativeResizeFilter(QApplication *app) : QObject(app) {
    setObjectName("auiWindowInteractions");
    app->installNativeEventFilter(this);
    app->installEventFilter(this);
  }

  ~NativeResizeFilter() override {
    // 应用退出时 qApp 可能已先销毁，instance() 为空则无需注销
    if (auto *app = QCoreApplication::instance()) app->removeNativeEventFilter(this);
  }

  bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override {
    if (eventType != QByteArrayLiteral("windows_generic_MSG")) return false;
    auto *msg = static_cast<MSG *>(message);
    if (!msg) return false;
    auto *window = QWidget::find(reinterpret_cast<WId>(msg->hwnd));
    if (!window || !window->isWindow() || !window->property("auiNativeResize").toBool())
      return false;
    if (msg->message == WM_STYLECHANGED || msg->message == WM_DPICHANGED)
      scheduleNativeResize(window);
    // 管理窗口使用 Qt 边条，样式同步只消除可能截获按下事件的原生缩放边框。
    if (msg->message == WM_NCHITTEST && !m_restoring) {
      m_restoring = true;
      AuiWindow::enableWin32Resize(window);
      m_restoring = false;
    }
    // 标题栏拖拽由 TitleBarDragFilter（Qt 事件）负责，这里只做边框与绘制抑制
    return AuiWindow::handleNativeEvent(window, nullptr, eventType, message, result);
  }

protected:
  /// @brief Qt 生命周期恢复边框；客户区收到边缘按下时复用系统缩放作为备用入口。
  bool eventFilter(QObject *watched, QEvent *event) override {
    const auto type = event->type();
    if (type != QEvent::Show && type != QEvent::WinIdChange && type != QEvent::WindowActivate &&
        type != QEvent::WindowUnblocked)
      return false;
    auto *widget = qobject_cast<QWidget *>(watched);
    QWidget *window = widget ? widget->window() : nullptr;
    if (!window) {
      if (auto *handle = qobject_cast<QWindow *>(watched))
        for (auto *candidate : QApplication::topLevelWidgets())
          if (candidate->windowHandle() == handle) {
            window = candidate;
            break;
          }
    }
    if (!window || !window->property("auiNativeResize").toBool()) return false;
    scheduleNativeResize(window);
    return false;
  }

private:
  bool m_restoring = false;
};
#endif

/// 为窗口安装一次命中测试（幂等：用属性标记防止重复安装）
void installNativeResize(QWidget *window) {
  AuiWindowResize::install(window);
#if defined(Q_OS_WIN)
  if (window->property("auiNativeResize").toBool()) return;
  window->setProperty("auiNativeResize", true);
  static QPointer<NativeResizeFilter> filter;
  if (!filter) filter = new NativeResizeFilter(qApp);
#else
  Q_UNUSED(window)
#endif
}

}  // namespace

void AuiWindow::setupFramelessWindow(QWidget *window) {
  window->setWindowFlags(Qt::FramelessWindowHint | Qt::WindowMinMaxButtonsHint);
  // 标记：窗口级样式表是创建时固化的，中心主题刷新据此统一重建所有 Aui 顶层窗口，
  // 避免新增窗口忘记接入主题刷新而残留旧主题样式（游戏工作区曾踩此坑）。
  window->setProperty("auiFramelessWindow", true);
  window->setStyleSheet(AuiStyle::mainStyleSheet());
  window->setWindowIcon(QIcon(appIconPixmap(256)));
  // 先装 Qt 边条，再关闭 Windows 原生边缘缩放，确保按下进入统一控件。
  installNativeResize(window);
  enableWin32Resize(window);
}

// ════════════════════════════════════════════════════════════
//  无边框对话框设置
// ════════════════════════════════════════════════════════════

void AuiWindow::setupFramelessDialog(QDialog *dialog, bool modal) {
  if (modal) {
    dialog->setWindowModality(Qt::WindowModal);
  } else {
    dialog->setWindowModality(Qt::NonModal);
  }
  dialog->setWindowFlags(dialog->windowFlags() | Qt::FramelessWindowHint);
  dialog->setStyleSheet(AuiStyle::mainStyleSheet() + AuiStyle::dialogStyleSheet());
  dialog->setWindowIcon(QIcon(appIconPixmap(256)));
  installNativeResize(dialog);
  enableWin32Resize(dialog);

  // 模态对话框自动安装遮罩（显示时安装，隐藏时移除）
  if (modal && !dialog->property("auiModalOverlayInstalled").toBool()) {
    dialog->setProperty("auiModalOverlayInstalled", true);
    dialog->installEventFilter(new ModalOverlayHelper(dialog));
  }
}

// ════════════════════════════════════════════════════════════
//  模态对话框样式设置（保留原生标题栏）
// ════════════════════════════════════════════════════════════

void AuiWindow::setupDialogStyle(QDialog *dialog) {
  dialog->setWindowIcon(QIcon(appIconPixmap(256)));

  // 设置标题栏颜色与窗口背景一致（Windows DWM API）
#ifdef Q_OS_WIN
  HWND hwnd = reinterpret_cast<HWND>(dialog->winId());
  COLORREF captionColor = RGB(AuiStyle::background().red(), AuiStyle::background().green(),
                              AuiStyle::background().blue());
  DwmSetWindowAttribute(hwnd, 35, &captionColor, sizeof(captionColor));
  COLORREF textColor =
      RGB(AuiStyle::textColor().red(), AuiStyle::textColor().green(), AuiStyle::textColor().blue());
  DwmSetWindowAttribute(hwnd, 36, &textColor, sizeof(textColor));
#endif

  // 应用统一样式表，确保颜色与 MainDevUi 一致
  dialog->setStyleSheet(AuiStyle::mainStyleSheet() + AuiStyle::dialogStyleSheet());
}

// ════════════════════════════════════════════════════════════
//  AC 程序图标
// ════════════════════════════════════════════════════════════

QPixmap AuiWindow::appIconPixmap(int size) {
  QPixmap px(size, size);
  px.fill(Qt::transparent);
  QPainter p(&px);
  p.setRenderHint(QPainter::Antialiasing);

  // ── 标题栏背景色圆角矩形 ──
  const qreal r = size * 0.2;
  QPainterPath path;
  path.addRoundedRect(QRectF(0, 0, size, size), r, r);
  p.fillPath(path, AuiStyle::titleBarBackground());

  // ── AC 文字 ──
  QPen pen(AuiStyle::appIconColor(), qMax(1.0, size * 0.08));
  pen.setCapStyle(Qt::RoundCap);
  p.setPen(pen);
  QFont f(QStringLiteral("Consolas"), qMax(1, size * 12 / 20), QFont::Black);
  p.setFont(f);
  p.drawText(QRectF(0, 0, size, size), Qt::AlignCenter, AuiStyle::appName());
  p.end();
  return px;
}

QLabel *AuiWindow::createAppIcon(QWidget *parent, int size) {
  auto *label = new QLabel(parent);
  // 标记并记录尺寸，供主题切换时 refreshAppIcons 用当前主题色重绘
  label->setObjectName(CodeConstants::ObjectNames::kAppIcon);
  label->setProperty("auiAppIconSize", size);
  label->setPixmap(appIconPixmap(size));
  return label;
}

void AuiWindow::refreshAppIcons(QWidget *root) {
  if (!root) return;
  for (QLabel *label : root->findChildren<QLabel *>()) {
    if (label->objectName() == QLatin1String(CodeConstants::ObjectNames::kAppIcon)) {
      const int size = label->property("auiAppIconSize").toInt();
      label->setPixmap(appIconPixmap(size));
    }
  }
}

// ════════════════════════════════════════════════════════════
//  主题刷新（标题栏 / 整个窗口）
// ════════════════════════════════════════════════════════════

void AuiWindow::refreshTitleBar(QWidget *titleBar) {
  if (!titleBar) return;
  // 清除标题栏上可能残留的旧样式表（避免 QStyleSheetStyle 干扰子控件颜色）
  titleBar->setStyleSheet(QString());
  // 背景走调色板（不设样式表），与 createTitleBar 的创建方式一致
  AuiStyle::applyTitleBarStyle(titleBar);
  if (auto *label = titleBar->findChild<QLabel *>(CodeConstants::ObjectNames::kTitleLabel))
    AuiStyle::applyTitleLabelStyle(label);
  // 菜单按钮与弹出菜单的样式表在创建时固化，需用当前主题色重建
  for (QToolButton *btn : titleBar->findChildren<QToolButton *>())
    AuiStyle::applyMenuButtonStyle(btn);
  for (QMenu *menu : titleBar->findChildren<QMenu *>()) AuiStyle::applyMenuStyle(menu);
  // 窗口控制按钮（最大化/关闭自绘图标）与 AC 程序图标随主题重绘
  AuiButton::refreshThemedButtons(titleBar);
  refreshAppIcons(titleBar);
  titleBar->repaint();
  for (QWidget *child : titleBar->findChildren<QWidget *>()) child->update();
}

void AuiWindow::refreshWindowTheme(QWidget *window, bool dialogStyle) {
  if (!window) return;
  // 窗口级样式表优先级高于 qApp 级，且在创建时固化；不重建就会一直压着旧主题色
  // （表现为切到浅色后整个标题栏/边框仍是深色）。
  window->setStyleSheet(dialogStyle ? AuiStyle::mainStyleSheet() + AuiStyle::dialogStyleSheet()
                                    : AuiStyle::mainStyleSheet());
  for (QWidget *titleBar : window->findChildren<QWidget *>(CodeConstants::ObjectNames::kTitleBar))
    refreshTitleBar(titleBar);
  // 对话框内的标准按钮/调试按钮样式同样在创建时固化，按当前主题重建
  if (dialogStyle) AuiButton::refreshThemedButtons(window);
}

// ════════════════════════════════════════════════════════════
//  内部辅助类
// ════════════════════════════════════════════════════════════

namespace {
class MaximizeButtonFilter : public QObject {
public:
  MaximizeButtonFilter(QWidget *window, QPushButton *maxBtn, QObject *parent = nullptr)
      : QObject(parent), m_window(window), m_maxBtn(maxBtn) {}

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    if (watched == m_window && event->type() == QEvent::WindowStateChange) {
      AuiButton::updateMaximizeIcon(m_maxBtn, m_window->isMaximized());
    }
    return false;
  }

private:
  QWidget *m_window;
  QPushButton *m_maxBtn;
};

class TitleBarDragFilter : public QObject {
public:
  TitleBarDragFilter(QWidget *window, bool allowMaximize, QObject *parent = nullptr)
      : QObject(parent ? parent : window), m_window(window), m_allowMaximize(allowMaximize) {}

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    Q_UNUSED(watched)
    if (event->type() == QEvent::MouseButtonPress) {
      auto *me = static_cast<QMouseEvent *>(event);
      if (me->button() == Qt::LeftButton) {
        if (QWindow *hw = m_window->windowHandle()) {
          hw->startSystemMove();
        }
        return true;
      }
    }
    if (event->type() == QEvent::MouseButtonDblClick) {
      auto *me = static_cast<QMouseEvent *>(event);
      // 仅当窗口显示最大化按钮（允许最大化）时，双击标题栏才切换最大化
      if (me->button() == Qt::LeftButton && m_allowMaximize) {
        AuiWindow::toggleMaximize(m_window);
        return true;
      }
    }
    return false;
  }

private:
  QWidget *m_window;
  bool m_allowMaximize;
};
}  // namespace

// ════════════════════════════════════════════════════════════
//  创建标准标题栏
// ════════════════════════════════════════════════════════════

TitleBarResult AuiWindow::createTitleBar(QWidget *window, const TitleBarOptions &options) {
  TitleBarResult result;

  auto *titleBar = new QWidget;
  AuiStyle::applyTitleBarStyle(titleBar);
  // 记录是否允许最大化（由是否显示最大化按钮决定），供 enableTitleBarDrag 双击标题栏时判断
  titleBar->setProperty("auiAllowMaximize", options.showMaxButton);
  auto *titleLayout = new QHBoxLayout(titleBar);
  titleLayout->setContentsMargins(AuiStyle::titleBarMargins());
  titleLayout->setSpacing(AuiStyle::titleBarSpacing());
  result.titleBar = titleBar;

  // ── AC 程序图标 ──
  titleLayout->addWidget(createAppIcon());
  result.contentInsertIndex = titleLayout->count();

  // ── 标题文字（左对齐模式：在 AC 图标之后、stretch 之前） ──
  QLabel *titleLabel = nullptr;
  if (!options.title.isEmpty() && !options.titleRightAligned) {
    titleLabel = new QLabel(options.title);
    AuiStyle::applyTitleLabelStyle(titleLabel);
    titleLabel->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
    titleLayout->addWidget(titleLabel);
    result.contentInsertIndex = titleLayout->count();
  }

  // ── 弹性空间 ──
  titleLayout->addStretch();

  // ── 标题文字（右对齐模式：在 stretch 之后、控制按钮之前） ──
  if (!options.title.isEmpty() && options.titleRightAligned) {
    titleLabel = new QLabel(options.title);
    AuiStyle::applyTitleLabelStyle(titleLabel);
    titleLayout->addWidget(titleLabel);
    titleLayout->addSpacing(8);
  }
  result.titleLabel = titleLabel;

  // ── 窗口控制按钮 ──
  QPushButton *maxBtn = nullptr;

  if (options.showMinButton) {
    auto *minBtn = AuiButton::createMinButton();
    QObject::connect(minBtn, &QPushButton::clicked, window, &QWidget::showMinimized);
    titleLayout->addWidget(minBtn);
  }

  if (options.showMaxButton) {
    maxBtn = AuiButton::createMaxButton();
    QObject::connect(maxBtn, &QPushButton::clicked, window, [window]() { toggleMaximize(window); });
    titleLayout->addWidget(maxBtn);
  }

  if (options.showCloseButton) {
    auto *closeBtn = AuiButton::createCloseButton();
    if (options.closeRejectsDialog) {
      QObject::connect(closeBtn, &QPushButton::clicked, window, [window]() {
        if (auto *dlg = qobject_cast<QDialog *>(window)) dlg->reject();
      });
    } else {
      QObject::connect(closeBtn, &QPushButton::clicked, window, &QWidget::close);
    }
    titleLayout->addWidget(closeBtn);
  }

  // ── 监听窗口状态变化，自动更新最大化按钮图标 ──
  if (maxBtn) {
    AuiButton::updateMaximizeIcon(maxBtn, window->isMaximized());
    window->installEventFilter(new MaximizeButtonFilter(window, maxBtn));
  }

  return result;
}

// ════════════════════════════════════════════════════════════
//  创建底部状态栏（状态文字 + QSizeGrip 可拖拽三角）
// ════════════════════════════════════════════════════════════

QWidget *AuiWindow::createStatusBar(QWidget *parent, const QString &text) {
  auto *label = new QLabel(text);
  label->setContentsMargins(4, 0, 4, 0);
  return createStatusBar(parent, label);
}

QWidget *AuiWindow::createStatusBar(QWidget *parent, QWidget *content) {
  auto *bar = new QWidget(parent);
  auto *layout = new QHBoxLayout(bar);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  layout->addWidget(content, 1);

  auto *grip = new QSizeGrip(bar);
  const QSize gs = AuiStyle::sizeGripSize();
  grip->setStyleSheet(
      QStringLiteral("QSizeGrip { width: %1px; height: %2px; }").arg(gs.width()).arg(gs.height()));
  layout->addWidget(grip);

  return bar;
}

// ════════════════════════════════════════════════════════════
//  应用窗口框架（1px 边框 QFrame）
// ════════════════════════════════════════════════════════════

void AuiWindow::applyWindowFrame(QWidget *window, QWidget *titleBar, QWidget *content) {
  // 注意：不在此处重置 content->layout() 的边距和间距，由各调用方按需设置。
  // 主窗口（满宽内容）设置 0 边距，对话框设置 8~16px 内边距。

  auto *frame = new QFrame(window);
  frame->setObjectName(CodeConstants::ObjectNames::kWindowFrame);
  auto *frameLayout = new QVBoxLayout(frame);
  // 设置窗口边框：四周 1px，标题栏通过负 margin 覆盖左右边框区域
  frameLayout->setContentsMargins(1, 0, 1, 1);
  frameLayout->setSpacing(0);

  if (titleBar) {
    frameLayout->addWidget(titleBar);
  }
  frameLayout->addWidget(content, 1);

  // QMainWindow 使用 setCentralWidget，其他窗口使用外层布局
  if (auto *mw = qobject_cast<QMainWindow *>(window)) {
    mw->setCentralWidget(frame);
  } else {
    // 清除原有布局
    QLayout *oldLayout = window->layout();
    if (oldLayout) {
      // 将原有布局中的控件移到 frame 中
      while (auto *item = oldLayout->takeAt(0)) {
        delete item;
      }
      delete oldLayout;
    }
    auto *winLayout = new QVBoxLayout(window);
    winLayout->setContentsMargins(0, 0, 0, 0);
    winLayout->setSpacing(0);
    winLayout->addWidget(frame);
  }

  // 标题栏交给 Qt 系统拖动；原生过滤器只负责缩放边缘和必要的绘制处理。
  enableTitleBarDrag(window, titleBar);
}

void AuiWindow::enableTitleBarDrag(QWidget *window, QWidget *titleBar) {
  if (window && titleBar) {
    // 仅当标题栏允许最大化（显示最大化按钮）时，双击标题栏才切换最大化
    const bool allowMaximize = titleBar->property("auiAllowMaximize").toBool();
    auto *filter = new TitleBarDragFilter(window, allowMaximize);
    titleBar->installEventFilter(filter);
  }
}

void AuiWindow::toggleMaximize(QWidget *window) {
  if (!window) return;
  if (window->isMaximized()) {
    window->showNormal();
  } else {
    window->showMaximized();
  }
}

// ════════════════════════════════════════════════════════════
//  Win32 拉伸边框
// ════════════════════════════════════════════════════════════

void AuiWindow::enableWin32Resize(QWidget *window) {
#if defined(Q_OS_WIN)
  if (!window || window->isFullScreen() ||
      window->windowFlags().testFlag(Qt::MSWindowsFixedSizeDialogHint) ||
      (window->minimumWidth() == window->maximumWidth() &&
       window->minimumHeight() == window->maximumHeight()))
    return;
  HWND hwnd = reinterpret_cast<HWND>(window->winId());
  LONG_PTR style = GetWindowLongPtr(hwnd, GWL_STYLE);
  if (window->property("auiWidgetResize").toBool()) {
    if (!(style & WS_THICKFRAME)) return;
    style &= ~WS_THICKFRAME;
  } else {
    if (style & WS_THICKFRAME) return;
    style |= WS_THICKFRAME;
  }
  SetWindowLongPtr(hwnd, GWL_STYLE, style);
  SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
#else
  Q_UNUSED(window)
#endif
}

Qt::Edges AuiWindow::resizeEdges(QWidget *window, const QPoint &globalPosition) {
  if (!window) return {};
  return edgesAtPosition(window, window->mapFromGlobal(globalPosition), window->size(), 5);
}

// ════════════════════════════════════════════════════════════
//  模态对话框遮罩层
// ════════════════════════════════════════════════════════════

namespace {

/// 单个窗口的遮罩层 — 覆盖一个应用窗口形成"变暗"效果
///
/// 通过 Win32 owner 关系（GWLP_HWNDPARENT）将遮罩绑定到目标窗口，
/// 使遮罩始终保持在目标窗口之上，但不影响其他应用窗口。
class WindowOverlay : public QWidget {
public:
  WindowOverlay(QDialog *dialog, QWidget *targetWindow, const QRect &windowGeometry)
      : QWidget(nullptr, Qt::FramelessWindowHint), m_dialog(dialog), m_targetWindow(targetWindow) {
    setObjectName("auiModalOverlay");
    setAttribute(Qt::WA_ShowWithoutActivating);
    setStyleSheet(QStringLiteral("background: black;"));
    setWindowOpacity(AuiStyle::modalOverlayColor().alphaF());
    setCursor(Qt::ForbiddenCursor);
    setGeometry(windowGeometry);
    show();
  }

  QWidget *targetWindow() const { return m_targetWindow; }

#ifdef Q_OS_WIN
  bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override {
    const auto *msg = static_cast<MSG *>(message);
    if (msg->message == WM_MOUSEACTIVATE) {
      *result = MA_NOACTIVATE;
      return true;
    }
    return QWidget::nativeEvent(eventType, message, result);
  }
#endif

protected:
  void mousePressEvent(QMouseEvent *event) override {
    QWidget::mousePressEvent(event);
    if (m_dialog) {
      m_dialog->raise();
      m_dialog->activateWindow();
    }
  }

private:
  QPointer<QDialog> m_dialog;
  QWidget *m_targetWindow;
};

/// 遮罩组 — 管理所有窗口的遮罩层
///
/// 为应用程序的每个可见顶层窗口（含父级对话框，支持嵌套模态）创建遮罩。
/// 删除时自动销毁所有子遮罩。
class OverlayGroup : public QObject {
public:
  OverlayGroup(QDialog *dialog, QObject *parent = nullptr) : QObject(parent), m_dialog(dialog) {}

  ~OverlayGroup() {
    release();
    for (auto *overlay : m_overlays) {
      delete overlay;
    }
  }

  /// @brief 遮罩是独立顶层窗口，隐藏对话框不会隐藏它；先释放输入，后延迟销毁。
  void release() {
    if (m_released) return;
    m_released = true;
    for (auto *overlay : m_overlays) {
      maskedTargetWindows().remove(overlay->targetWindow());
      overlay->hide();
    }
  }

  void addWindowOverlay(QWidget *targetWindow, const QRect &windowGeometry) {
    auto *overlay = new WindowOverlay(m_dialog, targetWindow, windowGeometry);
    m_overlays.append(overlay);
  }

  const QList<WindowOverlay *> &overlays() const { return m_overlays; }

private:
  QDialog *m_dialog;
  QList<WindowOverlay *> m_overlays;
  bool m_released = false;
};

}  // namespace

QWidget *AuiWindow::installModalOverlay(QDialog *dialog) {
  if (!dialog) return nullptr;

  auto *group = new OverlayGroup(dialog);

  // 为应用程序的每个可见顶层窗口创建遮罩（不跳过 QDialog，支持嵌套模态对话框）。
  // 但若某窗口已处于另一个模态对话框的遮罩之下，则不再新增遮罩，避免嵌套时背景叠加变暗。
  // 遮罩窗口（WindowOverlay 自身）也不能再被遮罩，否则已有遮罩会被不断叠加，导致背景越变越暗。
  const auto topLevels = QApplication::topLevelWidgets();
  for (auto *widget : topLevels) {
    if (widget == dialog) continue;
    if (!widget->isVisible()) continue;
    if (dynamic_cast<WindowOverlay *>(widget)) continue;
    if (maskedTargetWindows().contains(widget)) continue;
    group->addWindowOverlay(widget, widget->frameGeometry());
    maskedTargetWindows().insert(widget);
    QObject::connect(widget, &QObject::destroyed, group,
                     [widget] { maskedTargetWindows().remove(widget); });
  }

#ifdef Q_OS_WIN
  // 通过 Win32 owner 关系绑定遮罩到目标窗口：
  //   SetWindowLongPtr(GWLP_HWNDPARENT) 设置 owner（非 parent），
  //   使遮罩始终位于目标窗口之上，且非系统级 TOPMOST，不影响其他应用。
  // Z 轴顺序：应用窗口 < 遮罩(owned) < 对话框
  HWND dialogHwnd = reinterpret_cast<HWND>(dialog->winId());
  for (auto *overlay : group->overlays()) {
    HWND overlayHwnd = reinterpret_cast<HWND>(overlay->winId());
    HWND targetHwnd = reinterpret_cast<HWND>(overlay->targetWindow()->winId());
    // 设置 owner 关系：遮罩 owned by 目标窗口
    SetWindowLongPtr(overlayHwnd, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(targetHwnd));
    // 刷新 Z 轴顺序
    SetWindowPos(overlayHwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  }
  // 对话框置于所有遮罩之上
  SetWindowPos(dialogHwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
#endif

  dialog->activateWindow();

  // 返回一个不可见的 QWidget 作为句柄，OverlayGroup 作为其子对象自动管理生命周期
  auto *handle = new QWidget;
  handle->setObjectName("auiModalOverlayHandle");
  group->setParent(handle);
  return handle;
}

void AuiWindow::removeModalOverlay(QWidget *overlay) {
  if (!overlay) return;
  for (auto *child : overlay->children())
    if (auto *group = dynamic_cast<OverlayGroup *>(child)) group->release();
  overlay->hide();
  overlay->deleteLater();
}

// ════════════════════════════════════════════════════════════
//  Win32 原生事件处理
// ════════════════════════════════════════════════════════════

#if defined(Q_OS_WIN)
bool AuiWindow::handleNativeEvent(QWidget *window, QWidget *titleBar, const QByteArray &eventType,
                                  void *message, qintptr *result) {
  Q_UNUSED(eventType)
  if (!window || !message || !result) return false;
  const auto *msg = static_cast<MSG *>(message);

  // ── 抑制非客户区绘制，消除拉伸时黑色方块 ──
  if (msg->message == WM_NCPAINT) {
    *result = 0;
    return true;
  }
  if (msg->message == WM_ERASEBKGND) {
    *result = 1;
    return true;
  }

  if (msg->message == WM_NCHITTEST) {
    // 受管窗口的边条必须收到客户区鼠标事件；不能再返回 HTLEFT 等进入旧系统循环。
    if (window->property("auiWidgetResize").toBool()) {
      *result = HTCLIENT;
      return true;
    }
    const auto *modal = QApplication::activeModalWidget();
    if (!window->isEnabled() || (modal && modal->window() != window)) return false;
    const int x = GET_X_LPARAM(msg->lParam);
    const int y = GET_Y_LPARAM(msg->lParam);
    // WM_NCHITTEST 给的是物理屏幕坐标，不能直接交给接收逻辑坐标的 mapFromGlobal。
    RECT rectangle{};
    if (!GetWindowRect(msg->hwnd, &rectangle)) return false;
    const auto edges =
        edgesAtPosition(window, QPoint(x - rectangle.left, y - rectangle.top),
                        QSize(rectangle.right - rectangle.left, rectangle.bottom - rectangle.top),
                        qMax(1, qRound(5 * window->devicePixelRatioF())));
    const bool left = edges.testFlag(Qt::LeftEdge), right = edges.testFlag(Qt::RightEdge),
               top = edges.testFlag(Qt::TopEdge), bottom = edges.testFlag(Qt::BottomEdge);

    if (top && left) {
      *result = HTTOPLEFT;
      return true;
    }
    if (top && right) {
      *result = HTTOPRIGHT;
      return true;
    }
    if (bottom && left) {
      *result = HTBOTTOMLEFT;
      return true;
    }
    if (bottom && right) {
      *result = HTBOTTOMRIGHT;
      return true;
    }
    if (top) {
      *result = HTTOP;
      return true;
    }
    if (bottom) {
      *result = HTBOTTOM;
      return true;
    }
    if (left) {
      *result = HTLEFT;
      return true;
    }
    if (right) {
      *result = HTRIGHT;
      return true;
    }

    // 标题栏统一走 Qt 系统拖动，命中测试不接管按钮或返回另一套 HTCAPTION 路径。
    const qreal logicalY = (y - rectangle.top) / window->devicePixelRatioF();
    if (titleBar && logicalY >= 0 && logicalY < titleBar->height()) {
      *result = HTCLIENT;
      return true;
    }
  }
  return false;
}
#endif

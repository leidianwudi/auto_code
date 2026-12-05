/**
 * @file test_window_frame.cpp
 * @brief 公共窗口交互回归：遮罩即时释放、模态往返与八方向缩放；--native 验证 Windows 消息链。
 */
#include <QApplication>
#include <QDialog>
#include <QLabel>
#include <QMouseEvent>
#include <QTimer>
#include <QVBoxLayout>
#include <cstdio>

#include "src/util/ui/aui_window.h"
#include "src/util/ui/component/aui_message_box.h"
#include "src/util/ui/component/aui_window_resize.h"

#ifdef Q_OS_WIN
#include <windows.h>
#include <windowsx.h>
#endif

namespace {
int failures = 0;
#define CHECK(condition)                                               \
  do {                                                                 \
    if (!(condition)) {                                                \
      ++failures;                                                      \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
    }                                                                  \
  } while (false)

/// @brief 遮罩是独立顶层窗口，不能用对话框是否隐藏代替其可见性检查。
int visibleOverlays() {
  int count = 0;
  for (auto *widget : QApplication::topLevelWidgets())
    if (widget->objectName() == "auiModalOverlay" && widget->isVisible()) ++count;
  return count;
}

/// @brief 真实 HWND 消息经过应用原生过滤器，避免只测试命中计算而漏掉对话框后的分发问题。
void checkNativeEdges(QWidget &window) {
#ifdef Q_OS_WIN
  if (QApplication::platformName() != "windows") return;
  const HWND hwnd = reinterpret_cast<HWND>(window.winId());
  CHECK((GetWindowLongPtr(hwnd, GWL_STYLE) & WS_THICKFRAME) == 0);
  RECT rectangle{};
  CHECK(GetWindowRect(hwnd, &rectangle));
  const int left = rectangle.left + 1, right = rectangle.right - 2, top = rectangle.top + 1,
            bottom = rectangle.bottom - 2, middleX = (rectangle.left + rectangle.right) / 2,
            middleY = (rectangle.top + rectangle.bottom) / 2;
  struct Hit {
    int x, y, result;
  };
  const Hit hits[]{{left, middleY, HTLEFT},      {right, middleY, HTRIGHT},
                   {middleX, top, HTTOP},        {middleX, bottom, HTBOTTOM},
                   {left, top, HTTOPLEFT},       {right, top, HTTOPRIGHT},
                   {left, bottom, HTBOTTOMLEFT}, {right, bottom, HTBOTTOMRIGHT}};
  for (const auto &hit : hits)
    CHECK(SendMessage(hwnd, WM_NCHITTEST, 0, MAKELPARAM(hit.x, hit.y)) == HTCLIENT);
#else
  Q_UNUSED(window)
#endif
}

/// @brief 将按下、移动、释放发给真实边条，断言窗口几何变化，不能只断言命中返回码。
void checkEdgeDragging(QWidget &window) {
  const Qt::Edges edges[]{Qt::LeftEdge,
                          Qt::RightEdge,
                          Qt::TopEdge,
                          Qt::BottomEdge,
                          Qt::TopEdge | Qt::LeftEdge,
                          Qt::TopEdge | Qt::RightEdge,
                          Qt::BottomEdge | Qt::LeftEdge,
                          Qt::BottomEdge | Qt::RightEdge};
  for (const auto edge : edges) {
    const QRect before = window.geometry();
    auto *handle = window.findChild<QWidget *>("auiResizeEdge_" + QString::number(edge.toInt()));
    CHECK(handle && handle->isVisible());
    if (!handle) continue;
    const QPoint local = handle->rect().center(), origin = handle->mapToGlobal(local);
    const QPoint delta(edge.testFlag(Qt::LeftEdge)    ? -20
                       : edge.testFlag(Qt::RightEdge) ? 20
                                                      : 0,
                       edge.testFlag(Qt::TopEdge)      ? -20
                       : edge.testFlag(Qt::BottomEdge) ? 20
                                                       : 0);
    QMouseEvent press(QEvent::MouseButtonPress, local, origin, Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
    QApplication::sendEvent(handle, &press);
    QMouseEvent move(QEvent::MouseMove, local + delta, origin + delta, Qt::NoButton, Qt::LeftButton,
                     Qt::NoModifier);
    QApplication::sendEvent(handle, &move);
    const auto expected = AuiWindowResize::geometry(
        before, delta, edge, window.minimumSize().expandedTo(window.minimumSizeHint()),
        window.maximumSize());
    CHECK(window.geometry() == expected);
    QMouseEvent release(QEvent::MouseButtonRelease, local + delta, origin + delta, Qt::LeftButton,
                        Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(handle, &release);
    CHECK(QWidget::mouseGrabber() != handle);
    window.setGeometry(before);
    QApplication::processEvents();
  }
  CHECK(AuiWindowResize::geometry(QRect(10, 20, 200, 100), QPoint(1000, 1000),
                                  Qt::LeftEdge | Qt::TopEdge, QSize(80, 60),
                                  QSize(500, 500)) == QRect(130, 60, 80, 60));
}

/// @brief 可缩放轴独立判断；固定宽度不能借角落绕过限制，最大化也不暴露缩放边。
void checkLogicalEdges(QWidget &window) {
  auto hit = [&](int x, int y) {
    return AuiWindow::resizeEdges(&window, window.mapToGlobal(QPoint(x, y)));
  };
  CHECK(hit(1, 1) == (Qt::TopEdge | Qt::LeftEdge));
  CHECK(hit(window.width() - 2, window.height() - 2) == (Qt::BottomEdge | Qt::RightEdge));
  CHECK(hit(window.width() / 2, window.height() / 2) == Qt::Edges());
  CHECK(hit(-1, window.height() / 2) == Qt::Edges());
  window.setFixedWidth(window.width());
  CHECK(hit(1, 1) == Qt::TopEdge);
  CHECK(hit(1, window.height() / 2) == Qt::Edges());
  window.setMinimumWidth(0);
  window.setMaximumWidth(QWIDGETSIZE_MAX);
  window.setWindowState(Qt::WindowMaximized);
  CHECK(hit(1, 1) == Qt::Edges());
  window.setWindowState(Qt::WindowNoState);
  QApplication::processEvents();
}
}  // namespace

int main(int argc, char **argv) {
  bool native = false;
  for (int i = 1; i < argc; ++i) native |= QByteArray(argv[i]) == "--native";
  qputenv("QT_QPA_PLATFORM", native ? "windows" : "offscreen");
  QApplication app(argc, argv);
  QWidget window;
  AuiWindow::setupFramelessWindow(&window);
  const auto title = AuiWindow::createTitleBar(&window);
  auto *content = new QWidget;
  auto *layout = new QVBoxLayout(content);
  layout->addWidget(new QLabel(QStringLiteral("模态关闭后的窗口边缘回归")));
  layout->addWidget(AuiWindow::createStatusBar(content));
  AuiWindow::applyWindowFrame(&window, title.titleBar, content);
  window.resize(640, 420);
  window.show();
  app.processEvents();
  checkLogicalEdges(window);
  checkNativeEdges(window);
  checkEdgeDragging(window);

  // 与关闭界面相同的真实提示路径：接受、取消后立即检查，不能依赖下一轮延迟删除。
  for (int round = 0; round < 6; ++round) {
    QTimer::singleShot(0, &window, [round] {
      auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      CHECK(dialog);
      CHECK(visibleOverlays() > 0);
      if (!dialog) return;
      if (round % 2)
        dialog->accept();
      else
        dialog->reject();
    });
    const bool accepted = AuiMessageBox::confirm(&window, QStringLiteral("是否关闭"),
                                                 QStringLiteral("回归测试，不关闭主窗口"));
    CHECK(accepted == bool(round % 2));
    CHECK(visibleOverlays() == 0);
    checkNativeEdges(window);
    checkEdgeDragging(window);
  }

  // 嵌套提示只遮住父对话框，内层关闭不能解除外层遮罩；新提示不复用已释放的旧登记。
  {
    QDialog outer(&window);
    AuiWindow::setupFramelessDialog(&outer);
    QTimer::singleShot(0, &outer, [&] {
      const int outerMasks = visibleOverlays();
      CHECK(outerMasks > 0);
      QTimer::singleShot(0, &outer, [&] {
        CHECK(visibleOverlays() > outerMasks);
        if (auto *inner = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
          inner->reject();
      });
      AuiMessageBox::confirm(&outer, QStringLiteral("内层提示"), QStringLiteral("取消内层"));
      CHECK(visibleOverlays() == outerMasks);
      outer.reject();
    });
    outer.exec();
    CHECK(visibleOverlays() == 0);
    checkNativeEdges(window);
  }
  {
    auto *deleted = new QDialog(&window);
    AuiWindow::setupFramelessDialog(deleted);
    deleted->show();
    CHECK(visibleOverlays() > 0);
    delete deleted;
    CHECK(visibleOverlays() == 0);
  }

#ifdef Q_OS_WIN
  if (native) {
    // 外部重新添加原生缩放标志时，统一入口须再次撤销，保证按下进入 Qt 边条。
    const HWND hwnd = reinterpret_cast<HWND>(window.winId());
    SetWindowLongPtr(hwnd, GWL_STYLE, GetWindowLongPtr(hwnd, GWL_STYLE) | WS_THICKFRAME);
    const RECT before = [&] {
      RECT r{};
      GetWindowRect(hwnd, &r);
      return r;
    }();
    SendMessage(hwnd, WM_NCHITTEST, 0, MAKELPARAM(before.left + 1, before.top + 20));
    checkNativeEdges(window);
    window.setWindowFlag(Qt::WindowStaysOnTopHint, true);
    window.show();
    app.processEvents();
    checkNativeEdges(window);
    CHECK(app.findChildren<QObject *>("auiWindowInteractions").size() == 1);
  }
#endif
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  CHECK(visibleOverlays() == 0);
  std::printf("window frame: %d failure(s); native message checks %s\n", failures,
              native ? "enabled" : "skipped (use --native on Windows desktop)");
  return failures ? 1 : 0;
}

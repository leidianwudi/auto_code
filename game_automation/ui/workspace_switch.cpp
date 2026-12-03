#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMenuBar>
#include <QPointer>
#include <QStandardPaths>
#include <QTimer>
#include <QToolButton>
#include <memory>

#include "game_dev_ui.h"
#include "src/util/common/code_constants.h"
#include "src/util/ui/component/aui_icon.h"
#include "src/util/ui/component/aui_menu.h"
#include "src/util/ui/component/aui_style.h"
#include "src/util/ui/component/aui_tool_button.h"

namespace GameTest {
/// @brief 仅在同一用户会话的本地服务转发工作区请求。
static QString serverName() {
  return "auto-code-game-" +
         QString::number(qHash(QStandardPaths::writableLocation(QStandardPaths::HomeLocation)), 16);
}

bool forwardGameWorkspace(const QStringList &arguments) {
  if (!arguments.contains("--game-dev") && !arguments.contains("--open")) return false;
  QLocalSocket socket;
  socket.connectToServer(serverName());
  if (!socket.waitForConnected(150)) return false;
  const int position = arguments.indexOf("--open");
  const QString path = position >= 0 && position + 1 < arguments.size()
                           ? QFileInfo(arguments[position + 1]).absoluteFilePath()
                           : QString();
  socket.write(QJsonDocument(QJsonObject{{"path", path}}).toJson(QJsonDocument::Compact) + '\n');
  if (!socket.waitForBytesWritten(1000)) return false;
  if (socket.bytesAvailable() == 0 && !socket.waitForReadyRead(1500)) return false;
  return socket.readAll().contains("accepted");
}

void installGameWorkspace(QWidget *codegen, const QStringList &arguments) {
  auto *mainWindow = qobject_cast<QMainWindow *>(codegen);
  if (!mainWindow) return;
  auto game = std::make_shared<QPointer<GameDevUi>>();
  auto activate = [game, codegen](const QString &path) {
    if (!*game) {
      *game = new GameDevUi;
      (*game)->setAttribute(Qt::WA_DeleteOnClose, false);
      (*game)->onCodegen = [game, codegen] {
        (*game)->hide();
        codegen->showNormal();
        codegen->raise();
        codegen->activateWindow();
      };
    }
    if (!path.isEmpty()) (*game)->openPackage(path);
    codegen->hide();
    (*game)->showNormal();
    (*game)->raise();
    (*game)->activateWindow();
  };
  // 既有宿主使用 Aui 自定义标题栏，复用同一菜单区，不增加原生菜单行。
  auto *viewButton =
      mainWindow->findChild<QToolButton *>(CodeConstants::ObjectNames::kViewMenuButton);
  auto *titleLayout =
      viewButton ? qobject_cast<QHBoxLayout *>(viewButton->parentWidget()->layout()) : nullptr;
  if (titleLayout) {
    auto *menu = new AuiMenu(viewButton->parentWidget());
    // 与游戏工作区的「返回代码生成」用对称语义图标（自动随主题换色）
    QObject::connect(menu->addAction(QStringLiteral("游戏测试"), "devices"), &QAction::triggered,
                     mainWindow, [activate] { activate({}); });
    auto *button = new AuiToolButton;
    button->setObjectName(CodeConstants::ObjectNames::kGameWorkspaceButton);
    button->setText(QStringLiteral("工作区"));
    button->setPopupMode(QToolButton::InstantPopup);
    button->setMenu(menu);
    AuiStyle::applyMenuButtonStyle(button);
    AuiStyle::applyMenuStyle(menu);
    // 与游戏工作区一致：工作区菜单放在 AC 图标之后第一位（文件按钮之前），
    // 两个主界面切换入口位置相同，来回切换不用重新找
    auto *fileButton =
        mainWindow->findChild<QToolButton *>(CodeConstants::ObjectNames::kFileMenuButton);
    const int index = fileButton ? titleLayout->indexOf(fileButton) : 1;
    titleLayout->insertWidget(index, button);
  } else {
    auto *nativeMenu = mainWindow->menuBar()->addMenu(QStringLiteral("工作区"));
    auto *action = nativeMenu->addAction(QStringLiteral("游戏测试"), mainWindow,
                                         [activate] { activate({}); });
    AuiIcon::applyIcon(action, "devices");
  }
  auto *server = new QLocalServer(qApp);
  server->setSocketOptions(QLocalServer::UserAccessOption);
  if (!server->listen(serverName())) {
    // Windows 本地命名管道随进程退出销毁，不删除其他存活实例的服务。
    server->deleteLater();
    if (arguments.contains("--game-dev") || arguments.contains("--open"))
      QTimer::singleShot(200, qApp, [arguments] {
        if (forwardGameWorkspace(arguments)) qApp->quit();
      });
  } else {
    QObject::connect(server, &QLocalServer::newConnection, server, [server, activate] {
      while (auto *socket = server->nextPendingConnection()) {
        auto pending = std::make_shared<QByteArray>();
        auto consume = [socket, pending, activate] {
          *pending += socket->readAll();
          if (pending->size() > 65536) {
            socket->disconnectFromServer();
            return;
          }
          const auto index = pending->indexOf('\n');
          if (index < 0) return;
          const auto request = QJsonDocument::fromJson(pending->left(index)).object();
          if (request.isEmpty()) {
            socket->disconnectFromServer();
            return;
          }
          activate(request["path"].toString());
          socket->write("accepted\n");
          socket->disconnectFromServer();
        };
        QObject::connect(socket, &QLocalSocket::readyRead, socket, consume);
        QTimer::singleShot(0, socket, consume);
        QTimer::singleShot(10000, socket, [socket] { socket->disconnectFromServer(); });
        QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
      }
    });
  }
  QObject::connect(qApp, &QApplication::aboutToQuit, qApp, [game] {
    if (*game) delete game->data();
  });
  const int position = arguments.indexOf("--open");
  if (arguments.contains("--game-dev") || position >= 0)
    activate(position >= 0 && position + 1 < arguments.size() ? arguments[position + 1]
                                                              : QString());
}
}  // namespace GameTest

#include "aui_menu.h"

#include <QApplication>
#include <QEvent>
#include <QMap>

#include "aui_icon.h"
#include "aui_style.h"
#include "src/util/common/code_constants.h"
#include "src/util/ui/setting_store.h"

namespace {
/// 输入框由 Qt 临时生成右键菜单，在显示时补齐样式和编辑图标，避免遗漏这些入口。
class EditorMenuFilter : public QObject {
public:
  explicit EditorMenuFilter(QObject *parent) : QObject(parent) {}

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    if (event->type() == QEvent::Show)
      if (auto *menu = qobject_cast<QMenu *>(watched)) AuiMenu::prepareEditorMenu(menu);
    return false;
  }
};
}  // namespace

AuiMenu::AuiMenu(QWidget *parent) : QMenu(parent) {
  if (!qApp->findChild<QObject *>("AuiEditorMenuDefaults", Qt::FindDirectChildrenOnly)) {
    auto *filter = new EditorMenuFilter(qApp);
    filter->setObjectName("AuiEditorMenuDefaults");
    qApp->installEventFilter(filter);
  }
  auto refresh = [this]() { AuiStyle::applyMenuStyle(this); };
  refresh();
  connect(this, &QMenu::aboutToShow, this, refresh);
  connect(&SettingStore::ins(), &SettingStore::themeChanged, this, refresh);
  connect(&SettingStore::ins(), &SettingStore::colorsChanged, this, refresh);
}

QAction *AuiMenu::addAction(const QString &text, const QString &iconName) {
  auto *action = QMenu::addAction(text);
  AuiIcon::applyIcon(action, iconName);
  return action;
}

AuiMenu *AuiMenu::addMenu(const QString &title, const QString &iconName) {
  auto *menu = new AuiMenu(this);
  menu->setTitle(title);
  QMenu::addMenu(menu);
  AuiIcon::applyIcon(menu->menuAction(), iconName);
  return menu;
}

void AuiMenu::prepareEditorMenu(QMenu *menu) {
  AuiStyle::applyMenuStyle(menu);
  const QMap<QString, QPair<QString, QString>> commands = {
      {"edit-undo", {QStringLiteral("撤销"), "undo"}},
      {"edit-redo", {QStringLiteral("重做"), "redo"}},
      {"edit-cut", {QStringLiteral("剪切"), "cut"}},
      {"edit-copy", {QStringLiteral("复制"), "copy"}},
      {"edit-paste", {QStringLiteral("粘贴"), "paste"}},
      {"edit-delete", {QString::fromUtf8(CodeConstants::UiText::kDelete), "delete"}},
      {"select-all", {QString::fromUtf8(CodeConstants::UiText::kSelectAll), "select-all"}}};
  for (auto *action : menu->actions()) {
    const auto found = commands.constFind(action->objectName());
    if (found == commands.cend()) continue;
    const QString shortcut = action->text().section('\t', 1);
    action->setText(found->first + (shortcut.isEmpty() ? QString() : '\t' + shortcut));
    AuiIcon::applyIcon(action, found->second);
  }
}

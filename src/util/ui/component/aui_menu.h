#pragma once

#include <QMenu>

/// 统一紧凑间距、主题和图标的菜单，业务层仍复用原有 QAction 与信号连接。
class AuiMenu : public QMenu {
public:
  explicit AuiMenu(QWidget *parent = nullptr);
  using QMenu::addAction;
  using QMenu::addMenu;
  /// 通用菜单项可直接指定语义图标，动作行为由调用方连接。
  QAction *addAction(const QString &text, const QString &iconName);
  /// 子菜单采用相同封装，图标名称与 AuiIcon 共用。
  AuiMenu *addMenu(const QString &title, const QString &iconName);
  /// 为原生编辑菜单补齐统一样式、中文文案和编辑图标，保留原生启用状态与行为。
  static void prepareEditorMenu(QMenu *menu);
};

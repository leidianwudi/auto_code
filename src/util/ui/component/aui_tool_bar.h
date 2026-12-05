/**
 * @file aui_tool_bar.h
 * @brief 统一工具栏动作与样式工具
 *
 * 图标尺寸与代码生成标题栏动作保持一致（18px），图标颜色随主题刷新。
 * 业务面板创建 QToolBar 时统一走本工具，避免各自设置图标尺寸和按钮样式。
 */

#pragma once

#include <QAction>
#include <QSize>
#include <QString>
#include <QToolBar>
#include <QToolButton>
#include <functional>

#include "aui_icon.h"
#include "aui_style.h"

class AuiToolBar {
public:
  /// 工具栏图标边长（与代码生成标题栏动作图标一致）
  static constexpr int kIconSize = 18;

  /// 创建纯图标动作：悬停和溢出菜单显示完整名称，图标随主题换色
  static QAction *addIconAction(QToolBar *bar, QObject *context, const QString &icon,
                                const QString &tooltip,
                                const std::function<void()> &slot) {
    if (!bar) return nullptr;
    auto *action = bar->addAction(QString());
    AuiIcon::applyIcon(action, icon);
    action->setText(tooltip);  // 溢出菜单与无障碍名称使用完整说明
    action->setToolTip(tooltip);
    QObject::connect(action, &QAction::triggered, context, slot);
    return action;
  }

  /// 创建短文字动作：保留文字，悬停显示完整说明
  static QAction *addTextAction(QToolBar *bar, QObject *context, const QString &text,
                                const QString &tooltip,
                                const std::function<void()> &slot) {
    if (!bar) return nullptr;
    auto *action = bar->addAction(text);
    action->setToolTip(tooltip);
    QObject::connect(action, &QAction::triggered, context, slot);
    return action;
  }

  /// 应用统一工具栏样式：图标尺寸、背景/分隔线与动作按钮悬停样式
  static void applyStyle(QToolBar *bar) {
    if (!bar) return;
    bar->setIconSize(QSize(kIconSize, kIconSize));
    bar->setStyleSheet(
        QStringLiteral("QToolBar { background: %1; border: none; spacing: 2px;"
                       " padding: 2px 4px; }"
                       "QToolBar::separator { background: %2; width: 1px; margin: 3px 4px; }")
            .arg(AuiStyle::background().name(), AuiStyle::borderColor().name()));
    for (QToolButton *button : bar->findChildren<QToolButton *>())
      AuiStyle::applyMenuButtonStyle(button);
  }

private:
  AuiToolBar() = delete;
};

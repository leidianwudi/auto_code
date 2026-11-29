/**
 * @file aui_tab_widget.cpp
 * @brief 项目通用标签页容器实现
 */

#include "aui_tab_widget.h"

#include "aui_code_tab_bar.h"
#include "aui_style.h"

AuiTabWidget::AuiTabWidget(QWidget *parent, int tabHeight, bool stylePane)
    : QTabWidget(parent), m_stylePane(stylePane) {
  auto *bar = new AuiCodeTabBar(this);
  bar->setShowCloseButton(false);
  bar->setTabHeight(tabHeight);
  setTabBar(bar);
  // 必须在 setTabBar 之后设置：QTabWidget::setDocumentMode 只作用于当前
  // tabBar，提前设置会被随后替换的标签栏丢掉，导致标签栏只占标签宽度、
  // 右侧空白露出内容区背景色。
  setDocumentMode(true);
  reloadStyle();
}

AuiTabWidget::AuiTabWidget(QWidget *parent, AuiCodeTabBar *bar, int tabHeight, bool stylePane)
    : QTabWidget(parent), m_stylePane(stylePane) {
  bar->setParent(this);
  bar->setTabHeight(tabHeight);
  setTabBar(bar);
  setDocumentMode(true);  // 同上：必须在 setTabBar 之后
  reloadStyle();
}

void AuiTabWidget::setPaneBorder(bool bordered) {
  if (m_paneBorder == bordered) return;
  m_paneBorder = bordered;
  reloadStyle();
}

void AuiTabWidget::reloadStyle() {
  if (!m_stylePane) return;
  if (m_paneBorder) {
    // 嵌套页签的卡片式内容区：1px 边框 + 圆角，与父页面区分
    setStyleSheet(
        QStringLiteral("QTabWidget::pane { border: 1px solid %1; border-radius: 4px;"
                       " background: %2; top: -1px; }")
            .arg(AuiStyle::borderColor().name(), AuiStyle::editorBackground().name()));
    return;
  }
  // 内容区与选中标签同色（editor.background），避免选中 tab 与内容区出现色差；
  // 同时去掉设计器/全局 QSS 可能继承来的 pane 边框。
  setStyleSheet(QStringLiteral("QTabWidget::pane { border: none; background: %1; }")
                    .arg(AuiStyle::editorBackground().name()));
}

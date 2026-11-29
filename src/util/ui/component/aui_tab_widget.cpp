/**
 * @file aui_tab_widget.cpp
 * @brief 项目通用标签页容器实现
 */

#include "aui_tab_widget.h"

#include "aui_code_tab_bar.h"
#include "aui_style.h"

AuiTabWidget::AuiTabWidget(QWidget *parent, int tabHeight, bool stylePane)
    : QTabWidget(parent), m_stylePane(stylePane) {
  setDocumentMode(true);
  auto *bar = new AuiCodeTabBar(this);
  bar->setShowCloseButton(false);
  bar->setTabHeight(tabHeight);
  setTabBar(bar);
  reloadStyle();
}

AuiTabWidget::AuiTabWidget(QWidget *parent, AuiCodeTabBar *bar, int tabHeight, bool stylePane)
    : QTabWidget(parent), m_stylePane(stylePane) {
  setDocumentMode(true);
  bar->setParent(this);
  bar->setTabHeight(tabHeight);
  setTabBar(bar);
  reloadStyle();
}

void AuiTabWidget::reloadStyle() {
  if (!m_stylePane) return;
  // 内容区与选中标签同色（editor.background），避免选中 tab 与内容区出现色差；
  // 同时去掉设计器/全局 QSS 可能继承来的 pane 边框。
  setStyleSheet(QStringLiteral("QTabWidget::pane { border: none; background: %1; }")
                    .arg(AuiStyle::editorBackground().name()));
}

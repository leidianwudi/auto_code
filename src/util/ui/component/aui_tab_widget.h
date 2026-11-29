/**
 * @file aui_tab_widget.h
 * @brief 项目通用标签页容器（VSCode 风格自绘标签栏）
 *
 * 统一项目内「内容区页签」的外观与交互：内部注入通用 AuiCodeTabBar
 * （与编辑器标签栏、字段设置面板同款自绘样式），内容区与选中标签同色、
 * 无边框。业务面板直接实例化本控件，不要再使用原生 QTabWidget + 局部 QSS。
 */

#pragma once

#include <QTabWidget>

class AuiCodeTabBar;

class AuiTabWidget : public QTabWidget {
  Q_OBJECT

public:
  /// @param tabHeight 标签高度（0 表示使用标签栏默认高度）
  /// @param stylePane 是否设置内容区无边框、与编辑器同色（已有完整布局的面板容器可关闭）
  explicit AuiTabWidget(QWidget *parent = nullptr, int tabHeight = 28, bool stylePane = true);

  /// 主题变化后重建内容区背景色（控件级样式表不会随窗口级 QSS 自动更新）
  void reloadStyle();

  /// 内容区是否绘制 1px 边框 + 圆角（嵌套页签需要与父页面区分时开启）
  void setPaneBorder(bool bordered);

protected:
  /// 供子类注入自定义标签栏（如编辑器 DraggableTabBar）；标签栏所有权归本控件。
  AuiTabWidget(QWidget *parent, AuiCodeTabBar *bar, int tabHeight, bool stylePane);

private:
  bool m_stylePane = true;
  bool m_paneBorder = false;
};

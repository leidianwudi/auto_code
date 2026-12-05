/**
 * @file aui_button.h
 * @brief UI 公共按钮工具类
 *
 * 提供预定义样式的按钮工厂方法，统一按钮外观和交互行为。
 */

#pragma once

#include <QHBoxLayout>
#include <QIcon>
#include <QPushButton>
#include <QString>

/// 对话框按钮行创建结果
struct DialogButtons {
  QPushButton *okBtn;      ///< "确定"按钮
  QPushButton *cancelBtn;  ///< "取消"按钮（可能为 nullptr）
  QHBoxLayout *layout;     ///< 已排好的水平布局（居中，可直接加入 contentLayout）
};

class AuiButton {
public:
  // ════════════════════════════════════════════════════════════
  //  通用按钮样式
  // ════════════════════════════════════════════════════════════

  /// 对按钮应用标题栏按钮通用样式
  static void applyCommonStyle(QPushButton *btn);

  /// 对按钮应用图标按钮通用样式（透明背景 + hover/pressed 半透明效果）
  static void applyIconButtonStyle(QPushButton *btn);

  /// 对话框按钮样式表（QPushButton 边框 + hover/pressed/disabled，供 dialogStyleSheet 组合）
  static QString dialogButtonStyleSheet();

  /// 对单个对话框按钮应用样式
  static void applyDialogButtonStyle(QPushButton *btn);

  /// 紧凑对话框按钮样式表（高频操作界面用，内边距和字号更小）
  static QString compactDialogButtonStyleSheet();

  /// 对单个对话框按钮应用紧凑样式（标记供主题刷新）
  static void applyCompactDialogButtonStyle(QPushButton *btn);

  // ════════════════════════════════════════════════════════════
  //  工厂方法
  // ════════════════════════════════════════════════════════════
  /// 创建「向右拆分」按钮
  static QPushButton *createSplitButton();

  /// 创建「可视化/代码切换」按钮（checkable，按下表示可视化模式）
  static QPushButton *createVisualToggleButton();

  /// 创建「最小化」按钮
  static QPushButton *createMinButton();

  /// 创建「最大化」按钮（初始为未最大化图标）
  static QPushButton *createMaxButton();

  /// 创建「关闭」按钮
  static QPushButton *createCloseButton();

  /// 创建「构建 / 生成」按钮（QPushButton，三角形图标）
  static QPushButton *createBuildButton(int size = 18);

  /// 创建「停止」按钮（QPushButton，方形停止图标）
  static QPushButton *createStopButton(int size = 18);

  /// 创建「调试」按钮（QPushButton，红色 bug 图标，用于启动/继续调试）
  static QPushButton *createDebugButton(int size = 18);

  /// 创建「调试单步」图标按钮（仅图标，无文字）
  /// @param kind 0=继续 1=单步执行 2=单步进入 3=单步跳出
  static QPushButton *createDebugStepButton(int kind);

  /// 创建「全部折叠」图标按钮（VSCode 风格，图标随主题变色）
  static QPushButton *createCollapseAllButton(int size = 18);

  /// 创建「保存」按钮（QPushButton，软盘图标）
  static QPushButton *createSaveButton(int size = 18);

  /// 创建「保存全部」按钮（QPushButton，软盘图标 + 全部标记）
  static QPushButton *createSaveAllButton(int size = 20);

  /// 创建「撤销」按钮（QPushButton，逆时针弯箭头图标）
  static QPushButton *createUndoButton(int size = 18);

  /// 创建「恢复」按钮（QPushButton，顺时针弯箭头图标，与撤销对称）
  static QPushButton *createRedoButton(int size = 18);

  /// 创建「帮助」小按钮（问号图标；鼠标悬停显示帮助提示，点击弹出帮助对话框）
  /// @param title  帮助对话框标题
  /// @param text   帮助内容（悬停 tooltip 与点击对话框共用，支持 \n 换行）
  /// @param parent 按钮父控件
  /// @param size   图标像素尺寸
  static QPushButton *createHelpButton(const QString &title, const QString &text,
                                       QWidget *parent = nullptr, int size = 16);

  /// 创建对话框按钮行（居中布局，确定 + 可选取消）
  /// @param parent  按钮的父控件
  /// @param showCancel  是否显示"取消"按钮
  /// @return 包含按钮指针和布局的结构体
  static DialogButtons createDialogButtons(QWidget *parent, bool showCancel = true);

  // ════════════════════════════════════════════════════════════
  //  图标更新
  // ════════════════════════════════════════════════════════════
  /// 更新最大化 / 还原按钮图标
  static void updateMaximizeIcon(QPushButton *btn, bool isMaximized);

  // ════════════════════════════════════════════════════════════
  /// 主题切换后重建窗口内按钮样式/图标（对话框标准按钮 + 标题栏控制按钮）
  static void refreshThemedButtons(QWidget *root);

private:
  AuiButton() = delete;
};
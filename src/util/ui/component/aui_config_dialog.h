/**
 * @file aui_config_dialog.h
 * @brief 配置对话框和字段表格的通用界面工具
 *
 * 三个配置对话框（ButtonConfigDialog / ColumnStyleDialog / QueryStyleDialog）的
 * 重复样板统一封装：
 * - 无边框框架搭建（标题栏 + 内容区 + 确定/取消按钮 + 窗口框架应用）
 * - QComboBox 按 userData 选中（findData + setCurrentIndex 样板）
 * - 数值可编辑下拉框构建与读取（Int/Float 的最小值/最大值）
 * - 表格行删除按钮（自动定位按钮所在行并删除）
 * - 表格单元格紧凑按钮样式
 */

#pragma once

#include <QAbstractItemView>
#include <QHash>
#include <QHeaderView>
#include <QMargins>
#include <QPair>
#include <QString>
#include <QVariant>
#include <functional>
#include <initializer_list>

class QComboBox;
class QDialog;
class QPushButton;
class QTableWidget;
class QTableWidgetItem;
class QVBoxLayout;
class AuiTreeCombo;
class QWidget;

/// 配置对话框框架信息（beginConfigDialog 创建，finishConfigDialog 完成后失效）
struct ConfigDialogFrame {
  QWidget *titleBar = nullptr;           ///< 自定义标题栏
  QWidget *contentWidget = nullptr;      ///< 内容区域（含 contentLayout）
  QVBoxLayout *contentLayout = nullptr;  ///< 内容区主布局（业务控件添加到这里）
};

/**
 * @brief 搭建配置对话框框架（第一步）：无边框 + 自定义标题栏 + 内容区布局
 *
 * 使用方式：
 *   auto frame = beginConfigDialog(this, QStringLiteral("标题"));
 *   // ... 向 frame.contentLayout 添加业务控件 ...
 *   finishConfigDialog(this, frame);  // 添加确定/取消按钮并应用窗口框架
 */
ConfigDialogFrame beginConfigDialog(QDialog *dialog, const QString &title,
                                    const QMargins &margins = QMargins(8, 8, 8, 8),
                                    int spacing = 6);

/**
 * @brief 完成配置对话框框架（第二步）：添加确定/取消按钮、应用窗口框架
 *
 * 确定 → QDialog::accept，取消 → QDialog::reject（AuiButton::createDialogButtons 统一样式）
 */
/// @brief 提交校验返回 false 时保持窗口与输入不变；空回调保持原有行为。
void finishConfigDialog(QDialog *dialog, const ConfigDialogFrame &frame,
                        const std::function<bool()> &submit = {});

/// QComboBox 按 userData 选中项；未找到时选中 fallback（默认 -1 表示不改变当前项）
void comboSelectData(QComboBox *combo, const QVariant &data, int fallback = -1);

/// 创建可编辑数值下拉框（预设值列表 + 当前值，未匹配预设时填入编辑框）
QComboBox *createNumericCombo(QWidget *parent, const QList<double> &presetValues, double current);

/// 读取可编辑数值下拉框的当前值（优先 userData，其次编辑框文本）
double numericComboValue(const QComboBox *combo, double fallback = 0);

/// 创建表格行删除按钮：点击时自动定位按钮所在行（按 column 匹配）并删除该行
QPushButton *makeTableDeleteButton(QTableWidget *table, int column, QWidget *parent = nullptr);

/// 创建紧凑小按钮（适合表格单元格内使用，主题色随 AuiStyle 变化）
QPushButton *makeCompactButton(const QString &text, QWidget *parent = nullptr);

/// 创建纯复选框单元格，统一勾选、选择和居中绘制语义。
QTableWidgetItem *makeConfigCheckItem(bool checked);

/// 配置表格单列定义（供 makeConfigTable 批量设置列头 / 列宽模式 / 固定宽度）
struct ConfigTableColumn {
  QString header;                                           ///< 列头文本
  QHeaderView::ResizeMode mode = QHeaderView::Interactive;  ///< 列宽模式
  int width = 0;  ///< 固定宽度（>0 时设置，并将模式视为 Interactive）
};

/**
 * @brief 创建统一风格的「字段配置表格」公共构建器
 *
 * 消除各配置对话框重复的表格样板（新建 + 列头 + 列宽 + 行号隐藏 + 行选择）：
 *   - 默认隐藏行号、按列规格设置列头 / resize 模式 / 固定宽度
 *   - 统一最小/最大高度与行选择行为（默认 SelectItems，保持 Qt 原生语义）
 *   - 纯复选框单元格（无文本有勾选态）的勾选框自动居中（绘制与点击命中）
 *   - 统一 Ctrl+C 复制：选中单元格按行列组织为 TSV 进剪贴板（只读条目
 *     保留 ItemIsSelectable 即可选中变色后复制，与可编辑单元格操作一致）
 * 特殊行为（事件过滤器、NoEditTriggers 等）由调用方在返回后自行设置。
 */
QTableWidget *makeConfigTable(
    const std::initializer_list<ConfigTableColumn> &columns, QWidget *parent = nullptr,
    int minHeight = 60, int maxHeight = 0,
    QAbstractItemView::SelectionBehavior selection = QAbstractItemView::SelectItems);

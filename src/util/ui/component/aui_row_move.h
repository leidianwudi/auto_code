/**
 * @file aui_row_move.h
 * @brief 行上移/下移按钮组与通用行搬运
 *
 * 配置表格普遍需要「↑ 上移 / ↓ 下移」：按钮创建、当前行判定、越界检查、
 * 成功后选中目标行、广播变更这套流程原先在各编辑器/对话框里重复了十余处。
 * 本组件把按钮与流程收敛为一份实现，调用方只需提供"交换两行数据"的动作。
 */

#pragma once

#include <QWidget>
#include <functional>

class QPushButton;
class QTableWidget;

namespace AuiRowMove {

/// @brief 计算当前行的移动目标行；无选中、越界或表格为空时返回 -1。
/// @param table 目标表格
/// @param delta -1 上移 / +1 下移
int targetRow(const QTableWidget *table, int delta);

/// @brief 通用两行交换：所有列的条目整条搬运（块信号），cellWidget 只交换文本。
/// cellWidget 固定在行位置，直接换指针会因 setCellWidget 销毁旧控件而悬垂，
/// 因此可编辑下拉列改为交换当前文本（程序性赋值不触发用户信号）。
/// @return 是否交换成功（非法行号或同一行返回 false）
bool swapTableRows(QTableWidget *table, int from, int to);

}  // namespace AuiRowMove

/// @brief 紧凑样式的「↑ 上移 / ↓ 下移」按钮组，绑定表格后自动完成整套移动流程。
class AuiRowMoveButtons : public QWidget {
public:
  explicit AuiRowMoveButtons(QWidget *parent = nullptr);

  QPushButton *upButton() const { return m_up; }
  QPushButton *downButton() const { return m_down; }

  /// @brief 绑定目标表格与数据交换动作。
  /// @param table        目标表格（取当前行，成功后选中目标行）
  /// @param swap         交换 from/to 两行底层数据的动作（条目/模型/派生控件同步），
  ///                     返回是否成功；仅在目标行合法时被调用
  /// @param afterMove    移动成功后的回调（如 emit configChanged），可为空
  /// @param selectColumn 成功后的落点列：<0 选中整行，>=0 选中该列的单元格
  void bind(QTableWidget *table, std::function<bool(int from, int to)> swap,
            std::function<void()> afterMove = {}, int selectColumn = -1);

private:
  /// @brief 执行一次移动：取当前行 → 求目标 → 交换 → 选中 → 回调。
  void move(int delta);

  QPushButton *m_up = nullptr;
  QPushButton *m_down = nullptr;
  QTableWidget *m_table = nullptr;
  std::function<bool(int, int)> m_swap;
  std::function<void()> m_afterMove;
  int m_selectColumn = -1;
};

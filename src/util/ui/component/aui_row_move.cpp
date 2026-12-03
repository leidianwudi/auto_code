#include "aui_row_move.h"

#include <QHBoxLayout>
#include <QPushButton>
#include <QTableWidget>

#include "aui_cell_edit_combo.h"
#include "aui_config_dialog.h"
#include "src/util/common/code_constants.h"

namespace AuiRowMove {

int targetRow(const QTableWidget *table, int delta) {
  if (!table) return -1;
  const int row = table->currentRow();
  if (row < 0) return -1;
  const int target = row + delta;
  if (target < 0 || target >= table->rowCount()) return -1;
  return target;
}

bool swapTableRows(QTableWidget *table, int from, int to) {
  if (!table || from < 0 || to < 0 || from >= table->rowCount() || to >= table->rowCount() ||
      from == to)
    return false;
  // 全程块信号：逐列搬运会触发 itemChanged，由调用方在成功后显式广播一次
  table->blockSignals(true);
  for (int c = 0; c < table->columnCount(); ++c) {
    // 普通条目整条交换（widget 列取到 nullptr，setItem(nullptr) 等价清位）
    QTableWidgetItem *a = table->takeItem(from, c);
    QTableWidgetItem *b = table->takeItem(to, c);
    table->setItem(from, c, b);
    table->setItem(to, c, a);
    auto *wa = dynamic_cast<AuiCellEditCombo *>(table->cellWidget(from, c));
    auto *wb = dynamic_cast<AuiCellEditCombo *>(table->cellWidget(to, c));
    if (!wa || !wb) continue;
    const QString text = wa->text();
    wa->setText(wb->text());
    wb->setText(text);
  }
  table->blockSignals(false);
  return true;
}

}  // namespace AuiRowMove

AuiRowMoveButtons::AuiRowMoveButtons(QWidget *parent) : QWidget(parent) {
  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(2);
  m_up = makeCompactButton(QString::fromUtf8(CodeConstants::UiText::kMoveUp), this);
  m_down = makeCompactButton(QString::fromUtf8(CodeConstants::UiText::kMoveDown), this);
  layout->addWidget(m_up);
  layout->addWidget(m_down);
  connect(m_up, &QPushButton::clicked, this, [this] { move(-1); });
  connect(m_down, &QPushButton::clicked, this, [this] { move(1); });
}

void AuiRowMoveButtons::bind(QTableWidget *table, std::function<bool(int, int)> swap,
                             std::function<void()> afterMove, int selectColumn) {
  m_table = table;
  m_swap = std::move(swap);
  m_afterMove = std::move(afterMove);
  m_selectColumn = selectColumn;
}

void AuiRowMoveButtons::move(int delta) {
  if (!m_table || !m_swap) return;
  const int from = m_table->currentRow();
  const int target = AuiRowMove::targetRow(m_table, delta);
  if (from < 0 || target < 0) return;
  if (!m_swap(from, target)) return;
  if (m_selectColumn < 0)
    m_table->selectRow(target);
  else
    m_table->setCurrentCell(target, m_selectColumn);
  if (m_afterMove) m_afterMove();
}

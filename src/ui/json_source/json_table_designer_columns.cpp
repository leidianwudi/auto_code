/**
 * @file json_table_designer_columns.cpp
 * @brief JsonTableDesigner 字段表格填充 / 收集 / 行操作实现
 */

#include "json_table_designer.h"
#include "admin_page_widget.h"
#include <algorithm>
#include <QRegularExpression>

#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrent>

#include "table_database_service.h"
#include "table_import_dialog.h"
#include "table_schema_service.h"

using namespace TableSchema;

#include <QAbstractItemView>
#include <QAction>
#include <QBrush>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDialog>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QHelpEvent>
#include <QIcon>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPixmap>
#include <QPushButton>
#include <QSet>
#include <QSplitter>
#include <QStyleOptionHeader>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWidget>

#include "src/engine/ac_language.h"
#include "json_source_finder.h"
#include "src/ui/json_global_enum/json_global_enum_model.h"
#include "src/ui/json_vue/button_config_dialog.h"
#include "src/ui/json_vue/json_vue_model.h"
#include "src/util/common/code_constants.h"
#include "src/util/ui/component/aui_button.h"
#include "src/util/ui/component/aui_cell_edit_combo.h"
#include "src/util/ui/component/aui_cell_read_box.h"
#include "src/util/ui/component/aui_combo_box.h"
#include "src/util/ui/component/aui_config_dialog.h"
#include "src/util/ui/component/aui_icon.h"
#include "src/util/ui/component/aui_input_dialog.h"
#include "src/util/ui/component/aui_message_box.h"
#include "src/util/ui/component/aui_row_move.h"
#include "src/util/ui/component/aui_splitter.h"
#include "src/util/ui/component/aui_style.h"
#include "src/util/ui/component/aui_tab_widget.h"
#include "view_field_config_dialog.h"

#include "json_table_designer_internal.h"

using namespace JsonTableDesignerDetail;

// ════════════════════════════════════════════════════════════
//  字段表格填充 / 收集 / 行操作
// ════════════════════════════════════════════════════════════

void JsonTableDesigner::fillColumns(const QVector<JsonTableColumn> &cols) {
  m_colsTable->setRowCount(0);
  for (const auto &c : cols) appendColumnRow(c);
}

void JsonTableDesigner::appendColumnRow(const JsonTableColumn &c) {
  const int row = m_colsTable->rowCount();
  m_colsTable->insertRow(row);
  auto *nameItem = new QTableWidgetItem(c.name);
  // 物理字段行携带完整元数据，改名和移动后仍保留非数据库显示配置。
  nameItem->setData(Qt::UserRole, c.toJsonObject());
  m_colsTable->setItem(row, ColColName, nameItem);
  // 类型列文本由常驻下拉显示，条目只占位（避免条目文字与下拉文字叠成重影）
  m_colsTable->setItem(row, ColColType, new QTableWidgetItem);
  bindColTypeCombo(row, c.mysqlType);
  m_colsTable->setItem(row, ColColUnsigned, makeConfigCheckItem(c.isUnsigned));
  m_colsTable->setItem(row, ColColNullable, makeConfigCheckItem(c.nullable));
  m_colsTable->setItem(row, ColColPrimary, makeConfigCheckItem(c.isPrimary));
  m_colsTable->setItem(row, ColColAutoInc, makeConfigCheckItem(c.isAutoInc));
  m_colsTable->setItem(row, ColColDefault, new QTableWidgetItem(c.defaultValue));
  m_colsTable->setItem(row, ColColComment, new QTableWidgetItem(c.comment));
}

/// @brief 为字段表格某行绑定 MySQL 类型列的常驻输入框 + ▾ 下拉
void JsonTableDesigner::bindColTypeCombo(int row, const QString &type) {
  auto *cell = new AuiCellEditCombo(m_colsTable, ColColType, colTypePresets(), m_colsTable);
  cell->setText(type.isEmpty() ? QStringLiteral("bigint") : type);  // 与收集时兜底一致
  // 值变化统一上报：点候选走 valueCommitted（值变化才触发）；手输走 textEdited。
  // cellWidget 在构造之后才创建，connectChangeSignals 的 findChildren 覆盖不到，
  // 必须在此接线
  cell->valueCommitted = [this] {
    if (!m_loading) emit configChanged();
  };
  connect(cell->lineEdit(), &QLineEdit::textEdited, this, [this](const QString &) {
    if (!m_loading) emit configChanged();
  });
  m_colsTable->setCellWidget(row, ColColType, cell);
}

QString JsonTableDesigner::cellText(int row, int col) const {
  // 类型列是常驻编辑控件（AuiCellEditCombo：输入框 + ▾ 下拉），文本以控件为准
  // （AuiCellEditCombo 无 Q_OBJECT，不能用 qobject_cast，走 dynamic_cast）
  if (auto *cell = dynamic_cast<AuiCellEditCombo *>(m_colsTable->cellWidget(row, col)))
    return cell->text().trimmed();
  const QTableWidgetItem *it = m_colsTable->item(row, col);
  return it ? it->text().trimmed() : QString();
}

bool JsonTableDesigner::cellChecked(int row, int col) const {
  const QTableWidgetItem *it = m_colsTable->item(row, col);
  return it && it->checkState() == Qt::Checked;
}

JsonTableColumn JsonTableDesigner::columnFromRow(int row) const {
  JsonTableColumn c;
  if (const auto *nameItem = m_colsTable->item(row, ColColName))
    c = JsonTableColumn::fromJsonObject(nameItem->data(Qt::UserRole).toJsonObject());
  c.name = cellText(row, ColColName);
  c.mysqlType = cellText(row, ColColType);
  if (c.mysqlType.isEmpty()) c.mysqlType = QStringLiteral("bigint");
  c.isUnsigned = cellChecked(row, ColColUnsigned);
  c.nullable = cellChecked(row, ColColNullable);
  c.isPrimary = cellChecked(row, ColColPrimary);
  c.isAutoInc = cellChecked(row, ColColAutoInc);
  c.defaultValue = cellText(row, ColColDefault);
  c.comment = cellText(row, ColColComment);
  return c;
}

QVector<JsonTableColumn> JsonTableDesigner::collectColumns() const {
  QVector<JsonTableColumn> out;
  for (int r = 0; r < m_colsTable->rowCount(); ++r) {
    JsonTableColumn c = columnFromRow(r);
    if (c.name.isEmpty()) continue;  // 跳过未填列名的行
    out.append(c);
  }
  return out;
}

void JsonTableDesigner::addColumn() {
  appendColumnRow(JsonTableColumn());  // 模型缺省：bigint / list=true / form=input
  const int row = m_colsTable->rowCount() - 1;
  m_colsTable->setCurrentCell(row, ColColName);
  m_colsTable->editItem(m_colsTable->item(row, ColColName));  // 直接进入列名编辑
}

void JsonTableDesigner::deleteColumn() {
  const int row = m_colsTable->currentRow();
  if (row < 0) return;
  const QString name = cellText(row, ColColName);
  if (name.isEmpty()) {
    m_colsTable->removeRow(row);
    refreshColumnCandidates();
    return;
  }

  // 在模型副本上删除并清理引用；用户取消时界面不受影响
  JsonTableTable table = collectTable();
  for (int i = 0; i < table.columns.size(); ++i) {
    if (table.columns[i].name.compare(name, Qt::CaseInsensitive) == 0) {
      table.columns.removeAt(i);
      break;
    }
  }
  const RefCleanupStats cleanup = cleanRemovedColumnRefs(&table, QStringList() << name);
  if (!cleanup.details.isEmpty()) {
    const QString message =
        QStringLiteral("删除列「%1」将同时清理以下前端引用：\n\n%2\n\n是否继续？")
            .arg(name, cleanup.details.join(QStringLiteral("\n")));
    if (!AuiMessageBox::confirm(this, QStringLiteral("删除列并清理引用"), message)) return;
  }

  load(table, m_config, m_filePath);
  emit configChanged();
  updateValidateStatus();
}

bool JsonTableDesigner::swapColumns(int from, int to) {
  if (from == to || from < 0 || to < 0 || from >= m_colsTable->rowCount() ||
      to >= m_colsTable->rowCount())
    return false;
  // 整行搬运：先摘下条目，删行后按目标位置插回（复选框状态随条目保留）
  // 类型列的常驻下拉随 removeRow 销毁，搬完按保存的文本重新绑定
  const QString typeText = cellText(from, ColColType);
  QVector<QTableWidgetItem *> items(ColColCount);
  for (int c = 0; c < ColColCount; ++c) items[c] = m_colsTable->takeItem(from, c);
  m_colsTable->removeRow(from);
  m_colsTable->insertRow(to);
  for (int c = 0; c < ColColCount; ++c) m_colsTable->setItem(to, c, items[c]);
  bindColTypeCombo(to, typeText);
  refreshColumnCandidates();  // 行搬运不触发 itemChanged，显式刷新候选
  return true;
}


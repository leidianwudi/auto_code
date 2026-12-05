/**
 * @file json_table_designer_joins.cpp
 * @brief JsonTableDesigner 索引表格与联表查询声明实现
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
//  索引表格
// ════════════════════════════════════════════════════════════

void JsonTableDesigner::fillIndexes(const QVector<JsonTableIndex> &indexes) {
  fillIndexTable(m_indexTable, indexes);
}

void JsonTableDesigner::appendIndexRow() { appendIndexRowTo(m_indexTable); }

QVector<JsonTableIndex> JsonTableDesigner::collectIndexes() const {
  return collectIndexesFrom(m_indexTable);
}

/// 用索引定义全量重建指定索引表格（主表索引 / 翻译表额外索引共用）
void JsonTableDesigner::fillIndexTable(QTableWidget *table, const QVector<JsonTableIndex> &indexes) {
  table->setRowCount(0);
  for (const auto &ix : indexes) {
    const int row = table->rowCount();
    table->insertRow(row);
    table->setItem(row, IndexColName, new QTableWidgetItem(ix.name));
    table->setItem(row, IndexColCols, new QTableWidgetItem(ix.cols.join(QStringLiteral(","))));
    // 类型：常驻只读下拉（普通/唯一/全文）；文字可选中复制，点箭头切换
    auto *typeCombo =
        new AuiCellEditCombo(table, IndexColType, indexTypePresets(), table, true);
    typeCombo->setText(indexTypeDisplay(ix));
    typeCombo->valueCommitted = [this] {
      if (!m_loading) emit configChanged();
    };
    table->setCellWidget(row, IndexColType, typeCombo);
    auto *parserItem = new QTableWidgetItem(ix.parser);
    parserItem->setToolTip(QStringLiteral("全文索引解析器，如 ngram（留空 = 数据库默认；仅全文索引有效）"));
    table->setItem(row, IndexColParser, parserItem);
  }
}

/// 追加一行空索引（主表索引 / 翻译表额外索引共用）
void JsonTableDesigner::appendIndexRowTo(QTableWidget *table) {
  const int row = table->rowCount();
  table->insertRow(row);
  table->setItem(row, IndexColName, new QTableWidgetItem(QString()));
  table->setItem(row, IndexColCols, new QTableWidgetItem(QString()));
  auto *typeCombo =
      new AuiCellEditCombo(table, IndexColType, indexTypePresets(), table, true);
  typeCombo->setText(QStringLiteral("普通"));
  typeCombo->valueCommitted = [this] {
    if (!m_loading) emit configChanged();
  };
  table->setCellWidget(row, IndexColType, typeCombo);
  auto *parserItem = new QTableWidgetItem(QString());
  parserItem->setToolTip(QStringLiteral("全文索引解析器，如 ngram（留空 = 数据库默认；仅全文索引有效）"));
  table->setItem(row, IndexColParser, parserItem);
  table->setCurrentCell(row, IndexColName);
}

/// 从指定索引表格收集索引定义（跳过索引名为空的行；非全文不保留解析器）
QVector<JsonTableIndex> JsonTableDesigner::collectIndexesFrom(const QTableWidget *table) const {
  QVector<JsonTableIndex> out;
  for (int r = 0; r < table->rowCount(); ++r) {
    JsonTableIndex ix;
    ix.name = cellOf(table, r, IndexColName);
    if (ix.name.isEmpty()) continue;  // 跳过未填索引名的行
    const QString colsStr = cellOf(table, r, IndexColCols);
    for (const QString &c : colsStr.split(QLatin1Char(','))) {
      const QString col = c.trimmed();
      if (!col.isEmpty()) ix.cols.append(col);
    }
    const auto *typeCombo =
        dynamic_cast<const AuiCellEditCombo *>(table->cellWidget(r, IndexColType));
    const QString typeText = typeCombo ? typeCombo->text().trimmed() : QString();
    if (typeText == QStringLiteral("全文")) {
      ix.type = QStringLiteral("fulltext");
      ix.unique = false;
    } else if (typeText == QStringLiteral("唯一")) {
      ix.unique = true;
    }
    if (ix.isFulltext()) ix.parser = cellOf(table, r, IndexColParser);
    out.append(ix);
  }
  return out;
}

// ════════════════════════════════════════════════════════════
//  联表查询声明（joinTables 新格式）/ 列表读模型（selCols）
// ════════════════════════════════════════════════════════════

void JsonTableDesigner::fillJoins(const QVector<JsonTableJoinSpec> &joins) {
  // 编辑态整体重建（主从联动数据侧）
  m_joinDrafts = joins;
  m_joinTable->setRowCount(0);
  for (const auto &j : joins) appendJoinRow();
  // 逐行回填（appendJoinRow 建的是空行；三列均为 AuiCellEditCombo 常驻控件）
  for (int r = 0; r < joins.size() && r < m_joinTable->rowCount(); ++r) {
    const JsonTableJoinSpec &j = joins[r];
    if (auto *c = dynamic_cast<AuiCellEditCombo *>(m_joinTable->cellWidget(r, JoinColTable)))
      c->setText(j.table);
    auto *typeCombo = dynamic_cast<AuiCellEditCombo *>(m_joinTable->cellWidget(r, JoinColType));
    if (typeCombo)
      typeCombo->setText(j.type == QStringLiteral("INNER") ? QStringLiteral("INNER")
                                                           : QStringLiteral("LEFT"));
    if (j.on.size() == 2) {
      if (auto *c = dynamic_cast<AuiCellEditCombo *>(m_joinTable->cellWidget(r, JoinColOnMain)))
        c->setText(j.on.at(0));
      if (auto *c = dynamic_cast<AuiCellEditCombo *>(m_joinTable->cellWidget(r, JoinColOnJoin)))
        c->setText(j.on.at(1));
    }
  }
  // 候选刷新（联表表=项目表名；主表列=本表列名；联表列=各行目标表列名）
  refreshJoinCandidates();
  // 选中首行并回填其输出字段（无声明时字段表格清空）
  if (m_joinTable->rowCount() > 0) {
    m_joinTable->selectRow(0);
    m_joinCurRow = 0;
    fillJoinCols(0);
  } else {
    m_joinCurRow = -1;
    m_joinColTable->setRowCount(0);
  }
}

void JsonTableDesigner::appendJoinRow() {
  // 仅建表格行（m_joinDrafts 由调用方管理：addJoinBtn 先 append，fillJoins 整体重建）
  const int row = m_joinTable->rowCount();
  m_joinTable->insertRow(row);
  // 联表表 / 主表列 / 联表列：可编辑常驻下拉（候选由 refreshJoinCandidates 刷新；
  // 与类型列同一控件族——单击整格选中变色、双击进编辑态可输入/拖选复制、
  // 点箭头展开候选；旧 item+委托在双击编辑器下会重影且无法选中复制）
  auto makeEditableCombo = [this, row](int col) {
    auto *c = new AuiCellEditCombo(m_joinTable, col, QStringList(), this);
    c->valueCommitted = [this] {
      if (!m_loading) emit configChanged();
    };
    connect(c->lineEdit(), &QLineEdit::textEdited, this, [this](const QString &) {
      if (!m_loading) emit configChanged();
    });
    m_joinTable->setCellWidget(row, col, c);
    return c;
  };
  auto *tableCombo = makeEditableCombo(JoinColTable);
  // 联表表变化 → 同步该行「联表列」候选（目标表列名随表切换）
  auto refreshTarget = [this, row] {
    if (!m_loading) refreshJoinRowCandidates(row);
  };
  tableCombo->valueCommitted = [this, refreshTarget] {
    refreshTarget();
    if (!m_loading) emit configChanged();
  };
  connect(tableCombo->lineEdit(), &QLineEdit::textEdited, this,
          [this, refreshTarget](const QString &) {
            refreshTarget();
            if (!m_loading) emit configChanged();
          });
  // JOIN 类型：常驻只读下拉（文字可拖选/双击全选/Ctrl+C 复制，点箭头展开候选）
  auto *typeCombo = new AuiCellEditCombo(m_joinTable, JoinColType,
                                         {QStringLiteral("LEFT"), QStringLiteral("INNER")}, this,
                                         true);
  typeCombo->setText(QStringLiteral("LEFT"));
  typeCombo->valueCommitted = [this] {
    if (!m_loading) emit configChanged();
  };
  m_joinTable->setCellWidget(row, JoinColType, typeCombo);
  makeEditableCombo(JoinColOnMain);
  makeEditableCombo(JoinColOnJoin);
  m_joinTable->setCurrentCell(row, JoinColTable);
}

void JsonTableDesigner::refreshJoinCandidates() {
  // 候选来源：联表表=项目内表名（跨文件，按当前文件目录搜索）；主表列=本表列名；
  // 联表列=该行目标表列名
  const QString searchDir = m_filePath.isEmpty() ? QStringLiteral(PROJECT_SOURCE_DIR)
                                                 : QFileInfo(m_filePath).absolutePath();
  QStringList tableNames;
  for (const auto &t : listProjectTables(searchDir)) {
    if (!t.tableName.isEmpty()) tableNames.append(t.tableName);
  }
  QStringList mainCols;
  // 主表列候选取字段表格实时列名（含新增未保存的列）
  for (int r = 0; r < m_colsTable->rowCount(); ++r) {
    const QString n = cellText(r, ColColName);
    if (!n.isEmpty()) mainCols.append(n);
  }
  if (mainCols.isEmpty()) {
    for (const auto &c : m_table.columns) {
      if (!c.name.isEmpty()) mainCols.append(c.name);
    }
  }
  for (int r = 0; r < m_joinTable->rowCount(); ++r) {
    if (auto *c = dynamic_cast<AuiCellEditCombo *>(m_joinTable->cellWidget(r, JoinColTable)))
      c->setPresets(tableNames);
    if (auto *c = dynamic_cast<AuiCellEditCombo *>(m_joinTable->cellWidget(r, JoinColOnMain)))
      c->setPresets(mainCols);
    refreshJoinRowCandidates(r);
  }
}

void JsonTableDesigner::refreshJoinRowCandidates(int row) {
  if (row < 0 || row >= m_joinTable->rowCount()) return;
  auto *joinCol = dynamic_cast<AuiCellEditCombo *>(m_joinTable->cellWidget(row, JoinColOnJoin));
  if (!joinCol) return;
  QString target = cellWidgetText(m_joinTable, row, JoinColTable);
  if (target.isEmpty()) target = cellOf(m_joinTable, row, JoinColTable);
  joinCol->setPresets(joinTargetCandidates(target));
}

QVector<JsonTableJoinSpec> JsonTableDesigner::collectJoins() const {
  // 当前选中行的输出字段表格内容先入 draft（未切行前用户可能刚编辑）
  if (m_joinTable->currentRow() >= 0 && m_joinTable->currentRow() < m_joinDrafts.size())
    syncJoinColsToDraft(m_joinTable->currentRow());
  QVector<JsonTableJoinSpec> out;
  for (int r = 0; r < m_joinTable->rowCount() && r < m_joinDrafts.size(); ++r) {
    JsonTableJoinSpec j = m_joinDrafts.at(r);  // cols（含 label）来自编辑态
    // 表名/ON 两列均为常驻可编辑下拉控件，从控件读值
    j.table = cellWidgetText(m_joinTable, r, JoinColTable);
    auto *typeCombo = dynamic_cast<AuiCellEditCombo *>(m_joinTable->cellWidget(r, JoinColType));
    j.type = typeCombo ? typeCombo->text().trimmed() : QStringLiteral("LEFT");
    if (j.type.isEmpty()) j.type = QStringLiteral("LEFT");
    j.on = {cellWidgetText(m_joinTable, r, JoinColOnMain),
            cellWidgetText(m_joinTable, r, JoinColOnJoin)};
    // 全空行（表/ON/输出列均未填）跳过
    if (j.table.isEmpty() && j.on.value(0).isEmpty() && j.on.value(1).isEmpty() &&
        j.cols.isEmpty()) {
      continue;
    }
    out.append(j);
  }
  return out;
}

void JsonTableDesigner::syncJoinColsToDraft(int row) const {
  if (row < 0 || row >= m_joinDrafts.size()) return;
  m_joinDrafts[row].cols = collectJoinCols();
}

void JsonTableDesigner::fillJoinCols(int row) {
  if (row < 0 || row >= m_joinDrafts.size()) return;
  // 字段名下拉候选 = 被联表列名（目标表名从联表表控件读，缺省回退 draft）
  QString target = cellWidgetText(m_joinTable, row, JoinColTable);
  if (target.isEmpty()) target = m_joinDrafts.at(row).table;
  const QStringList candidates = joinTargetCandidates(target);
  // 重建全程置重建标记：connectChangeSignals 的接线挂在 model 层
  //（dataChanged/rowsRemoved/rowsInserted），表格自身 blockSignals 挡不住；
  // 不挡的话 setRowCount(0) 会同步触发 onChange → updateValidateStatus →
  // collectTable → collectJoins → syncJoinColsToDraft，把此刻的空表格内容写进
  // m_joinDrafts[row].cols，随后重建循环读到空列表 → 输出字段内容丢失
  m_joinColRebuilding = true;
  m_joinColTable->setRowCount(0);
  for (const auto &c : m_joinDrafts.at(row).cols) {
    appendJoinColRow(c.col, c.alias, c.label);
  }
  // 逐行绑定下拉候选（appendJoinColRow 用的是空候选，此处按目标表补）
  for (int r = 0; r < m_joinColTable->rowCount(); ++r) {
    if (auto *combo = dynamic_cast<AuiCellEditCombo *>(m_joinColTable->cellWidget(r, JColCol)))
      combo->setPresets(candidates);
    // 记录当前生效别名（列名变化/显式别名编辑时据此迁移字段呈现 ref）
    if (auto *aliasItem = m_joinColTable->item(r, JColAlias)) {
      const auto &draftCols = m_joinDrafts.at(row).cols;
      if (r < draftCols.size())
        aliasItem->setData(Qt::UserRole, joinOutputAlias(target, draftCols.at(r)));
    }
  }
  m_joinColRebuilding = false;
}

QStringList JsonTableDesigner::joinTargetCandidates(const QString &table) const {
  QStringList candidates;
  if (table.isEmpty()) return candidates;
  for (const auto &t : m_config.tables) {
    if (t.tableName == table) {
      for (const auto &c : t.columns) {
        if (!c.name.isEmpty()) candidates.append(c.name);
      }
      break;
    }
  }
  return candidates;
}

void JsonTableDesigner::appendJoinColRow(const QString &col, const QString &alias,
                                         const QString &label) {
  const int row = m_joinColTable->rowCount();
  m_joinColTable->insertRow(row);
  // 字段：常驻可编辑下拉（候选由 fillJoinCols 按被联表补齐；可自由输入）
  m_joinColTable->setItem(row, JColCol, new QTableWidgetItem);
  // 输出别名：普通文本条目（空 = 表名_列名；冲突时显式填写唯一别名）
  auto *aliasItem = new QTableWidgetItem(alias);
  aliasItem->setToolTip(QStringLiteral("空 = 表名_列名；与主表列名冲突时在此指定唯一别名"));
  m_joinColTable->setItem(row, JColAlias, aliasItem);
  auto *colCombo = new AuiCellEditCombo(m_joinColTable, JColCol, QStringList(), this);
  colCombo->setText(col);
  colCombo->valueCommitted = [this, colCombo, aliasItem] {
    if (!m_loading) {
      // 别名为空 = 跟随默认别名：列名变化时同步旧别名记录，供后续迁移使用
      if (aliasItem->text().trimmed().isEmpty()) {
        const int jr = m_joinTable->currentRow();
        const QString t = (jr >= 0 && jr < m_joinDrafts.size())
                              ? m_joinDrafts.at(jr).table.trimmed()
                              : QString();
        aliasItem->setData(Qt::UserRole, t + QLatin1Char('_') + colCombo->text().trimmed());
      }
      emit configChanged();
    }
  };
  connect(colCombo->lineEdit(), &QLineEdit::textEdited, this, [this](const QString &) {
    if (!m_loading) emit configChanged();
  });
  m_joinColTable->setCellWidget(row, JColCol, colCombo);
  // 显示标题：普通文本条目（空 = 回退目标列注释/列名）
  m_joinColTable->setItem(row, JColLabel, new QTableWidgetItem(label));
}

QVector<JsonTableJoinCol> JsonTableDesigner::collectJoinCols() const {
  QVector<JsonTableJoinCol> out;
  for (int r = 0; r < m_joinColTable->rowCount(); ++r) {
    auto *colCombo = dynamic_cast<AuiCellEditCombo *>(m_joinColTable->cellWidget(r, JColCol));
    const QString col = colCombo ? colCombo->text().trimmed() : QString();
    if (col.isEmpty()) continue;  // 跳过字段名为空的行
    JsonTableJoinCol c;
    c.col = col;
    c.alias = cellOf(m_joinColTable, r, JColAlias).trimmed();
    c.label = cellOf(m_joinColTable, r, JColLabel);
    // filter 恒空（只输出）：联表列的查询能力统一由字段呈现页的查询模式
    //（selColsEq/Like 别名通道）驱动，避免双通道重复生成查询条件
    out.append(c);
  }
  return out;
}


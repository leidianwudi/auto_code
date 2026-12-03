/**
 * @file json_vue_editor_columns.cpp
 * @brief JsonVueEditor 的列 / 查询字段列表操作实现
 *
 * 从 json_vue_editor.cpp 拆分：onAddColumn / onRemoveColumn /
 * onAddQueryField / onRemoveQueryField / columnDataNames / refreshQueryFieldDataNames。
 * 行上移/下移已统一由 AuiRowMoveButtons 调度。
 */

#include <QCheckBox>
#include <QComboBox>
#include <QPoint>
#include <QPushButton>
#include <QTableWidgetItem>

#include "json_vue_editor.h"

#include "src/util/common/code_constants.h"
#include "src/util/ui/component/aui_check_box.h"
#include "src/util/ui/component/aui_cell_edit_combo.h"
#include "json_vue_editor_helpers.h"
#include "src/util/ui/component/aui_message_box.h"

// ════════════════════════════════════════════════════════════
//  列配置操作
// ════════════════════════════════════════════════════════════

void JsonVueEditor::onAddColumn() {
  int row = m_columnTable->rowCount();
  m_columnTable->insertRow(row);

  m_columnTable->setItem(row, ColDataName, new QTableWidgetItem());

  auto *qVis = new AuiCenterCheckBox;
  qVis->setChecked(true);
  m_columnTable->setCellWidget(row, ColQueryVisible, qVis);
  connectCellWidgetSignals(qVis);

  m_columnTable->setItem(row, ColTitle, new QTableWidgetItem());

  auto *eVis = new AuiCenterCheckBox;
  eVis->setChecked(true);
  m_columnTable->setCellWidget(row, ColEditVisible, eVis);
  connectCellWidgetSignals(eVis);

  // 配置按钮（⚙ + 摘要文本，含取值域/显示类型/编辑样式/通用配置）
  ColumnConfig emptyCol;
  auto *configBtn = new QPushButton(columnConfigSummary(emptyCol), this);
  storeColumnConfig(configBtn, emptyCol);
  m_columnTable->setCellWidget(row, ColConfig, configBtn);
  configBtn->installEventFilter(this);  // 双击打开样式配置
  // 右键菜单：复制配置 / 粘贴配置
  configBtn->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(configBtn, &QPushButton::customContextMenuRequested, this,
          [this, configBtn](const QPoint &pos) {
            for (int r = 0; r < m_columnTable->rowCount(); ++r) {
              if (m_columnTable->cellWidget(r, ColConfig) == configBtn) {
                showColumnConfigMenu(r, configBtn->mapToGlobal(pos));
                break;
              }
            }
          });

  emit configChanged();
}

void JsonVueEditor::onRemoveColumn() {
  int row = m_columnTable->currentRow();
  if (row < 0) return;
  if (!AuiMessageBox::confirm(this, QString::fromUtf8(CodeConstants::UiText::kConfirmDelete),
                              QStringLiteral("确定要删除当前列配置吗？"))) {
    return;
  }
  m_columnTable->removeRow(row);
  refreshQueryFieldDataNames();
  emit configChanged();
}

// ════════════════════════════════════════════════════════════
//  查询字段操作
// ════════════════════════════════════════════════════════════

void JsonVueEditor::onAddQueryField() {
  int row = m_queryTable->rowCount();
  m_queryTable->insertRow(row);

  m_queryTable->setItem(row, QColDisplayName, new QTableWidgetItem());

  auto *dataCell = new AuiCellEditCombo(m_queryTable, QColDataName, columnDataNames(),
                                        m_queryTable, true);
  m_queryTable->setCellWidget(row, QColDataName, dataCell);
  connectCellWidgetSignals(dataCell);

  auto *styleCell = new AuiCellEditCombo(
      m_queryTable, QColInputStyle,
      {QString::fromLatin1(JsonVueStyle::kText), QString::fromLatin1(JsonVueStyle::kDate),
       QString::fromLatin1(JsonVueStyle::kSelect)},
      m_queryTable, true);
  m_queryTable->setCellWidget(row, QColInputStyle, styleCell);
  connectCellWidgetSignals(styleCell);
  // 输入样式变化时同步刷新该行配置按钮摘要（摘要依赖 inputStyle 分支）
  styleCell->valueCommitted = [this, styleCell]() {
    refreshQueryRowSummary(styleCell);
    if (!m_loading) emit configChanged();
  };

  auto *relCell = new AuiCellEditCombo(m_queryTable, QColRelation,
                                       {QString::fromUtf8(CodeConstants::UiText::kNormal), QString::fromUtf8(CodeConstants::UiText::kRange)},
                                       m_queryTable, true);
  m_queryTable->setCellWidget(row, QColRelation, relCell);
  connectCellWidgetSignals(relCell);

  // 配置按钮（⚙ + 摘要文本）
  QueryFieldConfig emptyQ;
  auto *qConfigBtn = new QPushButton(queryConfigSummary(emptyQ), this);
  storeQueryConfig(qConfigBtn, emptyQ);
  m_queryTable->setCellWidget(row, QColConfig, qConfigBtn);
  qConfigBtn->installEventFilter(this);  // 双击打开查询样式配置

  emit configChanged();
}

void JsonVueEditor::onRemoveQueryField() {
  int row = m_queryTable->currentRow();
  if (row < 0) return;
  if (!AuiMessageBox::confirm(this, QString::fromUtf8(CodeConstants::UiText::kConfirmDelete),
                              QStringLiteral("确定要删除当前查询字段吗？"))) {
    return;
  }
  m_queryTable->removeRow(row);
  emit configChanged();
}

QStringList JsonVueEditor::columnDataNames() const {
  QStringList names;
  for (int row = 0; row < m_columnTable->rowCount(); ++row) {
    auto *item = m_columnTable->item(row, ColDataName);
    if (item) {
      QString name = item->text().trimmed();
      if (!name.isEmpty()) names.append(name);
    }
  }
  return names;
}

void JsonVueEditor::refreshQueryFieldDataNames() {
  const QStringList names = columnDataNames();
  for (int row = 0; row < m_queryTable->rowCount(); ++row) {
    // setPresets 只更新候选列表，已填文本保留（等价原 clear/addItems/保留当前值）
    if (auto *cell = dynamic_cast<AuiCellEditCombo *>(m_queryTable->cellWidget(row, QColDataName)))
      cell->setPresets(names);
  }
}

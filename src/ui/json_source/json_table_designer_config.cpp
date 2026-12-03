/**
 * @file json_table_designer_config.cpp
 * @brief JsonTableDesigner 表级进阶键（查询配置 / 排序 / 操作按钮 / 枚举）实现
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
//  表级进阶键：查询配置 / 排序 / 表内枚举 / i18n
// ════════════════════════════════════════════════════════════

QStringList JsonTableDesigner::splitCsv(const QString &text) {
  QStringList out;
  for (const QString &part : text.split(QLatin1Char(','))) {
    const QString item = part.trimmed();
    if (!item.isEmpty()) out.append(item);
  }
  return out;
}

QString JsonTableDesigner::joinCsv(const QStringList &list) {
  return list.join(QStringLiteral(","));
}

void JsonTableDesigner::updateAppOutBtn() {
  if (!m_appOutBtn) return;
  const bool appOn = m_appQueryCombo &&
                     m_appQueryCombo->currentData().toString() != QStringLiteral("none");
  m_appOutBtn->setEnabled(appOn);
  if (!appOn) {
    m_appOutBtn->setText(QStringLiteral("C端出参: 不适用"));
    return;
  }
  m_appOutBtn->setText(m_appOutCols.isEmpty()
                           ? QStringLiteral("C端出参: 全部")
                           : QStringLiteral("C端出参: %1列").arg(m_appOutCols.size()));
  const QString current = m_appOutCols.isEmpty()
                              ? QStringLiteral("未选择（返回完整实体）")
                              : m_appOutCols.join(QStringLiteral(", "));
  m_appOutBtn->setToolTip(QStringLiteral(
      "C 端出参白名单：勾选后生成 out_<表>_.go，只输出所选列\n"
      "支持主表列、联表输出列（表名_列名）、多语言字段\n"
      "留空 = 直接返回完整实体（「输出」未勾选的列始终不出现）\n"
      "当前：%1").arg(current));
}

void JsonTableDesigner::editAppOutCols() {
  QDialog dlg(this);
  dlg.resize(560, 460);
  auto frame = beginConfigDialog(
      &dlg, QStringLiteral("C端出参白名单 - %1").arg(m_nameEdit->text().trimmed()));

  auto *tip = new QLabel(
      QStringLiteral("勾选 C 端接口（App / 小程序等客户端）允许输出的列：主表列、"
                     "联表输出列（表名_列名）、多语言字段均可勾选；"
                     "留空 = 返回完整实体。标记「不输出」的主表列不在此列出。"),
      &dlg);
  tip->setWordWrap(true);
  frame.contentLayout->addWidget(tip);

  auto *toolRow = new QHBoxLayout;
  auto *allBtn = makeCompactButton(QString::fromUtf8(CodeConstants::UiText::kSelectAll), &dlg);
  auto *noneBtn = makeCompactButton(QStringLiteral("全不选"), &dlg);
  auto *summary = new QLabel(&dlg);
  toolRow->addWidget(allBtn);
  toolRow->addWidget(noneBtn);
  toolRow->addStretch();
  toolRow->addWidget(summary);
  frame.contentLayout->addLayout(toolRow);

  // 统一字段配置表格：隐藏行号、纯勾选单元格居中、表头不可点选
  auto *table = makeConfigTable(
      {{QStringLiteral("选"), QHeaderView::ResizeToContents, 0},
       {QStringLiteral("列名"), QHeaderView::ResizeToContents, 0},
       {QStringLiteral("注释"), QHeaderView::Stretch, 0}},
      &dlg, 200);
  // 允许选中（只读列挂 AuiCellReadBox：单击整格选中变色、双击可拖选复制）；
  // 表格本身禁止编辑，勾选列点击切换不受影响
  table->setSelectionMode(QAbstractItemView::SingleSelection);
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);

  // 勾选行（列名 + 灰显注释；legacyChecked = 旧配置迁移预勾；badge = 注释列
  // 类型图标，联表链条 / 多语言地球同色）。联表/多语言行在注释列行内标记类型
  // （不对齐分组标题行，保持单一列表心智）
  auto appendCheckRow = [this, table](const QString &name, const QString &comment,
                                      bool legacyChecked, const QIcon &badge) {
    const int row = table->rowCount();
    table->insertRow(row);
    auto *check = new QTableWidgetItem;
    check->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
    check->setCheckState(m_appOutCols.contains(name) || legacyChecked ? Qt::Checked
                                                                      : Qt::Unchecked);
    table->setItem(row, 0, check);
    auto *nameItem = new QTableWidgetItem(name);
    nameItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    table->setItem(row, 1, nameItem);
    // 列名为只读文本：挂只读控件（单击整格选中变色、双击可拖选复制）
    table->setCellWidget(row, 1, new AuiCellReadBox(table, row, 1, name));
    auto *commentItem = new QTableWidgetItem(comment);
    commentItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    commentItem->setForeground(QBrush(QColor(0x80, 0x80, 0x80)));
    commentItem->setIcon(badge);  // 空图标 = 主表列（无类型徽标）
    table->setItem(row, 2, commentItem);
  };

  // 按字段呈现行序构建白名单列表（用户在字段呈现页调整的行序 = 保存后的
  // appOutCols 顺序 = 生成端出参 JSON 字段顺序，三者一致）；行类型按 ref
  // 命中集合判定：主表列 / 联表输出别名 / i18n 平铺字段
  QSet<QString> hiddenCols;  // 主表行「输出」未勾：白名单不列出（生成侧也会过滤）
  for (int r = 0; r < m_viewTable->rowCount(); ++r) {
    const QTableWidgetItem *outIt = m_viewTable->item(r, UColOutput);
    if (outIt && outIt->flags().testFlag(Qt::ItemIsUserCheckable) &&
        outIt->checkState() != Qt::Checked) {
      hiddenCols.insert(viewRefText(r));
    }
  }
  QSet<QString> colNames;  // 主表列名（字段页）
  for (int r = 0; r < m_colsTable->rowCount(); ++r) {
    const QString n = cellText(r, ColColName);
    if (!n.isEmpty()) colNames.insert(n);
  }
  QHash<QString, QString> aliasCmt;  // 联表别名 → 标记注释（标题链：联表页标题 >
                                     // 目标列注释缓存 > 别名）
  for (const auto &js : m_joinDrafts) {
    for (const auto &jc : js.cols) {
      if (jc.col.isEmpty() || js.table.isEmpty()) continue;
      const QString alias = joinOutputAlias(js.table, jc);
      QString cmt = jc.label;
      if (cmt.isEmpty()) cmt = m_aliasComments.value(alias);
      if (cmt.isEmpty()) cmt = alias;
      aliasCmt.insert(alias, QStringLiteral("联表 · %1 · %2").arg(js.table, cmt));
    }
  }
  // i18n 字段名在多语言页第 0 列的下拉控件里（item 文本为空），不能直接读
  // item；取控件文本，回退 item 文本
  auto i18nFieldName = [this](int row) -> QString {
    if (auto *combo = dynamic_cast<AuiCellEditCombo *>(m_i18nFieldTable->cellWidget(row, 0))) {
      return combo->text().trimmed();
    }
    return cellOf(m_i18nFieldTable, row, 0);
  };
  QHash<QString, QString> i18nCmt;  // i18n 字段名 → 标记注释
  for (int r = 0; r < m_i18nFieldTable->rowCount(); ++r) {
    const QString n = i18nFieldName(r);
    if (n.isEmpty()) continue;
    i18nCmt.insert(n, QStringLiteral("多语言 · %1").arg(cellOf(m_i18nFieldTable, r, 1)));
  }
  // i18n 旧配置迁移：白名单非空但不含任何 i18n 字段名 = 旧配置（生成端自动
  // 全量追加）→ 打开时预勾，确定后落盘完成迁移
  bool i18nLegacyAll = !m_appOutCols.isEmpty();
  for (int r = 0; r < m_i18nFieldTable->rowCount() && i18nLegacyAll; ++r) {
    const QString n = i18nFieldName(r);
    if (!n.isEmpty() && m_appOutCols.contains(n)) i18nLegacyAll = false;
  }
  for (int r = 0; r < m_viewTable->rowCount(); ++r) {
    const QString ref = viewRefText(r);
    if (ref.isEmpty()) continue;
    if (colNames.contains(ref)) {
      if (hiddenCols.contains(ref)) continue;
      // 注释列显示字段呈现页的标题（注意不能用 cellText——它固定读字段
      // 表格，会取到 MySQL 类型列的 int/varchar 之类）
      appendCheckRow(ref, cellOf(m_viewTable, r, UColTitle), false, QIcon());
    } else if (aliasCmt.contains(ref)) {
      appendCheckRow(ref, aliasCmt.value(ref), false, viewBadgeIcon(true));
    } else if (i18nCmt.contains(ref)) {
      appendCheckRow(ref, i18nCmt.value(ref), i18nLegacyAll, viewBadgeIcon(false));
    }
  }
  frame.contentLayout->addWidget(table, 1);

  auto *warn = new QLabel(&dlg);
  warn->setWordWrap(true);
  frame.contentLayout->addWidget(warn);

  const auto refreshSummary = [table, summary, warn]() {
    QStringList selected;
    for (int r = 0; r < table->rowCount(); ++r) {
      const QTableWidgetItem *check = table->item(r, 0);
      const QTableWidgetItem *name = table->item(r, 1);
      if (check && name && check->checkState() == Qt::Checked) selected << name->text();
    }
    if (selected.isEmpty()) {
      summary->setText(QStringLiteral("已选 0 列"));
      warn->setText(
          QStringLiteral("⚠ 未选择：C 端接口将返回完整实体（coin/up1 等会全部输出）。"));
      warn->setStyleSheet(QStringLiteral("color:#b26a00;"));
    } else {
      summary->setText(QStringLiteral("已选 %1 列").arg(selected.size()));
      QString shown = selected.mid(0, 8).join(QStringLiteral(", "));
      if (selected.size() > 8) shown += QStringLiteral(" …");
      warn->setText(QStringLiteral("输出列：%1").arg(shown));
      warn->setStyleSheet(QString());
    }
  };
  connect(table, &QTableWidget::itemChanged, &dlg,
          [refreshSummary](QTableWidgetItem *) { refreshSummary(); });
  connect(allBtn, &QPushButton::clicked, &dlg, [table]() {
    for (int r = 0; r < table->rowCount(); ++r) {
      if (auto *it = table->item(r, 0)) it->setCheckState(Qt::Checked);
    }
  });
  connect(noneBtn, &QPushButton::clicked, &dlg, [table]() {
    for (int r = 0; r < table->rowCount(); ++r) {
      if (auto *it = table->item(r, 0)) it->setCheckState(Qt::Unchecked);
    }
  });
  refreshSummary();

  // 框架封装：无边框 + 自定义标题栏 + 统一样式确定/取消
  finishConfigDialog(&dlg, frame);

  if (dlg.exec() != QDialog::Accepted) return;
  QStringList selected;
  for (int r = 0; r < table->rowCount(); ++r) {
    const QTableWidgetItem *check = table->item(r, 0);
    const QTableWidgetItem *name = table->item(r, 1);
    if (check && name && check->checkState() == Qt::Checked) selected << name->text();
  }
  m_appOutCols = selected;
  updateAppOutBtn();
  emit configChanged();
}

void JsonTableDesigner::fillSortTable(const QVector<QPair<QString, QString>> &sort) {
  m_sortTable->setRowCount(0);
  for (const auto &p : sort) appendSortRow(p.first, p.second);
}

void JsonTableDesigner::appendSortRow(const QString &col, const QString &dir) {
  const int row = m_sortTable->rowCount();
  m_sortTable->insertRow(row);
  // 排序列：常驻可编辑下拉（候选 = 字段列 + 联表 ref，可自由输入）
  m_sortTable->setItem(row, 0, new QTableWidgetItem);
  auto *refCombo = new AuiCellEditCombo(m_sortTable, 0, m_sortColOptions, this);
  refCombo->setText(col);
  refCombo->valueCommitted = [this] {
    if (!m_loading) emit configChanged();
  };
  connect(refCombo->lineEdit(), &QLineEdit::textEdited, this, [this](const QString &) {
    if (!m_loading) emit configChanged();
  });
  m_sortTable->setCellWidget(row, 0, refCombo);
  // 方向：常驻只读下拉（ASC/DESC，文字可拖选复制，点箭头展开候选）
  auto *dirCombo = new AuiCellEditCombo(m_sortTable, 1,
                                        {QStringLiteral("ASC"), QStringLiteral("DESC")}, this,
                                        true);
  dirCombo->setText(dir.isEmpty() ? QStringLiteral("DESC") : dir);
  dirCombo->valueCommitted = [this] {
    if (!m_loading) emit configChanged();
  };
  m_sortTable->setCellWidget(row, 1, dirCombo);
}

QVector<QPair<QString, QString>> JsonTableDesigner::collectSort() const {
  QVector<QPair<QString, QString>> out;
  for (int r = 0; r < m_sortTable->rowCount(); ++r) {
    auto *refCombo = dynamic_cast<AuiCellEditCombo *>(m_sortTable->cellWidget(r, 0));
    const QString col = refCombo ? refCombo->text().trimmed() : QString();
    if (col.isEmpty()) continue;  // 跳过排序列为空的行
    auto *dirCombo = dynamic_cast<AuiCellEditCombo *>(m_sortTable->cellWidget(r, 1));
    QString dir = dirCombo ? dirCombo->text().trimmed() : QString();
    if (dir.isEmpty()) dir = QStringLiteral("DESC");
    out.append({col, dir});
  }
  return out;
}

void JsonTableDesigner::appendI18nFieldRow(const QString &name, const QString &label) {
  const int row = m_i18nFieldTable->rowCount();
  m_i18nFieldTable->insertRow(row);
  // 字段：常驻可编辑下拉（候选 = 翻译表列名，随翻译表名实时切换；可自由输入）
  m_i18nFieldTable->setItem(row, 0, new QTableWidgetItem);
  auto *nameCombo = new AuiCellEditCombo(m_i18nFieldTable, 0, m_i18nFieldOptions, this);
  nameCombo->setText(name);
  nameCombo->valueCommitted = [this] {
    if (!m_loading) emit configChanged();
  };
  connect(nameCombo->lineEdit(), &QLineEdit::textEdited, this, [this](const QString &) {
    if (!m_loading) emit configChanged();
  });
  m_i18nFieldTable->setCellWidget(row, 0, nameCombo);
  // 显示标题：普通文本条目（空 = 回退链：标题映射 → 翻译表列注释 → 字段名）
  auto *labelItem = new QTableWidgetItem(label);
  m_i18nFieldTable->setItem(row, 1, labelItem);
}

/// @brief 读取字段呈现表某行的字段引用（优先下拉当前文本）
QString JsonTableDesigner::viewRefText(int row) const {
  if (row < 0 || row >= m_viewTable->rowCount()) return QString();
  if (auto *cell = dynamic_cast<AuiCellEditCombo *>(m_viewTable->cellWidget(row, UColRef)))
    return cell->text().trimmed();
  return cellOf(m_viewTable, row, UColRef);
}

/// @brief 刷新全部排序行的候选列表（字段表格列名变化时调用，保留已填值）
void JsonTableDesigner::setSortOptions(const QStringList &opts) {
  m_sortColOptions = opts;
  for (int r = 0; r < m_sortTable->rowCount(); ++r) {
    if (auto *cell = dynamic_cast<AuiCellEditCombo *>(m_sortTable->cellWidget(r, 0)))
      cell->setPresets(opts);
  }
}

// ════════════════════════════════════════════════════════════
//  操作按钮（buttons：键名与 .jsonvue ButtonConfig 一致）
// ════════════════════════════════════════════════════════════

/// 按钮表格「显示」列摘要
QString buttonDisplaySummary(const ButtonConfig &b) {
  QString text;
  if (b.visibleField.isEmpty()) {
    text = QStringLiteral("总是显示");
  } else {
    text = QStringLiteral("%1 %2 %3")
               .arg(b.visibleField, b.visibleOp == QStringLiteral("ne") ? QStringLiteral("≠")
                                                                       : QStringLiteral("="),
                    b.visibleValue);
  }
  if (!b.showLabel) text += QStringLiteral("（仅图标）");
  return text;
}

/// 按钮行为类型中文名
QString buttonActionLabel(ButtonActionType t) {
  switch (t) {
    case ButtonActionType::Ajax:
      return QStringLiteral("调 API");
    case ButtonActionType::Confirm:
      return QStringLiteral("二次确认");
    case ButtonActionType::Dialog:
      return QStringLiteral("对话框");
    case ButtonActionType::Link:
      return QStringLiteral("跳转");
  }
  return QString();
}

/// 生成未被占用的双状态分组键（state_N）
QString uniqueStateGroup(const QVector<ButtonConfig> &buttons) {
  QSet<QString> used;
  for (const auto &b : buttons) {
    if (!b.stateGroup.isEmpty()) used.insert(b.stateGroup);
  }
  int n = 1;
  QString group;
  do {
    group = QStringLiteral("state_%1").arg(n++);
  } while (used.contains(group));
  return group;
}

void JsonTableDesigner::fillButtons() {
  m_buttonTable->setRowCount(0);
  const auto groups = buttonRowGroups();
  for (const auto &g : groups) appendButtonGroupRow(g);
}

QVector<QVector<int>> JsonTableDesigner::buttonRowGroups() const {
  QVector<QVector<int>> groups;
  QHash<QString, int> groupRow;
  for (int i = 0; i < m_buttons.size(); ++i) {
    const QString &g = m_buttons[i].stateGroup;
    if (g.isEmpty()) {
      groups.append(QVector<int>{i});
      continue;
    }
    const auto it = groupRow.constFind(g);
    if (it != groupRow.constEnd()) {
      groups[it.value()].append(i);
    } else {
      groupRow.insert(g, groups.size());
      groups.append(QVector<int>{i});
    }
  }
  return groups;
}

void JsonTableDesigner::appendButtonGroupRow(const QVector<int> &indices) {
  if (indices.isEmpty()) return;
  const ButtonConfig &primary = m_buttons[indices.first()];
  const bool dual = indices.size() > 1;

  QString label;
  if (dual) {
    QStringList labels;
    for (int i : indices) {
      if (!m_buttons[i].label.isEmpty()) labels << m_buttons[i].label;
    }
    label = labels.join(QStringLiteral(" / "));
    if (label.isEmpty()) label = QStringLiteral("双状态");
  } else {
    label = primary.label;
  }

  QString position;
  if (dual) {
    bool allRow = true;
    bool allToolbar = true;
    for (int i : indices) {
      allRow = allRow && m_buttons[i].position == ButtonPosition::Row;
      allToolbar = allToolbar && m_buttons[i].position == ButtonPosition::Toolbar;
    }
    position = allRow ? QStringLiteral("行操作")
                      : (allToolbar ? QStringLiteral("工具栏") : QStringLiteral("混合"));
  } else {
    position = primary.position == ButtonPosition::Toolbar ? QStringLiteral("工具栏")
                                                           : QStringLiteral("行操作");
  }

  QString display;
  QString displayTip;
  QString actionText;
  if (dual) {
    // 显示列压缩为「标签=值 / 标签=值」（完整字段名放 tooltip，避免列宽截断）
    QStringList parts;
    QStringList tips;
    QStringList actions;
    for (int i : indices) {
      const ButtonConfig &b = m_buttons[i];
      const QString name = b.label.isEmpty() ? QStringLiteral("状态") : b.label;
      if (!b.actionKey.isEmpty()) actions << b.actionKey;
      if (b.visibleField.isEmpty()) {
        parts << name;
        tips << name;
      } else {
        const QString op =
            b.visibleOp == QStringLiteral("ne") ? QStringLiteral("≠") : QStringLiteral("=");
        parts << QStringLiteral("%1%2%3").arg(name, op, b.visibleValue);
        tips << QStringLiteral("%1：%2 %3 %4").arg(name, b.visibleField, op, b.visibleValue);
      }
    }
    display = parts.join(QStringLiteral(" / "));
    displayTip = tips.join(QStringLiteral("\n"));
    actionText = actions.isEmpty() ? primary.stateGroup : actions.join(QStringLiteral(" / "));
  } else {
    display = buttonDisplaySummary(primary);
    displayTip = display;
    actionText = primary.actionKey;
  }

  const int row = m_buttonTable->rowCount();
  m_buttonTable->insertRow(row);
  m_buttonTable->setItem(row, 0, new QTableWidgetItem(label));
  m_buttonTable->setItem(row, 1, new QTableWidgetItem(position));
  m_buttonTable->setItem(row, 2,
                         new QTableWidgetItem(dual ? QStringLiteral("双状态")
                                                   : buttonActionLabel(primary.actionType)));
  auto *displayItem = new QTableWidgetItem(display);
  displayItem->setToolTip(displayTip);
  m_buttonTable->setItem(row, 3, displayItem);
  m_buttonTable->setItem(row, 4, new QTableWidgetItem(actionText));
}

void JsonTableDesigner::onAddButton() {
  // 单/双状态在对话框内选择
  ButtonConfigDialog dlg(this);
  dlg.setSearchRoot(m_filePath.isEmpty() ? QString() : QFileInfo(m_filePath).absolutePath());
  dlg.setVisibilityFields(visibilityFieldsFor(m_table));
  if (dlg.exec() != QDialog::Accepted) return;

  QVector<ButtonConfig> states = dlg.getStates();
  if (states.isEmpty()) return;
  if (states.size() >= 2) {
    // 双状态：生成未被占用的分组键（同组在设计器列表中合并为一行）
    const QString group = uniqueStateGroup(m_buttons);
    states[0].stateGroup = group;
    states[1].stateGroup = group;
  } else {
    states[0].stateGroup.clear();
  }

  for (const auto &s : states) m_buttons.append(s);
  fillButtons();
  m_buttonTable->selectRow(m_buttonTable->rowCount() - 1);
  if (!m_loading) emit configChanged();
}

void JsonTableDesigner::onCopyButton() {
  const auto groups = buttonRowGroups();
  const int row = m_buttonTable->currentRow();
  if (row < 0 || row >= groups.size()) return;

  // 复制当前显示行（双状态组整体复制，组内顺序不变）到列表末尾
  QVector<ButtonConfig> copies;
  copies.reserve(groups[row].size());
  for (int idx : groups[row]) {
    if (idx >= 0 && idx < m_buttons.size()) copies.append(m_buttons[idx]);
  }
  if (copies.isEmpty()) return;

  // actionKey 是生成端的处理函数标识，副本必须唯一（xxxCopy / xxxCopy2…）
  QSet<QString> keys;
  for (const auto &btn : m_buttons) {
    if (!btn.actionKey.isEmpty()) keys.insert(btn.actionKey);
  }
  auto uniqueKey = [&keys](const QString &base) {
    if (base.isEmpty()) return QString();
    QString key = base + QStringLiteral("Copy");
    int n = 2;
    while (keys.contains(key)) key = base + QStringLiteral("Copy%1").arg(n++);
    keys.insert(key);
    return key;
  };
  for (auto &cfg : copies) {
    if (!cfg.label.isEmpty()) cfg.label += QStringLiteral(" 副本");
    cfg.actionKey = uniqueKey(cfg.actionKey);
  }

  if (copies.size() >= 2) {
    // 双状态副本：新建分组键，避免与原组混淆
    const QString group = uniqueStateGroup(m_buttons);
    for (auto &cfg : copies) cfg.stateGroup = group;
  } else {
    copies[0].stateGroup.clear();
  }

  for (const auto &cfg : copies) m_buttons.append(cfg);
  fillButtons();
  m_buttonTable->selectRow(m_buttonTable->rowCount() - 1);  // 副本追加在最后一行
  if (!m_loading) emit configChanged();
}

void JsonTableDesigner::onEditButton(int row) {
  const auto groups = buttonRowGroups();
  if (row < 0 || row >= groups.size()) return;
  if (!openButtonGroupEditor(groups[row])) return;
  fillButtons();
  if (row < m_buttonTable->rowCount()) m_buttonTable->selectRow(row);
  if (!m_loading) emit configChanged();
}

bool JsonTableDesigner::openButtonGroupEditor(const QVector<int> &indices) {
  QVector<int> ordered = indices;
  std::sort(ordered.begin(), ordered.end());
  QVector<ButtonConfig> states;
  QVector<int> valid;
  states.reserve(ordered.size());
  valid.reserve(ordered.size());
  for (int idx : ordered) {
    if (idx < 0 || idx >= m_buttons.size()) continue;
    valid.append(idx);
    states.append(m_buttons[idx]);
  }
  if (states.isEmpty()) return false;

  // 单层模态：单/双状态都在同一个对话框内，可随时切换状态模式
  ButtonConfigDialog dlg(states, this);
  dlg.setSearchRoot(m_filePath.isEmpty() ? QString() : QFileInfo(m_filePath).absolutePath());
  dlg.setVisibilityFields(visibilityFieldsFor(m_table));
  if (dlg.exec() != QDialog::Accepted) return false;

  const QVector<ButtonConfig> out = dlg.getStates();
  if (out.isEmpty()) return false;

  if (out.size() == 1) {
    // 对话框内切回单状态：保留第一份配置，删除组内其余状态（从后往前删）
    ButtonConfig cfg = out.first();
    cfg.stateGroup.clear();
    m_buttons[valid.first()] = cfg;
    QVector<int> rest;
    for (int i = 1; i < valid.size(); ++i) rest.append(valid[i]);
    std::sort(rest.begin(), rest.end(), [](int a, int b) { return a > b; });
    for (int idx : rest) {
      if (idx >= 0 && idx < m_buttons.size()) m_buttons.removeAt(idx);
    }
    return true;
  }

  // 对话框内启用双状态：沿用已有分组键，没有则新建
  const int first = valid.first();
  QString group = m_buttons[first].stateGroup;
  if (group.isEmpty()) group = uniqueStateGroup(m_buttons);

  ButtonConfig stateA = out[0];
  stateA.stateGroup = group;
  m_buttons[first] = stateA;
  if (valid.size() >= 2) {
    ButtonConfig stateB = out[1];
    stateB.stateGroup = group;
    m_buttons[valid[1]] = stateB;
    // 同组多余状态（正常不存在）：删除
    QVector<int> extra;
    for (int i = 2; i < valid.size(); ++i) extra.append(valid[i]);
    std::sort(extra.begin(), extra.end(), [](int a, int b) { return a > b; });
    for (int idx : extra) {
      if (idx >= 0 && idx < m_buttons.size()) m_buttons.removeAt(idx);
    }
  } else {
    ButtonConfig stateB = out[1];
    stateB.stateGroup = group;
    m_buttons.insert(first + 1, stateB);
  }
  return true;
}

void JsonTableDesigner::onRemoveButton() {
  const auto groups = buttonRowGroups();
  const int row = m_buttonTable->currentRow();
  if (row < 0 || row >= groups.size()) return;
  QVector<int> indices = groups[row];
  std::sort(indices.begin(), indices.end());
  for (int i = indices.size() - 1; i >= 0; --i) {
    const int idx = indices[i];
    if (idx >= 0 && idx < m_buttons.size()) m_buttons.removeAt(idx);
  }
  fillButtons();
  if (!m_loading) emit configChanged();
}

void JsonTableDesigner::syncEnumDrafts() {
  // 主表编辑内容 → m_enums（枚举列从常驻下拉控件读，说明读表格条目）
  for (int r = 0; r < m_enumTable->rowCount() && r < m_enums.size(); ++r) {
    m_enums[r].column = cellWidgetText(m_enumTable, r, 0);
    const QTableWidgetItem *cmtIt = m_enumTable->item(r, 1);
    if (cmtIt) m_enums[r].comment = cmtIt->text().trimmed();
  }
  // 选项表格 → 当前行
  if (m_enumCurRow >= 0 && m_enumCurRow < m_enums.size()) {
    m_enums[m_enumCurRow].options = collectEnumOptions();
  }
}

void JsonTableDesigner::rebuildEnumMaster() {
  m_enumSyncing = true;
  m_enumTable->setRowCount(0);
  for (const auto &e : m_enums) {
    const int row = m_enumTable->rowCount();
    m_enumTable->insertRow(row);
    // 枚举列：常驻可编辑下拉（候选=字段列名，与联表页同一控件族——单击整格
    // 选中变色、双击进编辑态可输入/拖选复制、点箭头展开候选；旧 item+委托
    // 在双击编辑器下会重影且无法选中复制）
    auto *colCombo = new AuiCellEditCombo(m_enumTable, 0, QStringList(), this);
    colCombo->setText(e.column);
    colCombo->valueCommitted = [this] {
      if (!m_loading) emit configChanged();
    };
    connect(colCombo->lineEdit(), &QLineEdit::textEdited, this, [this](const QString &) {
      if (!m_loading) emit configChanged();
    });
    m_enumTable->setCellWidget(row, 0, colCombo);
    m_enumTable->setItem(row, 1, new QTableWidgetItem(e.comment));
  }
  m_enumSyncing = false;
  // 候选 = 字段表格列名
  QStringList names;
  for (int r = 0; r < m_colsTable->rowCount(); ++r) {
    const QString n = cellText(r, ColColName);
    if (!n.isEmpty()) names.append(n);
  }
  for (int r = 0; r < m_enumTable->rowCount(); ++r) {
    if (auto *c = dynamic_cast<AuiCellEditCombo *>(m_enumTable->cellWidget(r, 0)))
      c->setPresets(names);
  }
}

void JsonTableDesigner::fillEnumOptions(int row) {
  m_enumSyncing = true;
  m_enumCurRow = (row >= 0 && row < m_enums.size()) ? row : -1;
  m_enumOptTable->setRowCount(0);
  if (m_enumCurRow >= 0) {
    for (const auto &o : m_enums[m_enumCurRow].options) {
      const int r = m_enumOptTable->rowCount();
      m_enumOptTable->insertRow(r);
      m_enumOptTable->setItem(r, 0, new QTableWidgetItem(o.key));
      m_enumOptTable->setItem(r, 1, new QTableWidgetItem(o.label));
      m_enumOptTable->setItem(r, 2, new QTableWidgetItem(o.value));
      // 值类型：常驻只读下拉（string/number，文字可拖选复制，点箭头展开候选）
      auto *typeCombo = new AuiCellEditCombo(m_enumOptTable, 3,
                                             {QStringLiteral("string"), QStringLiteral("number")},
                                             this, true);
      typeCombo->setText(o.valueType.isEmpty() ? QStringLiteral("string") : o.valueType);
      typeCombo->valueCommitted = [this] {
        if (!m_loading) emit configChanged();
      };
      m_enumOptTable->setCellWidget(r, 3, typeCombo);
    }
  }
  m_enumSyncing = false;
}

void JsonTableDesigner::appendEnumOptRow() {
  const int row = m_enumOptTable->rowCount();
  m_enumOptTable->insertRow(row);
  m_enumOptTable->setItem(row, 0, new QTableWidgetItem(QString()));
  m_enumOptTable->setItem(row, 1, new QTableWidgetItem(QString()));
  m_enumOptTable->setItem(row, 2, new QTableWidgetItem(QString()));
  // 值类型：常驻只读下拉（string/number，文字可拖选复制，点箭头展开候选）
  auto *typeCombo = new AuiCellEditCombo(m_enumOptTable, 3,
                                         {QStringLiteral("string"), QStringLiteral("number")},
                                         this, true);
  typeCombo->setText(QStringLiteral("string"));
  typeCombo->valueCommitted = [this] {
    if (!m_loading) emit configChanged();
  };
  m_enumOptTable->setCellWidget(row, 3, typeCombo);
  m_enumOptTable->setCurrentCell(row, 0);
}

QVector<JsonTableEnumOption> JsonTableDesigner::collectEnumOptions() const {
  QVector<JsonTableEnumOption> out;
  for (int r = 0; r < m_enumOptTable->rowCount(); ++r) {
    JsonTableEnumOption o;
    const QTableWidgetItem *keyIt = m_enumOptTable->item(r, 0);
    const QTableWidgetItem *labelIt = m_enumOptTable->item(r, 1);
    const QTableWidgetItem *valIt = m_enumOptTable->item(r, 2);
    o.key = keyIt ? keyIt->text().trimmed() : QString();
    o.label = labelIt ? labelIt->text().trimmed() : QString();
    o.value = valIt ? valIt->text().trimmed() : QString();
    auto *typeCombo = dynamic_cast<AuiCellEditCombo *>(m_enumOptTable->cellWidget(r, 3));
    o.valueType = typeCombo ? typeCombo->text().trimmed() : QString();
    if (o.value.isEmpty()) continue;  // 跳过未填 value 的行（value 是必填键）
    out.append(o);
  }
  return out;
}

QVector<JsonTableEnum> JsonTableDesigner::collectEnums() const {
  QVector<JsonTableEnum> out = m_enums;
  // 主表编辑内容 → out；当前行选项表格内容 → out（const 下按值修正副本）
  for (int r = 0; r < m_enumTable->rowCount() && r < out.size(); ++r) {
    out[r].column = cellWidgetText(m_enumTable, r, 0);
    const QTableWidgetItem *cmtIt = m_enumTable->item(r, 1);
    if (cmtIt) out[r].comment = cmtIt->text().trimmed();
  }
  if (m_enumCurRow >= 0 && m_enumCurRow < out.size()) {
    out[m_enumCurRow].options = collectEnumOptions();
  }
  return out;
}

// ════════════════════════════════════════════════════════════
//  全局枚举绑定（字段列 ↔ .jsonglobalenum 枚举名）
// ════════════════════════════════════════════════════════════

void JsonTableDesigner::refreshGlobalEnumCandidates() {
  // 仅刷新候选/预览，不改变配置：屏蔽表格模型信号，避免误标「已修改」
  QSignalBlocker blocker(m_globalEnumTable->model());
  m_globalEnumNames.clear();
  m_globalEnumPreviews.clear();
  const QString root = m_filePath.isEmpty() ? QStringLiteral(PROJECT_SOURCE_DIR)
                                            : QFileInfo(m_filePath).absolutePath();
  const QStringList files = findGlobalEnumFiles(root);
  QSet<QString> seen;
  for (const QString &file : files) {
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
    const JsonGlobalEnumConfig cfg =
        JsonGlobalEnumConfig::fromJsonString(QString::fromUtf8(f.readAll()));
    for (const auto &e : cfg.enums) {
      if (e.name.isEmpty() || seen.contains(e.name)) continue;
      seen.insert(e.name);
      m_globalEnumNames.append(e.name);
      QString preview = e.remark.isEmpty() ? QStringLiteral("(无说明)") : e.remark;
      QStringList opts;
      for (const auto &o : e.options) {
        opts.append(QStringLiteral("%1=%2").arg(o.label, o.value));
      }
      if (!opts.isEmpty()) preview += QStringLiteral(" | ") + opts.join(QStringLiteral(" / "));
      m_globalEnumPreviews.insert(e.name, preview);
    }
  }
  for (int r = 0; r < m_globalEnumTable->rowCount(); ++r) {
    if (auto *combo = dynamic_cast<AuiCellEditCombo *>(m_globalEnumTable->cellWidget(r, 1)))
      combo->setPresets(m_globalEnumNames);
    updateGlobalEnumRow(r);
  }
}

void JsonTableDesigner::rebuildGlobalEnumTable() {
  m_globalEnumTable->setRowCount(0);
  QVector<JsonTableGlobalEnumRef> refs = m_table.globalEnumRefs;
  // 旧格式（仅有 globalEnumCols）按「列名=枚举名」回填，避免程序化构造的表丢失配置
  if (refs.isEmpty()) {
    for (const QString &name : m_table.globalEnumCols) {
      JsonTableGlobalEnumRef ref;
      ref.column = name;
      ref.enumName = name;
      refs.append(ref);
    }
  }
  for (const auto &ref : refs) appendGlobalEnumRow(ref);
}

void JsonTableDesigner::appendGlobalEnumRow(const JsonTableGlobalEnumRef &ref) {
  QStringList columns;
  for (int r = 0; r < m_colsTable->rowCount(); ++r) {
    const QString name = cellText(r, ColColName);
    if (!name.isEmpty()) columns.append(name);
  }
  const int row = m_globalEnumTable->rowCount();
  m_globalEnumTable->insertRow(row);

  auto *colCombo = new AuiCellEditCombo(m_globalEnumTable, 0, columns, this);
  colCombo->setText(ref.column);
  colCombo->valueCommitted = [this] {
    if (!m_loading) emit configChanged();
  };
  connect(colCombo->lineEdit(), &QLineEdit::textEdited, this, [this](const QString &) {
    if (!m_loading) emit configChanged();
  });
  m_globalEnumTable->setCellWidget(row, 0, colCombo);

  auto *enumCombo = new AuiCellEditCombo(m_globalEnumTable, 1, m_globalEnumNames, this);
  enumCombo->setText(ref.enumName);
  // 行号动态查找：删除上方行后捕获的 row 会失效
  auto rowOfEnum = [this, enumCombo]() {
    for (int r = 0; r < m_globalEnumTable->rowCount(); ++r) {
      if (m_globalEnumTable->cellWidget(r, 1) == enumCombo) return r;
    }
    return -1;
  };
  enumCombo->valueCommitted = [this, colCombo, enumCombo, rowOfEnum] {
    // 字段列留空且存在同名列时自动补上（常见的同名绑定）
    if (colCombo->text().trimmed().isEmpty()) {
      const QString enumName = enumCombo->text().trimmed();
      for (int r = 0; r < m_colsTable->rowCount(); ++r) {
        if (cellText(r, ColColName) == enumName) {
          colCombo->setText(enumName);
          break;
        }
      }
    }
    updateGlobalEnumRow(rowOfEnum());
    if (!m_loading) emit configChanged();
  };
  connect(enumCombo->lineEdit(), &QLineEdit::textEdited, this,
          [this, rowOfEnum](const QString &) {
            updateGlobalEnumRow(rowOfEnum());
            if (!m_loading) emit configChanged();
          });
  m_globalEnumTable->setCellWidget(row, 1, enumCombo);
  m_globalEnumTable->setItem(row, 2, new QTableWidgetItem);
  updateGlobalEnumRow(row);
}

QVector<JsonTableGlobalEnumRef> JsonTableDesigner::collectGlobalEnumRefs() const {
  QVector<JsonTableGlobalEnumRef> refs;
  for (int r = 0; r < m_globalEnumTable->rowCount(); ++r) {
    const QString column = cellWidgetText(m_globalEnumTable, r, 0);
    const QString enumName = cellWidgetText(m_globalEnumTable, r, 1);
    if (column.isEmpty() && enumName.isEmpty()) continue;
    JsonTableGlobalEnumRef ref;
    ref.column = column;
    ref.enumName = enumName;
    refs.append(ref);
  }
  return refs;
}

void JsonTableDesigner::updateGlobalEnumRow(int row) {
  if (row < 0 || row >= m_globalEnumTable->rowCount()) return;
  auto *item = m_globalEnumTable->item(row, 2);
  if (!item) {
    item = new QTableWidgetItem;
    m_globalEnumTable->setItem(row, 2, item);
  }
  const QString enumName = cellWidgetText(m_globalEnumTable, row, 1);
  if (enumName.isEmpty()) {
    item->setText(QStringLiteral("—"));
    item->setToolTip(QString());
    item->setForeground(AuiStyle::mutedTextColor());
  } else if (m_globalEnumPreviews.contains(enumName)) {
    const QString preview = m_globalEnumPreviews.value(enumName);
    item->setText(preview);
    item->setToolTip(preview);
    item->setForeground(AuiStyle::textColor());
  } else {
    item->setText(QStringLiteral("未定义（.jsonglobalenum 中没有 %1）").arg(enumName));
    item->setToolTip(QStringLiteral("请检查全局枚举文件名 / 枚举 name，或点击“刷新”重新扫描"));
    item->setForeground(AuiStyle::warningColor());
  }
}

void JsonTableDesigner::autoMatchGlobalEnums() {
  QSet<QString> bound;
  for (const auto &ref : collectGlobalEnumRefs()) {
    if (!ref.column.isEmpty()) bound.insert(ref.column);
  }
  QSet<QString> localEnums;
  for (int r = 0; r < m_enumTable->rowCount(); ++r) {
    const QString col = cellWidgetText(m_enumTable, r, 0);
    if (!col.isEmpty()) localEnums.insert(col);
  }
  for (int r = 0; r < m_colsTable->rowCount(); ++r) {
    const QString name = cellText(r, ColColName);
    if (name.isEmpty() || bound.contains(name) || localEnums.contains(name) ||
        !m_globalEnumNames.contains(name)) {
      continue;
    }
    JsonTableGlobalEnumRef ref;
    ref.column = name;
    ref.enumName = name;
    appendGlobalEnumRow(ref);
    bound.insert(name);
  }
}


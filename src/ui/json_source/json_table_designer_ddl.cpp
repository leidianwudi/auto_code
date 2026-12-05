/**
 * @file json_table_designer_ddl.cpp
 * @brief JsonTableDesigner DDL 生成 / 预览 / 执行实现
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
//  DDL 生成 / 预览 / 执行
// ════════════════════════════════════════════════════════════

bool JsonTableDesigner::validateForDdl(QString *err) const {
  const JsonTableTable main = collectTable();
  if (!validatePhysicalSchema(main.tableName, main.tableComment, main.columns, err)) return false;
  if (!validateIndexDefs(main.columns, main.indexes, err)) return false;
  // 派生翻译表同样检查，错误的extKey/langKey/索引不能绕过主表校验。
  if (main.i18n.isEnabled()) {
    const JsonTableTable translated = deriveI18nTable(main);
    if (!validatePhysicalSchema(translated.tableName, translated.tableComment,
                                translated.columns, err)) return false;
    if (!validateIndexDefs(translated.columns, translated.indexes, err)) return false;
  }
  return true;
}

// ════════════════════════════════════════════════════════════
//  交叉校验 / 列名候选刷新
// ════════════════════════════════════════════════════════════

bool JsonTableDesigner::validateCrossRefs(QString *err) const {
  if (m_frontendCheck->isChecked() && !m_adminPage->validate(err)) return false;
  return TableSchema::validateCrossRefs(collectTable(), m_config, m_config.tables,
                                        m_table.tableName, err);
}

void JsonTableDesigner::refreshColumnCandidates() {
  // 本表列名（枚举列/全局枚举列/联表外键列/编辑列候选）
  QStringList names;
  for (int r = 0; r < m_colsTable->rowCount(); ++r) {
    const QString n = cellText(r, ColColName);
    if (!n.isEmpty()) names.append(n);
  }
  // 读模型 ref 候选 = 本表列名 + 联表输出别名（joinTables 新格式）
  //                  + 旧格式 ManyToOne 联表的「引用名.目标列」
  QStringList refCands = names;
  for (const auto &j : collectJoins()) {
    for (const auto &c : j.cols) {
      if (!c.col.isEmpty()) refCands.append(joinOutputAlias(j.table, c));
    }
  }
  for (const auto &j : m_table.joinTable) {
    if (!j.isJoinRelations || j.joinType != QStringLiteral("ManyToOne") ||
        j.joinEnClassPro.isEmpty()) {
      continue;
    }
    for (const auto &t : m_config.tables) {
      if (t.modelName != j.joinEnClass) continue;
      for (const auto &c : t.columns) {
        if (!c.name.isEmpty()) refCands.append(j.joinEnClassPro + QLatin1Char('.') + c.name);
      }
      break;
    }
  }
  // 枚举列 / 全局枚举绑定字段列候选走常驻下拉控件（遍历行设置预设）
  for (int r = 0; r < m_enumTable->rowCount(); ++r) {
    if (auto *c = dynamic_cast<AuiCellEditCombo *>(m_enumTable->cellWidget(r, 0)))
      c->setPresets(names);
  }
  for (int r = 0; r < m_globalEnumTable->rowCount(); ++r) {
    if (auto *c = dynamic_cast<AuiCellEditCombo *>(m_globalEnumTable->cellWidget(r, 0)))
      c->setPresets(names);
  }
  refreshJoinCandidates();
  // 字段呈现「字段引用」列 = 行身份标识（纯文本只读，见 appendRow），无候选；
  // 排序候选也不含 i18n 字段——翻译文本跨表排序第一版不支持
  setSortOptions(refCands);
}

void JsonTableDesigner::refreshI18nFieldCandidates() {
  QStringList names;
  const QString trans = m_i18nTableEdit->text().trimmed();
  if (!trans.isEmpty()) {
    for (const auto &t : m_config.tables) {
      if (t.tableName != trans) continue;
      for (const auto &c : t.columns) names.append(c.name);
      break;
    }
  }
  m_i18nFieldOptions = names;
  // 已有行换候选（保留已填文本，不重建）
  for (int r = 0; r < m_i18nFieldTable->rowCount(); ++r) {
    if (auto *combo = dynamic_cast<AuiCellEditCombo *>(m_i18nFieldTable->cellWidget(r, 0)))
      combo->setPresets(names);
  }
}

QString JsonTableDesigner::toCreateDdl() const {
  return createDdlText(m_nameEdit->text().trimmed(), m_commentEdit->text().trimmed(),
                       collectColumns(), collectIndexes());
}

QString JsonTableDesigner::i18nCreateDdl() const {
  const JsonTableTable main = collectTable();
  if (!main.i18n.isEnabled()) return {};
  // 同目录（含子目录）已有显式翻译表 .jsontable 时不派生（显式配置优先）
  const QString searchDir = m_filePath.isEmpty() ? QStringLiteral(PROJECT_SOURCE_DIR)
                                                 : QFileInfo(m_filePath).absolutePath();
  for (const auto &t : listProjectTables(searchDir)) {
    if (t.tableName == main.i18n.table) return {};
  }
  const JsonTableTable derived = deriveI18nTable(main);
  return createDdlText(derived.tableName, derived.tableComment, derived.columns, derived.indexes);
}

void JsonTableDesigner::previewDdl() {
  QString err;
  if (!validateForDdl(&err)) {
    AuiMessageBox::show(this, QStringLiteral("无法生成 DDL"), err);
    return;
  }
  QString sql = toCreateDdl();
  const QString i18nSql = i18nCreateDdl();
  if (!i18nSql.isEmpty()) sql += QStringLiteral("\n\n") + i18nSql;
  m_ddlView->setPlainText(sql);
}

void JsonTableDesigner::importFromDatabase() {
  const QString table = m_nameEdit->text().trimmed();
  if (table.isEmpty()) {
    AuiMessageBox::show(this, QStringLiteral("无法刷新"), QStringLiteral("请先填写表名"));
    return;
  }

  if (m_dbBusy) return;
  m_dbBusy = true;
  updateDbButtonStates();
  const auto revision = m_revision;
  const JsonTableConfig config = m_config;
  auto *watcher = new QFutureWatcher<DatabaseTableSnapshot>(this);
  connect(
      watcher, &QFutureWatcher<DatabaseTableSnapshot>::finished, this, [this, watcher, revision]() {
        const DatabaseTableSnapshot snapshot = watcher->result();
        watcher->deleteLater();
        m_dbBusy = false;
        updateDbButtonStates();
        if (!snapshot.error.isEmpty()) {
          AuiMessageBox::show(this, QStringLiteral("刷新失败"), snapshot.error);
          return;
        }
        if (revision != m_revision) {
          AuiMessageBox::show(this, QStringLiteral("配置已变化"),
                              QStringLiteral("读取期间配置已被修改，本次结果未应用，请重新刷新。"));
          return;
        }
        applyDatabaseSnapshot(snapshot);
      });
  watcher->setFuture(QtConcurrent::run(
      [config, table]() { return TableDatabaseService::readTable(config, table); }));
}

void JsonTableDesigner::applyDatabaseSnapshot(const DatabaseTableSnapshot &snapshot) {
  const QString table = m_nameEdit->text().trimmed();
  const auto &dbColumns = snapshot.columns;
  const auto &dbIndexes = snapshot.indexes;
  const QString &dbComment = snapshot.comment;
  const bool indexQueryOk = snapshot.indexQueryOk;
  // 差异计算：当前配置 vs 数据库（排除列跳过，但会在预览中标记）
  const QVector<JsonTableColumn> currentColumns = collectColumns();
  const QVector<JsonTableIndex> currentIndexes = collectIndexes();
  const QString currentComment = m_commentEdit->text().trimmed();
  const QStringList initialExcluded = splitCsv(m_excludeEdit->text());
  const QVector<ImportDiffEntry> entries =
      buildImportDiffEntries(currentColumns, dbColumns, initialExcluded);
  const QVector<IndexDiffEntry> indexEntries =
      indexQueryOk ? buildIndexDiffEntries(currentIndexes, dbIndexes) : QVector<IndexDiffEntry>();
  const bool commentDiffers = !dbComment.isEmpty() && dbComment != currentComment;
  if (entries.isEmpty() && indexEntries.isEmpty() && !commentDiffers) {
    AuiMessageBox::show(this, QStringLiteral("刷新结构"),
                        QStringLiteral("结构与数据库一致，无需刷新。"));
    return;
  }

  const ImportDiffResult result = runImportDiffDialog(this, table, entries, indexEntries,
                                                      currentComment, dbComment, initialExcluded);
  if (!result.accepted) return;

  // 应用选择：现有列保序；新增列按数据库顺序追加；删除列仅在勾选时移除。
  // 非数据库属性（显示标题 / 列级取值域）按原列保真，不随刷新改写
  QHash<QString, JsonTableColumn> dbByKey;
  for (const auto &col : dbColumns) {
    dbByKey.insert(col.name.toLower(), col);
  }
  QHash<QString, JsonTableColumn> origByKey;
  for (const auto &col : m_table.columns) {
    origByKey.insert(col.name.toLower(), col);
  }
  QVector<JsonTableColumn> nextColumns;
  for (const auto &cur : currentColumns) {
    const QString key = cur.name.toLower();
    const auto origIt = origByKey.constFind(key);
    if (dbByKey.contains(key) && result.applyByKey.value(key, false)) {
      // 物理属性取数据库值，设计器侧属性按原列保留
      JsonTableColumn merged = dbByKey.value(key);
      if (origIt != origByKey.constEnd()) {
        merged.title = origIt->title;
        merged.hidden = origIt->hidden;
        merged.extra = origIt->extra;
        merged.domainType = origIt->domainType;
        merged.domainSourceFile = origIt->domainSourceFile;
        merged.domainSourceId = origIt->domainSourceId;
        merged.domainUrl = origIt->domainUrl;
        // 标题由列注释派生时，数据库更新注释会让字段呈现标题跳变：把原显示
        // 标题固化为显式 title，保证刷新后标题不变
        if (merged.title.isEmpty() && !origIt->comment.isEmpty() &&
            merged.comment != origIt->comment) {
          merged.title = origIt->comment;
        }
      }
      nextColumns.append(merged);
    } else if (!dbByKey.contains(key) && result.applyByKey.value(key, false)) {
      // 删除列已勾选：不保留（前端引用由 cleanRemovedColumnRefs 清理）
    } else {
      JsonTableColumn keep = cur;
      if (origIt != origByKey.constEnd()) {
        keep.title = origIt->title;
        keep.domainType = origIt->domainType;
        keep.domainSourceFile = origIt->domainSourceFile;
        keep.domainSourceId = origIt->domainSourceId;
        keep.domainUrl = origIt->domainUrl;
      }
      nextColumns.append(keep);
    }
  }
  QSet<QString> keptKeys;
  for (const auto &col : nextColumns) {
    keptKeys.insert(col.name.toLower());
  }
  for (const auto &db : dbColumns) {
    const QString key = db.name.toLower();
    if (keptKeys.contains(key)) continue;
    if (result.applyByKey.value(key, false)) nextColumns.append(db);
  }

  // 索引应用（索引查询失败时保持原索引，不做任何删除）
  QVector<JsonTableIndex> nextIndexes = currentIndexes;
  if (indexQueryOk) {
    QHash<QString, JsonTableIndex> dbIndexByKey;
    for (const auto &index : dbIndexes) {
      dbIndexByKey.insert(index.name.toLower(), index);
    }
    nextIndexes.clear();
    for (const auto &cur : currentIndexes) {
      const QString key = cur.name.toLower();
      if (dbIndexByKey.contains(key)) {
        if (result.indexApplyByKey.value(key, false)) {
          JsonTableIndex fromDb = dbIndexByKey.value(key);
          // 数据库 STATISTICS 不含 WITH PARSER：同名列沿用现有解析器配置
          if (fromDb.isFulltext() && fromDb.parser.isEmpty()) fromDb.parser = cur.parser;
          nextIndexes.append(fromDb);
        } else {
          nextIndexes.append(cur);
        }
      } else if (!result.indexApplyByKey.value(key, false)) {
        nextIndexes.append(cur);  // 删除索引默认保留
      }
    }
    QSet<QString> keptIndexKeys;
    for (const auto &index : nextIndexes) {
      keptIndexKeys.insert(index.name.toLower());
    }
    for (const auto &index : dbIndexes) {
      const QString key = index.name.toLower();
      if (keptIndexKeys.contains(key)) continue;
      if (result.indexApplyByKey.value(key, false)) nextIndexes.append(index);
    }
  }

  int appliedAdded = 0;
  int appliedModified = 0;
  int appliedRemoved = 0;
  QStringList removedColumns;
  for (const auto &e : entries) {
    if (!result.applyByKey.value(e.name.toLower(), false)) continue;
    switch (e.kind) {
      case ImportDiffKind::Added:
        ++appliedAdded;
        break;
      case ImportDiffKind::Modified:
        ++appliedModified;
        break;
      case ImportDiffKind::Removed:
        ++appliedRemoved;
        removedColumns << e.name;
        break;
      default:
        break;
    }
  }
  int appliedIndexAdded = 0;
  int appliedIndexModified = 0;
  int appliedIndexRemoved = 0;
  for (const auto &e : indexEntries) {
    if (!result.indexApplyByKey.value(e.name.toLower(), false)) continue;
    switch (e.kind) {
      case ImportDiffKind::Added:
        ++appliedIndexAdded;
        break;
      case ImportDiffKind::Modified:
        ++appliedIndexModified;
        break;
      case ImportDiffKind::Removed:
        ++appliedIndexRemoved;
        break;
      default:
        break;
    }
  }

  // 模型回填：以当前编辑内容为基底，只替换数据库来源的信息（列物理属性 /
  // 索引 / 表注释 / 排除列）；字段呈现、联表、按钮、多语言等设计器配置不重建，
  // 避免从数据库刷新时改写非数据库信息
  JsonTableTable updated = collectTable();
  updated.columns = nextColumns;
  if (indexQueryOk) updated.indexes = nextIndexes;
  if (result.applyTableComment && !dbComment.isEmpty()) updated.tableComment = dbComment;
  setExcludedColumns(&updated, result.excludedColumns);
  const RefCleanupStats cleanup = cleanRemovedColumnRefs(&updated, removedColumns);

  load(updated, m_config, m_filePath);
  emit configChanged();
  updateValidateStatus();

  QString msg = QStringLiteral("已应用 %1 项列变更（新增 %2 / 修改 %3 / 删除 %4）。")
                    .arg(appliedAdded + appliedModified + appliedRemoved)
                    .arg(appliedAdded)
                    .arg(appliedModified)
                    .arg(appliedRemoved);
  if (indexQueryOk) {
    msg += QStringLiteral("\n索引：新增 %1 / 修改 %2 / 删除 %3。")
               .arg(appliedIndexAdded)
               .arg(appliedIndexModified)
               .arg(appliedIndexRemoved);
  } else {
    msg += QStringLiteral("\n索引结构读取失败，本次未同步索引。");
  }
  if (cleanup.total() > 0) {
    msg += QStringLiteral("\n已清理前端引用 %1 处（%2）。")
               .arg(cleanup.total())
               .arg(cleanup.summary());
  }
  if (!result.excludedColumns.isEmpty()) {
    msg += QStringLiteral("\n排除列：%1").arg(result.excludedColumns.join(QStringLiteral(", ")));
  }
  AuiMessageBox::show(this, QStringLiteral("刷新完成"), msg);
}

void JsonTableDesigner::executeCreateTable() {
  if (m_dbBusy) return;
  QString err;
  if (!validateForDdl(&err)) {
    AuiMessageBox::show(this, QStringLiteral("无法执行建表"), err);
    return;
  }
  // 主表 + 派生翻译表（启用 i18n 且同目录无显式翻译表配置时附带建表）
  QStringList sqls;
  sqls << toCreateDdl();
  const QString i18nSql = i18nCreateDdl();
  if (!i18nSql.isEmpty()) sqls << i18nSql;
  m_ddlView->setPlainText(sqls.join(QStringLiteral("\n\n")));

  if (!AuiMessageBox::confirm(this, QStringLiteral("执行建表"),
                              QStringLiteral("将在数据库「%1」执行 CREATE TABLE（%2 张表）。\n"
                                             "执行前请确认 DDL 预览内容，操作不会自动回滚。")
                                  .arg(m_config.dbDatabase)
                                  .arg(sqls.size())))
    return;

  m_dbBusy = true;
  updateDbButtonStates();
  const JsonTableConfig config = m_config;
  auto *watcher = new QFutureWatcher<DatabaseWriteResult>(this);
  connect(watcher, &QFutureWatcher<DatabaseWriteResult>::finished, this, [this, watcher]() {
    const DatabaseWriteResult result = watcher->result();
    watcher->deleteLater();
    m_dbBusy = false;
    updateDbButtonStates();
    if (!result.error.isEmpty()) {
      AuiMessageBox::show(this, QStringLiteral("建表失败"),
                          QStringLiteral("已完成 %1 条 DDL，后续执行失败：\n%2")
                              .arg(result.completedCount)
                              .arg(result.error));
    } else {
      AuiMessageBox::show(this, QStringLiteral("建表成功"),
                          QStringLiteral("已完成 %1 条 DDL。").arg(result.completedCount));
    }
  });
  watcher->setFuture(QtConcurrent::run(
      [config, sqls]() { return TableDatabaseService::executeDdl(config, sqls); }));
}


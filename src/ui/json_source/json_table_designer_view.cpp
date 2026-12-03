/**
 * @file json_table_designer_view.cpp
 * @brief JsonTableDesigner 字段呈现（三视图双向映射 + 字段设置面板）实现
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

/// @brief 字段呈现表格两行交换（from/to 相邻行）
/// 查询模式值持久化在引用条目 +27，其余列（含只读的「字段引用」文本条目）
/// 整行 takeItem 搬运（复选框/⚙/行内元数据随条目保留），全程块信号
/// @return 是否交换成功；选中目标行与广播由 AuiRowMoveButtons 统一完成
bool JsonTableDesigner::swapViewRows(int from, int to) {
  if (from == to || from < 0 || to < 0 || from >= m_viewTable->rowCount() ||
      to >= m_viewTable->rowCount())
    return false;
  // 交换全程块信号：逐列 setItem 触发的 itemChanged 会中途跑
  // refreshViewCfgSummary（把 i18n 行的「🌐 多语言」徽标覆盖成普通摘要）、
  // 连发 configChanged；成功后由调用方（组件）显式广播一次
  m_viewTable->blockSignals(true);
  for (int c = 0; c < UColCount; ++c) {
    if (c == UColQuery) {
      // 查询模式列：cellWidget 固定在行位置，模式值持久化在引用条目 +27，
      // 循环外按条目数据重置显示（见下方），此处跳过
      continue;
    }
    // 含「字段引用」只读文本条目：整条 takeItem 搬运（文本+元数据一起走；
    // 引用列已无常驻下拉，旧版「item 与 indexWidget 冲突」不复存在）
    QTableWidgetItem *it1 = m_viewTable->takeItem(from, c);
    QTableWidgetItem *it2 = m_viewTable->takeItem(to, c);
    m_viewTable->setItem(from, c, it2);
    m_viewTable->setItem(to, c, it1);
  }
  m_viewTable->blockSignals(false);
  // 查询模式下拉固定在行位置（cellWidget 不随条目走），模式值已随引用条目
  // （+27）交换 → 按条目数据重置两行显示（i18n 行 +27 恒 none = 不查询）
  for (int r : {from, to}) {
    auto *mc = dynamic_cast<AuiCellEditCombo *>(m_viewTable->cellWidget(r, UColQuery));
    if (!mc) continue;
    const QString queryMode = m_viewTable->item(r, UColRef)
                            ? m_viewTable->item(r, UColRef)->data(Qt::UserRole + 27).toString()
                            : QString();
    mc->setText(queryModeDisplay(queryMode.isEmpty() ? QStringLiteral("none") : queryMode));
  }
  // 字段引用列只读文本框同样固定在行位置（cellWidget 不随条目走），条目已随
  // takeItem 交换 → 按条目文本重置两行显示
  for (int r : {from, to}) {
    auto *e = dynamic_cast<AuiCellReadBox *>(m_viewTable->cellWidget(r, UColRef));
    if (!e) continue;
    const auto *it = m_viewTable->item(r, UColRef);
    if (it) e->setText(it->text());
  }
  // 标题列只读行（i18n / 联表）同样挂只读控件：交换后按每行的只读性校正
  //（只读 item 无 ItemIsEditable；cellWidget 固定行位，须移除/重建/同步文本）
  for (int r : {from, to}) {
    auto *titleIt = m_viewTable->item(r, UColTitle);
    const bool ro = titleIt && !titleIt->flags().testFlag(Qt::ItemIsEditable);
    auto *rb = dynamic_cast<AuiCellReadBox *>(m_viewTable->cellWidget(r, UColTitle));
    if (ro && !rb) {
      if (m_viewTable->cellWidget(r, UColTitle)) m_viewTable->removeCellWidget(r, UColTitle);
      auto *fresh = new AuiCellReadBox(m_viewTable, r, UColTitle, titleIt->text());
      fresh->setTip(titleIt->toolTip());
      m_viewTable->setCellWidget(r, UColTitle, fresh);
    } else if (!ro && rb) {
      m_viewTable->removeCellWidget(r, UColTitle);
    } else if (ro && rb) {
      rb->setText(titleIt->text());
    }
  }
  return true;
}

// 其余配置表（排序 / 操作按钮 / 联表 / 枚举主从表）的上移/下移动作
// 已在各工具行创建处直接绑定到 AuiRowMoveButtons，不再保留单独的 moveXxx 实现。

// ════════════════════════════════════════════════════════════
//  字段呈现（统一表格：三视图双向映射 + ⚙ 字段设置面板）
// ════════════════════════════════════════════════════════════

/// @brief 配置摘要（对齐 jsonvue 配置列：一行式只读展示关键设置）
/// 形如 "取值域数据源 dropurl, 显示:image, 编辑:select, 列宽:120"；
/// 空值按缺省语义显示（displayType 空=text、widget 空=text、未配置不显示该段）；
/// domainType 来自列级取值域（物理列）——⚙ 面板取值域区
static QString viewCfgSummary(const JsonTableSelCol &sc, const JsonTableEditCol &ec,
                              const QString &domainType, bool inForm = true,
                              bool noOutput = false) {
  QStringList parts;
  if (noOutput) {
    parts << QStringLiteral("不输出");
  }
  if (!domainType.isEmpty()) {
    parts << (QStringLiteral("取值域:") + domainType);
  }
  parts << (QStringLiteral("列表样式:") +
            (sc.displayType.isEmpty() ? QStringLiteral("text") : sc.displayType));
  parts << (QStringLiteral("表单控件:") + (ec.widget.isEmpty() ? QStringLiteral("text") : ec.widget));
  // 表单可编辑状态（仅进编辑表单的列显示；联表输出列固定只读展示）
  if (inForm) {
    parts << (ec.editEditable ? QStringLiteral("表单可编辑") : QStringLiteral("表单只读"));
  }
  if (sc.width > 0) {
    parts << (QStringLiteral("列宽:") + QString::number(sc.width));
  }
  return parts.join(QStringLiteral(", "));
}

void JsonTableDesigner::fillViewTable() {
  m_viewTable->setRowCount(0);
  // 联表上下文：引用名 → {目标表名, 主键, 列类型, 列注释}（行填充/⚙面板共用）
  struct JoinCtx {
    QString tableName;
    QString pk;
    QHash<QString, QString> types;
    QHash<QString, QString> comments;
  };
  QHash<QString, JoinCtx> joins;
  for (const auto &j : m_table.joinTable) {
    if (!j.isJoinRelations || j.joinType != QStringLiteral("ManyToOne") ||
        j.joinEnClassPro.isEmpty()) {
      continue;
    }
    for (const auto &t : m_config.tables) {
      if (t.modelName != j.joinEnClass) continue;
      JoinCtx ctx;
      ctx.tableName = t.tableName;
      ctx.pk = j.joinPk.isEmpty() ? QStringLiteral("id") : j.joinPk;
      for (const auto &c : t.columns) {
        ctx.types.insert(c.name, c.mysqlType);
        ctx.comments.insert(c.name, c.comment);
      }
      joins.insert(j.joinEnClassPro, ctx);
      break;
    }
  }
  // 新格式联表输出别名：ref（表名_列名）→ 显示标题（联表页配置，单一来源；
  // 空 = 回退目标列注释）。字段呈现的联表行自动跟随此处声明
  QSet<QString> aliasRefs;
  QSet<QString> aliasEnumRefs;           // 别名 → 目标表配置了表内枚举（⚙ 自动推导）
  QHash<QString, QString> aliasTitles;   // 别名 → 联表页标题（label；空 = 未配置）
  QHash<QString, QString> aliasTypes;    // 别名 → 目标列 mysqlType（⚙ 自动推导提示）
  m_aliasComments.clear();               // 别名 → 目标列注释（标题回退；成员缓存，
                                         // 供联表页显示标题编辑时的实时联动回退查询）
  if (!m_table.joinTables.isEmpty()) {
    const QString joinDir = m_filePath.isEmpty() ? QStringLiteral(PROJECT_SOURCE_DIR)
                                                 : QFileInfo(m_filePath).absolutePath();
    QHash<QString, QHash<QString, QString>> targetComments;  // 表名 → 列注释
    QHash<QString, QHash<QString, QString>> targetTypes;     // 表名 → 列类型
    QHash<QString, QSet<QString>> targetEnumCols;            // 表名 → 表内枚举列
    for (const auto &t : listProjectTables(joinDir)) {
      QHash<QString, QString> cm;
      QHash<QString, QString> ct;
      for (const auto &c : t.columns) {
        cm.insert(c.name, c.comment);
        ct.insert(c.name, c.mysqlType);
      }
      QSet<QString> es;
      for (const auto &e : t.enums) es.insert(e.column);
      targetComments.insert(t.tableName, cm);
      targetTypes.insert(t.tableName, ct);
      targetEnumCols.insert(t.tableName, es);
    }
    for (const auto &js : m_table.joinTables) {
      const auto tc = targetComments.constFind(js.table);
      const auto tt = targetTypes.constFind(js.table);
      const auto te = targetEnumCols.constFind(js.table);
      for (const auto &c : js.cols) {
        const QString alias = joinOutputAlias(js.table, c);
        aliasRefs.insert(alias);
        aliasTitles.insert(alias, c.label);
        if (tc != targetComments.constEnd() && tc.value().contains(c.col)) {
          m_aliasComments.insert(alias, tc.value().value(c.col));
        }
        if (tt != targetTypes.constEnd() && tt.value().contains(c.col)) {
          aliasTypes.insert(alias, tt.value().value(c.col));
        }
        // 与生成端 aliasMeta 一致：目标表 enums[] 命中该列 → 别名自动继承枚举
        if (te != targetEnumCols.constEnd() && te.value().contains(c.col)) {
          aliasEnumRefs.insert(alias);
        }
      }
    }
  }
  // 三视图配置索引（ref → 项）
  QHash<QString, JsonTableSelCol> selOf;
  for (const auto &c : m_table.selCols) selOf.insert(c.ref, c);
  QHash<QString, JsonTableQueryCol> queryOf;  // 命中模式（后写覆盖，同 ref 多模式罕见）
  for (const auto &c : m_table.selColsEq) queryOf.insert(c.ref, c);
  for (const auto &c : m_table.selColsLike) queryOf.insert(c.ref, c);
  for (const auto &c : m_table.selColsGap) queryOf.insert(c.ref, c);
  QHash<QString, JsonTableEditCol> editOf;
  for (const auto &e : m_table.editCols) editOf.insert(e.ref, e);
  // i18n 平铺字段（多语言行）：字段名 → 自定义标题（标题回退链与生成端一致）
  QHash<QString, QString> i18nLabels;
  for (const auto &f : m_table.i18n.fields) {
    if (!f.name.isEmpty()) i18nLabels.insert(f.name, f.label);
  }
  // 物理列注释（标题回退用）
  QHash<QString, QString> colComments;
  QHash<QString, QString> colTypes;
  for (const auto &c : m_table.columns) {
    colComments.insert(c.name, c.comment);
    colTypes.insert(c.name, c.mysqlType);
  }
  QHash<QString, QString> colTitles;
  for (const auto &c : m_table.columns) colTitles.insert(c.name, c.title);
  QSet<QString> enumCols;  ///< 表内枚举列（自动推导为标签/下拉）
  for (const auto &e : m_table.enums) enumCols.insert(e.column);
  QHash<QString, bool> colHidden;  ///< 列是否「不输出」（实体 json:"-"）
  for (const auto &c : m_table.columns) colHidden.insert(c.name, c.hidden);

  // 模式判定需区分键归属，循环三键填 mode2（ref → {mode, visible}）
  QHash<QString, QPair<QString, bool>> mode2;
  for (const auto &c : m_table.selColsEq) mode2.insert(c.ref, {QStringLiteral("eq"), c.visible});
  for (const auto &c : m_table.selColsLike)
    mode2.insert(c.ref, {QStringLiteral("like"), c.visible});
  for (const auto &c : m_table.selColsGap) mode2.insert(c.ref, {QStringLiteral("gap"), c.visible});

  auto appendRow = [&](const QString &ref, bool isJoinRow, bool isI18nRow) {
    const int row = m_viewTable->rowCount();
    m_viewTable->insertRow(row);
    // 标题（生效值）：i18n 行 = i18n.fields[].label（单一来源：多语言页「显示标题」，
    // 不查 selCols.label——历史固化值已废弃）；新格式联表行 = 联表页标题（单一来源，
    // aliasTitles）> 目标列注释 > 别名；其余行 = selCols.label > 列定义 title
    // > 列注释(本表/联表目标列) > ref
    QString title;
    const auto selIt = selOf.constFind(ref);
    const bool isAliasRow = aliasRefs.contains(ref);
    if (isI18nRow) {
      title = (i18nLabels.contains(ref) && !i18nLabels.value(ref).isEmpty())
                  ? i18nLabels.value(ref)
                  : ref;
    } else if (isAliasRow) {
      // 联表页标题优先（不查 selCols.label——字段呈现的联表行标题不固化）
      title = (aliasTitles.contains(ref) && !aliasTitles.value(ref).isEmpty())
                  ? aliasTitles.value(ref)
                  : QString();
      if (title.isEmpty() && m_aliasComments.contains(ref)) {
        title = m_aliasComments.value(ref);
      }
      if (title.isEmpty()) title = ref;
    } else if (selIt != selOf.constEnd() && !selIt.value().label.isEmpty()) {
      title = selIt.value().label;
    } else if (colTitles.contains(ref) && !colTitles.value(ref).isEmpty()) {
      title = colTitles.value(ref);
    } else if (isJoinRow) {
      const int dot = ref.indexOf(QLatin1Char('.'));
      if (dot > 0) {
        const QString pro = ref.left(dot);
        const QString cn = ref.mid(dot + 1);
        const auto jc = joins.constFind(pro);
        if (jc != joins.constEnd() && jc.value().comments.contains(cn)) {
          title = jc.value().comments.value(cn);
        }
      }
      if (title.isEmpty()) title = ref;
    } else if (editOf.contains(ref) && !editOf.value(ref).label.isEmpty()) {
      title = editOf.value(ref).label;
    } else if (colComments.contains(ref) && !colComments.value(ref).isEmpty()) {
      title = colComments.value(ref);
    } else {
      title = ref;
    }
    // 条目存文本（行身份，只读）+ 元数据槽位（⚙ 面板读写，collectViewTable 落三视图）
    auto *refItem = new QTableWidgetItem;
    refItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);  // 行身份标识，只读
    // 物理列/联表目标列类型（+28）：⚙ 字段设置用于自动推导提示与控件过滤。
    QString mysqlType;
    if (isAliasRow) {
      mysqlType = aliasTypes.value(ref);
    } else if (!isI18nRow) {
      mysqlType = colTypes.value(ref);
      if (mysqlType.isEmpty() && isJoinRow) {
        const int dot = ref.indexOf(QLatin1Char('.'));
        if (dot > 0) {
          const auto jc = joins.constFind(ref.left(dot));
          if (jc != joins.constEnd()) mysqlType = jc.value().types.value(ref.mid(dot + 1));
        }
      }
    }
    refItem->setData(Qt::UserRole + 28, mysqlType);
    // 联表输出别名行：目标表 enums[] 命中时与生成端一样自动推导（只读标记）
    const bool rowHasEnum = isAliasRow ? aliasEnumRefs.contains(ref) : enumCols.contains(ref);
    refItem->setData(Qt::UserRole + 29, (!isI18nRow && rowHasEnum) ? 1 : 0);
    const auto selMeta = selOf.value(ref);
    const auto editMeta = editOf.value(ref);
    refItem->setData(Qt::UserRole + 1, selMeta.width > 0 ? selMeta.width : 0);  // 列宽
    refItem->setData(Qt::UserRole + 2, editMeta.widget);                        // 控件类型
    // 列表展示/上传绑定/缩略图（⚙ 面板读写；collectViewTable 落三视图）
    refItem->setData(Qt::UserRole + 4, selMeta.displayType);  // 展示类型
    refItem->setData(Qt::UserRole + 5,
                     selMeta.listThumbWidth > 0 ? selMeta.listThumbWidth : 0);  // 列表缩略图宽
    refItem->setData(Qt::UserRole + 6,
                     selMeta.listThumbHeight > 0 ? selMeta.listThumbHeight : 0);  // 列表缩略图高
    refItem->setData(Qt::UserRole + 7, editMeta.uploadSourceFile);                // 上传预设文件
    refItem->setData(Qt::UserRole + 8, editMeta.uploadSourceId);                  // 上传预设 id
    refItem->setData(Qt::UserRole + 9,
                     editMeta.editThumbWidth > 0 ? editMeta.editThumbWidth : 0);  // 编辑缩略图宽
    refItem->setData(Qt::UserRole + 10,
                     editMeta.editThumbHeight > 0 ? editMeta.editThumbHeight : 0);  // 编辑缩略图高
    // 列级取值域（物理列；+11..+14 暂存，collectTable 回写 columns）
    QString dType, dFile, dId, dUrl;
    for (const auto &c : m_table.columns) {
      if (c.name == ref) {
        dType = c.domainType;
        dFile = c.domainSourceFile;
        dId = c.domainSourceId;
        dUrl = c.domainUrl;
        break;
      }
    }
    refItem->setData(Qt::UserRole + 11, dType);
    refItem->setData(Qt::UserRole + 12, dFile);
    refItem->setData(Qt::UserRole + 13, dId);
    refItem->setData(Qt::UserRole + 14, dUrl);
    // 编辑表单精细参数（+15..+23；⚙ 面板读写，collectViewTable 落 editCols）
    refItem->setData(Qt::UserRole + 15, editMeta.placeholder);
    refItem->setData(Qt::UserRole + 16, editMeta.maxlength > 0 ? editMeta.maxlength : 0);
    refItem->setData(Qt::UserRole + 17, editMeta.textareaRows > 0 ? editMeta.textareaRows : 0);
    refItem->setData(Qt::UserRole + 18, editMeta.minValue != 0 ? editMeta.minValue : 0);
    refItem->setData(Qt::UserRole + 19, editMeta.maxValue != 0 ? editMeta.maxValue : 0);
    refItem->setData(Qt::UserRole + 20, editMeta.precision > 0 ? editMeta.precision : 0);
    refItem->setData(Qt::UserRole + 21, editMeta.dateFormat);
    refItem->setData(Qt::UserRole + 22, editMeta.formSpan > 0 ? editMeta.formSpan : 0);
    refItem->setData(Qt::UserRole + 23, editMeta.formDefaultValue);
    m_viewTable->setItem(row, UColRef, refItem);
    const QString sourceLabel = isJoinRow ? QStringLiteral("联表") :
        isI18nRow ? QStringLiteral("多语言") : QStringLiteral("数据库");
    // 引用列 = 行身份标识（行集由字段表格/联表声明/多语言 fields 派生），
    // 纯文本不可编辑（可选中复制）：改 ref 会让行元数据错位、配置丢失
    refItem->setText(ref);
    // 引用列常驻只读文本框（通用只读单元格控件 AuiCellReadBox）：item 仍是
    // 数据源（元数据/查询模式 +27 等全在条目上），widget 纯显示——无边框透
    // 明贴合、单击聚焦背景变色、拖选/双击选词/Ctrl+C 与可编辑输入框一致。
    // 原「来源」列去掉后，来源信息挂到该单元格的悬停提示，避免丢失接口/临时字段区分。
    auto *refBox = new AuiCellReadBox(m_viewTable, row, UColRef, ref);
    refBox->setTip(QStringLiteral("来源：") + sourceLabel);
    m_viewTable->setCellWidget(row, UColRef, refBox);
    // i18n 行标题只读（单一来源 = 多语言页「显示标题」）；新格式联表行标题只读
    //（单一来源 = 联表页「显示标题」）——此处改动均不会落盘
    auto *titleItem = new QTableWidgetItem(title);
    const bool titleReadOnly = isI18nRow || isAliasRow;
    if (isI18nRow) {
      titleItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
      titleItem->setToolTip(QStringLiteral("多语言字段标题在「多语言」页的显示标题列配置"));
    } else if (isAliasRow) {
      titleItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
      titleItem->setToolTip(QStringLiteral("联表列标题在「联表」页的显示标题列配置"));
    }
    m_viewTable->setItem(row, UColTitle, titleItem);
    // 只读标题行（i18n / 联表）：与引用列同一通用只读控件——单击整格选中变色、
    // 双击进入可拖选复制的编辑态（只读 item 在 QSS 下无选中高亮，须挂控件）
    if (titleReadOnly) {
      auto *rb = new AuiCellReadBox(m_viewTable, row, UColTitle, title);
      rb->setTip(titleItem->toolTip());
      m_viewTable->setCellWidget(row, UColTitle, rb);
    }
    // 列表勾选
    auto *listItem = new QTableWidgetItem;
    listItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
    listItem->setCheckState(selOf.contains(ref) ? Qt::Checked : Qt::Unchecked);
    listItem->setTextAlignment(Qt::AlignCenter);
    m_viewTable->setItem(row, UColList, listItem);
    // 查询模式下拉（不查询/精确/模糊/范围/仅接口；只读，文字可拖选复制）；
    // i18n 行无候选（跨表查询第一版不支持，配置区恒显「不查询」）。
    // 模式值持久化在引用条目 +27（cellWidget 固定在行位置，随条目交换/搬运
    // 才不会在行交换时错位/丢失；下拉文本仅显示用，改值时同步回写）
    auto *modeCombo =
        new AuiCellEditCombo(m_viewTable, UColQuery,
                             isI18nRow ? QStringList() : queryModePresets(), this, true);
    QString mode = QStringLiteral("none");
    bool qVisible = true;
    if (const auto mIt = mode2.constFind(ref); mIt != mode2.constEnd()) {
      mode = mIt.value().first;
      qVisible = mIt.value().second;
    }
    if (!qVisible) mode = QStringLiteral("api");
    modeCombo->setText(queryModeDisplay(mode));
    refItem->setData(Qt::UserRole + 27, mode);
    if (isI18nRow) {
      modeCombo->setToolTip(QStringLiteral("多语言字段不支持查询（跨表查询第一版未支持）"));
    }
    modeCombo->valueCommitted = [this, modeCombo] {
      // 按 widget 实例反查所在行（行交换后行号会变，不能捕获 row）
      for (int i = 0; i < m_viewTable->rowCount(); ++i) {
        if (m_viewTable->cellWidget(i, UColQuery) == modeCombo) {
          if (auto *refIt = m_viewTable->item(i, UColRef))
            refIt->setData(Qt::UserRole + 27, queryModeData(modeCombo->text().trimmed()));
          break;
        }
      }
      if (!m_loading) emit configChanged();
    };
    m_viewTable->setCellWidget(row, UColQuery, modeCombo);
    // 展示 / 写入：未配置 editCols 时缺省 true（全列可写可展示）；
    // 联表行固定只读展示（visible=true, writable=false）；
    // i18n 行两勾均不适用（恒进列表、不进编辑表单）→ 灰显提示
    bool showField = true;
    bool writeField = true;
    if (isJoinRow || isI18nRow) {
      writeField = false;
    } else if (const auto eIt = editOf.constFind(ref); eIt != editOf.constEnd()) {
      showField = eIt.value().visible;
      writeField = eIt.value().writable;
    }
    auto makeCheck = [](bool on) {
      auto *it = new QTableWidgetItem;
      it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
      it->setCheckState(on ? Qt::Checked : Qt::Unchecked);
      it->setTextAlignment(Qt::AlignCenter);
      return it;
    };
    if (isI18nRow) {
      auto *sItem = makeCheck(true);
      sItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
      sItem->setToolTip(QStringLiteral("多语言字段恒进列表（生成端按 i18n 配置输出）"));
      m_viewTable->setItem(row, UColVisible, sItem);
      auto *wItem = makeCheck(false);
      wItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
      wItem->setToolTip(QStringLiteral("多语言字段不进编辑表单（由 write 页语言 Tab 承接）"));
      m_viewTable->setItem(row, UColWritable, wItem);
    } else if (isJoinRow) {
      // 联表行写入列灰显「—」不可点（与输出列「—」视觉一致）：写入是主表列
      // 能力，联表输出列只读展示、输出内容由「联表」页配置 → 勾选无意义；
      // 原未勾选复选框可点，误点会把联表别名收进 editCols.writable
      m_viewTable->setItem(row, UColVisible, makeCheck(showField));
      auto *wItem = new QTableWidgetItem(QStringLiteral("—"));
      wItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
      wItem->setTextAlignment(Qt::AlignCenter);
      wItem->setToolTip(
          QStringLiteral("联表输出列不进写入参数 InUpd（输出内容由「联表」页配置）"));
      m_viewTable->setItem(row, UColWritable, wItem);
    } else {
      m_viewTable->setItem(row, UColVisible, makeCheck(showField));
      m_viewTable->setItem(row, UColWritable, makeCheck(writeField));
    }
    // 输出（实体 json）：联表输出列由 joinTables、i18n 平铺字段由翻译表配置
    // 控制 → 本列不适用 → 灰显「—」
    const bool noOutput = (isJoinRow || isI18nRow) ? false : colHidden.value(ref, false);
    if (isJoinRow || isI18nRow) {
      auto *outItem = new QTableWidgetItem(QStringLiteral("—"));
      outItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
      outItem->setTextAlignment(Qt::AlignCenter);
      outItem->setToolTip(isI18nRow ? QStringLiteral("多语言平铺字段：响应内容由翻译表 i18n 配置控制")
                                    : QStringLiteral("联表输出列由「联表」页的输出字段控制"));
      m_viewTable->setItem(row, UColOutput, outItem);
    } else {
      m_viewTable->setItem(row, UColOutput, makeCheck(!noOutput));
    }
    // 配置列（⚙ 与摘要合成一列，对齐 jsonvue；双击单元格打开设置面板）；
    // i18n 行无 ⚙ 面板（不进编辑表单），摘要固定为多语言徽标；联表行加联表
    // 徽标（自绘同色小图标，见 viewBadgeIcon）
    auto *cfgItem = new QTableWidgetItem(
        isI18nRow ? QStringLiteral("⚙ 多语言")
                  : QStringLiteral("⚙ ") +
                        (isJoinRow ? QStringLiteral("联表 · ") : QString()) +
                        viewCfgSummary(selMeta, editMeta, dType, showField, noOutput));
    if (isI18nRow) {
      cfgItem->setIcon(viewBadgeIcon(false));
    } else if (isJoinRow) {
      cfgItem->setIcon(viewBadgeIcon(true));
    }
    cfgItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    m_viewTable->setItem(row, UColCfg, cfgItem);
    // 编辑可编辑/必填槽位（+24/+25；必填在 ⚙ 字段设置面板编辑，联表/i18n 行
    // 不进编辑表单，固定只读不校验）
    refItem->setData(Qt::UserRole + 24,
                     (isJoinRow || isI18nRow)
                         ? 0
                         : (editOf.contains(ref) ? (editOf.value(ref).editEditable ? 1 : 0) : 1));
    refItem->setData(Qt::UserRole + 25,
                     (isJoinRow || isI18nRow)
                         ? 0
                         : (editOf.contains(ref) ? (editOf.value(ref).required ? 1 : 0) : 0));
    // 列表开关（+26；与编辑控件解耦，联表/i18n 行只读）
    refItem->setData(Qt::UserRole + 26,
                     (isJoinRow || isI18nRow)
                         ? 0
                         : (editOf.contains(ref) ? (editOf.value(ref).switchEditable ? 1 : 0) : 0));
  };

  // 行序 = 上次保存的字段呈现行序 > selCols 顺序 > columns 顺序 > i18n 字段；
  // 未列出的 ref（未勾选列表的物理列/仅查询 ref/旧格式联表路径/输出别名）追加在后
  QStringList orderedRefs;
  auto pushRef = [&](const QString &r) {
    if (r.isEmpty() || orderedRefs.contains(r)) return;
    orderedRefs.append(r);
  };
  const QJsonArray viewOrderArr =
      m_table.extra.value(QString::fromLatin1(JsonTableKey::kViewOrder)).toArray();
  for (const auto &v : viewOrderArr) pushRef(v.toString().trimmed());
  for (const auto &sc : m_table.selCols) pushRef(sc.ref);
  for (const auto &c : m_table.columns) pushRef(c.name);
  for (const auto &f : m_table.i18n.fields) pushRef(f.name);
  // 新格式联表输出别名自动入列（跟随「联表」页的输出字段，不再手动添加）
  for (const QString &alias : aliasRefs) pushRef(alias);
  for (auto it = selOf.constBegin(); it != selOf.constEnd(); ++it) pushRef(it.key());
  for (auto it = queryOf.constBegin(); it != queryOf.constEnd(); ++it) pushRef(it.key());
  for (const QString &ref : orderedRefs) {
    const bool isJoin = ref.contains(QLatin1Char('.')) || aliasRefs.contains(ref);
    const bool isI18n = i18nLabels.contains(ref);
    appendRow(ref, isJoin, isI18n);
  }
}

void JsonTableDesigner::collectViewTable(JsonTableTable *out) const {
  out->selCols.clear();
  out->selColsEq.clear();
  out->selColsLike.clear();
  out->selColsGap.clear();
  out->editCols.clear();
  // i18n 平铺字段行：仅进 selCols（列表展示），不进 editCols / 物理列回写
  const bool hasI18n = !m_table.i18n.fields.isEmpty();
  // 新格式联表输出别名集（联表行标题不固化进 selCols.label，单一来源=联表页）
  QSet<QString> aliasRefs;
  for (const auto &js : m_table.joinTables) {
    for (const auto &c : js.cols) {
      if (!c.col.isEmpty()) aliasRefs.insert(joinOutputAlias(js.table, c));
    }
  }
  for (int r = 0; r < m_viewTable->rowCount(); ++r) {
    const QString ref = viewRefText(r);
    if (ref.isEmpty()) continue;
    const bool isI18nRef = hasI18n && [&]() {
      for (const auto &f : m_table.i18n.fields) {
        if (f.name == ref) return true;
      }
      return false;
    }();
    const QString title = cellOf(m_viewTable, r, UColTitle);
    QString widthStr;
    QString widget;
    QString displayType;
    int listThumbW = 0;
    int listThumbH = 0;
    QString uploadFile;
    QString uploadId;
    int editThumbW = 0;
    int editThumbH = 0;
    QString domainType;
    QString domainFile;
    QString domainId;
    QString domainUrl;
    QString placeholder;
    int maxlength = 0;
    int textareaRows = 0;
    double minValue = 0;
    double maxValue = 0;
    int precision = 0;
    QString dateFormat;
    int formSpan = 0;
    QString formDefaultValue;
    if (const QTableWidgetItem *refIt = m_viewTable->item(r, UColRef)) {
      widthStr = refIt->data(Qt::UserRole + 1).toString();
      widget = refIt->data(Qt::UserRole + 2).toString();
      displayType = refIt->data(Qt::UserRole + 4).toString();
      listThumbW = refIt->data(Qt::UserRole + 5).toInt();
      listThumbH = refIt->data(Qt::UserRole + 6).toInt();
      uploadFile = refIt->data(Qt::UserRole + 7).toString();
      uploadId = refIt->data(Qt::UserRole + 8).toString();
      editThumbW = refIt->data(Qt::UserRole + 9).toInt();
      editThumbH = refIt->data(Qt::UserRole + 10).toInt();
      domainType = refIt->data(Qt::UserRole + 11).toString();
      domainFile = refIt->data(Qt::UserRole + 12).toString();
      domainId = refIt->data(Qt::UserRole + 13).toString();
      domainUrl = refIt->data(Qt::UserRole + 14).toString();
      placeholder = refIt->data(Qt::UserRole + 15).toString();
      maxlength = refIt->data(Qt::UserRole + 16).toInt();
      textareaRows = refIt->data(Qt::UserRole + 17).toInt();
      minValue = refIt->data(Qt::UserRole + 18).toDouble();
      maxValue = refIt->data(Qt::UserRole + 19).toDouble();
      precision = refIt->data(Qt::UserRole + 20).toInt();
      dateFormat = refIt->data(Qt::UserRole + 21).toString();
      formSpan = refIt->data(Qt::UserRole + 22).toInt();
      formDefaultValue = refIt->data(Qt::UserRole + 23).toString();
    }
    // 列表视图
    const QTableWidgetItem *listIt = m_viewTable->item(r, UColList);
    if (listIt && listIt->checkState() == Qt::Checked) {
      JsonTableSelCol c;
      c.ref = ref;
      // i18n/联表行标题不固化进 selCols.label（单一来源分别在多语言页/联表页；
      // 固化会让 selCols.label 恒覆盖页面配置，标题改不动）
      if (!isI18nRef && !aliasRefs.contains(ref) && !title.isEmpty() && title != ref)
        c.label = title;
      c.width = widthStr.toInt();
      c.displayType = displayType;
      c.listThumbWidth = listThumbW;
      c.listThumbHeight = listThumbH;
      out->selCols.append(c);
    }
    // 查询视图（模式下拉）：模式值持久化在引用条目 +27（cellWidget 固定在行
    // 位置，行交换/搬运后会错位；条目数据才是权威）。+27 空时回退下拉文本
    QString mode;
    if (const QTableWidgetItem *refIt = m_viewTable->item(r, UColRef))
      mode = refIt->data(Qt::UserRole + 27).toString();
    if (mode.isEmpty()) {
      auto *modeCombo = dynamic_cast<AuiCellEditCombo *>(m_viewTable->cellWidget(r, UColQuery));
      mode = modeCombo ? queryModeData(modeCombo->text().trimmed()) : QStringLiteral("none");
    }
    if (mode != QStringLiteral("none")) {
      JsonTableQueryCol qc;
      qc.ref = ref;
      qc.visible = (mode != QStringLiteral("api"));  // 仅接口 = 后端生成、前端不渲染
      if (mode == QStringLiteral("eq"))
        out->selColsEq.append(qc);
      else if (mode == QStringLiteral("like"))
        out->selColsLike.append(qc);
      else if (mode == QStringLiteral("gap"))
        out->selColsGap.append(qc);
    }
    // 展示 / 写入（列表勾选）与可编辑（⚙ 弹窗配置）三者独立：
    //   展示=false → Vue 不渲染；写入=false → 不进 InUpd；可编辑=false → 表单只读
    const QTableWidgetItem *showIt = m_viewTable->item(r, UColVisible);
    const QTableWidgetItem *writeIt = m_viewTable->item(r, UColWritable);
    const bool showField = showIt ? (showIt->checkState() == Qt::Checked) : true;
    const bool writeField = writeIt ? (writeIt->checkState() == Qt::Checked) : true;
    bool editableField = true;
    if (const QTableWidgetItem *eeIt = m_viewTable->item(r, UColRef))
      editableField = eeIt->data(Qt::UserRole + 24).toInt() != 0;
    const bool isJoinRef = ref.contains(QLatin1Char('.'));
    if (isJoinRef) editableField = false;
    // 必填槽位（+25）：原「必填」列已并入 ⚙ 字段设置面板
    bool requiredField = false;
    if (const QTableWidgetItem *refIt = m_viewTable->item(r, UColRef))
      requiredField = refIt->data(Qt::UserRole + 25).toInt() != 0;
    // 列表开关槽位（+26）：列表渲染 0/1 开关，与编辑控件解耦
    bool switchField = false;
    if (const QTableWidgetItem *refIt = m_viewTable->item(r, UColRef))
      switchField = refIt->data(Qt::UserRole + 26).toInt() != 0;
    if (isJoinRef) switchField = false;
    // 方案 B：editCols 覆盖所有字段（默认 visible/writable/editEditable=true），
    // 由「展示/写入」勾选与 ⚙ 配置显式表达每个字段状态；不再用“是否列出”做白名单。
    // i18n 平铺字段行不进 editCols（不进编辑表单，语言 Tab 承接；否则触发
    // 「编辑列不在字段列表中」交叉校验）
    if (!isI18nRef) {
      JsonTableEditCol ec;
      ec.ref = ref;
      ec.visible = showField;
      ec.writable = writeField;
      ec.editEditable = editableField;
      // 编辑标题：唯一来源 = 「字段呈现」的标题列（空 = 生成端回退列注释）
      if (!title.isEmpty() && title != ref) {
        ec.label = title;
      }
      ec.widget = widget;
      ec.uploadSourceFile = uploadFile;
      ec.uploadSourceId = uploadId;
      ec.editThumbWidth = editThumbW;
      ec.editThumbHeight = editThumbH;
      ec.placeholder = placeholder;
      ec.maxlength = maxlength;
      ec.textareaRows = textareaRows;
      ec.minValue = minValue;
      ec.maxValue = maxValue;
      ec.precision = precision;
      ec.dateFormat = dateFormat;
      ec.formSpan = formSpan;
      ec.formDefaultValue = formDefaultValue;
      ec.required = requiredField;
      ec.switchEditable = switchField;
      out->editCols.append(ec);
    }
    // 列级取值域暂存 → 回写物理列定义（联表/i18n 行无域；域随列存储）
    if (!ref.contains(QLatin1Char('.')) && !isI18nRef && !domainType.isEmpty()) {
      for (auto &c : out->columns) {
        if (c.name == ref) {
          c.domainType = domainType;
          c.domainSourceFile = domainFile;
          c.domainSourceId = domainId;
          c.domainUrl = domainUrl;
          break;
        }
      }
    }
    // 列级标题 → 回写物理列定义（三视图共用一个标题；与注释/引用相同的值
    // 视为未覆写不落键，避免批量固化注释导致后续注释修改无法传导）
    if (!ref.contains(QLatin1Char('.')) && !isI18nRef) {
      const QTableWidgetItem *outIt = m_viewTable->item(r, UColOutput);
      const bool noOutput = outIt && outIt->flags().testFlag(Qt::ItemIsUserCheckable) &&
                            outIt->checkState() != Qt::Checked;
      for (auto &c : out->columns) {
        if (c.name == ref) {
          c.title = (title.isEmpty() || title == ref || title == c.comment) ? QString() : title;
          c.hidden = noOutput;
          break;
        }
      }
    }
  }
}

void JsonTableDesigner::openViewFieldConfig(int row) {
  if (row < 0 || row >= m_viewTable->rowCount()) return;
  const QString ref = viewRefText(row);
  if (ref.isEmpty()) return;
  // i18n 平铺字段行：无 ⚙ 面板（不进编辑表单，摘要列固定徽标）
  for (const auto &f : m_table.i18n.fields) {
    if (f.name == ref) return;
  }
  // 联表行 = 旧格式 pro.col 或 新格式输出别名（编辑表单区整区折叠：别名只读展示）
  bool isJoinRow = ref.contains(QLatin1Char('.'));
  if (!isJoinRow) {
    for (const auto &js : m_table.joinTables) {
      for (const auto &c : js.cols) {
        if (ref == joinOutputAlias(js.table, c)) {
          isJoinRow = true;
          break;
        }
      }
      if (isJoinRow) break;
    }
  }
  QTableWidgetItem *refIt = m_viewTable->item(row, UColRef);
  if (!refIt) return;

  // 行槽位 → 双视图结构（列表侧 sc / 编辑侧 ec）
  JsonTableSelCol sc;
  sc.ref = ref;
  sc.width = refIt->data(Qt::UserRole + 1).toInt();
  sc.displayType = refIt->data(Qt::UserRole + 4).toString();
  sc.listThumbWidth = refIt->data(Qt::UserRole + 5).toInt();
  sc.listThumbHeight = refIt->data(Qt::UserRole + 6).toInt();
  JsonTableEditCol ec;
  ec.widget = refIt->data(Qt::UserRole + 2).toString();
  ec.editEditable = refIt->data(Qt::UserRole + 24).toInt() != 0;
  ec.required = refIt->data(Qt::UserRole + 25).toInt() != 0;
  ec.switchEditable = refIt->data(Qt::UserRole + 26).toInt() != 0;
  ec.uploadSourceFile = refIt->data(Qt::UserRole + 7).toString();
  ec.uploadSourceId = refIt->data(Qt::UserRole + 8).toString();
  ec.editThumbWidth = refIt->data(Qt::UserRole + 9).toInt();
  ec.editThumbHeight = refIt->data(Qt::UserRole + 10).toInt();
  ec.placeholder = refIt->data(Qt::UserRole + 15).toString();
  ec.maxlength = refIt->data(Qt::UserRole + 16).toInt();
  ec.textareaRows = refIt->data(Qt::UserRole + 17).toInt();
  ec.minValue = refIt->data(Qt::UserRole + 18).toDouble();
  ec.maxValue = refIt->data(Qt::UserRole + 19).toDouble();
  ec.precision = refIt->data(Qt::UserRole + 20).toInt();
  ec.dateFormat = refIt->data(Qt::UserRole + 21).toString();
  ec.formSpan = refIt->data(Qt::UserRole + 22).toInt();
  ec.formDefaultValue = refIt->data(Qt::UserRole + 23).toString();

  ViewFieldConfigDialog dlg(ref, isJoinRow, this);
  dlg.setSearchRoot(m_filePath.isEmpty() ? QString() : QFileInfo(m_filePath).absolutePath());
  dlg.setMysqlType(refIt->data(Qt::UserRole + 28).toString(),
                   refIt->data(Qt::UserRole + 29).toInt() != 0);
  dlg.setCurrent(sc, ec);
  if (!isJoinRow) {
    // 列级取值域初值（+11..+14 暂存槽位）
    JsonTableColumn dc;
    dc.domainType = refIt->data(Qt::UserRole + 11).toString();
    dc.domainSourceFile = refIt->data(Qt::UserRole + 12).toString();
    dc.domainSourceId = refIt->data(Qt::UserRole + 13).toString();
    dc.domainUrl = refIt->data(Qt::UserRole + 14).toString();
    dlg.setDomain(dc);
  }
  if (dlg.exec() != QDialog::Accepted) return;
  // 确定后写回行槽位（collectViewTable 读取落三视图/列定义），并刷新配置摘要
  dlg.fillListResult(&sc);
  dlg.fillEditResult(&ec);
  refIt->setData(Qt::UserRole + 1, sc.width);
  refIt->setData(Qt::UserRole + 2, ec.widget);
  refIt->setData(Qt::UserRole + 4, sc.displayType);
  refIt->setData(Qt::UserRole + 5, sc.listThumbWidth);
  refIt->setData(Qt::UserRole + 6, sc.listThumbHeight);
  refIt->setData(Qt::UserRole + 7, ec.uploadSourceFile);
  refIt->setData(Qt::UserRole + 8, ec.uploadSourceId);
  refIt->setData(Qt::UserRole + 9, ec.editThumbWidth);
  refIt->setData(Qt::UserRole + 10, ec.editThumbHeight);
  refIt->setData(Qt::UserRole + 15, ec.placeholder);
  refIt->setData(Qt::UserRole + 16, ec.maxlength);
  refIt->setData(Qt::UserRole + 17, ec.textareaRows);
  refIt->setData(Qt::UserRole + 18, ec.minValue);
  refIt->setData(Qt::UserRole + 19, ec.maxValue);
  refIt->setData(Qt::UserRole + 20, ec.precision);
  refIt->setData(Qt::UserRole + 21, ec.dateFormat);
  refIt->setData(Qt::UserRole + 22, ec.formSpan);
  refIt->setData(Qt::UserRole + 23, ec.formDefaultValue);
  refIt->setData(Qt::UserRole + 24, ec.editEditable ? 1 : 0);
  refIt->setData(Qt::UserRole + 25, ec.required ? 1 : 0);
  refIt->setData(Qt::UserRole + 26, ec.switchEditable ? 1 : 0);
  refIt->setData(Qt::UserRole + 11, dlg.domainType());
  refIt->setData(Qt::UserRole + 12, dlg.domainSourceFile());
  refIt->setData(Qt::UserRole + 13, dlg.domainSourceId());
  refIt->setData(Qt::UserRole + 14, dlg.domainUrl());
  // 刷新配置摘要（含表单可编辑状态；inForm 取当前「表单展示」勾选）
  refreshViewCfgSummary(row);
}

/// @brief 按行槽位与「表单展示」勾选重建配置摘要（⚙ 列）
void JsonTableDesigner::refreshViewCfgSummary(int row) {
  if (row < 0 || row >= m_viewTable->rowCount()) return;
  auto *cfgIt = m_viewTable->item(row, UColCfg);
  auto *refIt = m_viewTable->item(row, UColRef);
  if (!cfgIt || !refIt) return;
  // i18n 行摘要恒为多语言徽标（无 ⚙ 面板）；任何刷新路径不得覆盖成普通摘要
  const QString ref = viewRefText(row);
  for (const auto &f : m_table.i18n.fields) {
    if (f.name == ref) {
      cfgIt->setText(QStringLiteral("⚙ 多语言"));
      cfgIt->setIcon(viewBadgeIcon(false));
      return;
    }
  }
  JsonTableSelCol sc;
  JsonTableEditCol ec;
  sc.width = refIt->data(Qt::UserRole + 1).toInt();
  sc.displayType = refIt->data(Qt::UserRole + 4).toString();
  ec.widget = refIt->data(Qt::UserRole + 2).toString();
  ec.editEditable = refIt->data(Qt::UserRole + 24).toInt() != 0;
  const QString domainType = refIt->data(Qt::UserRole + 11).toString();
  const QTableWidgetItem *showIt = m_viewTable->item(row, UColVisible);
  const bool inForm = showIt && showIt->checkState() != Qt::Unchecked;
  // 输出勾：不勾 = 实体 json:"-"（联表行的「—」不可勾选，按正常输出处理）
  const QTableWidgetItem *outIt = m_viewTable->item(row, UColOutput);
  const bool noOutput = outIt && outIt->flags().testFlag(Qt::ItemIsUserCheckable) &&
                        outIt->checkState() != Qt::Checked;
  // 联表行摘要加「联表」徽标（与 appendRow 首次填充保持一致；i18n 行
  // 摘要固定「⚙ 多语言」且 ⚙ 面板不可开，不会走到本函数）。联表行判定 =
  // 输出格灰显「—」（无 UserCheckable），覆盖旧格式 pro.col 与新格式别名两类
  QString prefix;
  if (outIt && !outIt->flags().testFlag(Qt::ItemIsUserCheckable)) {
    prefix = QStringLiteral("联表 · ");
  }
  cfgIt->setText(QStringLiteral("⚙ ") + prefix +
                 viewCfgSummary(sc, ec, domainType, inForm, noOutput));
  cfgIt->setIcon(prefix.isEmpty() ? QIcon() : viewBadgeIcon(true));
}

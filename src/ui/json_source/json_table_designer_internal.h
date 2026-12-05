/**
 * @file json_table_designer_internal.h
 * @brief JsonTableDesigner 拆分后各实现文件共享的局部工具（原 cpp 匿名 namespace）
 */

#pragma once

#include <QColor>
#include <QIcon>
#include <QPainter>
#include <QPen>
#include <QPair>
#include <QPixmap>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVector>

#include "json_table_model.h"
#include "src/util/common/code_constants.h"
#include "src/util/ui/component/aui_cell_edit_combo.h"

namespace JsonTableDesignerDetail {

/// 字段表格列索引（页面呈现全部由三视图接管，字段表格只留纯物理属性；
/// 历史 列表/搜索/表单角色/必填 列均已退役）
enum ColCols {
  ColColName = 0,  ///< 列名
  ColColType,      ///< MySQL 类型（可编辑下拉）
  ColColUnsigned,  ///< 无符号（UNSIGNED）复选框
  ColColNullable,  ///< 可空 复选框
  ColColPrimary,   ///< 主键 复选框
  ColColAutoInc,   ///< 自增 复选框
  ColColDefault,   ///< 默认值
  ColColComment,   ///< 注释
  ColColCount
};

/// MySQL 类型列预设（可编辑下拉，仍可自由输入）
inline QStringList colTypePresets() {
  return {QStringLiteral("bigint"),   QStringLiteral("int"),
          QStringLiteral("tinyint"),  QStringLiteral("varchar(64)"),
          QStringLiteral("text"),     QStringLiteral("decimal(10,2)"),
          QStringLiteral("datetime"), QStringLiteral("json"),
          QStringLiteral("boolean")};
}

/// 查询模式下拉候选（显示文本 ↔ 配置值双向映射；下拉只显示文本，收集时转回值）
inline QStringList queryModePresets() {
  return {QStringLiteral("不查询"), QStringLiteral("精确"), QStringLiteral("模糊"),
          QString::fromUtf8(CodeConstants::UiText::kRange),   QStringLiteral("仅接口")};
}

inline QString queryModeData(const QString &display) {
  if (display == QStringLiteral("精确")) return QStringLiteral("eq");
  if (display == QStringLiteral("模糊")) return QStringLiteral("like");
  if (display == QString::fromUtf8(CodeConstants::UiText::kRange)) return QStringLiteral("gap");
  if (display == QStringLiteral("仅接口")) return QStringLiteral("api");
  return QStringLiteral("none");
}

inline QString queryModeDisplay(const QString &data) {
  if (data == QStringLiteral("eq")) return QStringLiteral("精确");
  if (data == QStringLiteral("like")) return QStringLiteral("模糊");
  if (data == QStringLiteral("gap")) return QString::fromUtf8(CodeConstants::UiText::kRange);
  if (data == QStringLiteral("api")) return QStringLiteral("仅接口");
  return QStringLiteral("不查询");
}

/// 联表声明表格列索引（joinTable；输出列已迁至「输出字段」主从表格）
enum JoinCols {
  JoinColTable = 0,  ///< 被联表名（joinTables[].table，可编辑下拉=项目表名）
  JoinColType,       ///< JOIN 类型（LEFT/INNER 下拉）
  JoinColOnMain,     ///< on[0] 主表列（可编辑下拉=本表列名）
  JoinColOnJoin,     ///< on[1] 被联表列（目标表列名）
  JoinColCount
};

/// 联表输出字段表格列索引（m_joinColTable：选中声明行的输出列；筛选能力统一
/// 由字段呈现页的查询模式驱动（selColsEq/Like 别名通道），此处不再单列）
enum JoinColCols {
  JColCol = 0,   ///< 输出列名（∈ 被联表列）
  JColAlias,     ///< 输出别名（空 = 表名_列名；冲突时可显式指定）
  JColLabel,     ///< 显示标题（空 = 回退目标列注释/列名）
  JColCount
};

/// 字段呈现统一表格列索引（一行 = 一个字段：列表/查询/编辑三视图合一）
enum UCols {
  UColRef = 0,   ///< 字段引用（本表列名 或 引用名.目标列，可编辑下拉；来源见悬停提示）
  UColTitle,     ///< 标题（生效值 = selCols.label > 列注释 > ref；写回 selCols.label）
  UColWritable,  ///< 写入参数勾（Go InUpd 包含该字段）
  UColOutput,    ///< 输出勾（Go 实体 json:"-"：取消后 API 响应不含该列）
  UColQuery,     ///< 查询模式（cell widget：不查询/精确/模糊/范围/仅接口）
  UColList,      ///< 列表勾选（在 selCols 中）
  UColVisible,   ///< 表单展示勾（Vue 渲染表单项）
  UColCfg,       ///< 配置（⚙ + 一行式摘要合成一列：双击打开字段设置面板；必填在面板内）
  UColCount
};

/// 索引表格列索引（主表索引与翻译表额外索引用同一套列）
enum IndexCols {
  IndexColName = 0,  ///< 索引名
  IndexColCols,      ///< 列（逗号分隔文本）
  IndexColType,      ///< 类型（常驻只读下拉：普通/唯一/全文）
  IndexColParser,    ///< 全文解析器（如 ngram；非全文留空）
  IndexColCount
};

/// 索引类型下拉候选（显示文本）
inline QStringList indexTypePresets() {
  return {QStringLiteral("普通"), QStringLiteral("唯一"), QStringLiteral("全文")};
}

/// 索引定义 → 类型下拉显示文本
inline QString indexTypeDisplay(const JsonTableIndex &index) {
  if (index.isFulltext()) return QStringLiteral("全文");
  if (index.isUniqueIndex()) return QStringLiteral("唯一");
  return QStringLiteral("普通");
}

/// 复选框列条目（无可编辑文本，点击勾选框直接切换）

/// 单元格常驻控件文本（AuiCellEditCombo 等；无控件返回空）
inline QString cellWidgetText(const QTableWidget *table, int row, int col) {
  if (!table) return QString();
  if (const auto *c = dynamic_cast<const AuiCellEditCombo *>(table->cellWidget(row, col)))
    return c->text().trimmed();
  return QString();
}

/// 联表输出别名：显式 alias 优先，空 = 表名_列名（与生成端 aliasMeta 一致）
inline QString joinOutputAlias(const QString &table, const JsonTableJoinCol &c) {
  return c.alias.isEmpty() ? table + QLatin1Char('_') + c.col : c.alias;
}

/// 按钮“显示条件”可选字段：本表物理列 + 联表输出别名（ref, 标签）
inline QVector<QPair<QString, QString>> visibilityFieldsFor(const JsonTableTable &table) {
  QVector<QPair<QString, QString>> out;
  QSet<QString> seen;
  for (const auto &c : table.columns) {
    if (c.name.isEmpty() || seen.contains(c.name)) continue;
    QString label = c.title.isEmpty() ? c.comment : c.title;
    if (label.isEmpty()) label = c.name;
    out.append({c.name, label});
    seen.insert(c.name);
  }
  for (const auto &js : table.joinTables) {
    for (const auto &c : js.cols) {
      const QString alias = joinOutputAlias(js.table, c);
      if (alias.isEmpty() || seen.contains(alias)) continue;
      QString label = c.label.isEmpty() ? alias : c.label;
      out.append({alias, label + QStringLiteral(" · 联表")});
      seen.insert(alias);
    }
  }
  return out;
}

/// 通用表格单元格文本（空表/缺条目返回空串；截断空白）
inline QString cellOf(const QTableWidget *table, int row, int col) {
  const QTableWidgetItem *it = table ? table->item(row, col) : nullptr;
  return it ? it->text().trimmed() : QString();
}

/// 类型徽标小图标：联表 = 链条、多语言 = 地球，两者同一蓝色（自绘而非 emoji：
/// emoji 颜色由字体决定——🔗 灰棕、🌐 蓝，无法保证一致；自绘图标颜色固定）
inline QIcon viewBadgeIcon(bool join) {
  constexpr int kSize = 12;      ///< 逻辑尺寸（px）
  constexpr qreal kScale = 2.0;  ///< 2x 采样，缩小显示时清晰
  QPixmap pm(static_cast<int>(kSize * kScale), static_cast<int>(kSize * kScale));
  pm.setDevicePixelRatio(kScale);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing, true);
  QPen pen(QColor(0x4A, 0x90, 0xE2));
  pen.setWidthF(1.2);
  pen.setCapStyle(Qt::RoundCap);
  p.setPen(pen);
  p.setBrush(Qt::NoBrush);
  if (join) {
    // 联表：两个相交的圆环（链条）
    constexpr qreal d = 6.5;
    p.drawEllipse(QRectF(1.2, (kSize - d) / 2.0, d, d));
    p.drawEllipse(QRectF(kSize - 1.2 - d, (kSize - d) / 2.0, d, d));
  } else {
    // 多语言：地球（外圆 + 赤道 + 经线椭圆）
    const QRectF r(1.2, 1.2, kSize - 2.4, kSize - 2.4);
    p.drawEllipse(r);
    p.drawLine(QPointF(r.left(), kSize / 2.0), QPointF(r.right(), kSize / 2.0));
    p.drawEllipse(QRectF(kSize / 2.0 - r.width() / 4.5, r.top(), r.width() / 2.25, r.height()));
  }
  p.end();
  return QIcon(pm);
}

}  // namespace JsonTableDesignerDetail

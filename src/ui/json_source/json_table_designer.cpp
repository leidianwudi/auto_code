/**
 * @file json_table_designer.cpp
 * @brief .jsontable 表设计器面板实现（可视化编辑器内嵌，逐编辑广播）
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
//  构造 / 界面构建
// ════════════════════════════════════════════════════════════

JsonTableDesigner::JsonTableDesigner(const JsonTableTable &table, const JsonTableConfig &config,
                                     const QString &filePath, QWidget *parent)
    : QWidget(parent), m_table(table), m_config(config), m_filePath(filePath) {
  m_buttons = table.buttons;
  setupUI();
  refill();
  connectChangeSignals();
  connect(this, &JsonTableDesigner::configChanged, this, [this]() { ++m_revision; });
}

void JsonTableDesigner::setupUI() {
  // 外围间距对齐 jsonvue 可视化编辑器（margins 2 / spacing 2）
  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(2, 2, 2, 2);
  rootLayout->setSpacing(2);
  auto *layout = rootLayout;

  // 显式最小宽度（覆盖布局的 minimumSizeHint 聚合）：IDE 左右拆分时可视化
  // 面板允许拖到较窄——行内输入框已设水平 Ignored（可被压窄、内容横向滚动），
  // 窄于此值时按钮/标签等不可压缩项会被截断显示
  setMinimumWidth(300);

  // ── 页签容器（对齐 jsonvue「一行=一字段」心智）：
  //    字段(物理) / 字段呈现(生成设置+三视图合一+排序) / 联表 / 枚举 / 多语言 /
  //    索引 / DDL。索引是物理结构（决定 DDL 预览与执行建表内容），独立成页放
  //    DDL 前：配索引 → 预览 DDL → 执行建表一条线；联表是查询声明，与索引领域分离
  auto *tabs = new AuiTabWidget(this);
  auto makeTab = [tabs](const QString &title) {
    auto *w = new QWidget(tabs);
    auto *lay = new QVBoxLayout(w);
    lay->setContentsMargins(2, 2, 2, 2);
    lay->setSpacing(2);
    tabs->addTab(w, title);
    return lay;
  };
  // 可拖动分隔页内的「分区」：标题行 + 表格装进同一个 QWidget，
  // 作为 QSplitter 的独立段，拖动分隔条即可调整各段高度
  auto makeSection = [](QSplitter *owner) {
    auto *w = new QWidget(owner);
    auto *lay = new QVBoxLayout(w);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(2);
    return lay;
  };
  auto *fieldTab = makeTab(QStringLiteral("字段"));
  auto *presentTab = makeTab(QStringLiteral("字段呈现"));
  auto *joinTab = makeTab(QStringLiteral("联表"));
  auto *enumTab = makeTab(QStringLiteral("枚举"));
  auto *i18nTab = makeTab(QStringLiteral("多语言"));
  auto *indexTab = makeTab(QStringLiteral("索引"));
  auto *ddlTab = makeTab(QStringLiteral("DDL"));

  // ── 顶部：表名 / 模型名 / 表注释 / manualUpdateTime（字段页）──
  auto *topRow = new QHBoxLayout;
  topRow->setSpacing(6);
  auto addField = [&topRow](const QString &label, QLineEdit **edit, const QString &placeholder) {
    topRow->addWidget(new QLabel(label, topRow->parentWidget()));
    auto *e = new QLineEdit(topRow->parentWidget());
    e->setPlaceholderText(placeholder);
    // 水平 Ignored：布局计算忽略 minimumSizeHint——窄面板（IDE 左右拆分）下
    // 输入框可被压到很窄（内容横向滚动），行最小宽度不再被 3 组输入框撑大；
    // 宽面板下空间仍按 stretch 均分，视觉与默认一致
    e->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    topRow->addWidget(e, 1);
    *edit = e;
  };
  addField(QStringLiteral("表名:"), &m_nameEdit, QStringLiteral("如 shop"));
  addField(QStringLiteral("模型名:"), &m_modelEdit, QStringLiteral("生成代码用的标识"));
  addField(QStringLiteral("表注释:"), &m_commentEdit, QStringLiteral("如 商品表"));
  m_manualUpdateCheck = new QCheckBox(QStringLiteral("手动维护更新时间"), this);
  m_manualUpdateCheck->setToolTip(
      QStringLiteral("勾选后生成端不由数据库 ON UPDATE 维护更新时间字段"));
  topRow->addWidget(m_manualUpdateCheck);
  fieldTab->addLayout(topRow);

  // ── 字段表格工具行 ──
  auto *colHeader = new QHBoxLayout;
  colHeader->addWidget(new QLabel(QStringLiteral("字段:"), this));
  colHeader->addStretch();
  auto *addColBtn = makeCompactButton(QStringLiteral("+ 加列"), this);
  auto *delColBtn = makeCompactButton(QStringLiteral("- 删列"), this);
  auto *colMove = new AuiRowMoveButtons(this);
  m_refreshFieldsBtn = makeCompactButton(QStringLiteral("从数据库刷新字段"), this);
  colHeader->addWidget(addColBtn);
  colHeader->addWidget(delColBtn);
  colHeader->addWidget(colMove);
  colHeader->addSpacing(8);
  colHeader->addWidget(m_refreshFieldsBtn);
  fieldTab->addLayout(colHeader);
  auto *schemaHint = new QLabel(QStringLiteral("此页保存数据库结构快照，类型、默认值和注释以数据库为准。数据库变更后请点击“从数据库刷新字段”；表注释用作页面与弹窗标题，下拉和开关请在“字段呈现”配置。"), this);
  schemaHint->setWordWrap(true);
  fieldTab->addWidget(schemaHint);

  // ── 字段表格（纯物理属性，独占字段页；页面呈现由三视图接管）──
  m_colsTable = makeConfigTable({{QStringLiteral("列名"), QHeaderView::Interactive, 110},
                                 {QStringLiteral("MySQL类型"), QHeaderView::Interactive, 120},
                                 {QStringLiteral("无符号"), QHeaderView::Interactive, 62},
                                 {QStringLiteral("可空"), QHeaderView::Interactive, 50},
                                 {QStringLiteral("主键"), QHeaderView::Interactive, 50},
                                 {QStringLiteral("自增"), QHeaderView::Interactive, 50},
                                 {QStringLiteral("默认值"), QHeaderView::Interactive, 90},
                                 {QStringLiteral("数据库注释"), QHeaderView::Stretch, 0}},
                                this, 300, 0, QAbstractItemView::SelectItems);
  m_colsTable->setObjectName("databaseFields");
  fieldTab->addWidget(m_colsTable, 1);
  // 「无符号」列头提示（MySQL UNSIGNED 语义）
  m_colsTable->horizontalHeaderItem(ColColUnsigned)
      ->setToolTip(QStringLiteral(
          "无符号整数（UNSIGNED）：不允许负数，取值范围从 0 开始，仅对整数类型有效"));

  // MySQL 类型列用常驻可编辑下拉（cellWidget，点箭头展开），不走委托编辑：
  // 委托编辑器的弹层会因失焦被 closeEditor 连带销毁，且透明化后会透出单元格文字

  // ── 字段呈现统一表格（一行 = 一个字段：列表/查询/编辑三视图合一）──
  // 行集完全派生（物理列跟随字段表格 / 联表行跟随联表页输出字段 / i18n 行跟随
  // 多语言页），无手动增删按钮，仅提供行序调整
  auto *viewHeader = new QHBoxLayout;
  viewHeader->addWidget(new QLabel(QStringLiteral("字段呈现:"), this));
  viewHeader->addStretch();
  auto *viewMove = new AuiRowMoveButtons(this);
  viewHeader->addWidget(viewMove);
  // 三段式垂直分隔：字段呈现 / 默认排序 / 操作按钮 各占一段，
  // 拖动任意分隔条即可调整高度；短窗口下排序/按钮区不会被压到只剩一两行。
  auto *presentSplit = new AuiSplitter(Qt::Vertical, this);
  presentSplit->setObjectName(QStringLiteral("presentSplit"));
  presentSplit->setChildrenCollapsible(false);

  // 上段：字段呈现
  auto *viewLay = makeSection(presentSplit);
  viewLay->addLayout(viewHeader);
  presentSplit->addWidget(viewLay->parentWidget());

  // 列模式：文本列与勾选列全部 Interactive（可拖拽调宽），末列 ⚙ Stretch 吸收
  // 剩余宽度——前两列原为 Stretch 会被 Qt 禁用拖拽柄，导致列宽拖不动
  // 来源（数据库/联表/多语言/接口返回/临时请求）不单独占列：联表/多语言
  // 可从各自配置页看出，接口/临时字段的来源改为字段引用单元格的悬停提示。
  m_viewTable = makeConfigTable({{QStringLiteral("字段引用"), QHeaderView::Interactive, 170},
                                 {QString::fromUtf8(CodeConstants::UiText::kTitle), QHeaderView::Interactive, 130},
                                 {QStringLiteral("写入"), QHeaderView::Interactive, 56},
                                 {QString::fromUtf8(CodeConstants::UiText::kOutput), QHeaderView::Interactive, 56},
                                 {QStringLiteral("查询"), QHeaderView::Interactive, 88},
                                 {QStringLiteral("列表"), QHeaderView::Interactive, 56},
                                 {QStringLiteral("展示"), QHeaderView::Interactive, 56},
                                 {QStringLiteral("配置"), QHeaderView::Stretch, 0}},
                                this, 240, 0, QAbstractItemView::SelectItems);
  m_viewTable->setObjectName("fieldPresentation");
  // 功能列表头：问号并入标题（「列表 ?」），悬停整格显示对应说明
  m_headerTips = {
      {UColList, QStringLiteral("勾选后该字段出现在列表页表格中\n（列标题 / 列宽在 ⚙ 列配置）")},
      {UColQuery, QStringLiteral("查询方式：\n"
                                 "· 不查询：列表页无该字段的查询控件\n"
                                 "· 精确 / 模糊 / 范围：前端渲染输入控件，后端生成对应查询条件\n"
                                 "· 仅接口：后端生成查询条件，前端不渲染输入控件\n"
                                 "枚举列 / 外键列的查询控件自动为下拉框；业务接口页仅支持表内枚举，\n"
                                 "远程取值域请使用标准 CRUD 页面")},
      {UColVisible, QStringLiteral("☑ 编辑/新增/详情表单显示该字段\n"
                                  "☐ 上述表单不显示该字段（不影响「列表」页与「查询」条件）\n"
                                  "表单内是否可输入由 ⚙ 里的「表单可编辑」控制")},
      {UColWritable, QStringLiteral("☑ 进入写参数 InUpd，接口可写入该字段\n"
                                   "☐ 不写入（只展示或完全不参与）；与「展示」独立组合")},
      {UColOutput, QStringLiteral("☑ 接口正常输出该列\n"
                                 "☐ 不输出（如密码）：实体 json 标记为 json:\"-\"，"
                                 "所有 API 响应都不含该列\n"
                                 "写参数 InUpd 不受影响（编辑表单仍可提交该字段）")},
      {UColCfg, QStringLiteral("配置：⚙ 列表样式=列表展示类型、表单控件/表单可编辑/必填；"
                               "双击单元格打开设置")}};
  m_viewHeader = m_viewTable->horizontalHeader();
  for (auto tipIt = m_headerTips.constBegin(); tipIt != m_headerTips.constEnd(); ++tipIt) {
    if (auto *h = m_viewTable->horizontalHeaderItem(tipIt.key())) {
      h->setText(h->text() + QStringLiteral(" ?"));
      h->setToolTip(tipIt.value());
    }
  }
  viewLay->addWidget(m_viewTable, 1);
  // 字段引用列用常驻可编辑下拉（cellWidget，单击即展开），不走委托编辑：
  // 编辑器失焦会 closeEditor 连带销毁弹层，表现为「下拉一出现就收起」

  // 中段：默认排序（列表呈现的附属配置）
  auto *sortLay = makeSection(presentSplit);
  presentSplit->addWidget(sortLay->parentWidget());
  auto *sortHeader = new QHBoxLayout;
  sortHeader->addWidget(new QLabel(QStringLiteral("默认排序:"), this));
  sortHeader->addStretch();
  auto *addSortBtn = makeCompactButton(QStringLiteral("+ 加排序"), this);
  auto *delSortBtn = makeCompactButton(QStringLiteral("- 删排序"), this);
  auto *sortMove = new AuiRowMoveButtons(this);
  sortHeader->addWidget(addSortBtn);
  sortHeader->addWidget(delSortBtn);
  sortHeader->addWidget(sortMove);
  sortLay->addLayout(sortHeader);

  m_sortTable = makeConfigTable({{QStringLiteral("排序列"), QHeaderView::Interactive, 140},
                                 {QStringLiteral("方向"), QHeaderView::Stretch, 0}},
                                this, 60, 0, QAbstractItemView::SelectItems);
  sortLay->addWidget(m_sortTable, 1);
  sortMove->bind(
      m_sortTable,
      [this](int from, int to) { return AuiRowMove::swapTableRows(m_sortTable, from, to); },
      [this] {
        if (!m_loading) emit configChanged();
      },
      0);
  // 排序列用常驻下拉（cellWidget，点右侧箭头展开、Alt+↓/F4 亦可），
  // 不走委托编辑：编辑器生命周期会让弹层连带销毁（双击后一闪即收）

  // 下段：操作按钮（buttons：键名与 .jsonvue ButtonConfig 完全一致）
  auto *btnLay = makeSection(presentSplit);
  presentSplit->addWidget(btnLay->parentWidget());
  auto *btnHeader = new QHBoxLayout;
  btnHeader->addWidget(new QLabel(QStringLiteral("操作按钮:"), this));
  btnHeader->addStretch();
  auto *addBtnBtn = makeCompactButton(QStringLiteral("+ 加按钮"), this);
  auto *copyBtnBtn = makeCompactButton(QStringLiteral("复制按钮"), this);
  auto *delBtnBtn = makeCompactButton(QStringLiteral("- 删按钮"), this);
  auto *buttonMove = new AuiRowMoveButtons(this);
  btnHeader->addWidget(addBtnBtn);
  btnHeader->addWidget(copyBtnBtn);
  btnHeader->addWidget(delBtnBtn);
  btnHeader->addWidget(buttonMove);
  btnLay->addLayout(btnHeader);

  m_buttonTable = makeConfigTable({{QStringLiteral("按钮文字"), QHeaderView::Interactive, 140},
                                   {QString::fromUtf8(CodeConstants::UiText::kPosition), QHeaderView::Interactive, 80},
                                   {QStringLiteral("行为"), QHeaderView::Interactive, 90},
                                   {QStringLiteral("显示"), QHeaderView::Interactive, 150},
                                   {QStringLiteral("动作"), QHeaderView::Stretch, 0}},
                                  this, 0, 0, QAbstractItemView::SelectRows);
  m_buttonTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_buttonTable->setToolTip(
      QStringLiteral("列表页自定义按钮（工具栏/行操作列），行为支持 直接调 API / 二次确认 / "
                     "对话框表单 / 跳转；\n「显示」列为按行状态的显示条件或仅图标模式；"
                     "双击数据行或「+ 加按钮」打开按钮配置对话框，\n对话框顶部可选择"
                     "「单状态 / 双状态」（双状态 = 同一业务的两个互斥状态，列表中合并为一行）；"
                     "「复制按钮」把选中按钮复制到列表末尾"));
  btnLay->addWidget(m_buttonTable, 1);
  connect(addBtnBtn, &QPushButton::clicked, this, &JsonTableDesigner::onAddButton);
  connect(copyBtnBtn, &QPushButton::clicked, this, &JsonTableDesigner::onCopyButton);
  connect(delBtnBtn, &QPushButton::clicked, this, &JsonTableDesigner::onRemoveButton);
  buttonMove->bind(
      m_buttonTable,
      [this](int from, int to) {
        auto groups = buttonRowGroups();
        if (from < 0 || to < 0 || from >= groups.size() || to >= groups.size()) return false;
        // 按显示行整体移动：组内状态顺序不变，双状态组不会被拆散；交换后平铺回
        // m_buttons（所有显示行覆盖全部下标，顺序即新顺序）
        groups.swapItemsAt(from, to);
        QVector<ButtonConfig> ordered;
        ordered.reserve(m_buttons.size());
        for (const auto &group : groups)
          for (int index : group) ordered.append(m_buttons.at(index));
        m_buttons = ordered;
        fillButtons();  // 表格条目是摘要（真实数据在 m_buttons），整表重建最可靠
        return true;
      },
      [this] {
        if (!m_loading) emit configChanged();
      });
  connect(m_buttonTable, &QTableWidget::cellDoubleClicked, this,
          [this](int row, int) { onEditButton(row); });
  fillButtons();

  // 操作按钮段容器：显式给定最小尺寸，允许默认收缩到只剩标题行（≈26px），
  // 让出的高度全部给「字段呈现」正表。注意必须 setMinimumSize(0, 26)（两维
  // 均有效才覆盖 minimumSizeHint）；只 setMinimumHeight(0) 时 minimumSize
  // 仍是无效值（宽=-1），QSplitter 会回退用 minimumSizeHint（QTableWidget
  // 自带 ≈60px），导致 setSizes 的小值被钳制到 90 左右"无效"。
  btnLay->parentWidget()->setMinimumSize(0, 26);

  // 三段高度比例：字段呈现 3 份，排序 / 按钮各 1 份（可拖动调整）
  presentSplit->setStretchFactor(0, 3);
  presentSplit->setStretchFactor(1, 1);
  presentSplit->setStretchFactor(2, 1);
  // setSizes 是期望值，总和高出/不足部分按比例缩放：{320,90,10} 实际把多余
  // 空间分给前两段，第三段被上方 26px 最小尺寸钳到标题行
  presentSplit->setSizes({320, 90, 60});
  // ── 顶部：生成设置（表级生成开关，从字段页迁入；门禁下方三视图/按钮产物）──
  //    一行三段，段间竖线分隔：
  //      生成前端页面 │ 按钮: 新增 编辑 删除 详情 │ C端模块: [不生成/只读查询/空接口] [鉴权]
  //    生成前端页面 = 三视图总开关（false = 纯 API 模块，下方配置不生效）；
  //    按钮组同属页面呈现范畴；删除勾选同时控制工具栏批量删除与行内删除图标
  //    （两者同生同灭，避免"能批量删但不能单删"的怪状态）
  auto *genSep = new QLabel(QStringLiteral("── 生成设置 ──"), this);
  genSep->setAlignment(Qt::AlignCenter);
  presentTab->addWidget(genSep);
  auto *genRow = new QHBoxLayout;
  genRow->setSpacing(6);
  // 段间竖线（VLine + Sunken 阴影，跟随主题边框色）
  auto addVSep = [this, genRow]() {
    auto *v = new QFrame(this);
    v->setFrameShape(QFrame::VLine);
    v->setFrameShadow(QFrame::Sunken);
    genRow->addWidget(v);
  };
  m_frontendCheck = new QCheckBox(QStringLiteral("生成前端页面"), this);
  m_frontendCheck->setChecked(m_table.frontend);
  m_frontendCheck->setToolTip(
      QStringLiteral("取消勾选 = 纯 API 模块：后端链照常生成 "
                     "API，前端链跳过此表（下方三视图/排序/按钮配置不生效）"));
  genRow->addWidget(m_frontendCheck);
  addVSep();
  genRow->addWidget(new QLabel(QStringLiteral("按钮:"), this));
  m_genAddCheck = new QCheckBox(QStringLiteral("新增"), this);
  m_genAddCheck->setToolTip(QStringLiteral("工具栏「新增」按钮（打开编辑弹窗新增）"));
  genRow->addWidget(m_genAddCheck);
  m_genEditCheck = new QCheckBox(QStringLiteral("编辑"), this);
  m_genEditCheck->setToolTip(QStringLiteral("行操作列「编辑」图标（打开编辑弹窗修改）"));
  genRow->addWidget(m_genEditCheck);
  m_genDeleteCheck = new QCheckBox(QString::fromUtf8(CodeConstants::UiText::kDelete), this);
  m_genDeleteCheck->setToolTip(
      QStringLiteral("行操作列「删除」图标 + 工具栏「删除」批量按钮（两者同一开关）"));
  genRow->addWidget(m_genDeleteCheck);
  m_genDetailCheck = new QCheckBox(QStringLiteral("详情"), this);
  m_genDetailCheck->setToolTip(QStringLiteral("行操作列「详情」图标（只读弹窗查看）"));
  genRow->addWidget(m_genDetailCheck);
  // 「生成前端页面」开关联动按钮组可用状态：未勾选（纯 API 模块）时按钮配置
  // 不生效，置灰提示；仅改 enabled 不改勾选值，重新勾上后原配置原样恢复
  connect(m_frontendCheck, &QCheckBox::toggled, this,
          [this](bool) { updateGenButtonsEnabled(); });
  addVSep();
  // C 端模块（modules/app）：三态（不生成/只读查询/空接口），鉴权默认需登录
  genRow->addWidget(new QLabel(QStringLiteral("C端模块:"), this));
  // ? 帮助：解释「C端」概念与本段三个控件的含义（悬停看摘要、点击看完整说明）
  genRow->addWidget(AuiButton::createHelpButton(
      QStringLiteral("C端模块说明"),
      QStringLiteral(
          "C端 = 面向终端用户的客户端（App / 小程序 / H5 / 前台网站），\n"
          "本段控制生成到 modules/app/<模块目录> 的只读接口（永不生成写接口）；\n"
          "后台管理端页面与写接口走 modules/admin，两端共用 data 共享层。\n\n"
          "不生成：该表只在后台管理端使用\n"
          "只读查询：生成 selectByIn / selectById 两个查询接口\n"
          "空接口：只生成 service/handler/router 骨架与手写扩展三件套，\n"
          "        业务接口写在 *_ext_* 三件套（RegisterExtRoutes 自动挂载）\n\n"
          "鉴权：公开浏览 = 不挂 UserAuth（如商品列表）；需登录 = 默认\n"
          "C端出参：出参白名单，只输出所选列（out_<表>_.go）；留空 = 返回完整实体"),
      this));
  m_appQueryCombo = AuiComboBox::create(this);
  m_appQueryCombo->addItem(QStringLiteral("不生成"), QStringLiteral("none"));
  m_appQueryCombo->addItem(QStringLiteral("只读查询"), QStringLiteral("query"));
  m_appQueryCombo->addItem(QStringLiteral("空接口"), QStringLiteral("empty"));
  m_appQueryCombo->setToolTip(QStringLiteral(
      "C端 = 客户端（App/小程序/H5/前台网站），生成到 modules/app\n"
      "只读查询 = 生成 selectByIn/selectById 两接口（永不生成写接口）\n"
      "空接口 = 仅生成 service/handler/router 骨架与手写扩展三件套，"
      "不生成只读接口；自定义接口写在 *_ext_* 三件套，RegisterExtRoutes 自动挂载\n"
      "service 的查询编排方法在两种形态下均保留（供扩展接口内部复用，不暴露 HTTP）"));
  genRow->addWidget(m_appQueryCombo);
  m_appAuthCombo = AuiComboBox::create(this);
  m_appAuthCombo->addItem(QStringLiteral("公开浏览"), QStringLiteral("public"));
  m_appAuthCombo->addItem(QStringLiteral("需登录"), QStringLiteral("user"));
  m_appAuthCombo->setToolTip(QStringLiteral(
      "public=不挂 UserAuth（如商品列表）；user=需登录（默认，宁可漏开放不可误开放）\n"
      "作用于 mount 路由组（含扩展路由）"));
  genRow->addWidget(m_appAuthCombo);
  m_appOutBtn = makeCompactButton(QStringLiteral("C端出参: 全部"), this);
  m_appOutBtn->setToolTip(QStringLiteral(
      "C 端出参白名单：勾选后生成 out_<表>_.go，只输出所选列\n"
      "支持主表列、联表输出列（表名_列名）、多语言字段\n"
      "留空 = 直接返回完整实体（「输出」未勾选的列始终不出现）"));
  genRow->addWidget(m_appOutBtn);
  addVSep();
  // 表缓存骨架（data 层手写件）：仅首次生成，之后重新生成不覆盖
  m_genCacheCheck = new QCheckBox(QStringLiteral("表缓存"), this);
  m_genCacheCheck->setChecked(m_table.genCache);
  m_genCacheCheck->setToolTip(QStringLiteral(
      "勾选后首次生成 data/<前缀>/<表>/<表>_cache.go 骨架（手写件，重新生成不覆盖）\n"
      "只给读多写少、且本表是缓存主数据源的表勾选；admin/user_ext 等强一致表不要勾\n"
      "取消勾选不会删除已生成的 *_cache.go，需要手动删除"));
  genRow->addWidget(m_genCacheCheck);
  genRow->addStretch();
  connect(m_appQueryCombo, &QComboBox::activated, this, [this](int) {
    const bool appOn =
        m_appQueryCombo->currentData().toString() != QStringLiteral("none");
    m_appAuthCombo->setEnabled(appOn);
    updateAppOutBtn();
    if (!m_loading) emit configChanged();
  });
  connect(m_appOutBtn, &QPushButton::clicked, this, [this]() { editAppOutCols(); });
  presentTab->addLayout(genRow);

  presentTab->addWidget(presentSplit, 1);

  // ── 联表查询声明表格（joinTables 新格式：声明式 JOIN → 生成 QuerySpec 流水线）──
  auto *joinHeader = new QHBoxLayout;
  joinHeader->addWidget(new QLabel(QStringLiteral("联表(joinTables):"), this));
  joinHeader->addStretch();
  auto *addJoinBtn = makeCompactButton(QStringLiteral("+ 加联表"), this);
  auto *delJoinBtn = makeCompactButton(QStringLiteral("- 删联表"), this);
  auto *joinMove = new AuiRowMoveButtons(this);
  joinHeader->addWidget(addJoinBtn);
  joinHeader->addWidget(delJoinBtn);
  joinHeader->addWidget(joinMove);

  // 联表声明独占「联表」页上半（索引已拆到独立页签；下半为输出字段主从表格）
  joinTab->addLayout(joinHeader);

  m_joinTable = makeConfigTable({{QStringLiteral("联表表"), QHeaderView::Interactive, 110},
                                 {QString::fromUtf8(CodeConstants::UiText::kType), QHeaderView::Interactive, 76},
                                 {QStringLiteral("主表列"), QHeaderView::Interactive, 100},
                                 {QStringLiteral("联表列"), QHeaderView::Interactive, 100}},
                                this, 110, 0, QAbstractItemView::SelectRows);
  m_joinTable->setToolTip(
      QStringLiteral("联表表=被联表名（项目内 .jsontable）；类型=LEFT/INNER（缺省 LEFT）；\n"
                     "主表列/联表列=ON 两列（on:[主表列,联表列]，表名由规格自带）；\n"
                     "输出字段在下方表格配置（字段/输出别名/显示标题）；\n"
                     "查询能力在「字段呈现」页的查询视图（精确/模糊）里按输出别名配置。\n"
                     "生成端产出 EnXxxView 视图 + querySpec 联表流水线"));
  joinTab->addWidget(m_joinTable);
  joinMove->bind(
      m_joinTable,
      [this](int from, int to) {
        if (!AuiRowMove::swapTableRows(m_joinTable, from, to)) return false;
        // 联表行含 cellWidget（类型/输出字段下拉）：条目交换不动 cellWidget，
        // 交换后按 m_joinDrafts 重建两行 + drafts 同步交换
        syncJoinColsToDraft(from);
        syncJoinColsToDraft(to);
        m_joinDrafts.swapItemsAt(from, to);
        for (int r : {from, to}) {
          auto *tc =
              dynamic_cast<AuiCellEditCombo *>(m_joinTable->cellWidget(r, JoinColType));
          if (tc)
            tc->setText(m_joinDrafts.at(r).type == QStringLiteral("INNER")
                            ? QStringLiteral("INNER")
                            : QStringLiteral("LEFT"));
          // 联表表/ON 两列文本已随条目交换；联表列候选随目标表刷新
          refreshJoinRowCandidates(r);
        }
        return true;
      },
      [this] {
        if (!m_loading) emit configChanged();
      },
      JoinColTable);

  // ── 联表输出字段（主从联动，对齐表内枚举/多语言：选中上方声明行，下方编辑
  //    该声明的输出字段 + 显示标题；标题空 = 回退目标列注释/列名）──
  auto *joinColHeader = new QHBoxLayout;
  joinColHeader->setSpacing(6);
  joinColHeader->addWidget(new QLabel(QStringLiteral("输出字段（选中上方联表后编辑）:"), this));
  joinColHeader->addStretch();
  m_joinColAddBtn = makeCompactButton(QStringLiteral("+ 加字段"), this);
  m_joinColDelBtn = makeCompactButton(QStringLiteral("- 删字段"), this);
  joinColHeader->addWidget(m_joinColAddBtn);
  joinColHeader->addWidget(m_joinColDelBtn);

  m_joinColTable = makeConfigTable({{QStringLiteral("字段"), QHeaderView::Interactive, 140},
                                    {QStringLiteral("输出别名"), QHeaderView::Interactive, 140},
                                    {QStringLiteral("显示标题"), QHeaderView::Stretch, 0}},
                                   this, 110, 0, QAbstractItemView::SelectItems);
  m_joinColTable->setToolTip(
      QStringLiteral("字段=被联表输出列名（字段呈现自动出现）；\n"
                     "输出别名=空则按 表名_列名 生成，与主表列名冲突时在此指定唯一别名；\n"
                     "显示标题=列表页列标题（空 = 回退目标列注释/列名）；\n"
                     "联表列的查询能力在「字段呈现」页的查询模式下拉配置（精确/模糊）"));
  joinTab->addLayout(joinColHeader);
  joinTab->addWidget(m_joinColTable, 1);
  connect(m_joinColAddBtn, &QPushButton::clicked, this, [this]() {
    syncJoinColsToDraft(m_joinTable->currentRow());
    appendJoinColRow(QString(), QString(), QString());
    // 新行绑定字段名候选 = 被联表列名（appendJoinColRow 用空候选，此处按目标表补）
    const int r = m_joinTable->currentRow();
    if (r >= 0 && r < m_joinDrafts.size()) {
      const QStringList cands = joinTargetCandidates(m_joinDrafts.at(r).table);
      if (auto *combo = dynamic_cast<AuiCellEditCombo *>(m_joinColTable->cellWidget(r, JColCol)))
        combo->setPresets(cands);
    }
    syncJoinColsToDraft(m_joinTable->currentRow());  // 新行入 draft
  });
  connect(m_joinColDelBtn, &QPushButton::clicked, this, [this]() {
    const int row = m_joinColTable->currentRow();
    if (row >= 0) m_joinColTable->removeRow(row);
    syncJoinColsToDraft(m_joinTable->currentRow());
  });
  // 主从联动：声明行切换 → 旧行字段表格内容入 draft、新行重建字段表格
  connect(m_joinTable, &QTableWidget::currentCellChanged, this,
          [this](int curRow, int, int prevRow, int) {
            if (m_loading) return;
            if (prevRow >= 0 && prevRow < m_joinDrafts.size()) syncJoinColsToDraft(prevRow);
            if (curRow >= 0 && curRow < m_joinDrafts.size()) fillJoinCols(curRow);
            m_joinCurRow = curRow;
          });
  // ── 索引页（独立页签，DDL 前：索引直接决定 DDL 预览与执行建表内容）──
  auto *idxHeader = new QHBoxLayout;
  idxHeader->addWidget(new QLabel(QStringLiteral("索引:"), this));
  idxHeader->addStretch();
  auto *addIdxBtn = makeCompactButton(QStringLiteral("+ 加索引"), this);
  auto *delIdxBtn = makeCompactButton(QStringLiteral("- 删索引"), this);
  idxHeader->addWidget(addIdxBtn);
  idxHeader->addWidget(delIdxBtn);

  m_indexTable = makeConfigTable({{QStringLiteral("索引名"), QHeaderView::Stretch, 0},
                                  {QStringLiteral("列(逗号分隔)"), QHeaderView::Stretch, 0},
                                  {QStringLiteral("类型"), QHeaderView::Interactive, 72},
                                  {QStringLiteral("解析器"), QHeaderView::Interactive, 90}},
                                 this, 200, 0, QAbstractItemView::SelectItems);
  m_indexTable->setToolTip(
      QStringLiteral("唯一索引自动生成 Insert/Update 唯一性预检（后端）；\n"
                     "全文索引只允许 char/varchar/text 列，解析器可填 ngram（留空=数据库默认）"));
  indexTab->addLayout(idxHeader);
  indexTab->addWidget(m_indexTable, 1);

  // ── 表内枚举区（主从表：主表选枚举行，从表编辑选项）──
  auto *enumHeader = new QHBoxLayout;
  enumHeader->addWidget(new QLabel(QStringLiteral("表内枚举:"), this));
  enumHeader->addStretch();
  auto *addEnumBtn = makeCompactButton(QStringLiteral("+ 加枚举"), this);
  auto *delEnumBtn = makeCompactButton(QStringLiteral("- 删枚举"), this);
  auto *enumMove = new AuiRowMoveButtons(this);
  enumHeader->addWidget(addEnumBtn);
  enumHeader->addWidget(delEnumBtn);
  enumHeader->addWidget(enumMove);

  // 上下两段可拖动：枚举主表 / 枚举选项
  auto *enumSplit = new AuiSplitter(Qt::Vertical, this);
  enumSplit->setObjectName(QStringLiteral("enumSplit"));
  enumSplit->setChildrenCollapsible(false);
  auto *enumLay = makeSection(enumSplit);
  enumLay->addLayout(enumHeader);
  enumSplit->addWidget(enumLay->parentWidget());

  m_enumTable = makeConfigTable({{QStringLiteral("枚举列"), QHeaderView::Interactive, 150},
                                 {QString::fromUtf8(CodeConstants::UiText::kDescription), QHeaderView::Stretch, 0}},
                                this, 72, 0, QAbstractItemView::SelectRows);
  m_enumTable->setToolTip(QStringLiteral("枚举列需与字段表格中的列名一致（如 status）"));
  enumLay->addWidget(m_enumTable, 1);
  enumMove->bind(
      m_enumTable,
      [this](int from, int to) {
        syncEnumDrafts();  // 主表/选项表的当前编辑内容先落 draft（切行同款语义）
        m_enums.swapItemsAt(from, to);
        rebuildEnumMaster();  // 按新顺序重建主表（内部 m_enumSyncing 守卫）
        return true;
      },
      [this] {
        if (!m_loading) emit configChanged();
      });
  // 枚举列候选（预设 = 字段表格列名）由 refreshColumnCandidates 遍历行刷新
  m_enumTable->verticalHeader()->setDefaultSectionSize(30);

  auto *optHeader = new QHBoxLayout;
  optHeader->addWidget(new QLabel(QStringLiteral("枚举选项（选中上方枚举后编辑）:"), this));
  optHeader->addStretch();
  auto *addOptBtn = makeCompactButton(QStringLiteral("+ 加选项"), this);
  auto *delOptBtn = makeCompactButton(QStringLiteral("- 删选项"), this);
  auto *optMove = new AuiRowMoveButtons(this);
  optHeader->addWidget(addOptBtn);
  optHeader->addWidget(delOptBtn);
  optHeader->addWidget(optMove);
  auto *optLay = makeSection(enumSplit);
  optLay->addLayout(optHeader);
  enumSplit->addWidget(optLay->parentWidget());

  m_enumOptTable = makeConfigTable({{QStringLiteral("成员名(key)"), QHeaderView::Interactive, 120},
                                    {QStringLiteral("说明(label)"), QHeaderView::Stretch, 0},
                                    {QStringLiteral("值(value)"), QHeaderView::Interactive, 90},
                                    {QString::fromUtf8(CodeConstants::UiText::kValueType), QHeaderView::Interactive, 96}},
                                   this, 100, 0, QAbstractItemView::SelectItems);
  optLay->addWidget(m_enumOptTable, 1);
  optMove->bind(
      m_enumOptTable,
      [this](int from, int to) {
        if (m_enumCurRow < 0 || m_enumCurRow >= m_enums.size()) return false;
        syncEnumDrafts();  // 选项表的当前编辑内容先落 draft（切行同款语义）
        auto &options = m_enums[m_enumCurRow].options;
        if (from < 0 || to < 0 || from >= options.size() || to >= options.size()) return false;
        options.swapItemsAt(from, to);
        fillEnumOptions(m_enumCurRow);  // 按新顺序重建选项表（含值类型下拉）
        return true;
      },
      [this] {
        if (!m_loading) emit configChanged();
      },
      0);
  enumSplit->setStretchFactor(0, 1);
  enumSplit->setStretchFactor(1, 2);
  enumSplit->setSizes({160, 320});
  enumTab->addWidget(enumSplit, 1);

  // 各配置表统一行高，避免默认行高偏挤
  for (auto *tw : {m_colsTable, m_viewTable, m_sortTable, m_buttonTable, m_joinTable, m_indexTable,
                   m_enumTable, m_enumOptTable}) {
    tw->verticalHeader()->setDefaultSectionSize(30);
  }

  // ── 全局枚举绑定（字段列 ↔ .jsonglobalenum 枚举，列名与枚举名可不同）──
  auto *geHeader = new QHBoxLayout;
  geHeader->setSpacing(6);
  geHeader->addWidget(new QLabel(QStringLiteral("全局枚举绑定:"), this));
  geHeader->addStretch();
  auto *geRefreshBtn = makeCompactButton(QStringLiteral("刷新"), this);
  geRefreshBtn->setToolTip(QStringLiteral("重新扫描 .jsonglobalenum（外部修改枚举文件后使用）"));
  auto *geAutoBtn = makeCompactButton(QStringLiteral("按列名匹配"), this);
  geAutoBtn->setToolTip(QStringLiteral("把名称相同且尚未绑定的字段列与全局枚举自动配对"));
  auto *geAddBtn = makeCompactButton(QStringLiteral("+ 加绑定"), this);
  auto *geDelBtn = makeCompactButton(QStringLiteral("- 删绑定"), this);
  geHeader->addWidget(geRefreshBtn);
  geHeader->addWidget(geAutoBtn);
  geHeader->addWidget(geAddBtn);
  geHeader->addWidget(geDelBtn);
  enumTab->addLayout(geHeader);

  m_globalEnumTable = makeConfigTable(
      {{QStringLiteral("字段列"), QHeaderView::Interactive, 150},
       {QStringLiteral("全局枚举"), QHeaderView::Interactive, 180},
       {QStringLiteral("选项预览"), QHeaderView::Stretch, 0}},
      this, 90, 180, QAbstractItemView::SelectRows);
  m_globalEnumTable->setToolTip(
      QStringLiteral("字段列：本表物理列；全局枚举：.jsonglobalenum 中的枚举 name。\n"
                     "两者可以不同名；选项预览显示实际取值，未定义时提示。"));
  m_globalEnumTable->verticalHeader()->setDefaultSectionSize(30);
  enumTab->addWidget(m_globalEnumTable);

  connect(geAddBtn, &QPushButton::clicked, this, [this]() {
    appendGlobalEnumRow(JsonTableGlobalEnumRef());
    m_globalEnumTable->selectRow(m_globalEnumTable->rowCount() - 1);
  });
  connect(geDelBtn, &QPushButton::clicked, this, [this]() {
    const int row = m_globalEnumTable->currentRow();
    if (row < 0) return;
    m_globalEnumTable->removeRow(row);
  });
  connect(geAutoBtn, &QPushButton::clicked, this, [this]() { autoMatchGlobalEnums(); });
  connect(geRefreshBtn, &QPushButton::clicked, this, [this]() {
    refreshGlobalEnumCandidates();
    updateValidateStatus();
  });

  // ── 多语言翻译表配置（多语言页）──
  m_i18nCheck =
      new QCheckBox(QStringLiteral("启用多语言（主表 + 翻译表联合查询/事务写入/级联删除）"), this);
  i18nTab->addWidget(m_i18nCheck);
  auto *i18nRow1 = new QHBoxLayout;
  i18nRow1->setSpacing(6);
  i18nRow1->addWidget(new QLabel(QStringLiteral("翻译表:"), this));
  m_i18nTableEdit = new QLineEdit(this);
  m_i18nTableEdit->setPlaceholderText(QStringLiteral("如 shop0"));
  // 水平 Ignored：窄面板下可压缩（同顶部行，见 addField 注释）
  m_i18nTableEdit->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  i18nRow1->addWidget(m_i18nTableEdit, 1);
  i18nRow1->addWidget(new QLabel(QStringLiteral("外键列:"), this));
  m_i18nExtEdit = new QLineEdit(this);
  m_i18nExtEdit->setPlaceholderText(QStringLiteral("如 ext_id"));
  m_i18nExtEdit->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  i18nRow1->addWidget(m_i18nExtEdit, 1);
  i18nRow1->addWidget(new QLabel(QStringLiteral("语言列:"), this));
  m_i18nLangKeyEdit = new QLineEdit(this);
  m_i18nLangKeyEdit->setPlaceholderText(QStringLiteral("如 lang"));
  m_i18nLangKeyEdit->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  i18nRow1->addWidget(m_i18nLangKeyEdit, 1);
  i18nTab->addLayout(i18nRow1);
  auto *i18nRow2 = new QHBoxLayout;
  i18nRow2->setSpacing(6);
  i18nRow2->addWidget(new QLabel(QStringLiteral("默认语言:"), this));
  m_i18nDefaultLangEdit = new QLineEdit(this);
  m_i18nDefaultLangEdit->setMaximumWidth(80);
  m_i18nDefaultLangEdit->setPlaceholderText(QStringLiteral("zh"));
  i18nRow2->addWidget(m_i18nDefaultLangEdit);
  i18nRow2->addWidget(new QLabel(QStringLiteral("语言来源:"), this));
  m_i18nLangFromCombo = AuiComboBox::create(this);
  m_i18nLangFromCombo->addItem(QStringLiteral("body（请求体 lang 字段）"), QStringLiteral("body"));
  m_i18nLangFromCombo->addItem(QStringLiteral("header（请求头，预留）"), QStringLiteral("header"));
  m_i18nLangFromCombo->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  i18nRow2->addWidget(m_i18nLangFromCombo);
  i18nTab->addLayout(i18nRow2);
  // ── 多语言字段表格（列 = 字段名 + 显示标题；标题空 = 回退链）──
  auto *i18nFieldHeader = new QHBoxLayout;
  i18nFieldHeader->setSpacing(6);
  auto *i18nFieldTip = new QLabel(
      QStringLiteral("多语言字段（显示标题空 = 回退：标题映射 → 翻译表列注释 → 字段名）"), this);
  i18nFieldTip->setToolTip(
      QStringLiteral("字段为翻译表的文本列（不能与主表列重名）；\n"
                     "显示标题为生成页面的列标题，留空时按回退链取名"));
  i18nFieldHeader->addWidget(i18nFieldTip);
  i18nFieldHeader->addStretch();
  m_i18nFieldAddBtn = makeCompactButton(QStringLiteral("+ 加字段"), this);
  m_i18nFieldDelBtn = makeCompactButton(QStringLiteral("- 删字段"), this);
  i18nFieldHeader->addWidget(m_i18nFieldAddBtn);
  i18nFieldHeader->addWidget(m_i18nFieldDelBtn);
  i18nTab->addLayout(i18nFieldHeader);
  m_i18nFieldTable = makeConfigTable(
      {{QStringLiteral("字段"), QHeaderView::Interactive, 160},
       {QStringLiteral("显示标题"), QHeaderView::Stretch, 0}},
      this, 90, 0, QAbstractItemView::SelectItems);
  i18nTab->addWidget(m_i18nFieldTable);
  // ── 翻译表额外索引（如 ngram 全文索引；随主表 i18n 派生翻译表生成 DDL）──
  auto *i18nIndexHeader = new QHBoxLayout;
  i18nIndexHeader->setSpacing(6);
  auto *i18nIndexTip =
      new QLabel(QStringLiteral("翻译表索引（可选，派生翻译表时追加；如 name 的 ngram 全文索引）"),
                 this);
  i18nIndexTip->setToolTip(
      QStringLiteral("翻译表通常自动生成 uk_{外键}_{语言列} 唯一索引；\n"
                     "此处可追加全文索引（列填翻译字段名，类型选「全文」，解析器填 ngram）"));
  i18nIndexHeader->addWidget(i18nIndexTip);
  i18nIndexHeader->addStretch();
  m_i18nIndexAddBtn = makeCompactButton(QStringLiteral("+ 加索引"), this);
  m_i18nIndexDelBtn = makeCompactButton(QStringLiteral("- 删索引"), this);
  i18nIndexHeader->addWidget(m_i18nIndexAddBtn);
  i18nIndexHeader->addWidget(m_i18nIndexDelBtn);
  i18nTab->addLayout(i18nIndexHeader);
  m_i18nIndexTable = makeConfigTable({{QStringLiteral("索引名"), QHeaderView::Stretch, 0},
                                      {QStringLiteral("列(逗号分隔)"), QHeaderView::Stretch, 0},
                                      {QStringLiteral("类型"), QHeaderView::Interactive, 72},
                                      {QStringLiteral("解析器"), QHeaderView::Interactive, 90}},
                                     this, 70, 0, QAbstractItemView::SelectItems);
  i18nTab->addWidget(m_i18nIndexTable);
  i18nTab->addStretch(1);
  applyI18nEnabled(false);

  // ── 刷新时忽略的列（排除列）──
  // 从数据库刷新结构时，这些列不会新增也不会被修改；用于 token/locked 等
  // 不希望进入生成配置的认证列。持久化在 table.extra.excludeColumns。
  auto *excludeRow = new QHBoxLayout;
  excludeRow->setSpacing(6);
  excludeRow->addWidget(new QLabel(QStringLiteral("排除列:"), this));
  m_excludeEdit = new QLineEdit(this);
  m_excludeEdit->setPlaceholderText(
      QStringLiteral("逗号分隔，如 token,locked（从数据库刷新时忽略这些列）"));
  m_excludeEdit->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);  // 窄面板可压缩
  m_excludeEdit->setToolTip(
      QStringLiteral("从数据库刷新结构时忽略的列：既不新增、也不修改；\n"
                     "适合 token/locked 等不想进入生成配置的认证列"));
  excludeRow->addWidget(m_excludeEdit, 1);
  ddlTab->addLayout(excludeRow);

  // ── DDL 预览 + 执行区（DDL 页）──
  auto *ddlHeader = new QHBoxLayout;
  ddlHeader->addWidget(new QLabel(QStringLiteral("DDL:"), this));
  ddlHeader->addStretch();
  m_importBtn = makeCompactButton(QStringLiteral("从数据库刷新结构"), this);
  auto *previewBtn = makeCompactButton(QStringLiteral("DDL 预览"), this);
  auto *execBtn = makeCompactButton(QStringLiteral("执行建表"), this);
  ddlHeader->addWidget(m_importBtn);
  ddlHeader->addWidget(previewBtn);
  ddlHeader->addWidget(execBtn);
  ddlTab->addLayout(ddlHeader);

  m_ddlView = new QPlainTextEdit(this);
  m_ddlView->setReadOnly(true);
  m_ddlView->setPlaceholderText(QStringLiteral("点击「DDL 预览」生成 CREATE TABLE 语句"));
  m_ddlView->setMinimumHeight(160);
  ddlTab->addWidget(m_ddlView, 1);

  // meta.db 就绪性由 updateDbButtonStates 统一处理（构造时 config 可能为空，
  // 真正的连接信息在 load() 后才到位，refill 末尾会重新评估）
  updateDbButtonStates();

  // ── 连接 ──
  connect(m_refreshFieldsBtn, &QPushButton::clicked, this, &JsonTableDesigner::importFromDatabase);
  connect(addColBtn, &QPushButton::clicked, this, [this]() { addColumn(); });
  connect(delColBtn, &QPushButton::clicked, this, [this]() { deleteColumn(); });
  // 列顺序调整：整行搬运（setItem 触发 itemChanged → configChanged，无需额外广播）
  colMove->bind(m_colsTable, [this](int from, int to) { return swapColumns(from, to); },
                nullptr, ColColName);
  connect(addIdxBtn, &QPushButton::clicked, this, [this]() { appendIndexRow(); });
  connect(delIdxBtn, &QPushButton::clicked, this, [this]() {
    const int row = m_indexTable->currentRow();
    if (row >= 0) m_indexTable->removeRow(row);
  });
  connect(m_importBtn, &QPushButton::clicked, this, &JsonTableDesigner::importFromDatabase);
  connect(previewBtn, &QPushButton::clicked, this, &JsonTableDesigner::previewDdl);
  m_executeBtn = execBtn;
  connect(execBtn, &QPushButton::clicked, this, &JsonTableDesigner::executeCreateTable);
  connect(addSortBtn, &QPushButton::clicked, this,
          [this]() { appendSortRow(QString(), QStringLiteral("DESC")); });
  connect(delSortBtn, &QPushButton::clicked, this, [this]() {
    const int row = m_sortTable->currentRow();
    if (row >= 0) m_sortTable->removeRow(row);
  });
  connect(m_i18nFieldAddBtn, &QPushButton::clicked, this,
          [this]() { appendI18nFieldRow(QString(), QString()); });
  connect(m_i18nFieldDelBtn, &QPushButton::clicked, this, [this]() {
    const int row = m_i18nFieldTable->currentRow();
    if (row >= 0) m_i18nFieldTable->removeRow(row);
  });
  connect(m_i18nIndexAddBtn, &QPushButton::clicked, this,
          [this]() { appendIndexRowTo(m_i18nIndexTable); });
  connect(m_i18nIndexDelBtn, &QPushButton::clicked, this, [this]() {
    const int row = m_i18nIndexTable->currentRow();
    if (row >= 0) m_i18nIndexTable->removeRow(row);
  });
  connect(addJoinBtn, &QPushButton::clicked, this, [this]() {
    m_joinDrafts.append(JsonTableJoinSpec());
    appendJoinRow();
    // 新行候选（联表表=项目表名；主表列=本表列名；联表列=目标表列名）
    refreshJoinCandidates();
  });
  connect(delJoinBtn, &QPushButton::clicked, this, [this]() {
    const int row = m_joinTable->currentRow();
    if (row >= 0) {
      m_joinTable->removeRow(row);
      if (row < m_joinDrafts.size()) m_joinDrafts.removeAt(row);
      m_joinCurRow = -1;
      m_joinColTable->setRowCount(0);
    }
  });
  // 联表行自动跟随「联表」页的输出字段（不再手动添加）；物理列行跟随字段表格
  viewMove->bind(m_viewTable, [this](int from, int to) { return swapViewRows(from, to); },
                 [this] {
                   if (!m_loading) emit configChanged();
                 },
                 UColRef);
  connect(addEnumBtn, &QPushButton::clicked, this, [this]() {
    syncEnumDrafts();
    JsonTableEnum e;
    m_enums.append(e);
    rebuildEnumMaster();
    const int newRow = m_enumTable->rowCount() - 1;
    m_enumTable->selectRow(newRow);
    m_enumTable->setCurrentCell(newRow, 0);
    // 枚举列为常驻可编辑下拉（cellWidget），直接聚焦输入框进入编辑
    if (auto *c = dynamic_cast<AuiCellEditCombo *>(m_enumTable->cellWidget(newRow, 0)))
      c->lineEdit()->setFocus(Qt::OtherFocusReason);
  });
  connect(delEnumBtn, &QPushButton::clicked, this, [this]() {
    const int row = m_enumTable->currentRow();
    if (row < 0 || row >= m_enums.size()) return;
    syncEnumDrafts();
    m_enums.removeAt(row);
    rebuildEnumMaster();
    const int next = qMin(row, m_enumTable->rowCount() - 1);
    if (next >= 0) m_enumTable->selectRow(next);
  });
  // 枚举主表移动已在创建时绑定（交换 + 重建后由 AuiRowMoveButtons 选中目标行触发主从联动）
  connect(addOptBtn, &QPushButton::clicked, this, [this]() {
    if (m_enumCurRow < 0) return;
    appendEnumOptRow();
  });
  connect(delOptBtn, &QPushButton::clicked, this, [this]() {
    const int row = m_enumOptTable->currentRow();
    if (row >= 0) m_enumOptTable->removeRow(row);
  });
  // 枚举主从表联动：行切换前把主表/选项表的编辑内容存回 m_enums
  connect(m_enumTable, &QTableWidget::currentCellChanged, this,
          [this](int cur, int, int prev, int) {
            if (m_enumSyncing) return;
            syncEnumDrafts();
            fillEnumOptions(cur);
          });
  connect(m_i18nCheck, &QCheckBox::toggled, this, [this](bool on) { applyI18nEnabled(on); });
  // 字段表格编辑 → 列名候选刷新（枚举列下拉/联表外键列/编辑列等）
  connect(m_colsTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *it) {
    if (!it) return;
    refreshColumnCandidates();
  });
  // 字段呈现表「配置」列双击（⚙ 与摘要同一单元格）→ 字段设置面板
  // （单击不弹：避免只想点选单元格/复制摘要时误开对话框）
  connect(m_viewTable, &QTableWidget::cellDoubleClicked, this, [this](int row, int col) {
    if (col == UColCfg) openViewFieldConfig(row);
  });
  // 翻译表名输入 → 多语言字段候选切换
  connect(m_i18nTableEdit, &QLineEdit::textChanged, this,
          [this]() { refreshI18nFieldCandidates(); });

  m_adminPage = new AdminPageWidget(this);
  tabs->addTab(m_adminPage, QStringLiteral("页面与接口"));
  connect(m_adminPage, &AdminPageWidget::configChanged, this, [this]() {
    if (!m_loading) {
      updateGenButtonsEnabled();
      emit configChanged();
      updateValidateStatus();
    }
  });
  layout->addWidget(tabs, 1);

  // ── 交叉校验状态行（被动：随编辑自动刷新，替代原弹窗确定拦截与校验按钮）──
  // 文字可选中复制（错误详情常需贴给他人排查）：QLabel 默认不可选，
  // 开启鼠标/键盘选择后右键自动带「复制」菜单，光标同步换 IBeam 提示可复制
  m_validateLabel = new QLabel(this);
  m_validateLabel->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
  m_validateLabel->setCursor(Qt::IBeamCursor);
  m_validateLabel->setContentsMargins(4, 0, 4, 0);
  layout->addWidget(m_validateLabel);
  // 整体样式表固化构造时的主题色：主题切换后需用当前色重建（applyStyle 内部
  // 已同步重建 AuiTabWidget 内容区样式），否则已打开的设计器在深色下残留浅色。
  // 交叉校验标签的颜色也固化在样式表里，随主题一并重建
  connect(&SettingStore::ins(), &SettingStore::themeChanged, this, [this]() {
    applyStyle();
    updateValidateStatus();
  });
  applyStyle();
}

// ════════════════════════════════════════════════════════════
//  refill（loadConfig 后全量回填各表格）
// ════════════════════════════════════════════════════════════

void JsonTableDesigner::refill() {
  m_loading = true;
  m_nameEdit->setText(m_table.tableName);
  m_modelEdit->setText(m_table.modelName);
  m_commentEdit->setText(m_table.tableComment);
  m_manualUpdateCheck->setChecked(m_table.manualUpdateTime);
  m_frontendCheck->setChecked(m_table.frontend);
  m_adminPage->setConfig(m_table.extra.value("adminPage").toObject());
  m_genAddCheck->setChecked(m_table.genAdd);
  m_genEditCheck->setChecked(m_table.genEdit);
  m_genDeleteCheck->setChecked(m_table.genDelete);
  m_genDetailCheck->setChecked(m_table.genDetail);
  // 回填后同步按钮组可用状态（仅置灰联动，勾选值保持 m_table 原样）
  updateGenButtonsEnabled();
  m_genCacheCheck->setChecked(m_table.genCache);
  {
    // C 端形态：bool + mode → 下拉（"none"/"query"/"empty"）
    const QString appMode =
        m_table.appQuery ? (m_table.appQueryMode == QStringLiteral("empty")
                                ? QStringLiteral("empty")
                                : QStringLiteral("query"))
                         : QStringLiteral("none");
    const int appIdx = m_appQueryCombo->findData(appMode);
    m_appQueryCombo->setCurrentIndex(appIdx >= 0 ? appIdx : 0);
    const int authIdx = m_appAuthCombo->findData(m_table.appAuth);
    m_appAuthCombo->setCurrentIndex(authIdx >= 0 ? authIdx : 1);
    m_appAuthCombo->setEnabled(appMode != QStringLiteral("none"));
    m_appOutCols = m_table.appOutCols;
    updateAppOutBtn();
  }
  fillColumns(m_table.columns);
  fillIndexes(m_table.indexes);
  fillJoins(m_table.joinTables);
  fillViewTable();
  // 记录回填后的行序基线：保存时只有用户真正移动过行才落 viewOrder，
  // 避免打开文件后没动就凭空新增键（那会让「单击/失焦」被误判成内容变化）
  m_viewBaselineOrder.clear();
  for (int r = 0; r < m_viewTable->rowCount(); ++r) {
    const QString ref = viewRefText(r);
    if (!ref.isEmpty()) m_viewBaselineOrder << ref;
  }
  fillSortTable(m_table.selColsSort);
  m_buttons = m_table.buttons;
  fillButtons();
  m_enums = m_table.enums;
  rebuildEnumMaster();
  if (m_enumTable->rowCount() > 0) m_enumTable->selectRow(0);
  refreshGlobalEnumCandidates();
  rebuildGlobalEnumTable();
  m_i18nCheck->setChecked(m_table.i18n.isEnabled());
  m_i18nTableEdit->setText(m_table.i18n.table);
  m_i18nExtEdit->setText(m_table.i18n.extKey);
  m_i18nLangKeyEdit->setText(m_table.i18n.langKey);
  m_i18nDefaultLangEdit->setText(m_table.i18n.defaultLang);
  comboSelectData(m_i18nLangFromCombo, m_table.i18n.langFrom);
  m_i18nFieldTable->setRowCount(0);
  for (const auto &f : m_table.i18n.fields) appendI18nFieldRow(f.name, f.label);
  fillIndexTable(m_i18nIndexTable, m_table.i18n.indexes);
  applyI18nEnabled(m_i18nCheck->isChecked());
  // 排除列（设计器专属键，存 table.extra，生成期不消费）
  QStringList excludedColumns;
  const QJsonArray excludedArray =
      m_table.extra.value(QString::fromLatin1(JsonTableKey::kExcludeColumns)).toArray();
  for (const auto &value : excludedArray) {
    const QString name = value.toString().trimmed();
    if (!name.isEmpty()) excludedColumns << name;
  }
  m_excludeEdit->setText(joinCsv(excludedColumns));
  refreshColumnCandidates();
  refreshI18nFieldCandidates();
  m_loading = false;
  updateDbButtonStates();
  updateValidateStatus();
}

void JsonTableDesigner::updateDbButtonStates() {
  // 密码允许为空（本机 MySQL 免密场景），只要求连接定位三要素齐全
  const bool ready =
      !m_config.dbHost.isEmpty() && !m_config.dbUser.isEmpty() && !m_config.dbDatabase.isEmpty();
  const QString readyTip = QStringLiteral("按当前表名拉取数据库结构，先展示差异再按勾选应用");
  const QString missingTip =
      QStringLiteral("meta.db 未配置完整（host/user/database），无法从数据库刷新结构");
  if (m_executeBtn) m_executeBtn->setEnabled(ready && !m_dbBusy);
  for (QPushButton *button : {m_importBtn, m_refreshFieldsBtn}) {
    if (!button) continue;
    button->setEnabled(ready && !m_dbBusy);
    button->setToolTip(ready ? readyTip : missingTip);
  }
}

void JsonTableDesigner::load(const JsonTableTable &table, const JsonTableConfig &config,
                             const QString &filePath) {
  ++m_revision;
  m_table = table;
  m_config = config;
  m_filePath = filePath;
  m_buttons = table.buttons;
  refill();
}

void JsonTableDesigner::updateValidateStatus() {
  if (!m_validateLabel) return;
  QString err;
  if (validateCrossRefs(&err)) {
    m_validateLabel->setText(QStringLiteral("✓ 交叉引用校验通过"));
    m_validateLabel->setStyleSheet(
        QStringLiteral("color: %1; font-size: 12px;").arg(AuiStyle::mutedTextColor().name()));
  } else {
    m_validateLabel->setText(QStringLiteral("⚠ %1").arg(err));
    m_validateLabel->setStyleSheet(
        QStringLiteral("color: %1; font-size: 12px;").arg(AuiStyle::warningColor().name()));
  }
}

void JsonTableDesigner::applyI18nEnabled(bool on) {
  m_i18nTableEdit->setEnabled(on);
  m_i18nExtEdit->setEnabled(on);
  m_i18nLangKeyEdit->setEnabled(on);
  m_i18nDefaultLangEdit->setEnabled(on);
  m_i18nLangFromCombo->setEnabled(on);
  m_i18nFieldTable->setEnabled(on);
  m_i18nFieldAddBtn->setEnabled(on);
  m_i18nFieldDelBtn->setEnabled(on);
  m_i18nIndexTable->setEnabled(on);
  m_i18nIndexAddBtn->setEnabled(on);
  m_i18nIndexDelBtn->setEnabled(on);
}

void JsonTableDesigner::updateGenButtonsEnabled() {
  // 仅联动可用状态（置灰），不改勾选值：collect 仍按原勾选保存，
  // 「生成前端页面」重新勾上后按钮配置原样恢复
  const bool on = m_frontendCheck->isChecked();
  m_genAddCheck->setEnabled(on);
  m_genEditCheck->setEnabled(on);
  m_genDeleteCheck->setEnabled(on);
  m_genDetailCheck->setEnabled(on);
  m_genAddCheck->setToolTip(QStringLiteral("工具栏「新增」按钮（打开编辑弹窗新增）"));
  m_genDeleteCheck->setToolTip(
      QStringLiteral("行操作列「删除」图标 + 工具栏「删除」批量按钮（两者同一开关）"));
  m_genDetailCheck->setToolTip(QStringLiteral("行操作列「详情」图标（只读弹窗查看）"));
}

void JsonTableDesigner::connectChangeSignals() {
  // 表格：模型级变更（条目编辑/行增删/搬运）全部覆盖；行内下拉在创建点单独接线
  auto onChange = [this]() {
    if (m_loading) return;
    // 枚举主从联动（fillEnumOptions/rebuildEnumMaster）会重建表格，产生的
    // dataChanged/rowsInserted 是程序性刷新而非用户编辑，不能误报「已修改」
    //（典型路径：点表内枚举任意一行 → 联动重建选项表 → 若不挡会立即亮保存）
    if (m_enumSyncing) return;
    // 联表输出字段表格程序性重建（fillJoinCols）同理：接线在 model 层
    //（dataChanged/rowsRemoved/rowsInserted），表格自身 blockSignals 挡不住；
    // 不挡的话重建中 setRowCount(0) 会同步跑 updateValidateStatus → collectJoins
    // → syncJoinColsToDraft，把此刻的空表格内容写进 drafts 造成输出字段丢失
    if (m_joinColRebuilding) return;
    emit configChanged();
    updateValidateStatus();
  };
  for (QTableWidget *tw : findChildren<QTableWidget *>()) {
    connect(tw->model(), &QAbstractItemModel::dataChanged, this, onChange);
    connect(tw->model(), &QAbstractItemModel::rowsInserted, this, onChange);
    connect(tw->model(), &QAbstractItemModel::rowsRemoved, this, onChange);
  }
  // 静态输入控件（setupUI 构建的顶层控件；行内下拉的内部输入框跳过：
  // 后者随 combo 一起单独接线，避免「点一下单元格」就误报变化）
  for (QLineEdit *le : findChildren<QLineEdit *>()) {
    if (qobject_cast<QComboBox *>(le->parentWidget())) continue;
    connect(le, &QLineEdit::textChanged, this, onChange);
  }
  for (QCheckBox *cb : findChildren<QCheckBox *>()) {
    connect(cb, &QCheckBox::toggled, this, onChange);
  }
  for (QComboBox *combo : findChildren<QComboBox *>()) {
    connect(combo, &QComboBox::currentIndexChanged, this, onChange);
  }
  // 「表单展示」「输出」勾选变化 → 刷新该行配置摘要
  connect(m_viewTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *it) {
    if (!it || m_loading || it->row() < 0) return;
    if (it->column() == UColVisible || it->column() == UColOutput)
      refreshViewCfgSummary(it->row());
  });
  // 多语言页「显示标题」编辑 → 实时同步字段呈现 i18n 行标题（两处联动；
  // 数据落盘仍走 collectTable，此处仅刷新界面，不重复广播 configChanged）
  connect(m_i18nFieldTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *it) {
    if (!it || m_loading || it->column() != 1 || it->row() < 0) return;
    auto *nameCombo = dynamic_cast<AuiCellEditCombo *>(m_i18nFieldTable->cellWidget(it->row(), 0));
    const QString name = nameCombo ? nameCombo->text().trimmed() : QString();
    if (name.isEmpty()) return;
    const QString label = it->text().trimmed();
    const QString title = label.isEmpty() ? name : label;  // 空 = 回退字段名
    for (int r = 0; r < m_viewTable->rowCount(); ++r) {
      if (viewRefText(r) != name) continue;
      auto *titleIt = m_viewTable->item(r, UColTitle);
      // i18n 行标题条目无 ItemIsEditable（appendRow 置只读）；物理列行不动
      if (titleIt && titleIt->flags().testFlag(Qt::ItemIsEditable)) break;
      if (titleIt) titleIt->setText(title);
      // 只读标题行挂有 AuiCellReadBox，同步其显示文本（item 是数据源）
      if (auto *rb = dynamic_cast<AuiCellReadBox *>(m_viewTable->cellWidget(r, UColTitle)))
        rb->setText(title);
      break;
    }
  });
  // 联表页「显示标题」编辑 → 实时同步字段呈现联表行标题（对齐多语言页两处联动；
  // 数据落盘仍走 collectTable，此处仅刷新界面）。标题链与 fillViewTable 一致：
  // 编辑态 label > 目标列注释（m_aliasComments 回填缓存）> 别名
  connect(m_joinColTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *it) {
    if (!it || m_loading || m_joinColRebuilding) return;
    // 输出别名提交：别名是字段呈现的行身份，需同步迁移 ref/标题回退/排序引用。
    // 只迁移带联表徽标的行，避免误改同名物理列（冲突配置本身会被校验拦截）。
    if (it->column() == JColAlias && it->row() >= 0) {
      const int jr = m_joinTable->currentRow();
      if (jr < 0 || jr >= m_joinDrafts.size()) return;
      auto *colCombo =
          dynamic_cast<AuiCellEditCombo *>(m_joinColTable->cellWidget(it->row(), JColCol));
      const QString col = colCombo ? colCombo->text().trimmed() : QString();
      const QString table = m_joinDrafts.at(jr).table.trimmed();
      if (col.isEmpty() || table.isEmpty()) return;
      const QString newAlias =
          it->text().trimmed().isEmpty() ? table + QLatin1Char('_') + col : it->text().trimmed();
      QString oldAlias = it->data(Qt::UserRole).toString();
      if (oldAlias.isEmpty()) oldAlias = table + QLatin1Char('_') + col;
      if (oldAlias == newAlias) {
        if (it->data(Qt::UserRole).toString() != newAlias) it->setData(Qt::UserRole, newAlias);
        return;
      }
      it->setData(Qt::UserRole, newAlias);
      // 别名 → 目标列注释缓存跟随迁移（标题回退链使用）
      if (m_aliasComments.contains(oldAlias)) {
        const QString comment = m_aliasComments.take(oldAlias);
        m_aliasComments.insert(newAlias, comment);
      }
      m_viewTable->model()->blockSignals(true);
      for (int r = 0; r < m_viewTable->rowCount(); ++r) {
        auto *refIt = m_viewTable->item(r, UColRef);
        if (!refIt || refIt->text() != oldAlias) continue;
        auto *cfgIt = m_viewTable->item(r, UColCfg);
        if (!cfgIt || cfgIt->icon().isNull()) continue;  // 仅联表行（带徽标）
        refIt->setText(newAlias);
        // 标题仍是旧别名（自动回退值）时同步为新别名回退
        if (auto *titleIt = m_viewTable->item(r, UColTitle)) {
          if (titleIt->text() == oldAlias) {
            QString fallback = newAlias;
            if (m_aliasComments.contains(newAlias) &&
                !m_aliasComments.value(newAlias).isEmpty()) {
              fallback = m_aliasComments.value(newAlias);
            }
            titleIt->setText(fallback);
            if (auto *rb = dynamic_cast<AuiCellReadBox *>(
                    m_viewTable->cellWidget(r, UColTitle))) {
              rb->setText(fallback);
            }
          }
        }
      }
      m_viewTable->model()->blockSignals(false);
      m_sortTable->model()->blockSignals(true);
      for (int r = 0; r < m_sortTable->rowCount(); ++r) {
        auto *sortIt = m_sortTable->item(r, 0);
        if (sortIt && sortIt->text() == oldAlias) sortIt->setText(newAlias);
      }
      m_sortTable->model()->blockSignals(false);
      syncJoinColsToDraft(jr);
      m_table.joinTables = collectJoins();
      updateValidateStatus();
      return;
    }
    if (it->column() != JColLabel || it->row() < 0) return;
    // alias = 被联表名_输出列名（表名取主从联动的当前声明行编辑态）
    const int jr = m_joinTable->currentRow();
    if (jr < 0 || jr >= m_joinDrafts.size()) return;
    auto *colCombo = dynamic_cast<AuiCellEditCombo *>(m_joinColTable->cellWidget(it->row(), JColCol));
    const QString col = colCombo ? colCombo->text().trimmed() : QString();
    const QString table = m_joinDrafts.at(jr).table.trimmed();
    if (col.isEmpty() || table.isEmpty()) return;
    QString alias = cellOf(m_joinColTable, it->row(), JColAlias).trimmed();
    if (alias.isEmpty()) alias = table + QLatin1Char('_') + col;
    const QString label = it->text().trimmed();
    QString fallback = alias;
    if (m_aliasComments.contains(alias) && !m_aliasComments.value(alias).isEmpty())
      fallback = m_aliasComments.value(alias);
    const QString title = label.isEmpty() ? fallback : label;
    for (int r = 0; r < m_viewTable->rowCount(); ++r) {
      if (viewRefText(r) != alias) continue;
      auto *titleIt = m_viewTable->item(r, UColTitle);
      // 联表行标题条目无 ItemIsEditable（appendRow 置只读）；物理列行不动
      if (titleIt && titleIt->flags().testFlag(Qt::ItemIsEditable)) break;
      if (titleIt) titleIt->setText(title);
      // 只读标题行挂有 AuiCellReadBox，同步其显示文本（item 是数据源）
      if (auto *rb = dynamic_cast<AuiCellReadBox *>(m_viewTable->cellWidget(r, UColTitle)))
        rb->setText(title);
      break;
    }
  });
}

void JsonTableDesigner::applyStyle() {
  const auto fontPx = QString::number(AuiStyle::dialogFontSize());
  const auto text = AuiStyle::textColor().name();
  const auto border = AuiStyle::borderColor().name();
  const auto bg = AuiStyle::panelBackground().name();
  const auto headerBg = AuiStyle::background().name();
  const auto alt = AuiStyle::listAlternateBackground().name();

  QString qss = QStringLiteral(
                    "QLabel { font-size: %1px; color: %2; background: transparent; }"
                    "QPushButton { padding: 2px 8px; font-size: %1px; color: %2; }"
                    "QCheckBox { font-size: %1px; color: %2; }"
                    // 禁用态降为弱色：控件级样式表优先于全局样式表，
                    // 全局的 QCheckBox:disabled 在此被覆盖，必须本地补
                    "QCheckBox:disabled { color: %7; }"
                    "QTableWidget { font-size: %1px; background: %4; color: %2;"
                    "  gridline-color: %3; alternate-background-color: %5; }"
                    "QTableWidget::item { color: %2; }"
                    "QHeaderView::section { padding: 2px; font-size: %1px;"
                    "  background: %6; color: %2; border: none;"
                    "  border-right: 1px solid %3; border-bottom: 1px solid %3; }"
                    "QComboBox { font-size: %1px; color: %2; background: %4;"
                    "  border: 1px solid %3; border-radius: 3px; padding: 1px 4px; }"
                    "QLineEdit { font-size: %1px; color: %2; background: %4;"
                    "  border: 1px solid %3; border-radius: 3px; padding: 1px 4px; }"
                    "QPlainTextEdit { font-size: %1px; color: %2; background: %4;"
                    "  border: 1px solid %3; }"
                    // 分隔条由 AuiSplitterHandle 自绘（1px 细线 + 三点抓手），
                    // 不走 QSS，避免样式表与自绘重叠
                    "QScrollBar:vertical, QScrollBar:horizontal { background: %4; }")
                    .arg(fontPx, text, border, bg, alt, headerBg,
                         AuiStyle::mutedTextColor().name());
  setStyleSheet(qss);
  // AuiTabWidget 的内容区背景固化在控件级样式表中，主题切换时需同步重建
  // （含嵌套的「页面与接口」页签）。
  for (AuiTabWidget *tabs : findChildren<AuiTabWidget *>()) tabs->reloadStyle();
}

// ════════════════════════════════════════════════════════════
//  结果收集
// ════════════════════════════════════════════════════════════

JsonTableTable JsonTableDesigner::collectTable() const {
  JsonTableTable t = m_table;  // extra 未知键保真（joinTable 等未结构化节点原样写回）
  t.tableName = m_nameEdit->text().trimmed();
  t.modelName = m_modelEdit->text().trimmed();
  t.tableComment = m_commentEdit->text().trimmed();
  t.manualUpdateTime = m_manualUpdateCheck->isChecked();
  t.frontend = m_frontendCheck->isChecked();
  const QJsonObject adminPage = m_adminPage->config();
  if (adminPage.isEmpty()) t.extra.remove("adminPage");
  else t.extra.insert("adminPage", adminPage);
  t.genAdd = m_genAddCheck->isChecked();
  t.genEdit = m_genEditCheck->isChecked();
  t.genDelete = m_genDeleteCheck->isChecked();
  t.genDetail = m_genDetailCheck->isChecked();
  t.genCache = m_genCacheCheck->isChecked();
  // C 端形态：下拉 → bool + mode（"query" 不落 mode 键，缺省=只读查询）
  const QString appMode = m_appQueryCombo->currentData().toString();
  t.appQuery = (appMode != QStringLiteral("none"));
  t.appQueryMode = (appMode == QStringLiteral("empty")) ? QStringLiteral("empty") : QString();
  t.appAuth = m_appAuthCombo->currentData().toString();
  if (t.appAuth.isEmpty()) t.appAuth = QStringLiteral("user");
  // C 端出参白名单：仅 appQuery 生效；按字段表顺序，过滤已删除/改名的列
  t.appOutCols.clear();
  if (t.appQuery) {
    for (int r = 0; r < m_colsTable->rowCount(); ++r) {
      const QString name = cellText(r, ColColName);
      if (!name.isEmpty() && m_appOutCols.contains(name)) t.appOutCols.append(name);
    }
  }
  t.buttons = m_buttons;
  t.columns = collectColumns();
  t.indexes = collectIndexes();
  // ── 表级进阶键 ──
  t.joinTable = m_table.joinTable;  // 旧格式联表不再编辑，原样保真（避免旧文件保存丢失）
  t.joinTables = collectJoins();
  collectViewTable(&t);  // 统一字段表格 → 三视图（selCols/eq/like/gap/editCols）
  // 字段呈现行序持久化（设计器专属键，存 extra；生成端不消费）：
  // 只有用户真正移动过行（与回填基线不同）才写；未动时保持文件原状，
  // 避免打开后凭空新增键，进而让「单击/失焦」被误判成内容变化
  QStringList currentOrder;
  for (int r = 0; r < m_viewTable->rowCount(); ++r) {
    const QString ref = viewRefText(r);
    if (!ref.isEmpty()) currentOrder << ref;
  }
  if (currentOrder != m_viewBaselineOrder) {
    QJsonArray viewOrderArr;
    for (const QString &ref : currentOrder) viewOrderArr.append(ref);
    if (viewOrderArr.isEmpty())
      t.extra.remove(QString::fromLatin1(JsonTableKey::kViewOrder));
    else
      t.extra.insert(QString::fromLatin1(JsonTableKey::kViewOrder), viewOrderArr);
  }
  t.selColsSort = collectSort();
  t.enums = collectEnums();
  t.globalEnumRefs = collectGlobalEnumRefs();
  // 旧格式 globalEnumCols 仅保留同名绑定（列名=枚举名），兼容 Nest 等旧生成链；
  // Go / admin_pure 优先消费 globalEnumRefs，支持列名与枚举名不同。
  t.globalEnumCols.clear();
  for (const auto &ref : t.globalEnumRefs) {
    if (!ref.column.isEmpty() && ref.column == ref.enumName &&
        !t.globalEnumCols.contains(ref.column)) {
      t.globalEnumCols.append(ref.column);
    }
  }
  if (m_i18nCheck->isChecked()) {
    t.i18n.table = m_i18nTableEdit->text().trimmed();
    t.i18n.extKey = m_i18nExtEdit->text().trimmed();
    t.i18n.langKey = m_i18nLangKeyEdit->text().trimmed();
    // 多语言字段：从表格收集（对象形态落盘 name + label，label 空 = 回退链）
    QList<JsonTableI18nField> i18nFields;
    for (int r = 0; r < m_i18nFieldTable->rowCount(); ++r) {
      auto *nameCombo = dynamic_cast<AuiCellEditCombo *>(m_i18nFieldTable->cellWidget(r, 0));
      const QString name = nameCombo ? nameCombo->text().trimmed() : QString();
      if (name.isEmpty()) continue;
      JsonTableI18nField f;
      f.name = name;
      // 标题列读多语言字段表自身（cellText 固定读字段表格 m_colsTable，不能用）
      f.label = cellOf(m_i18nFieldTable, r, 1);
      i18nFields.append(f);
    }
    t.i18n.fields = i18nFields;
    t.i18n.indexes = collectIndexesFrom(m_i18nIndexTable);
    t.i18n.defaultLang = m_i18nDefaultLangEdit->text().trimmed();
    if (t.i18n.defaultLang.isEmpty()) t.i18n.defaultLang = QStringLiteral("zh");
    t.i18n.langFrom = m_i18nLangFromCombo->currentData().toString();
    if (t.i18n.langFrom.isEmpty()) t.i18n.langFrom = QStringLiteral("body");
  } else {
    t.i18n = JsonTableI18n();  // 未启用：清空（table 空 → toJson 不落键）
  }
  // 排除列：设计器专属键，写入 extra 保真（生成期不消费）
  setExcludedColumns(&t, splitCsv(m_excludeEdit->text()));
  return t;
}

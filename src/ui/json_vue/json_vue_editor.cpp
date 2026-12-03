/**
 * @file json_vue_editor.cpp
 * @brief .jsonvue 可视化编辑器面板实现
 *
 * 按职责拆分到多个实现文件（共用辅助函数见 json_vue_editor_helpers.h）：
 * - 本文件：构造 / UI 构建 / 样式 / 配置加载与收集 / 事件过滤
 * - json_vue_editor_http.cpp：HTTP 生成与接口配置加载
 * - json_vue_editor_columns.cpp：列 / 查询字段列表操作
 * - json_vue_editor_config.cpp：配置对话框与操作按钮管理
 */

#include "json_vue_editor.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include "json_vue_editor_helpers.h"
#include "src/util/common/code_constants.h"
#include "src/util/common/util_json.h"
#include "src/util/ui/component/aui_button.h"
#include "src/util/ui/component/aui_cell_edit_combo.h"
#include "src/util/ui/component/aui_check_box.h"
#include "src/util/ui/component/aui_combo_box.h"
#include "src/util/ui/component/aui_config_dialog.h"
#include "src/util/ui/component/aui_row_move.h"
#include "src/util/ui/component/aui_style.h"
#include "src/util/ui/component/aui_tab_widget.h"

// ════════════════════════════════════════════════════════════
//  构造
// ════════════════════════════════════════════════════════════

JsonVueEditor::JsonVueEditor(QWidget *parent) : QWidget(parent) {
  // 允许容器自身获得焦点：面板切换（如点击 tab 头）时 focusActiveView()
  // 需要在可视化模式下聚焦到当前页，默认 NoFocus 会导致 setFocus 无效
  setFocusPolicy(Qt::StrongFocus);
  setupUI();
}

// ════════════════════════════════════════════════════════════
//  界面构建
// ════════════════════════════════════════════════════════════

void JsonVueEditor::setupUI() {
  auto *mainLayout = new QVBoxLayout(this);
  mainLayout->setContentsMargins(2, 2, 2, 2);
  mainLayout->setSpacing(2);

  // 显式最小宽度（覆盖布局 minimumSizeHint 聚合）：IDE 左右拆分时可视化面板
  // 允许拖到较窄；行内输入框已设水平 Ignored，窄时内容横向滚动
  setMinimumWidth(300);

  // 页签（对齐成熟低代码平台）。接口与列合并为一个页签：
  // 接口是页面数据的来源，列从接口响应推导，两者是同一条工作流
  // （填 URL → 探测生成列 → 配置列），拆开反而要来回切换
  auto *tabs = new AuiTabWidget(this);
  auto *dataTab = new QWidget(this);
  auto *dataLay = new QVBoxLayout(dataTab);
  dataLay->setContentsMargins(0, 0, 0, 0);
  dataLay->setSpacing(2);
  dataLay->addWidget(buildMetaSection());
  dataLay->addWidget(buildColumnsSection(), 1);
  tabs->addTab(dataTab, QStringLiteral("接口与列"));
  tabs->addTab(buildQueryFieldsSection(), QStringLiteral("查询设置"));
  tabs->addTab(buildButtonsSection(), QStringLiteral("操作按钮"));
  tabs->setTabToolTip(0, QStringLiteral("数据来源（接口 URL）与 HTTP 返回的数据列"));
  mainLayout->addWidget(tabs, 1);

  applyStyle();

  // 连接静态输入控件的编辑信号
  connectStaticControlSignals();

  // 表格文本单元格编辑信号
  connect(m_columnTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *) {
    if (!m_loading) emit configChanged();
  });
  connect(m_queryTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *) {
    if (!m_loading) emit configChanged();
  });
}

void JsonVueEditor::connectStaticControlSignals() {
  // 接口配置区的输入控件
  connect(m_descEdit, &QLineEdit::textChanged, this, [this]() {
    if (!m_loading) emit configChanged();
  });
  connect(m_methodCombo, &QComboBox::currentTextChanged, this, [this]() {
    if (!m_loading) emit configChanged();
  });
  connect(m_dataUrlEdit, &QLineEdit::textChanged, this, [this]() {
    if (!m_loading) emit configChanged();
  });
  connect(m_noDeleteCheck, &QCheckBox::stateChanged, this, [this]() {
    if (!m_loading) emit configChanged();
  });
  connect(m_noEditCheck, &QCheckBox::stateChanged, this, [this]() {
    if (!m_loading) emit configChanged();
  });
  connect(m_noDetailCheck, &QCheckBox::stateChanged, this, [this]() {
    if (!m_loading) emit configChanged();
  });
}

void JsonVueEditor::connectCellWidgetSignals(QWidget *widget) {
  if (!widget) return;
  // 点击单元格内嵌控件（下拉框/复选框）时同步选中所在行（见 eventFilter）
  widget->installEventFilter(this);
  // 所在行选中变化时让控件重绘（NoBorderCombo 的行选中联动背景依赖此刷新）
  QWidget *vp = widget->parentWidget();
  if (auto *t = vp ? qobject_cast<QTableWidget *>(vp->parentWidget()) : nullptr) {
    connect(t->selectionModel(), &QItemSelectionModel::selectionChanged, widget,
            [widget]() { widget->update(); });
  }
  if (auto *cb = qobject_cast<QCheckBox *>(widget)) {
    connect(cb, &QCheckBox::stateChanged, this, [this]() {
      if (!m_loading) emit configChanged();
    });
  } else if (auto *cell = dynamic_cast<AuiCellEditCombo *>(widget)) {
    // 单元格下拉：只在用户真正改变值时上报（点候选 valueCommitted / 编辑提交 textEdited）
    cell->valueCommitted = [this]() {
      if (!m_loading) emit configChanged();
    };
  } else if (auto *combo = qobject_cast<QComboBox *>(widget)) {
    // 只在用户真正改变值时上报：单击/聚焦/程序性同步都不应标记「已修改」
    AuiComboBox::connectValueCommitted(combo, this, [this]() {
      if (!m_loading) emit configChanged();
    });
  }
}

void JsonVueEditor::refreshQueryRowSummary(AuiCellEditCombo *styleCell) {
  // 输入样式变化时同步刷新该行配置按钮摘要（摘要依赖 inputStyle 分支）
  for (int r = 0; r < m_queryTable->rowCount(); ++r) {
    if (m_queryTable->cellWidget(r, QColInputStyle) != styleCell) continue;
    auto *cfg = qobject_cast<QPushButton *>(m_queryTable->cellWidget(r, QColConfig));
    if (cfg) {
      QueryFieldConfig qq;
      readQueryConfig(cfg, qq);
      qq.inputStyle = stringToQueryInputStyle(styleCell->text());
      cfg->setText(queryConfigSummary(qq));
    }
    break;
  }
}

// 构建接口配置区
QWidget *JsonVueEditor::buildMetaSection() {
  // 同页签内的子分组：标题恢复（接口与列页签的上半区）
  auto *group = new QGroupBox(QStringLiteral("接口配置（数据来源）"), this);
  auto *layout = new QVBoxLayout(group);
  layout->setSpacing(2);
  layout->setContentsMargins(4, 2, 4, 2);  // 内边距

  // 接口配置区第 1 行：说明 | 来源 单行排布。
  // 两个输入框使用相同 stretch（1:1）→ 实际宽度相等，且随窗口缩放同步拉伸（尽可能长）
  constexpr int kRowSpacing = 6;
  auto *row = new QHBoxLayout;
  row->setSpacing(kRowSpacing);

  row->addWidget(new QLabel(QString::fromUtf8(CodeConstants::UiText::kDescriptionColon)));
  m_descEdit = new QLineEdit(this);
  m_descEdit->setPlaceholderText(QStringLiteral("请输入界面说明"));
  m_descEdit->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);  // 窄面板可压缩
  row->addWidget(m_descEdit, 1);

  row->addWidget(new QLabel(QStringLiteral("来源:")));
  m_methodCombo = AuiComboBox::create(this);
  m_methodCombo->addItems(
      {QString::fromLatin1(JsonVueHttp::kGet), QString::fromLatin1(JsonVueHttp::kPost),
       QString::fromLatin1(JsonVueHttp::kPut), QString::fromLatin1(JsonVueHttp::kDelete)});
  // 宽度需容纳 "delete" + 箭头区，避免文字被截断；箭头正常显示（不用 hideArrow）
  m_methodCombo->setFixedWidth(70);
  row->addWidget(m_methodCombo);
  m_dataUrlEdit = new QLineEdit(this);
  m_dataUrlEdit->setPlaceholderText(QStringLiteral("例如 config/selectByIn"));
  m_dataUrlEdit->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);  // 窄面板可压缩
  row->addWidget(m_dataUrlEdit, 1);
  // 让方法下拉框与 URL 输入框高度一致，避免并排时错位
  m_methodCombo->setFixedHeight(m_dataUrlEdit->sizeHint().height());
  m_generateBtn = new QPushButton(QStringLiteral("生成"), this);
  // 生成按钮左右净间距为 0：插入 -1×行距 的负 spacer 抵消两侧各 6px 间距，
  // 使按钮紧贴左侧 URL 输入框与右侧问号帮助按钮
  row->addSpacing(-1 * kRowSpacing);
  row->addWidget(m_generateBtn);
  row->addSpacing(-1 * kRowSpacing);
  // 问号帮助按钮：说明 URL 前缀（baseUrl）的来源（悬停提示 + 点击弹对话框）
  row->addWidget(AuiButton::createHelpButton(
      QStringLiteral("URL 前缀来源"),
      QStringLiteral("URL 输入框只需填写相对路径（如 config/selectByIn）。\n"
                     "生成请求时，URL 前缀（baseUrl）取自 api_auth_data.ac 文件：\n"
                     "从当前 .jsonvue 文件所在目录逐级向上查找最近的 api_auth_data.ac，\n"
                     "读取其中的 baseUrl 常量拼接为完整请求地址。\n"
                     "该文件同时提供 authHeader（鉴权头）与 postData（POST 默认数据）。\n\n"
                     "每次点击「生成」都会重新读取该文件，修改后无需重启程序。"),
      this));

  layout->addLayout(row);

  // ── 第2行：三个复选框 ──
  //   不可编辑（修改接口）、不可删除（删除接口）、不可查看详情（详情接口）
  auto *checkRow = new QHBoxLayout;
  m_noEditCheck = new QCheckBox(QStringLiteral("不可编辑"), this);
  m_noDeleteCheck = new QCheckBox(QStringLiteral("不可删除"), this);
  m_noDetailCheck = new QCheckBox(QStringLiteral("不可查看详情"), this);
  checkRow->addWidget(m_noEditCheck);
  checkRow->addWidget(m_noDeleteCheck);
  checkRow->addWidget(m_noDetailCheck);
  checkRow->addStretch();
  layout->addLayout(checkRow);

  connect(m_generateBtn, &QPushButton::clicked, this, &JsonVueEditor::onGenerate);
  return group;
}

QWidget *JsonVueEditor::buildColumnsSection() {
  // 同页签内的子分组：标题恢复（接口与列页签的下半区）
  auto *group = new QGroupBox(QStringLiteral("列配置（HTTP 返回的数据列）"), this);
  auto *layout = new QVBoxLayout(group);
  layout->setSpacing(2);
  layout->setContentsMargins(2, 2, 2, 2);

  // 操作按钮行
  auto *btnRow = new QHBoxLayout;
  m_addColBtn = new QPushButton(QStringLiteral("+ 添加列"), this);
  m_removeColBtn = new QPushButton(QStringLiteral("- 删除列"), this);
  auto *colMove = new AuiRowMoveButtons(this);
  btnRow->addWidget(m_addColBtn);
  btnRow->addWidget(m_removeColBtn);
  btnRow->addWidget(colMove);
  btnRow->addStretch();
  layout->addLayout(btnRow);

  // 列配置表格
  m_columnTable = makeConfigTable(
      {{QStringLiteral("字段名"), QHeaderView::Interactive, 120},
       {QString::fromUtf8(CodeConstants::UiText::kTitle), QHeaderView::Interactive, 120},
       {QStringLiteral("列表列"), QHeaderView::Interactive, 70},
       {QStringLiteral("编辑字段"), QHeaderView::Interactive, 70},
       {QString::fromUtf8(CodeConstants::UiText::kConfig), QHeaderView::Stretch, 0}},
      this, 60, 0, QAbstractItemView::SelectRows);
  // 可见性列命名消歧：勾选控制"字段是否出现在该页"，不是"如何显示"
  if (auto *h = m_columnTable->horizontalHeaderItem(ColQueryVisible)) {
    h->setToolTip(QStringLiteral("勾选：该字段出现在列表页表格中（作为一个列）"));
  }
  if (auto *h = m_columnTable->horizontalHeaderItem(ColEditVisible)) {
    h->setToolTip(QStringLiteral("勾选：该字段出现在编辑表单中（作为一个表单字段）"));
  }
  m_columnTable->installEventFilter(this);  // 拦截空格键：仅进入编辑，不输入空格
  layout->addWidget(m_columnTable);

  colMove->bind(
      m_columnTable,
      [this](int from, int to) {
        JsonVueConfig cfg = collectConfig();
        if (from >= cfg.columns.size() || to >= cfg.columns.size()) return false;
        cfg.columns.swapItemsAt(from, to);
        loadConfig(cfg);
        return true;
      },
      [this] { emit configChanged(); });
  connect(m_addColBtn, &QPushButton::clicked, this, &JsonVueEditor::onAddColumn);
  connect(m_removeColBtn, &QPushButton::clicked, this, &JsonVueEditor::onRemoveColumn);

  return group;
}

QWidget *JsonVueEditor::buildQueryFieldsSection() {
  auto *group = new QGroupBox(this);
  auto *layout = new QVBoxLayout(group);
  layout->setSpacing(2);
  layout->setContentsMargins(2, 2, 2, 2);

  auto *btnRow = new QHBoxLayout;
  m_addQueryBtn = new QPushButton(QStringLiteral("+ 添加查询字段"), this);
  m_removeQueryBtn = new QPushButton(QStringLiteral("- 删除查询字段"), this);
  auto *queryMove = new AuiRowMoveButtons(this);
  btnRow->addWidget(m_addQueryBtn);
  btnRow->addWidget(m_removeQueryBtn);
  btnRow->addWidget(queryMove);
  btnRow->addStretch();
  layout->addLayout(btnRow);

  m_queryTable = makeConfigTable(
      {{QStringLiteral("字段名"), QHeaderView::Interactive, 120},
       {QStringLiteral("标签名"), QHeaderView::Interactive, 120},
       {QStringLiteral("输入框样式"), QHeaderView::Interactive, 100},
       {QStringLiteral("查询关系"), QHeaderView::Interactive, 80},
       {QString::fromUtf8(CodeConstants::UiText::kConfig), QHeaderView::Stretch, 0}},
      this, 60, 0, QAbstractItemView::SelectRows);
  layout->addWidget(m_queryTable);

  queryMove->bind(
      m_queryTable,
      [this](int from, int to) {
        JsonVueConfig cfg = collectConfig();
        if (from >= cfg.queryFields.size() || to >= cfg.queryFields.size()) return false;
        cfg.queryFields.swapItemsAt(from, to);
        loadConfig(cfg);
        return true;
      },
      [this] { emit configChanged(); });
  connect(m_addQueryBtn, &QPushButton::clicked, this, &JsonVueEditor::onAddQueryField);
  connect(m_removeQueryBtn, &QPushButton::clicked, this, &JsonVueEditor::onRemoveQueryField);

  return group;
}

QWidget *JsonVueEditor::buildButtonsSection() {
  auto *group = new QGroupBox(this);
  auto *layout = new QVBoxLayout(group);
  layout->setSpacing(2);
  layout->setContentsMargins(2, 2, 2, 2);

  auto *btnRow = new QHBoxLayout;
  m_addButtonBtn = new QPushButton(QStringLiteral("+ 添加按钮"), this);
  m_removeButtonBtn = new QPushButton(QStringLiteral("- 删除按钮"), this);
  auto *buttonMove = new AuiRowMoveButtons(this);
  btnRow->addWidget(m_addButtonBtn);
  btnRow->addWidget(m_removeButtonBtn);
  btnRow->addWidget(buttonMove);
  btnRow->addStretch();
  layout->addLayout(btnRow);

  m_buttonTable = makeConfigTable(
      {{QStringLiteral("按钮文字"), QHeaderView::Interactive, 120},
       {QStringLiteral("动作标识"), QHeaderView::Interactive, 120},
       {QString::fromUtf8(CodeConstants::UiText::kPosition), QHeaderView::Interactive, 80},
       {QStringLiteral("行为类型"), QHeaderView::Interactive, 100},
       {QString::fromUtf8(CodeConstants::UiText::kConfig), QHeaderView::Stretch, 0}},
      this, 60, 0, QAbstractItemView::SelectRows);
  m_buttonTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  layout->addWidget(m_buttonTable);

  buttonMove->bind(
      m_buttonTable,
      [this](int from, int to) {
        if (from >= m_buttons.size() || to >= m_buttons.size()) return false;
        m_buttons.swapItemsAt(from, to);
        refreshButtonRow(from);
        refreshButtonRow(to);
        return true;
      },
      [this] { emit configChanged(); });
  connect(m_addButtonBtn, &QPushButton::clicked, this, &JsonVueEditor::onAddButton);
  connect(m_removeButtonBtn, &QPushButton::clicked, this, &JsonVueEditor::onRemoveButton);

  return group;
}

/**
 * @brief 应用可视化编辑器的全局 QSS 样式表
 *
 * 统一设置所有子控件的字体大小、内边距、边框等视觉属性，
 * 使界面风格紧凑一致，避免各控件默认间距过大导致操作区域变小。
 */
void JsonVueEditor::applyStyle() {
  // 从主题取色，保证深色/浅色下表格行线、表头、标签、分组标题、输入框均清晰可读
  const auto fontPx = QString::number(AuiStyle::dialogFontSize());
  const auto text = AuiStyle::textColor().name();
  const auto border = AuiStyle::borderColor().name();
  const auto bg = AuiStyle::panelBackground().name();
  const auto headerBg = AuiStyle::background().name();
  const auto alt = AuiStyle::listAlternateBackground().name();

  QString qss = QStringLiteral(
                    // ── QGroupBox 分组容器 + 标题 ──
                    "QGroupBox {"
                    "  font-size: %1px; font-weight: bold; color: %2;"
                    "  border: 1px solid %3; border-radius: 4px;"
                    "  margin-top: 10px; padding-top: 5px;"
                    "  background: transparent;"
                    "}"
                    "QGroupBox::title {"
                    "  subcontrol-origin: margin; left: 2px; padding: 0 2px; color: %2;"
                    "}"
                    // ── QLabel 标签 ──
                    "QLabel { font-size: %1px; color: %2; background: transparent; }"
                    // ── QCheckBox 复选框 ──
                    "QCheckBox { font-size: %1px; color: %2; }"
                    // 禁用态降为弱色：控件级样式表优先于全局样式表，
                    // 全局的 QCheckBox:disabled 在此被覆盖，必须本地补
                    "QCheckBox:disabled { color: %7; }"
                    // ── QLineEdit 输入框 ──
                    "QLineEdit { padding: 1px 2px; font-size: %1px;"
                    "  background: %4; color: %2; border: 1px solid %3; }"
                    // ── QComboBox 下拉框 ──
                    "QComboBox { padding: 0px; font-size: %1px; color: %2; background: %4; }"
                    "QComboBox QAbstractItemView { background: %4; color: %2;"
                    "  selection-background-color: %5; selection-color: %2; }"
                    // ── QPushButton 按钮 ──
                    "QPushButton { padding: 2px 8px; font-size: %1px; color: %2; }"
                    // ── QTableWidget 表格（背景/文字/行线/交替行色）──
                    "QTableWidget { font-size: %1px; background: %4; color: %2;"
                    "  gridline-color: %3; alternate-background-color: %5; }"
                    "QTableWidget::item { color: %2; }"
                    // ── QHeaderView 表头 ──
                    "QHeaderView::section { padding: 2px; font-size: %1px;"
                    "  background: %6; color: %2; border: none;"
                    "  border-right: 1px solid %3; border-bottom: 1px solid %3; }"
                    // ── 滚动条 ──
                    "QScrollBar:vertical, QScrollBar:horizontal { background: %4; }")
                    .arg(fontPx, text, border, bg, alt, headerBg,
                         AuiStyle::mutedTextColor().name());
  setStyleSheet(qss);
  // AuiTabWidget 的内容区背景固化在控件级样式表中，主题切换时需同步重建
  for (AuiTabWidget *tabs : findChildren<AuiTabWidget *>()) tabs->reloadStyle();
}

/// 主题/颜色变化后重新应用样式表
void JsonVueEditor::reloadStyle() { applyStyle(); }

// ════════════════════════════════════════════════════════════
//  加载 / 收集配置
// ════════════════════════════════════════════════════════════

void JsonVueEditor::setJsonVueFilePath(const QString &path) {
  m_jsonvueDir = path.isEmpty() ? QString() : QFileInfo(path).absoluteDir().absolutePath();
}

void JsonVueEditor::loadConfig(const JsonVueConfig &config) {
  m_loading = true;  // 加载期间抑制 configChanged 信号

  // 接口配置
  m_loadedMeta = config.meta;  // 保留界面不再编辑的接口名，避免保存时丢失
  m_descEdit->setText(config.meta.description);
  m_methodCombo->setCurrentText(config.meta.dataMethod);
  m_dataUrlEdit->setText(config.meta.dataUrl);
  m_noDeleteCheck->setChecked(config.meta.noDelete);
  m_noEditCheck->setChecked(config.meta.noEdit);
  m_noDetailCheck->setChecked(config.meta.noDetail);

  // 列配置
  m_columnTable->setRowCount(0);
  for (const auto &col : config.columns) {
    int row = m_columnTable->rowCount();
    m_columnTable->insertRow(row);

    m_columnTable->setItem(row, ColDataName, new QTableWidgetItem(col.dataName));

    // 标题：优先用列表页列标题（queryName），为空则用编辑页标签（editName）
    QString title = col.queryName.isEmpty() ? col.editName : col.queryName;
    m_columnTable->setItem(row, ColTitle, new QTableWidgetItem(title));

    auto *qVis = new AuiCenterCheckBox;
    qVis->setChecked(col.queryVisible);
    m_columnTable->setCellWidget(row, ColQueryVisible, qVis);
    connectCellWidgetSignals(qVis);

    auto *eVis = new AuiCenterCheckBox;
    eVis->setChecked(col.editVisible);
    m_columnTable->setCellWidget(row, ColEditVisible, eVis);
    connectCellWidgetSignals(eVis);

    // 配置按钮（⚙ + 摘要文本，含取值域/显示类型/编辑样式/通用配置）
    auto *configBtn = new QPushButton(columnConfigSummary(col), this);
    storeColumnConfig(configBtn, col);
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
  }

  // 查询字段
  m_queryTable->setRowCount(0);
  for (const auto &q : config.queryFields) {
    int row = m_queryTable->rowCount();
    m_queryTable->insertRow(row);

    m_queryTable->setItem(row, QColDisplayName, new QTableWidgetItem(q.displayName));

    auto *dataCell = new AuiCellEditCombo(m_queryTable, QColDataName, columnDataNames(),
                                          m_queryTable, true);
    dataCell->setText(q.dataName);
    m_queryTable->setCellWidget(row, QColDataName, dataCell);
    connectCellWidgetSignals(dataCell);

    auto *styleCell = new AuiCellEditCombo(
        m_queryTable, QColInputStyle,
        {QString::fromLatin1(JsonVueStyle::kText), QString::fromLatin1(JsonVueStyle::kDate),
         QString::fromLatin1(JsonVueStyle::kSelect)},
        m_queryTable, true);
    styleCell->setText(queryInputStyleToString(q.inputStyle));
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
    relCell->setText(queryRelDataToText(queryRelationToString(q.relation)));
    m_queryTable->setCellWidget(row, QColRelation, relCell);
    connectCellWidgetSignals(relCell);

    // 配置按钮（⚙ + 摘要文本）
    auto *qConfigBtn = new QPushButton(queryConfigSummary(q), this);
    storeQueryConfig(qConfigBtn, q);
    m_queryTable->setCellWidget(row, QColConfig, qConfigBtn);
    qConfigBtn->installEventFilter(this);  // 双击打开查询样式配置
  }

  // 操作按钮
  m_buttons = config.buttons;
  m_buttonTable->setRowCount(0);
  for (const auto &btn : config.buttons) {
    int row = m_buttonTable->rowCount();
    m_buttonTable->insertRow(row);
    m_buttonTable->setItem(row, BColLabel, new QTableWidgetItem(btn.label));
    m_buttonTable->setItem(row, BColActionKey, new QTableWidgetItem(btn.actionKey));
    m_buttonTable->setItem(row, BColPosition,
                           new QTableWidgetItem(buttonPositionToString(btn.position)));
    m_buttonTable->setItem(row, BColActionType,
                           new QTableWidgetItem(buttonActionTypeToString(btn.actionType)));

    // 配置按钮（⚙ + 摘要文本），双击打开配置对话框
    auto *configBtn = new QPushButton(buttonConfigSummary(btn), this);
    m_buttonTable->setCellWidget(row, BColConfig, configBtn);
    configBtn->installEventFilter(this);  // 双击打开按钮配置
  }

  m_loading = false;
  // 标记配置已加载：此后保真合并中数组为空视为用户删除的结果，不再防清空还原
  m_configLoaded = true;
}

JsonVueConfig JsonVueEditor::collectConfig() const {
  JsonVueConfig cfg;

  // 接口配置
  cfg.meta.description = m_descEdit->text().trimmed();
  cfg.meta.dataMethod = m_methodCombo->currentText();
  cfg.meta.dataUrl = m_dataUrlEdit->text().trimmed();
  // 接口名保留加载时的值（界面不再编辑，生成时由来源 URL 自动推导）
  cfg.meta.queryApi = m_loadedMeta.queryApi;
  cfg.meta.deleteApi = m_loadedMeta.deleteApi;
  cfg.meta.updateApi = m_loadedMeta.updateApi;
  cfg.meta.noDelete = m_noDeleteCheck->isChecked();
  cfg.meta.noEdit = m_noEditCheck->isChecked();
  cfg.meta.noDetail = m_noDetailCheck->isChecked();

  // 列配置
  for (int row = 0; row < m_columnTable->rowCount(); ++row) {
    ColumnConfig col;
    auto *dnItem = m_columnTable->item(row, ColDataName);
    if (dnItem) col.dataName = dnItem->text().trimmed();
    auto *qVis = qobject_cast<QCheckBox *>(m_columnTable->cellWidget(row, ColQueryVisible));
    if (qVis) col.queryVisible = qVis->isChecked();
    auto *eVis = qobject_cast<QCheckBox *>(m_columnTable->cellWidget(row, ColEditVisible));
    if (eVis) col.editVisible = eVis->isChecked();
    // 标题（合并后的单列）写回查询标签 queryName（唯一列标签字段；
    // editName 由生成侧 admin_data.ac 自动推导）——实现“配置只要一个标签”
    auto *titleItem = m_columnTable->item(row, ColTitle);
    if (titleItem) {
      col.queryName = titleItem->text().trimmed();
    }
    // 读取所有配置（含 editStyle/editEditable/switchEditable/displayType 等）
    auto *configBtn = qobject_cast<QPushButton *>(m_columnTable->cellWidget(row, ColConfig));
    if (configBtn) {
      readColumnConfig(configBtn, col);
    }

    // 所见即所得：列行原样收集，不再按字段名丢弃。此前新建列（字段名初始为空）
    // 在上移/下移的 collect+load 往返中会直接从界面消失，退出保存时也会静默丢失。
    // 合并按 dataName 补齐，字段名留空的行原样透传。
    cfg.columns.append(col);
  }

  // 查询字段
  for (int row = 0; row < m_queryTable->rowCount(); ++row) {
    QueryFieldConfig q;
    auto *dnItem = m_queryTable->item(row, QColDisplayName);
    if (dnItem) q.displayName = dnItem->text().trimmed();
    auto *dataCell = dynamic_cast<AuiCellEditCombo *>(m_queryTable->cellWidget(row, QColDataName));
    if (dataCell) q.dataName = dataCell->text();
    auto *styleCell =
        dynamic_cast<AuiCellEditCombo *>(m_queryTable->cellWidget(row, QColInputStyle));
    if (styleCell) q.inputStyle = stringToQueryInputStyle(styleCell->text());
    auto *relCell = dynamic_cast<AuiCellEditCombo *>(m_queryTable->cellWidget(row, QColRelation));
    if (relCell) q.relation = stringToQueryRelation(queryRelTextToData(relCell->text()));
    // 读取所有配置
    auto *qConfigBtn = qobject_cast<QPushButton *>(m_queryTable->cellWidget(row, QColConfig));
    if (qConfigBtn) {
      readQueryConfig(qConfigBtn, q);
    }

    // 所见即所得：表格里的行原样收集，不再按标签名丢弃（此前标签名留空的行会被
    // 静默丢弃，导致退出保存后可视化新增的查询字段丢失）。合并按 dataName 补齐，
    // 标签名留空不影响保存与回读。
    cfg.queryFields.append(q);
  }

  // 操作按钮（直接从 m_buttons 返回，表格只用于显示）
  cfg.buttons = m_buttons;

  return cfg;
}

namespace {
/// 合并 meta：以新 meta 为主，把磁盘原文中界面未表达的 key 补齐（保留界面不再编辑的字段）
QJsonObject mergeMeta(const QJsonObject &newMeta, const QJsonObject &oldMeta) {
  QJsonObject out = newMeta;
  for (auto it = oldMeta.begin(); it != oldMeta.end(); ++it) {
    if (!out.contains(it.key())) out.insert(it.key(), it.value());
  }
  return out;
}

/// 按 key 匹配的数组级保真合并：
/// - 新数组非空：以新数组为准（顺序/数量），每个元素同 key 元素缺失的字段从原文补齐
/// - 新数组为空且原文非空：allowEmpty=false（界面未加载）时返回原文，
///   防止界面未加载时保存把数据清空；allowEmpty=true（界面已加载）时返回空数组——
///   加载后数组为空是用户删除的结果，必须如实写盘（否则删除最后一个
///   按钮/查询字段/列后保存，会被本函数还原成删除前的内容）
QJsonArray mergeArrayByKey(const QJsonArray &news, const QJsonArray &olds, const char *key,
                           bool allowEmpty) {
  if (news.isEmpty()) return allowEmpty ? news : olds;
  QJsonArray out;
  for (const auto &nv : news) {
    if (!nv.isObject()) {
      out.append(nv);
      continue;
    }
    QJsonObject ne = nv.toObject();
    const QString neKey = ne.value(QString::fromLatin1(key)).toString();
    for (const auto &ov : olds) {
      if (!ov.isObject()) continue;
      const QJsonObject oe = ov.toObject();
      if (oe.value(QString::fromLatin1(key)).toString() != neKey) continue;
      // 补齐界面未表达的字段（保留原文里用户没改过的配置）
      for (auto it = oe.begin(); it != oe.end(); ++it) {
        if (!ne.contains(it.key())) ne.insert(it.key(), it.value());
      }
      break;
    }
    out.append(ne);
  }
  return out;
}
}  // namespace

void JsonVueEditor::setPreservedSource(const QString &src) {
  // 记录磁盘原文（JSON5 也支持），作为可视化写回时的保真合并底
  if (src.trimmed().isEmpty()) {
    m_preserved = QJsonObject();
    return;
  }
  QJsonParseError perr;
  QJsonDocument doc = UtilJson::fromJson(src, &perr);
  if (perr.error == QJsonParseError::NoError && doc.isObject()) {
    m_preserved = doc.object();
  } else {
    m_preserved = QJsonObject();
  }
}

QJsonObject JsonVueEditor::collectMergedObject() const {
  // 界面当前配置（强类型，含最新编辑值）
  JsonVueConfig cfg = collectConfig();
  QJsonObject root = cfg.toJsonObject();

  // 无原文（新建文件）或原文解析失败时，直接使用界面即时结果，行为与之前一致
  if (m_preserved.isEmpty()) return root;

  // meta：补齐界面未表达的字段
  root[JsonVueKey::kMeta] = mergeMeta(root.value(JsonVueKey::kMeta).toObject(),
                                      m_preserved.value(JsonVueKey::kMeta).toObject());

  // 各业务数组：字段级补齐 + 空数组防清空（防清空仅未加载时生效——
  // 界面加载后数组为空是用户删除的结果，应如实写盘而非还原磁盘原文）
  const bool allowEmpty = m_configLoaded;
  QJsonArray columns =
      mergeArrayByKey(root.value(JsonVueKey::kColumns).toArray(),
                      m_preserved.value(JsonVueKey::kColumns).toArray(), JsonVueKey::kDataName,
                      allowEmpty);
  // 先留存新保存的列数组：合并后需逐列对比"新保存是否写了某键"——
  // UI 把「纯文本」「未声明取值域」表达为不写键（JSON5 写出器跳过空值），
  // 而保真合并会把原文旧键补回来，导致清空后重开又复活（修改无效的错觉）
  const QJsonArray newCols = root.value(JsonVueKey::kColumns).toArray();
  // 列标签已归一为 queryName：清除保真合并可能从原文带回来的旧 editName，
  // 保证写盘后的配置只含一个标签字段
  for (int i = 0; i < columns.size(); ++i) {
    if (columns[i].isObject()) {
      QJsonObject col = columns[i].toObject();
      col.remove(JsonVueKey::kEditName);
      columns[i] = col;
    }
  }
  // 方案 B / 空值语义清理（对照新保存对象逐列判定）：
  //   - 新保存未写 domain 键 → 用户显式清空取值域 → 剔除 domain* 与旧源键
  //     （生成器只认 domain* 键，selectUrl 手动路径不依赖域声明故保留）
  //   - 新保存已写 domain 键 → 剔除旧版数据源键（由 domain* 接管）
  //   - 新保存未写 displayType → 用户选回纯文本 → 剔除 displayType/tagItems/布尔文字
  static const char *kLegacyColSourceKeys[] = {
      JsonVueKey::kBoolSourceFile,   JsonVueKey::kBoolSourceId,
      JsonVueKey::kSelectSourceFile, JsonVueKey::kSelectSourceId,
      JsonVueKey::kSelectUrl};
  for (int i = 0; i < columns.size(); ++i) {
    if (!columns[i].isObject()) continue;
    QJsonObject col = columns[i].toObject();
    const QString dn = col.value(JsonVueKey::kDataName).toString();
    QJsonObject newCol;
    for (int j = 0; j < newCols.size(); ++j) {
      const QJsonObject cand = newCols[j].toObject();
      if (cand.value(JsonVueKey::kDataName).toString() == dn) {
        newCol = cand;
        break;
      }
    }
    if (newCol.contains(JsonVueKey::kDomainType)) {
      // 已声明取值域：剔除旧版数据源键（由 domain* 接管）
      for (const char *k : kLegacyColSourceKeys) col.remove(QString::fromLatin1(k));
    } else {
      // 未声明：剔除域键与旧源键（显式清空，防止保真合并复活旧取值域）
      col.remove(JsonVueKey::kDomainType);
      col.remove(JsonVueKey::kDomainSourceFile);
      col.remove(JsonVueKey::kDomainSourceId);
      col.remove(JsonVueKey::kDomainUrl);
      col.remove(JsonVueKey::kBoolSourceFile);
      col.remove(JsonVueKey::kBoolSourceId);
      col.remove(JsonVueKey::kSelectSourceFile);
      col.remove(JsonVueKey::kSelectSourceId);
    }
    if (!newCol.contains(JsonVueKey::kDisplayType)) {
      // 用户选回纯文本：清掉展示类键，防止旧的 tag/布尔/select 展示配置复活
      col.remove(JsonVueKey::kDisplayType);
      col.remove(JsonVueKey::kTagItems);
      col.remove(JsonVueKey::kBoolTrueText);
      col.remove(JsonVueKey::kBoolFalseText);
    }
    // 图片缩略图尺寸（字段级覆盖）：toJson 仅成对 >0 时落键；新保存未写 =
    // 用户清回「跟随预设」→ 剔除保真合并带回的旧尺寸键
    if (!newCol.contains(JsonVueKey::kListThumbWidth)) {
      col.remove(JsonVueKey::kListThumbWidth);
      col.remove(JsonVueKey::kListThumbHeight);
    }
    if (!newCol.contains(JsonVueKey::kEditThumbWidth)) {
      col.remove(JsonVueKey::kEditThumbWidth);
      col.remove(JsonVueKey::kEditThumbHeight);
    }
    columns[i] = col;
  }
  root[JsonVueKey::kColumns] = columns;
  QJsonArray queryFieldsMerged =
      mergeArrayByKey(root.value(JsonVueKey::kQueryFields).toArray(),
                      m_preserved.value(JsonVueKey::kQueryFields).toArray(), JsonVueKey::kDataName,
                      allowEmpty);
  // 方案 B：查询字段沿用列取值域（domainInherit 缺省 true）时，剔除保真合并
  // 带回的历史静态源引用拷贝（生成侧沿用列域，字段自身引用不参与）；
  // selectUrl 保留——列未配远程源时旧数据的查询下拉仍走自身 url
  for (int i = 0; i < queryFieldsMerged.size(); ++i) {
    if (!queryFieldsMerged[i].isObject()) continue;
    QJsonObject qf = queryFieldsMerged[i].toObject();
    if (qf.value(JsonVueKey::kInputStyle).toString() ==
            QString::fromLatin1(JsonVueStyle::kSelect) &&
        qf.value(JsonVueKey::kDomainInherit).toBool(true)) {
      qf.remove(JsonVueKey::kSelectSourceFile);
      qf.remove(JsonVueKey::kSelectSourceId);
    }
    queryFieldsMerged[i] = qf;
  }
  root[JsonVueKey::kQueryFields] = queryFieldsMerged;
  QJsonArray buttonsMerged =
      mergeArrayByKey(root.value(JsonVueKey::kButtons).toArray(),
                      m_preserved.value(JsonVueKey::kButtons).toArray(), JsonVueKey::kActionKey,
                      allowEmpty);
  // 空值语义清理（与列同理，对照新保存对象逐按钮判定）：按钮的可选键在 toJson
  // 里空值不落盘，用户清空（如确认提示、跳转路径、删光对话框字段、换行为类型）
  // 后会被保真合并复活。新保存未写的可选键 = 用户清空或该行为类型下不适用 → 剔除
  static const char *kOptionalBtnKeys[] = {
      JsonVueKey::kLabel,       JsonVueKey::kIcon,        JsonVueKey::kButtonType,
      JsonVueKey::kApiName,     JsonVueKey::kConfirmText, JsonVueKey::kDialogTitle,
      JsonVueKey::kDialogApi,   JsonVueKey::kDialogFields, JsonVueKey::kLinkPath};
  const QJsonArray newBtns = root.value(JsonVueKey::kButtons).toArray();
  for (int i = 0; i < buttonsMerged.size(); ++i) {
    if (!buttonsMerged[i].isObject()) continue;
    QJsonObject btn = buttonsMerged[i].toObject();
    const QString ak = btn.value(JsonVueKey::kActionKey).toString();
    QJsonObject newBtn;
    for (int j = 0; j < newBtns.size(); ++j) {
      const QJsonObject cand = newBtns[j].toObject();
      if (cand.value(JsonVueKey::kActionKey).toString() == ak) {
        newBtn = cand;
        break;
      }
    }
    for (const char *k : kOptionalBtnKeys) {
      if (!newBtn.contains(QString::fromLatin1(k))) btn.remove(QString::fromLatin1(k));
    }
    buttonsMerged[i] = btn;
  }
  root[JsonVueKey::kButtons] = buttonsMerged;

  // 顶层还有保留其它键（界面未表达的结构），一并保留避免丢失
  for (auto it = m_preserved.begin(); it != m_preserved.end(); ++it) {
    if (!root.contains(it.key())) root.insert(it.key(), it.value());
  }
  return root;
}

// ════════════════════════════════════════════════════════════
//  事件过滤 / 配置右键菜单
// ════════════════════════════════════════════════════════════

bool JsonVueEditor::eventFilter(QObject *obj, QEvent *ev) {
  // 拦截列配置表格中的空格键：第一次按空格仅进入编辑状态，
  // 不把空格字符输入到编辑框（与 Excel 行为一致）。
  // 编辑器打开时键盘事件由编辑器（QLineEdit）处理，不会经过本过滤器，
  // 因此无需额外判断编辑状态。
  if (obj == m_columnTable && ev->type() == QEvent::KeyPress) {
    auto *keyEv = static_cast<QKeyEvent *>(ev);
    if (keyEv->key() == Qt::Key_Space && !keyEv->isAutoRepeat()) {
      QModelIndex idx = m_columnTable->currentIndex();
      if (idx.isValid() && idx.column() == ColTitle) {
        m_columnTable->edit(idx);  // 仅进入编辑，不传递空格键
        return true;               // 消费事件，阻止空格输入
      }
    }
    return QWidget::eventFilter(obj, ev);
  }

  // 点击单元格内嵌控件（下拉框/复选框/配置按钮）时同步选中所在行：
  // 查询设置表格首列就是下拉框，控件会吃掉点击事件，导致整行没有选中反馈、
  // 上移/下移没有明确的操作对象。这里按下时补选行，事件本身照常传递
  // （下拉框仍会弹出、复选框仍会切换）。
  if (ev->type() == QEvent::MouseButtonPress) {
    for (QTableWidget *t : {m_columnTable, m_queryTable, m_buttonTable}) {
      if (!t) continue;
      for (int r = 0; r < t->rowCount(); ++r) {
        for (int c = 0; c < t->columnCount(); ++c) {
          if (t->cellWidget(r, c) == obj) {
            t->selectRow(r);
          }
        }
      }
    }
  }

  // 配置按钮双击：列配置按钮打开样式配置，查询配置按钮打开查询样式配置
  if (ev->type() == QEvent::MouseButtonDblClick) {
    auto *btn = qobject_cast<QPushButton *>(obj);
    if (btn) {
      // 列配置表格的配置按钮
      for (int r = 0; r < m_columnTable->rowCount(); ++r) {
        if (m_columnTable->cellWidget(r, ColConfig) == btn) {
          m_columnTable->selectRow(r);
          onConfigureCombobox();
          return true;  // 消费双击事件，避免按钮再触发其它行为
        }
      }
      // 查询设置表格的配置按钮
      for (int r = 0; r < m_queryTable->rowCount(); ++r) {
        if (m_queryTable->cellWidget(r, QColConfig) == btn) {
          m_queryTable->selectRow(r);
          onConfigureQuerySelect();
          return true;
        }
      }
      // 操作按钮表格的配置按钮
      for (int r = 0; r < m_buttonTable->rowCount(); ++r) {
        if (m_buttonTable->cellWidget(r, BColConfig) == btn) {
          m_buttonTable->selectRow(r);
          onEditButton(r);
          return true;
        }
      }
    }
  }
  return QWidget::eventFilter(obj, ev);
}

void JsonVueEditor::showColumnConfigMenu(int row, const QPoint &globalPos) {
  if (row < 0 || row >= m_columnTable->rowCount()) return;

  QMenu menu(this);
  QAction *copyAct = menu.addAction(QStringLiteral("复制配置"));
  QAction *pasteAct = menu.addAction(QStringLiteral("粘贴配置"));
  pasteAct->setEnabled(m_hasCopiedConfig);

  QAction *chosen = menu.exec(globalPos);
  if (chosen == copyAct) {
    // 复制该行的配置
    auto *srcBtn = qobject_cast<QPushButton *>(m_columnTable->cellWidget(row, ColConfig));
    if (srcBtn) {
      readColumnConfig(srcBtn, m_copiedColumnConfig);
      m_hasCopiedConfig = true;
    }
  } else if (chosen == pasteAct) {
    // 粘贴配置到目标行（保留其字段名、标题、可见性，仅覆盖样式配置）
    auto *dstBtn = qobject_cast<QPushButton *>(m_columnTable->cellWidget(row, ColConfig));
    if (dstBtn) {
      storeColumnConfig(dstBtn, m_copiedColumnConfig);
      dstBtn->setText(columnConfigSummary(m_copiedColumnConfig));
      if (!m_loading) emit configChanged();
    }
  }
}

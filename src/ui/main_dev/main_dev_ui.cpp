/**
 * @file main_dev_ui.cpp
 * @brief 代码编辑器主窗口（视图层）实现
 */

#include "main_dev_ui.h"

#include <QApplication>
#include <QCloseEvent>
#include <QCollator>
#include <QDir>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEvent>
#include <QFileInfo>
#include <QFileInfoList>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPointer>
#include <QScrollBar>
#include <QSettings>
#include <QSizeGrip>
#include <QStandardPaths>
#include <QStyle>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextStream>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>

#include "main_dev_ui_ext.h"
#include "src/ui/demo/demo_mgr.h"
#include "src/ui/help/about_dialog.h"
#include "src/ui/help/help_doc_mgr.h"
#include "src/util/common/code_constants.h"
#include "src/util/ui/component/aui_splitter.h"
#include "src/util/ui/aui_window.h"
#include "src/util/ui/code/code_editor.h"
#include "src/util/ui/code/code_log.h"
#include "src/util/ui/component/aui_button.h"
#include "src/util/ui/component/aui_combo_box.h"
#include "src/util/ui/component/aui_combo_delete.h"
#include "src/util/ui/component/aui_menu.h"
#include "src/util/ui/component/aui_tool_button.h"
#include "src/util/ui/component/aui_style.h"
#include "src/util/ui/setting_store.h"


//  构造
// ════════════════════════════════════════════════════════════

MainDevUi::MainDevUi(QWidget *parent) : QMainWindow(parent) {}

// ──────────────────────────────────────────────────────────────
//  界面布局 — 入口
// ──────────────────────────────────────────────────────────────

void MainDevUi::setupUI() {
  AuiWindow::setupFramelessWindow(this);

  // ── 标题栏 ──
  setupTitleBar();

  // ── 编辑器区域 ──
  setupEditorArea();

  // ── 内容容器（编辑器 + 状态栏） ──
  auto *contentWidget = new QWidget;
  auto *contentLayout = new QVBoxLayout(contentWidget);
  contentLayout->setContentsMargins(0, 0, 0, 0);
  contentLayout->setSpacing(0);
  contentLayout->addWidget(m_mainSplitter, 1);

  // ── 底部状态栏 ──
  setupStatusBar(contentWidget, contentLayout);

  // ── 外层 QFrame 窗口框架 ──
  AuiWindow::applyWindowFrame(this, m_titleBar, contentWidget);
  AuiWindow::enableWin32Resize(this);
}

// ──────────────────────────────────────────────────────────────
//  构建自定义标题栏
// ──────────────────────────────────────────────────────────────

void MainDevUi::setupTitleBar() {
  TitleBarOptions opts;
  opts.title = windowTitle();
  opts.titleRightAligned = true;
  auto tb = AuiWindow::createTitleBar(this, opts);
  m_titleBar = tb.titleBar;
  m_titleLabel = tb.titleLabel;
  auto *titleLayout = qobject_cast<QHBoxLayout *>(tb.titleBar->layout());

  // ── 文件菜单 ──
  auto *fileMenu = new AuiMenu(m_titleBar);
  m_openAction = fileMenu->addAction(QStringLiteral("打开(&O)..."), "note");
  m_openAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+O")));
  m_openFolderAction = fileMenu->addAction(QStringLiteral("打开文件夹(&F)..."), "folder");
  fileMenu->addSeparator();
  m_settingsAction = fileMenu->addAction(QStringLiteral("设置(&S)..."), "settings");

  auto *fileBtn = new AuiToolButton;
  fileBtn->setObjectName("AuiFileMenuButton");
  fileBtn->setText(QStringLiteral("文件(&F)"));
  fileBtn->setPopupMode(QToolButton::InstantPopup);
  AuiStyle::applyMenuButtonStyle(fileBtn);
  fileBtn->setMenu(fileMenu);
  AuiStyle::applyMenuStyle(fileMenu);
  titleLayout->insertWidget(tb.contentInsertIndex, fileBtn);
  tb.contentInsertIndex++;

  // ── 视图菜单 ──
  auto *viewMenu = new AuiMenu(m_titleBar);
  m_splitAction = viewMenu->addAction(QStringLiteral("向右拆分编辑器"), "split");
  m_splitAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+\\")));
  m_closeAction = viewMenu->addAction(QStringLiteral("关闭标签页"), "close");
  m_closeAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+W")));

  auto *viewBtn = new AuiToolButton;
  viewBtn->setObjectName("AuiViewMenuButton");
  viewBtn->setText(QStringLiteral("视图(&V)"));
  viewBtn->setPopupMode(QToolButton::InstantPopup);
  AuiStyle::applyMenuButtonStyle(viewBtn);
  viewBtn->setMenu(viewMenu);
  AuiStyle::applyMenuStyle(viewMenu);
  titleLayout->insertWidget(tb.contentInsertIndex, viewBtn);
  tb.contentInsertIndex++;

  // ── 帮助菜单 ──
  auto *helpMenu = new AuiMenu(m_titleBar);
  m_helpExampleAction = helpMenu->addAction(QStringLiteral("例子(&E)..."), "code");
  m_helpDocAction = helpMenu->addAction(QStringLiteral("帮助文档(&D)..."), "help");
  m_aboutAction = helpMenu->addAction(QStringLiteral("关于(&A)..."), "about");

  auto *helpBtn = new AuiToolButton;
  helpBtn->setObjectName("AuiHelpMenuButton");
  helpBtn->setText(QStringLiteral("帮助(&H)"));
  helpBtn->setPopupMode(QToolButton::InstantPopup);
  AuiStyle::applyMenuButtonStyle(helpBtn);
  helpBtn->setMenu(helpMenu);
  AuiStyle::applyMenuStyle(helpMenu);
  titleLayout->insertWidget(tb.contentInsertIndex, helpBtn);
  tb.contentInsertIndex++;

  // ── 执行按钮 ──
  m_buildBtn = AuiButton::createBuildButton();
  m_buildBtn->setToolTip(QStringLiteral("执行 (%1)")
                             .arg(SettingStore::ins()
                                      .shortcut(QStringLiteral("sc.run"))
                                      .toString(QKeySequence::NativeText)));
  titleLayout->insertWidget(tb.contentInsertIndex, m_buildBtn);
  tb.contentInsertIndex++;

  // ── 停止按钮（默认禁用，执行脚本时启用） ──
  m_stopBtn = AuiButton::createStopButton();
  m_stopBtn->setEnabled(false);
  titleLayout->insertWidget(tb.contentInsertIndex, m_stopBtn);
  tb.contentInsertIndex++;

  // ── 调试按钮（红色 bug 图标，启动/继续调试） ──
  m_debugBtn = AuiButton::createDebugButton();
  titleLayout->insertWidget(tb.contentInsertIndex, m_debugBtn);
  tb.contentInsertIndex++;

  // ── 启动项下拉框 ──
  m_startupCombo = AuiComboDelete::create();
  m_startupCombo->setMinimumWidth(150);
  m_startupCombo->setToolTip(QStringLiteral("选择启动项"));
  titleLayout->insertWidget(tb.contentInsertIndex, m_startupCombo);
  tb.contentInsertIndex++;

  // ── 保存按钮 ──
  m_saveBtn = AuiButton::createSaveButton();
  m_saveBtn->setEnabled(false);
  titleLayout->insertWidget(tb.contentInsertIndex, m_saveBtn);
  tb.contentInsertIndex++;

  // ── 保存全部按钮 ──
  m_saveAllBtn = AuiButton::createSaveAllButton();
  m_saveAllBtn->setEnabled(false);
  titleLayout->insertWidget(tb.contentInsertIndex, m_saveAllBtn);
  tb.contentInsertIndex++;

  // ── 撤销按钮（全部保存之后；作用于当前激活页，见 MainDevMgr）──
  m_undoBtn = AuiButton::createUndoButton();
  m_undoBtn->setEnabled(false);
  titleLayout->insertWidget(tb.contentInsertIndex, m_undoBtn);
  tb.contentInsertIndex++;

  // ── 恢复按钮（撤销的对称操作）──
  m_redoBtn = AuiButton::createRedoButton();
  m_redoBtn->setEnabled(false);
  titleLayout->insertWidget(tb.contentInsertIndex, m_redoBtn);
  tb.contentInsertIndex++;

  // ── 可视化/代码切换按钮（在拆分按钮之前插入，位于拆分按钮左侧） ──
  m_visualToggleBtn = AuiButton::createVisualToggleButton();

  // ── 拆分按钮（在标题标签之前插入） ──
  m_splitBtn = AuiButton::createSplitButton();
  int titleIdx = titleLayout->indexOf(m_titleLabel);
  titleLayout->insertWidget(titleIdx, m_visualToggleBtn);
  titleLayout->insertWidget(titleIdx + 1, m_splitBtn);

  connect(m_splitBtn, &QPushButton::clicked, m_splitAction, &QAction::trigger);

  // ── 帮助 → 例子 ──
  connect(m_helpExampleAction, &QAction::triggered, this, []() { DemoMgr::ins().open(); });

  // ── 帮助 → 帮助文档 ──
  connect(m_helpDocAction, &QAction::triggered, this, []() { HelpDocMgr::ins().open(); });

  // ── 帮助 → 关于 ──
  connect(m_aboutAction, &QAction::triggered, this, [this]() {
    AboutDialog dlg(this);
    dlg.exec();
  });
}

// ──────────────────────────────────────────────────────────────
//  构建编辑器区域（文件树 + 分割器 + 编辑器面板）
// ──────────────────────────────────────────────────────────────

void MainDevUi::setupEditorArea() {
  // 主工作区组装：左侧面板 → 编辑器分割器 → 底部面板 → 分割器组装
  setupLeftPanel();
  setupEditorSplitter();
  setupBottomPanel();
  assembleMainSplitter();
}

void MainDevUi::setupLeftPanel() {
  // ── 左侧：文件树 + 调试 + 查找 + 引用 双 tab（LeftPanelTabWidget 复用 AuiCodeTabBar 自绘样式）──
  m_fileTree = new TreeDir;
  m_debugPanel = new DebugPanel;
  m_findPanel = new SearchPanel;
  m_referencePanel = new ReferencePanel;

  // 文件面板头部：文件名过滤输入框 + 全部折叠按钮（紧凑行高，上下留白 2px）
  auto *fileHeader = new QWidget;
  fileHeader->setObjectName(QStringLiteral("filePanelHeader"));
  auto *fileHeaderLayout = new QHBoxLayout(fileHeader);
  // 上边距与查找面板输入框一致（6px）；下方 2px 保持头部紧凑
  fileHeaderLayout->setContentsMargins(6, 6, 6, 0);
  fileHeaderLayout->setSpacing(4);

  m_fileFilterEdit = new QLineEdit;
  m_fileFilterEdit->setPlaceholderText(QStringLiteral("过滤文件名"));
  m_fileFilterEdit->setClearButtonEnabled(true);
  // 不设固定高度，由 padding 自然撑起，与查找面板输入框高度一致
  connect(m_fileFilterEdit, &QLineEdit::textChanged, m_fileTree, &TreeDir::filterByText);
  fileHeaderLayout->addWidget(m_fileFilterEdit, 1);  // 占满剩余宽度（折叠按钮前面）
  auto *fileCollapseBtn = AuiButton::createCollapseAllButton();
  connect(fileCollapseBtn, &QPushButton::clicked, m_fileTree, &QTreeWidget::collapseAll);
  fileHeaderLayout->addWidget(fileCollapseBtn);

  // 头部背景随主题；过滤输入框样式复用 AuiStyle 统一的面板输入框样式（与查找面板一致）
  auto applyFileHeaderBg = [fileHeader]() {
    fileHeader->setStyleSheet(
        QStringLiteral("#filePanelHeader { background-color: %1; }")
            .arg(AuiStyle::panelBackground().name()) +
        AuiStyle::inputBoxStyleSheet(QStringLiteral("#filePanelHeader QLineEdit")));
  };
  applyFileHeaderBg();
  connect(&SettingStore::ins(), &SettingStore::themeChanged, fileHeader, applyFileHeaderBg);

  // 文件面板容器：头部 + 文件树
  auto *filePanel = new QWidget;
  auto *filePanelLayout = new QVBoxLayout(filePanel);
  filePanelLayout->setContentsMargins(0, 0, 0, 0);
  filePanelLayout->setSpacing(0);
  filePanelLayout->addWidget(fileHeader);
  filePanelLayout->addWidget(m_fileTree, 1);

  auto *leftTabs = new LeftPanelTabWidget;
  m_leftTabs = leftTabs;
  leftTabs->addTab(filePanel, QString::fromUtf8(CodeConstants::UiText::kFile));
  leftTabs->addTab(m_debugPanel, QStringLiteral("调试"));
  leftTabs->addTab(m_findPanel, QStringLiteral("查找"));
  leftTabs->addTab(m_referencePanel, QStringLiteral("引用"));

  connect(m_fileTree, &TreeDir::startupItemsChanged, this, &MainDevUi::refreshStartupCombo);

  connect(m_startupCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int /*idx*/) {
            QString path = m_startupCombo->currentData().toString();
            if (!path.isEmpty()) m_fileTree->setSelectedStartup(path);
          });

  // 删除按钮：从启动项集合中移除该项
  connect(m_startupCombo, &AuiComboDelete::itemDeleteRequested, this, [this](int index) {
    const QString path = m_startupCombo->itemData(index).toString();
    if (!path.isEmpty()) m_fileTree->removeStartup(path);
  });
}

void MainDevUi::setupEditorSplitter() {
  // ── 右侧编辑器分割器 ──
  m_editorSplitter = new AuiSplitter(Qt::Horizontal);
  m_editorSplitter->setChildrenCollapsible(false);

  QTabWidget *initialTabs = createEditorPanel();
  m_editorSplitter->addWidget(initialTabs);
  m_editorSplitter->setStretchFactor(0, 1);
}

void MainDevUi::setupBottomPanel() {
  // ── 输出面板 ──
  m_outputPanel = new CodeLog;
  m_outputPanel->installEventFilter(this);

  // ── 问题面板（VSCode 风格：可双击跳转的错误/警告列表） ──
  m_problemPanel = new ProblemPanel;
  m_problemPanel->installEventFilter(this);

  // ── 底部 tab 容器：输出 + 问题 ──
  // BottomTabWidget 复用 AuiCodeTabBar 自绘样式（选中蓝色指示条/主题背景/文字），
  // 纯标签页不显示关闭按钮，始终高亮选中标签（VSCode 风格）。
  m_outputTabs = new BottomTabWidget;
  m_outputTabs->addTab(m_outputPanel, QStringLiteral("输出"));
  m_outputTabs->addTab(m_problemPanel, QStringLiteral("问题"));
}

void MainDevUi::assembleMainSplitter() {
  // ── 垂直分割器：编辑器 + 底部 tab 面板 ──
  m_contentSplitter = new AuiSplitter(Qt::Vertical);
  m_contentSplitter->addWidget(m_editorSplitter);
  m_contentSplitter->addWidget(m_outputTabs);
  m_contentSplitter->setStretchFactor(0, 1);
  m_contentSplitter->setStretchFactor(1, 0);

  // ── 主分割器：文件树(tab) + 右侧区域 ──
  m_mainSplitter = new AuiSplitter(Qt::Horizontal);
  m_mainSplitter->addWidget(m_leftTabs);
  m_mainSplitter->addWidget(m_contentSplitter);
  m_mainSplitter->setStretchFactor(0, 0);
  m_mainSplitter->setStretchFactor(1, 1);
}

// ──────────────────────────────────────────────────────────────
//  构建底部状态栏
// ──────────────────────────────────────────────────────────────

void MainDevUi::setupStatusBar(QWidget *contentWidget, QVBoxLayout *contentLayout) {
  auto *statusBarContent = new QWidget;
  auto *statusBarContentLayout = new QHBoxLayout(statusBarContent);
  statusBarContentLayout->setContentsMargins(4, 0, 4, 0);
  statusBarContentLayout->setSpacing(0);

  // 错误信息已移至底部“问题”tab，状态栏仅保留光标位置（靠右显示）
  statusBarContentLayout->addStretch(1);
  m_cursorPositionLabel = new QLabel(QStringLiteral("行: 1, 列: 1"));
  m_cursorPositionLabel->setMinimumWidth(120);
  m_cursorPositionLabel->setAlignment(Qt::AlignCenter);
  m_cursorPositionLabel->setFixedHeight(18);  // 收紧工具栏高度
  statusBarContentLayout->addWidget(m_cursorPositionLabel);

  contentLayout->addWidget(AuiWindow::createStatusBar(contentWidget, statusBarContent));
}

// ══════════════════════════════════════════════════════════════
//  窗口原生事件（WM_NCHITTEST — 可拉伸边框 + 标题栏拖拽）
// ══════════════════════════════════════════════════════════════

#if defined(Q_OS_WIN)
bool MainDevUi::nativeEvent(const QByteArray &eventType, void *message, qintptr *result) {
  if (AuiWindow::handleNativeEvent(this, m_titleBar, eventType, message, result)) {
    return true;
  }
  return QMainWindow::nativeEvent(eventType, message, result);
}
#endif

// ══════════════════════════════════════════════════════════════
//  窗口状态变化
// ══════════════════════════════════════════════════════════════

void MainDevUi::changeEvent(QEvent *ev) { QMainWindow::changeEvent(ev); }

// ──────────────────────────────────────────────────────────────
//  编辑器面板组创建
// ──────────────────────────────────────────────────────────────

QTabWidget *MainDevUi::createEditorPanel() {
  auto *tabs = new DimmableTabWidget;
  tabs->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  tabs->setContentsMargins(0, 0, 0, 0);
  return tabs;
}

void MainDevUi::showEvent(QShowEvent *event) {
  QMainWindow::showEvent(event);
  // 仅在首次显示时设置分割器初始比例（若已从设置还原布局则跳过）
  static bool firstShow = true;
  if (firstShow && !m_layoutRestored) {
    firstShow = false;
    const int w = width();
    const int h = height();
    // 初始目录树宽度固定为 260（不小于最小宽度），避免大窗口下过宽
    const int leftW = qBound(TreeDir::kMinWidth, 260, w / 2);
    m_mainSplitter->setSizes({leftW, w - leftW});
    m_contentSplitter->setSizes({h - 120, 120});
  }
}

/// @brief 窗口布局状态存储路径（AppData 目录下）
static QString uiLayoutSettingsPath() {
  QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
  if (dir.isEmpty())
    dir = QDir::homePath() + QString::fromUtf8(CodeConstants::Paths::kAppDataDirName);
  QDir().mkpath(dir);
  return dir + QStringLiteral("/window.ini");
}

void MainDevUi::restoreLayout() {
  QSettings s(uiLayoutSettingsPath(), QSettings::IniFormat);
  bool restored = false;
  const QByteArray geo = s.value(QStringLiteral("window/geometry")).toByteArray();
  if (!geo.isEmpty()) {
    restoreGeometry(geo);
    restored = true;
  }
  if (m_mainSplitter) {
    const QByteArray st = s.value(QStringLiteral("window/mainSplitter")).toByteArray();
    if (!st.isEmpty()) {
      m_mainSplitter->restoreState(st);
      restored = true;
    }
  }
  if (m_contentSplitter) {
    const QByteArray st = s.value(QStringLiteral("window/contentSplitter")).toByteArray();
    if (!st.isEmpty()) {
      m_contentSplitter->restoreState(st);
      restored = true;
    }
  }
  if (m_editorSplitter) {
    const QByteArray st = s.value(QStringLiteral("window/editorSplitter")).toByteArray();
    if (!st.isEmpty()) {
      m_editorSplitter->restoreState(st);
      restored = true;
    }
  }
  // 仅当确实有保存的数据时才标记已还原；
  // 首次启动（无数据）时保持不变，让 showEvent 应用默认分割比例
  m_layoutRestored = restored;
}

void MainDevUi::saveLayout() {
  QSettings s(uiLayoutSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("window/geometry"), saveGeometry());
  if (m_mainSplitter)
    s.setValue(QStringLiteral("window/mainSplitter"), m_mainSplitter->saveState());
  if (m_contentSplitter)
    s.setValue(QStringLiteral("window/contentSplitter"), m_contentSplitter->saveState());
  if (m_editorSplitter)
    s.setValue(QStringLiteral("window/editorSplitter"), m_editorSplitter->saveState());
}

void MainDevUi::closeEvent(QCloseEvent *event) {
  // 有未保存修改时先弹窗（保存/不保存/取消）；取消则阻止关闭
  if (m_closeConfirmer && !m_closeConfirmer()) {
    event->ignore();
    return;
  }
  // 关闭窗口前保存目录树状态（勾选、启动项、展开节点等），供下次启动恢复
  if (m_fileTree) m_fileTree->saveState();
  // 保存窗口几何与分割器大小
  saveLayout();
  // 通知 MainDevMgr 保存断点等会话状态
  emit uiClosing();
  QApplication::quit();
  QMainWindow::closeEvent(event);
}

// ══════════════════════════════════════════════════════════════
//  编辑器面板组操作
// ══════════════════════════════════════════════════════════════

int MainDevUi::editorPanelCount() const { return m_editorSplitter->count(); }

QTabWidget *MainDevUi::editorPanelAt(int index) const {
  return qobject_cast<QTabWidget *>(m_editorSplitter->widget(index));
}

int MainDevUi::editorPanelIndex(const QTabWidget *tabs) const {
  return m_editorSplitter->indexOf(const_cast<QTabWidget *>(tabs));
}

void MainDevUi::addEditorPanel(QTabWidget *panel) { m_editorSplitter->addWidget(panel); }

void MainDevUi::removeEditorPanelAt(int index) {
  QWidget *w = m_editorSplitter->widget(index);
  if (w) w->deleteLater();
}

void MainDevUi::setEditorPanelsUniformStretch() {
  int count = m_editorSplitter->count();
  for (int i = 0; i < count; ++i) m_editorSplitter->setStretchFactor(i, 1);
}

// ══════════════════════════════════════════════════════════════
//  主分割器操作
// ══════════════════════════════════════════════════════════════

void MainDevUi::adjustMainSplitter() {
  m_mainSplitter->setSizes(
      {m_fileTree->width(), m_mainSplitter->width() - m_fileTree->width() - 6});
}

int MainDevUi::mainSplitterWidth() const { return m_mainSplitter->width(); }

int MainDevUi::fileTreeWidth() const { return m_fileTree->width(); }

// ══════════════════════════════════════════════════════════════
//  状态栏
// ══════════════════════════════════════════════════════════════

void MainDevUi::setCursorStatusText(const QString &text) { m_cursorPositionLabel->setText(text); }

// ══════════════════════════════════════════════════════════════
//  标签页颜色
// ══════════════════════════════════════════════════════════════

void MainDevUi::applyTabDimming(QTabWidget *active) {
  for (int i = 0; i < editorPanelCount(); ++i) {
    auto *tabs = editorPanelAt(i);
    if (!tabs) continue;
    // 通过可聚焦代理样式按面板聚焦状态自绘文字颜色（不依赖 setTabTextColor）：
    // 聚焦面板当前标签用正文色、其余灰；非聚焦面板整体压暗为灰
    AuiStyle::setTabFocusState(tabs->tabBar(), tabs == active);
  }
}

void MainDevUi::refreshTitleBarStyle() {
  if (!m_titleBar) return;
  // 清除标题栏上可能残留的旧样式表（避免 QStyleSheetStyle 干扰子控件颜色）
  m_titleBar->setStyleSheet(QString());
  // 重新应用标题栏背景（调色板方式，不设样式表）
  AuiStyle::applyTitleBarStyle(m_titleBar);
  // 刷新标题文字样式
  if (m_titleLabel) AuiStyle::applyTitleLabelStyle(m_titleLabel);
  // 刷新菜单按钮（QToolButton）和弹出菜单（QMenu）的样式表 + 调色板，
  // 确保主题切换后文字色随主题更新
  for (QToolButton *btn : m_titleBar->findChildren<QToolButton *>()) {
    AuiStyle::applyMenuButtonStyle(btn);
  }
  for (QMenu *menu : m_titleBar->findChildren<QMenu *>()) {
    AuiStyle::applyMenuStyle(menu);
  }
  // 重绘标题栏控制按钮图标（最大化按钮自绘图标随主题变色）
  AuiButton::refreshThemedButtons(m_titleBar);
  // 重绘标题栏 AC 应用图标（背景/文字色随主题变色）
  AuiWindow::refreshAppIcons(m_titleBar);
  // 触发标题栏及所有子控件重绘（同步 repaint 确保主题切换即时生效）
  m_titleBar->repaint();
  for (QWidget *child : m_titleBar->findChildren<QWidget *>()) child->update();
}

// ══════════════════════════════════════════════════════════════
//  输出面板
// ══════════════════════════════════════════════════════════════

void MainDevUi::appendOutput(const QString &text, bool isError) {
  m_outputPanel->append(text, isError);
}

void MainDevUi::clearOutput() { m_outputPanel->clearLog(); }

bool MainDevUi::eventFilter(QObject *obj, QEvent *ev) {
  if (obj == m_outputPanel && ev->type() == QEvent::KeyPress) {
    auto *keyEv = static_cast<QKeyEvent *>(ev);
    if (keyEv->key() == Qt::Key_Backspace || keyEv->key() == Qt::Key_Delete) {
      clearOutput();
      return true;
    }
  }
  return QMainWindow::eventFilter(obj, ev);
}

/// @brief 刷新启动项下拉框
void MainDevUi::refreshStartupCombo() {
  if (!m_startupCombo || !m_fileTree) return;

  m_startupCombo->blockSignals(true);
  m_startupCombo->clear();

  QStringList files = m_fileTree->startupFiles();
  QFileInfo selInfo(m_fileTree->selectedStartup());

  // 按文件名自然排序（数字按大小、汉字按拼音），保证下拉框顺序稳定
  QCollator collator;
  collator.setNumericMode(true);
  std::sort(files.begin(), files.end(), [&collator](const QString &a, const QString &b) {
    return collator.compare(QFileInfo(a).fileName(), QFileInfo(b).fileName()) < 0;
  });

  for (const QString &path : files) {
    QFileInfo fi(path);
    m_startupCombo->addItem(fi.fileName(), path);
    if (path == m_fileTree->selectedStartup())
      m_startupCombo->setCurrentIndex(m_startupCombo->count() - 1);
  }

  m_startupCombo->blockSignals(false);
}

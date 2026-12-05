#include "game_dev_ui.h"

#include <QBuffer>
#include <QButtonGroup>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFutureWatcher>
#include <QGraphicsSimpleTextItem>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLabel>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTextBlock>
#include <QTextCursor>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <cmath>

#include "annotation_draft.h"
#include "background_task.h"
#include "evidence_loader.h"
#include "flow_editor.h"
#include "game_automation/authoring/package_inputs.h"
#include "game_automation/authoring/visual_assets.h"
#include "game_automation/common/json_io.h"
#include "game_automation/common/path_safety.h"
#include "game_automation/common/storage_identity.h"
#include "game_automation/runner/protocol_keys.h"
#include "game_settings_keys.h"
#include "image_annotator.h"
#include "runner_query.h"
#include "src/util/common/code_constants.h"
#include "src/util/ui/aui_window.h"
#include "src/util/ui/code/code_editor.h"
#include "src/util/ui/component/aui_button.h"
#include "src/util/ui/component/aui_combo_box.h"
#include "src/util/ui/component/aui_config_dialog.h"
#include "src/util/ui/component/aui_icon.h"
#include "src/util/ui/component/aui_input_dialog.h"
#include "src/util/ui/component/aui_menu.h"
#include "src/util/ui/component/aui_message_box.h"
#include "src/util/ui/component/aui_splitter.h"
#include "src/util/ui/component/aui_style.h"
#include "src/util/ui/component/aui_tab_widget.h"
#include "src/util/ui/component/aui_tool_bar.h"
#include "src/util/ui/component/aui_tool_button.h"
#include "src/util/ui/component/aui_tree.h"
#include "src/util/ui/highlighter/light_ac.h"
#include "src/util/ui/highlighter/light_json.h"
#include "src/util/ui/setting_store.h"
#include "visual_workspace.h"
#include "workspace_directory.h"

namespace GameTest {
/// @brief UI 写入配置也使用原子文件替换，避免半个 JSON 包。
static bool saveBytes(const QString &path, const QByteArray &bytes) {
  QSaveFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

/// @brief 组装单行控制命令（cancel/shutdown），键名统一走协议常量。
static QByteArray controlLine(const char *command) {
  return QJsonDocument(QJsonObject{{"type", command}}).toJson(QJsonDocument::Compact) + '\n';
}

/// @brief 多行参数输入：与 AuiInputDialog 共用无边框标题栏和对话框按钮样式。
static bool getMultiLineText(QWidget *parent, const QString &title, const QString &label,
                             const QString &init, QString *text) {
  QDialog dialog(parent);
  dialog.setWindowTitle(title);
  AuiWindow::setupFramelessDialog(&dialog);
  TitleBarOptions options;
  options.title = title;
  options.showMinButton = false;
  options.showMaxButton = false;
  options.closeRejectsDialog = true;
  const auto titleBar = AuiWindow::createTitleBar(&dialog, options);
  auto *content = new QWidget;
  auto *layout = new QVBoxLayout(content);
  layout->setContentsMargins(16, 12, 16, 12);
  layout->setSpacing(8);
  layout->addWidget(new QLabel(label, content));
  auto *edit = new QPlainTextEdit(init, content);
  edit->setMinimumHeight(120);
  layout->addWidget(edit, 1);
  const auto buttons = AuiButton::createDialogButtons(&dialog, true);
  AuiButton::applyCompactDialogButtonStyle(buttons.okBtn);
  AuiButton::applyCompactDialogButtonStyle(buttons.cancelBtn);
  QObject::connect(buttons.okBtn, &QPushButton::clicked, &dialog, &QDialog::accept);
  QObject::connect(buttons.cancelBtn, &QPushButton::clicked, &dialog, &QDialog::reject);
  layout->addLayout(buttons.layout);
  AuiWindow::applyWindowFrame(&dialog, titleBar.titleBar, content);
  dialog.resize(460, 300);
  if (dialog.exec() != QDialog::Accepted) return false;
  *text = edit->toPlainText();
  return true;
}

/// @brief 识别结果标签配色：固定高对比色，深浅截图上都能区分多个类别。
static QColor annotationColor(const QString &name) {
  static const QColor palette[] = {QColor("#4CAF50"), QColor("#2196F3"), QColor("#FF9800"),
                                   QColor("#E91E63"), QColor("#9C27B0"), QColor("#00BCD4"),
                                   QColor("#FFC107"), QColor("#F44336")};
  if (name.isEmpty()) return AuiStyle::successTextColor();
  return palette[uint(qHash(name)) % (sizeof(palette) / sizeof(palette[0]))];
}

GameDevUi::GameDevUi(QWidget *parent) : QMainWindow(parent) {
  m_evidenceLoader = new EvidenceLoader(this);
  m_evidenceLoader->completed = [this](const auto &request, const auto &result) {
    evidenceLoaded(request, result);
  };
  setWindowTitle(QStringLiteral("Auto Code · 游戏测试"));
  resize(1400, 900);
  // 项目统一无边框框架：AuiWindow 标题栏 + 1px 边框窗口框（与主窗口观感一致）
  AuiWindow::setupFramelessWindow(this);
  m_draft = std::make_unique<AnnotationDraft>();
  m_draftTimer = new QTimer(this);
  m_draftTimer->setSingleShot(true);
  connect(m_draftTimer, &QTimer::timeout, this, [this] {
    QString error;
    if (!saveAnnotationDraft(&error))
      m_log->appendPlainText(QStringLiteral("标注草稿保存失败：") + error);
  });
  m_fileWatcher = new QFileSystemWatcher(this);
  connect(m_fileWatcher, &QFileSystemWatcher::fileChanged, this, &GameDevUi::onWatchedFileChanged);
  connect(m_fileWatcher, &QFileSystemWatcher::directoryChanged, this,
          &GameDevUi::onWatchedFileChanged);
  m_splitter = new AuiSplitter(Qt::Horizontal, this);
  m_tree = AuiTree::createListTree();
  m_tree->setHeaderLabel(QStringLiteral("游戏 / 用例文件"));
  m_splitter->addWidget(m_tree);
  connect(m_tree, &QTreeWidget::itemExpanded, this,
          [this](QTreeWidgetItem *item) { loadTreeDirectory(item); });
  m_editor = new CodeEditor(m_splitter);
  auto *right = new AuiSplitter(Qt::Vertical, m_splitter);
  m_preview = new ImageAnnotator(right);
  m_log = new QPlainTextEdit(right);
  m_log->setReadOnly(true);
  m_log->setMaximumBlockCount(2000);
  m_diagnostics = AuiTree::createListTree();
  m_diagnostics->setObjectName(CodeConstants::ObjectNames::kGameDiagnostics);
  m_diagnostics->setHeaderLabels(
      {QStringLiteral("阶段 / 问题"), QString::fromUtf8(CodeConstants::UiText::kPosition)});
  right->addWidget(m_diagnostics);
  connect(m_diagnostics, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item, int) {
    const QString path = item->data(0, Qt::UserRole).toString();
    if (!QFileInfo::exists(path)) {
      showStatus(QStringLiteral("原文件已移动或不存在，请查看执行快照"));
      return;
    }
    const QString expected = item->data(2, Qt::UserRole).toString();
    if (!expected.isEmpty() && QString::fromLatin1(diskVersion(path).digest.toHex()) != expected)
      AuiMessageBox::show(
          this, QStringLiteral("源码版本已变化"),
          QStringLiteral("当前源码与执行版本不同，行号仅供参考；精确内容请查看执行快照。"));
    openFile(path);
    if (m_file != path) return;
    const int line = item->data(1, Qt::UserRole).toInt();
    const auto block = m_editor->document()->findBlockByLineNumber(std::max(0, line - 1));
    if (block.isValid()) m_editor->setTextCursor(QTextCursor(block));
    m_editor->setFocus();
  });
  m_probeTimeout = new QTimer(this);
  m_probeTimeout->setSingleShot(true);
  m_probeIdle = new QTimer(this);
  m_probeIdle->setSingleShot(true);
  connect(m_probeTimeout, &QTimer::timeout, this, [this] {
    m_log->appendPlainText(QStringLiteral("离线试跑超过 30 秒，已终止；下次请求重建会话"));
    stopProbe();
  });
  connect(m_probeIdle, &QTimer::timeout, this, &GameDevUi::stopProbe);
  connect(&m_probe, &QProcess::readyReadStandardOutput, this, &GameDevUi::consumeProbe);
  connect(&m_probe, &QProcess::readyReadStandardError, this, [this] {
    m_log->appendPlainText(QString::fromUtf8(m_probe.readAllStandardError()).left(8192));
  });
  connect(&m_probe, &QProcess::errorOccurred, this, [this] {
    m_log->appendPlainText(m_probe.errorString());
    m_probeRequest.clear();
    m_probeTimeout->stop();
  });
  connect(&m_versionProcess, &QProcess::finished, this,
          [this](int code, QProcess::ExitStatus status) {
            const QFileInfo info(m_runner);
            const auto output =
                QJsonDocument::fromJson(m_versionProcess.readAllStandardOutput()).object();
            const bool compatible =
                status == QProcess::NormalExit && code == 0 &&
                output.value("protocolVersion").toInt() == 1 &&
                output.value(Protocol::kCapabilityVersion).toInt() == 1 &&
                output.value(Protocol::kEngineApiVersion).toInt() == 1 &&
                output.value("features").toArray().contains("flow.v1") &&
                output.value("features").toArray().contains("deviceSession.v1") &&
                output.value("features").toArray().contains("framePinnedMatch.v1") &&
                output.value("features").toArray().contains("actionOutcome.v1") &&
                output.value("features").toArray().contains("safeAdbLease.v1") &&
                output.value("features").toArray().contains("packageInputs.v1") &&
                output.value("features").toArray().contains("targetOverrides.v1") &&
                output.value("features").toArray().contains("targetInspect.v1") && info.exists();
            m_runnerCompatible = compatible;
            if (!compatible) {
              m_log->appendPlainText(QStringLiteral("runner 与工作区版本不兼容"));
              m_pendingRunArgs.clear();
              if (m_visual) m_visual->setOfflineBusy(false);
              if (m_visual && !m_offlineRun) m_visual->setRunning(false);
              return;
            }
            m_runnerIdentity = info.canonicalFilePath() + '|' + QString::number(info.size()) + '|' +
                               QString::number(info.lastModified().toMSecsSinceEpoch());
            if (!m_pendingRunArgs.isEmpty()) {
              const auto arguments = m_pendingRunArgs;
              m_pendingRunArgs.clear();
              startRun(arguments);
            }
          });
  connect(&m_versionProcess, &QProcess::errorOccurred, this, [this] {
    if (m_versionProcess.state() == QProcess::NotRunning) {
      m_log->appendPlainText(m_versionProcess.errorString());
      m_pendingRunArgs.clear();
      if (m_visual) m_visual->setOfflineBusy(false);
      if (m_visual && !m_offlineRun) m_visual->setRunning(false);
    }
  });
  connect(
      &m_contractProcess, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        const QFileInfo info(m_runner);
        const auto output =
            QJsonDocument::fromJson(m_contractProcess.readAllStandardOutput()).object();
        m_apiContract = status == QProcess::NormalExit && code == 0 ? output.value("api").toArray()
                                                                    : QJsonArray();
        m_apiContractIdentity = info.canonicalFilePath() + '|' + QString::number(info.size()) +
                                '|' + QString::number(info.lastModified().toMSecsSinceEpoch());
        if (m_visual) m_visual->flowEditor()->setApiContract(m_apiContract);
        if (!m_apiContractRequested) return;
        m_apiContractRequested = false;
        for (const auto &value : m_apiContract) {
          const auto item = value.toObject();
          QStringList parameters;
          for (const auto &parameter : item["parameters"].toArray()) {
            const auto field = parameter.toObject();
            parameters << field["name"].toString() +
                              (field["required"].toBool() ? QString() : QStringLiteral("?"));
          }
          const auto returnsValue = item["returns"];
          const QString returnsText =
              returnsValue.isObject()
                  ? QString::fromUtf8(
                        QJsonDocument(returnsValue.toObject()).toJson(QJsonDocument::Compact))
                  : returnsValue.toString();
          m_log->appendPlainText(item["name"].toString() + "({ " + parameters.join(", ") +
                                 " }) → " + returnsText);
        }
        showStatus(QStringLiteral("能力 API 已加载"));
      });
  m_splitter->setSizes({220, 650, 500});

  // ── 标题栏 + 「工作区」菜单按钮（与主窗口的 文件/视图 按钮同款）──
  TitleBarOptions opts;
  opts.title = windowTitle();
  opts.titleRightAligned = true;
  const auto tb = AuiWindow::createTitleBar(this, opts);
  m_titleBar = tb.titleBar;
  auto *workspaceMenu = new AuiMenu(m_titleBar);
  // 菜单项图标用 AuiIcon 语义名（自动随主题换色），与主窗口「工作区→游戏测试」对称
  connect(workspaceMenu->addAction(QStringLiteral("返回代码生成"), "code"), &QAction::triggered,
          this, [this] {
            if (onCodegen) onCodegen();
          });
  connect(workspaceMenu->addAction(QStringLiteral("选择 runner"), "import"), &QAction::triggered,
          this, [this] {
            if (m_visual && m_visual->locked()) return;
            const auto path =
                QFileDialog::getOpenFileName(this, QStringLiteral("game_runner.exe"), {}, "*.exe");
            if (!path.isEmpty()) {
              m_runner = path;
              if (m_visual) m_visual->setRunner(path);
              invalidateRunnerContract();
            }
          });
  connect(workspaceMenu->addAction(QStringLiteral("模型目录"), "folder"), &QAction::triggered, this,
          [this] {
            if (m_visual && m_visual->locked()) return;
            const auto path = QFileDialog::getExistingDirectory(this, QStringLiteral("模型根目录"));
            if (!path.isEmpty()) {
              m_models = path;
              if (m_visual) m_visual->setModelsRoot(path);
            }
          });
  connect(workspaceMenu->addAction(QStringLiteral("打开报告目录"), "notebook"), &QAction::triggered,
          this, [this] {
            if (!m_resultRoot.isEmpty())
              QDesktopServices::openUrl(QUrl::fromLocalFile(m_resultRoot));
          });
  connect(workspaceMenu->addAction(QStringLiteral("运行前检查"), "check"), &QAction::triggered,
          this, [this] { checkPackage(); });
  connect(workspaceMenu->addAction(QStringLiteral("停止后台查询与目录加载"), "stop"),
          &QAction::triggered, this, [this] {
            if (m_treeCancelled) m_treeCancelled->store(true);
            if (m_checkCancelled) m_checkCancelled->store(true);
            if (m_visual) m_visual->cancelQueries();
            showStatus(QStringLiteral("已取消后台查询；重新展开目录或重开检查可重试"));
          });
  auto *menuBtn = new AuiToolButton;
  menuBtn->setText(QStringLiteral("工作区"));
  menuBtn->setPopupMode(QToolButton::InstantPopup);
  AuiStyle::applyMenuButtonStyle(menuBtn);
  menuBtn->setMenu(workspaceMenu);
  AuiStyle::applyMenuStyle(workspaceMenu);
  if (auto *titleLayout = qobject_cast<QHBoxLayout *>(m_titleBar->layout()))
    titleLayout->insertWidget(tb.contentInsertIndex, menuBtn);

  // ── 页面切换：标题栏「工作区」右侧的分段按钮。
  //    两个页面互斥，一次点击切换且选中态常显，不占用内容区高度。──
  m_pageSwitch = new QWidget(m_titleBar);
  m_pageSwitch->setObjectName("gamePageSwitch");
  m_pageSwitch->setProperty("auiSegmentGroup", true);
  auto *switchLayout = new QHBoxLayout(m_pageSwitch);
  switchLayout->setContentsMargins(1, 1, 1, 1);
  switchLayout->setSpacing(0);
  auto makePageButton = [this, switchLayout](const QString &text, const QString &icon,
                                             const QString &tooltip) {
    auto *button = new AuiToolButton(m_pageSwitch);
    button->setText(text);
    button->setIcon(AuiIcon::createIcon(icon));
    button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    button->setToolTip(tooltip);
    button->setCheckable(true);
    button->setMetrics(24, AuiStyle::kSegmentButtonIconSize, 6);
    switchLayout->addWidget(button);
    return button;
  };
  m_visualNav = makePageButton(QStringLiteral("可视化"), "devices",
                               QStringLiteral("可视化编排：连接设备、取图、录制与编辑流程"));
  m_sourceNav = makePageButton(QStringLiteral("源码"), "code",
                               QStringLiteral("源码与标注：高级源码、诊断与数据标注"));
  auto *pageGroup = new QButtonGroup(m_pageSwitch);
  pageGroup->setExclusive(true);
  pageGroup->addButton(m_visualNav, 0);
  pageGroup->addButton(m_sourceNav, 1);
  if (auto *titleLayout = qobject_cast<QHBoxLayout *>(m_titleBar->layout()))
    titleLayout->insertWidget(tb.contentInsertIndex + 1, m_pageSwitch);

  // ── 内容容器：页面栈；命令条归属各自页面，切换页面时内容顶部不发生位移 ──
  auto *content = new QWidget;
  auto *contentLayout = new QVBoxLayout(content);
  contentLayout->setContentsMargins(0, 0, 0, 0);
  contentLayout->setSpacing(0);
  m_pages = new QStackedWidget(content);
  m_visual = new VisualWorkspace(m_pages);
  // 用例/资产工具栏放进「源码与标注」页面内部，不再占用页面栈上方空间。
  auto *sourcePage = new QWidget(m_pages);
  auto *sourceLayout = new QVBoxLayout(sourcePage);
  sourceLayout->setContentsMargins(0, 0, 0, 0);
  sourceLayout->setSpacing(0);
  auto *tools = new QToolBar(QStringLiteral("用例"), sourcePage);
  tools->setMovable(false);
  tools->setFloatable(false);
  sourceLayout->addWidget(tools);
  auto *assets = new QToolBar(QStringLiteral("资产"), sourcePage);
  assets->setMovable(false);
  assets->setFloatable(false);
  sourceLayout->addWidget(assets);
  sourceLayout->addWidget(m_splitter, 1);
  m_pages->addWidget(m_visual);
  m_pages->addWidget(sourcePage);
  contentLayout->addWidget(m_pages, 1);
  connect(pageGroup, &QButtonGroup::idClicked, m_pages, &QStackedWidget::setCurrentIndex);
  m_visualNav->setChecked(true);
  connect(m_visual, &VisualWorkspace::interactionLockedChanged, m_editor, &CodeEditor::setReadOnly);
  connect(m_visual, &VisualWorkspace::message, this, [this](const QString &text) {
    m_log->appendPlainText(text);
    showStatus(text);
  });
  connect(m_visual, &VisualWorkspace::createRequested, this, &GameDevUi::createVisualPackage);
  connect(m_visual, &VisualWorkspace::openRequested, this, [this] {
    const QString path =
        QFileDialog::getExistingDirectory(this, QStringLiteral("打开用例目录（.gcase）或套件"));
    if (path.isEmpty()) return;
    if (QFileInfo(QDir(path).filePath("manifest.json")).isFile()) {
      openPackage(path);
      return;
    }
    const auto cases = QDir(path).entryList({"*.gcase"}, QDir::Dirs | QDir::NoDotAndDotDot);
    bool ok = false;
    const QString selected = AuiInputDialog::getItem(this, QStringLiteral("选择用例"),
                                                     QStringLiteral("用例"), cases, 0, &ok, true);
    if (ok && !selected.isEmpty()) openPackage(QDir(path).filePath(selected));
  });
  connect(m_visual, &VisualWorkspace::stopRequested, this, &GameDevUi::requestStop);
  connect(m_visual, &VisualWorkspace::targetSelected, this, [this](const QString &target) {
    QString key;
    for (const auto &candidate : m_attemptOrder)
      if (m_attempts[candidate].targetId == target) key = candidate;
    if (!key.isEmpty()) selectAttempt(key);
  });
  connect(m_visual, &VisualWorkspace::debugRequested, this, [this](const QString &command) {
    if (m_process.state() == QProcess::Running)
      m_process.write(QJsonDocument(QJsonObject{{"type", "flowDebug"}, {"command", command}})
                          .toJson(QJsonDocument::Compact) +
                      '\n');
  });
  connect(m_visual, &VisualWorkspace::runRequested, this, [this](const RunRequest &request) {
    if (request.caseDirectory != m_activeCase || request.runner != m_runner) {
      m_visual->setRunning(false);
      showStatus(QStringLiteral("运行上下文已改变，本次准备已取消"));
      return;
    }
    run(false, false, &request);
  });
  m_visual->saveTarget = [this](const QImage &image, const QRect &rect, const QString &name,
                                QString *error) {
    return saveRegion(name, rect, true, error, image);
  };
  m_visual->assetConfig = [this] {
    QJsonObject config;
    QString error;
    if (m_activeCase.isEmpty()) return QJsonObject();
    readVersionedJson(QDir(m_activeCase).filePath("case.json"), &config, &error);
    return VisualAssets::effective(config);
  };
  m_visual->commitAssets = [this](const QJsonArray &operations, QString *error) {
    if (m_visual->locked() || m_activeCase.isEmpty()) return false;
    const QString path = QDir(m_activeCase).filePath("case.json");
    if (path == m_file && !saveEditor()) return false;
    QJsonObject config;
    if (!readVersionedJson(path, &config, error)) return false;
    for (const auto &value : operations) {
      const auto operation = value.toObject();
      if (!VisualAssets::edit(config, m_activeCase, operation["action"].toString(),
                              operation["id"].toString(), operation["changes"].toObject(),
                              m_visual->flowEditor()->document(), error))
        return false;
    }
    if (!saveVersionedJson(path, config, error)) return false;
    if (path == m_file) reloadFileFromDisk();
    return true;
  };
  m_visual->saveRoi = [this](const QImage &image, const QRect &rect, const QString &name,
                             QString *error) {
    return saveRegion(name, rect, false, error, image);
  };
  m_visual->selectProfile = [this](const QString &name) {
    QString error;
    const bool ok = selectProfile(name, &error);
    if (!ok) showStatus(error);
    return ok;
  };
  m_visual->bindSource = [this](const QJsonObject &source, int width, int height) {
    if (m_visual->locked() || m_activeCase.isEmpty() || width <= 0 || height <= 0) return false;
    const QString path = QDir(m_activeCase).filePath("case.json");
    if (path == m_file && !saveEditor()) return false;
    QJsonObject config;
    QString error;
    if (!readVersionedJson(path, &config, &error)) {
      showStatus(error);
      return false;
    }
    if (!source.isEmpty()) config["source"] = source;
    auto profiles = config["profiles"].toObject();
    QString profile = config["profile"].toString();
    const auto current = profiles[profile].toObject();
    if (current["w"].toInt() != width || current["h"].toInt() != height) {
      profile = QString("device_%1x%2").arg(width).arg(height);
      if (!profiles.contains(profile))
        profiles[profile] = QJsonObject{{"w", width},
                                        {"h", height},
                                        {"dpiScale", 1},
                                        {"uiScale", 1},
                                        {"templates", QJsonObject{}},
                                        {"rois", QJsonObject{}}};
      config["profiles"] = profiles;
      config["profile"] = profile;
    }
    if (!saveVersionedJson(path, config, &error)) {
      showStatus(error);
      return false;
    }
    if (path == m_file) reloadFileFromDisk();
    updateContext();
    return true;
  };
  m_visual->createProfile = [this](int width, int height) {
    return m_visual->bindSource({}, width, height);
  };
  // 项目统一状态栏：状态文字 + 尺寸抓手
  m_statusLabel = new QLabel;
  m_statusLabel->setContentsMargins(4, 0, 4, 0);
  contentLayout->addWidget(AuiWindow::createStatusBar(content, m_statusLabel));
  AuiWindow::applyWindowFrame(this, m_titleBar, content);
  // 边框拉伸/命中测试由 setupFramelessWindow 统一安装

  AuiToolBar::addIconAction(tools, this, "new", QStringLiteral("新建包"),
                            [this] { createPackage(); });
  AuiToolBar::addIconAction(tools, this, "folder", QStringLiteral("打开包或套件"), [this] {
    const auto directory =
        QFileDialog::getExistingDirectory(this, QStringLiteral("打开用例包或套件"));
    if (!directory.isEmpty()) openPackage(directory);
  });
  auto *save = AuiToolBar::addIconAction(
      tools, this, "save",
      QString::fromUtf8(CodeConstants::UiText::kSave) + QStringLiteral("（Ctrl+S）"),
      [this] { saveEditor(); });
  save->setShortcut(QKeySequence::Save);
  AuiToolBar::addIconAction(tools, this, "help", QStringLiteral("能力 API 说明"),
                            [this] { loadApiContract(true); });
  m_editor->setCompletionProvider([this](const QString &text, int position) {
    const QString prefix = text.left(position);
    QStringList values;
    static const QRegularExpression functionContext(R"(call\(\s*"game"\s*,\s*"[A-Za-z]*$)");
    static const QRegularExpression argumentContext(
        R"REGEX(call\(\s*"game"\s*,\s*"([^"]+)"\s*,\s*\{[^}]*$)REGEX");
    const auto argument = argumentContext.match(prefix);
    for (const auto &value : m_apiContract) {
      const auto item = value.toObject();
      if (functionContext.match(prefix).hasMatch())
        values << item["name"].toString();
      else if (argument.hasMatch() && item["name"].toString() == argument.captured(1))
        for (const auto &parameter : item["parameters"].toArray())
          values << parameter.toObject()["name"].toString();
    }
    return values;
  });
  AuiToolBar::addIconAction(tools, this, "play", QStringLiteral("运行当前用例"),
                            [this] { run(false); });
  AuiToolBar::addTextAction(tools, this, QStringLiteral("套件运行"), QStringLiteral("运行整个套件"),
                            [this] { run(false, true); });
  AuiToolBar::addIconAction(tools, this, "devices", QStringLiteral("选择并发目标"), [this] {
    if (m_visual && m_visual->locked()) return;
    m_targets = QFileDialog::getOpenFileName(this, QStringLiteral("targets.json（取消清除选择）"),
                                             {}, "*.json");
    updateContext();
  });
  m_contextLabel = new QLabel(this);
  tools->addWidget(m_contextLabel);
  m_profiles = AuiComboBox::create(this);
  m_profiles->setObjectName("gameProfiles");
  tools->addWidget(m_profiles);
  connect(m_profiles, &QComboBox::textActivated, this, [this](const QString &name) {
    QString error;
    if (!selectProfile(name, &error)) m_log->appendPlainText(error);
  });
  m_attemptFilter = AuiComboBox::create(this);
  m_attemptFilter->setObjectName("gameAttempts");
  m_visual->setAttemptModel(m_attemptFilter->model());
  connect(m_visual, &VisualWorkspace::attemptSelected, this, [this](const QString &key) {
    if (selectAttempt(key)) m_visual->setFollowLatestAttempts(false);
  });
  connect(m_visual, &VisualWorkspace::caseContextAccepted, this, &GameDevUi::acceptCaseContext);
  m_attemptFilter->setMinimumContentsLength(20);
  tools->addWidget(m_attemptFilter);
  connect(m_attemptFilter, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (index < 0) return;
    const QString key = m_attemptFilter->itemData(index).toString();
    if (!key.isEmpty()) {
      if (m_visual) m_visual->setFollowLatestAttempts(false);
      selectAttempt(key);
    }
  });
  AuiToolBar::addIconAction(tools, this, "stop", QStringLiteral("停止运行"),
                            [this] { requestStop(); });
  m_allowInput = new QCheckBox(QStringLiteral("允许真实输入"), this);
  tools->addWidget(m_allowInput);
  AuiToolBar::addTextAction(
      assets, this, QStringLiteral("截图"), QStringLiteral("载入本地截图"), [this] {
        const auto path = QFileDialog::getOpenFileName(this, QStringLiteral("截图"), {},
                                                       "Images (*.png *.bmp *.jpg)");
        if (path.isEmpty()) return;
        QImage image(path);
        if (image.isNull()) {
          AuiMessageBox::show(this, QStringLiteral("截图"), QStringLiteral("无法读取图片"));
          return;
        }
        if (!resolveAnnotations()) return;
        resetAnnotationContext();
        m_session.reset();
        showAnnotationImage(path);
      });
  AuiToolBar::addTextAction(assets, this, QStringLiteral("存 ROI"),
                            QStringLiteral("保存当前框选为 ROI"), [this] { saveSelection(false); });
  AuiToolBar::addTextAction(assets, this, QStringLiteral("提模板"),
                            QStringLiteral("提取当前框选为模板"), [this] { saveSelection(true); });
  AuiToolBar::addTextAction(assets, this, QStringLiteral("离线跑"),
                            QStringLiteral("用当前图片运行离线用例"), [this] { run(true); });
  AuiToolBar::addTextAction(assets, this, QStringLiteral("试匹配"), QStringLiteral("试匹配模板"),
                            [this] { trial(false); });
  AuiToolBar::addTextAction(assets, this, QStringLiteral("试模型"), QStringLiteral("试跑模型"),
                            [this] { trial(true); });
  AuiToolBar::addTextAction(
      assets, this, QStringLiteral("目标框"), QStringLiteral("添加标注目标框"), [this] {
        const QRect rect = m_preview->selection();
        if (rect.isEmpty()) return;
        const QString label = AuiInputDialog::getText(this, QStringLiteral("目标类别"),
                                                      QStringLiteral("类别名"), QString(), true);
        if (label.isEmpty()) return;
        addAnnotation(rect, label);
      });
  AuiToolBar::addTextAction(
      assets, this, QStringLiteral("导入数据"), QStringLiteral("导入 YOLO 数据集"), [this] {
        const auto root = QFileDialog::getExistingDirectory(this, QStringLiteral("YOLO 数据集"));
        if (!root.isEmpty()) importDataset(root);
      });
  auto *previous = AuiToolBar::addTextAction(
      assets, this, QStringLiteral("上一张"), QStringLiteral("上一张截图（Alt+Left）"),
      [this] { selectSample(m_session.currentIndex() - 1); });
  previous->setShortcut(QKeySequence("Alt+Left"));
  auto *next = AuiToolBar::addTextAction(assets, this, QStringLiteral("下一张"),
                                         QStringLiteral("下一张截图（Alt+Right）"),
                                         [this] { selectSample(m_session.currentIndex() + 1); });
  next->setShortcut(QKeySequence("Alt+Right"));
  AuiToolBar::addTextAction(assets, this, QStringLiteral("撤框"),
                            QStringLiteral("撤销上一个目标框"), [this] {
                              if (m_session.boxes().isEmpty()) return;
                              m_session.removeLastBox();
                              annotationChanged();
                              m_preview->setImage(m_image);
                              for (const auto &value : m_session.boxes()) {
                                const auto box = value.toObject();
                                m_preview->box(QRectF(box["x"].toDouble(), box["y"].toDouble(),
                                                      box["w"].toDouble(), box["h"].toDouble()));
                              }
                            });
  AuiToolBar::addTextAction(assets, this, QStringLiteral("导出样本"),
                            QStringLiteral("导出 YOLO 样本"), [this] { exportSample(); });
  AuiToolBar::addTextAction(
      assets, this, QStringLiteral("恢复草稿"), QStringLiteral("恢复标注草稿"), [this] {
        const auto candidates = AnnotationDraft::available();
        if (candidates.isEmpty()) {
          AuiMessageBox::show(this, QStringLiteral("标注草稿"), QStringLiteral("没有可恢复草稿"));
          return;
        }
        const auto path = AuiInputDialog::getItem(this, QStringLiteral("恢复标注草稿"),
                                                  QStringLiteral("选择上次保存的草稿"), candidates,
                                                  0, nullptr, true);
        if (!path.isEmpty()) restoreDraft(path);
      });
  connect(m_tree, &QTreeWidget::itemDoubleClicked, this,
          [this](QTreeWidgetItem *item, int) { openFile(item->data(0, Qt::UserRole).toString()); });
  connect(&m_process, &QProcess::readyReadStandardOutput, this, &GameDevUi::consumeOutput);
  connect(&m_process, &QProcess::readyReadStandardError, this, [this] {
    m_log->appendPlainText(QString::fromUtf8(m_process.readAllStandardError()).left(8192));
  });
  connect(&m_process, &QProcess::errorOccurred, this, [this] {
    if (m_process.state() == QProcess::NotRunning) {
      m_runLock.reset();
      if (m_visual) m_visual->setOfflineBusy(false);
      if (m_visual && !m_offlineRun) m_visual->setRunning(false);
    }
    m_log->appendPlainText(m_process.errorString());
  });
  connect(&m_process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) {
    consumeOutput();
    m_runLock.reset();
    m_stopRequested = false;
    if (m_visual) m_visual->setOfflineBusy(false);
    if (m_visual && !m_offlineRun) m_visual->setRunning(false);
    showStatus(QStringLiteral("执行结束，退出码 %1").arg(code));
  });
  // 主题切换：窗口级样式表与标题栏统一走 AuiWindow::refreshWindowTheme
  // （与主窗口/对话框同一套逻辑，含标题栏背景、菜单按钮、窗口控制图标、AC 图标），
  // 工具栏与日志面板这些本窗口特有控件由 applyStyle 刷新。
  // 注意：窗口级样式表在 setupFramelessWindow 时固化，必须重建；统一由
  // AuiStyle::bindThemeRefresh 绑定，避免漏接 themeChanged/colorsChanged。
  AuiStyle::bindThemeRefresh(this, [this] {
    AuiWindow::refreshWindowTheme(this);
    applyStyle();
  });
  QSettings state("AutoCode", "GameTest");
  restoreGeometry(state.value(SettingsKeys::kGeometry).toByteArray());
  m_splitter->restoreState(state.value(SettingsKeys::kSplitter).toByteArray());
  m_runner = state
                 .value(SettingsKeys::kRunner,
                        QDir(QCoreApplication::applicationDirPath()).filePath("game_runner.exe"))
                 .toString();
  m_models = state.value(SettingsKeys::kModels).toString();
  m_visual->setRunner(m_runner);
  m_visual->setModelsRoot(m_models);
  const QString recent = state.value(SettingsKeys::kRecent).toString();
  if (QDir(recent).exists() && !recent.isEmpty()) openPackage(recent);
  QTimer::singleShot(0, this, [this] {
    const auto candidates = AnnotationDraft::available();
    if (hasUnsavedAnnotations() || candidates.isEmpty()) return;
    if (!AuiMessageBox::confirm(this, QStringLiteral("发现标注草稿"),
                                QStringLiteral("恢复上次未导出的标注？也可以稍后从工具栏恢复。")))
      return;
    restoreDraft(candidates.first());
  });
}

GameDevUi::~GameDevUi() {
  if (m_treeCancelled) m_treeCancelled->store(true);
  if (m_checkCancelled) m_checkCancelled->store(true);
  m_evidenceLoader->clear(true);
  m_evidenceLoader->completed = {};
  ++m_treeGeneration;
  if (hasUnsavedAnnotations()) saveAnnotationDraft();
  stopProbe();
  if (m_process.state() != QProcess::NotRunning) {
    m_process.write(controlLine(Protocol::kCancel));
    m_process.waitForFinished(5000);
  }
  saveState();
}

/// @brief 复用 runner 离线包诊断，检查窗口只展示结果，不获取设备输入控制权。
void GameDevUi::checkPackage() {
  if (m_checking || m_package.isEmpty() || m_runner.isEmpty() ||
      (m_visual && (m_visual->locked() || !m_visual->canInspectRunResult()))) {
    showStatus(QStringLiteral("请先选择 runner 和用例，并等待运行或录制完成"));
    return;
  }
  const QString root = m_activeCase.isEmpty() ? m_package : m_activeCase, runner = m_runner,
                models = m_models;
  m_checking = true;
  m_checkCancelled = std::make_shared<std::atomic_bool>(false);
  const auto cancelled = m_checkCancelled;
  QDialog dialog(this);
  auto frame = beginConfigDialog(&dialog, QStringLiteral("运行前检查（只读）"));
  const bool unsaved =
      m_editor->document()->isModified() || (m_visual && m_visual->flowEditor()->hasPendingEdits());
  auto *scope =
      new QLabel(QStringLiteral("检查范围：磁盘上已保存的用例，使用用例默认配置。设备方案/"
                                "本次参数覆盖在运行准备时校验。") +
                     (unsaved ? QStringLiteral("\n当前存在未保存修改，本次检查不包含这些修改。")
                              : QStringLiteral("\n本次检查不会保存或修改用例。")),
                 &dialog);
  scope->setObjectName("packageCheckScope");
  scope->setWordWrap(true);
  frame.contentLayout->addWidget(scope);
  auto *status = new QLabel(
      QStringLiteral("检查入口、方案、模板、模型、参数与能力；不连接游戏，不发送输入。"), &dialog);
  status->setWordWrap(true);
  frame.contentLayout->addWidget(status);
  auto *tree = AuiTree::createListTree();
  tree->setObjectName("packageCheckResults");
  tree->setParent(&dialog);
  tree->setHeaderLabels({QStringLiteral("检查项"), QStringLiteral("结论/处理建议")});
  frame.contentLayout->addWidget(tree);
  auto *details = new QPlainTextEdit(&dialog);
  details->setReadOnly(true);
  frame.contentLayout->addWidget(details);
  auto *locate = makeCompactButton(QStringLiteral("定位当前问题步骤"), &dialog);
  locate->setObjectName("packageCheckLocate");
  locate->setEnabled(false);
  locate->setToolTip(QStringLiteral("请选择包含流程与步骤信息的问题；包配置错误请查看详情"));
  auto *folder = makeCompactButton(QStringLiteral("打开用例目录"), &dialog);
  frame.contentLayout->addWidget(locate);
  frame.contentLayout->addWidget(folder);
  connect(folder, &QPushButton::clicked, &dialog,
          [root] { QDesktopServices::openUrl(QUrl::fromLocalFile(root)); });
  QJsonObject selectedProblem;
  connect(locate, &QPushButton::clicked, &dialog, [&] {
    if (!tree->currentItem()) return;
    selectedProblem = tree->currentItem()->data(0, Qt::UserRole).toJsonObject();
    dialog.accept();
  });
  connect(tree, &QTreeWidget::currentItemChanged, &dialog,
          [details, locate](QTreeWidgetItem *item) {
            if (item) details->setPlainText(item->toolTip(0));
            const auto problem = item ? item->data(0, Qt::UserRole).toJsonObject() : QJsonObject();
            locate->setEnabled(!problem["stepId"].toString().isEmpty() &&
                               !problem["flow"].toString().isEmpty());
          });
  auto *stop = makeCompactButton(QStringLiteral("取消检查"), &dialog);
  frame.contentLayout->addWidget(stop);
  connect(stop, &QPushButton::clicked, &dialog, [cancelled, status] {
    cancelled->store(true);
    status->setText(QStringLiteral("已取消检查"));
  });
  finishConfigDialog(&dialog, frame);
  connect(&dialog, &QDialog::finished, &dialog, [cancelled] { cancelled->store(true); });
  auto *watcher = new QFutureWatcher<QJsonObject>(&dialog);
  connect(watcher, &QFutureWatcher<QJsonObject>::finished, &dialog, [=, this] {
    const auto report = watcher->result();
    watcher->deleteLater();
    if (cancelled->load() || runner != m_runner ||
        root != (m_activeCase.isEmpty() ? m_package : m_activeCase))
      return;
    stop->setEnabled(false);
    status->setText(report["ok"].toBool()
                        ? QStringLiteral("离线包检查通过；设备在线/应用检查将在运行准备时执行")
                        : QStringLiteral("检查发现问题，请查看详情并修正后重试"));
    details->setPlainText(QString::fromUtf8(QJsonDocument(report).toJson()));
    for (const auto &value : report["packages"].toArray()) {
      const auto package = value.toObject();
      auto *item = new QTreeWidgetItem(
          tree, {package["path"].toString(),
                 package["ok"].toBool() ? QStringLiteral("通过")
                                        : QStringLiteral("入口、配置或资产有误，请查看详情")});
      item->setToolTip(0, QString::fromUtf8(QJsonDocument(package).toJson()));
      for (const auto &failure : package["errors"].toArray()) {
        const auto error = failure.toObject();
        auto location = error["details"].toObject();
        const QString title =
            location["stepId"].toString().isEmpty()
                ? error["pointer"].toString(error["kind"].toString())
                : location["stepId"].toString() + " · " + location["field"].toString();
        auto *child = new QTreeWidgetItem(
            item, {title, FlowCompiler::diagnosticMessage(error["kind"].toString(),
                                                          error["message"].toString())});
        child->setToolTip(0, QString::fromUtf8(QJsonDocument(error).toJson()));
        location["casePath"] = package["path"];
        child->setData(0, Qt::UserRole, location);
      }
      item->setExpanded(true);
    }
  });
  watcher->setFuture(QtConcurrent::run([root, runner, models, cancelled] {
    try {
      QStringList args{"--check-package", root};
      if (!models.isEmpty()) args << "--models-root" << models;
      return runnerQuery(runner, args, 120000, cancelled.get(), true);
    } catch (const Error &error) {
      return QJsonObject{{"ok", false}, {"message", error.message}};
    }
  }));
  dialog.resize(760, 580);
  dialog.exec();
  m_checking = false;
  if (!selectedProblem.isEmpty()) {
    QString error;
    if (!setActiveCase(selectedProblem["casePath"].toString(), &error) ||
        !m_visual->flowEditor()->focusProblem(selectedProblem["flow"].toString(),
                                              selectedProblem["stepId"].toString(),
                                              selectedProblem["field"].toString(), &error)) {
      showStatus(error.isEmpty() ? QStringLiteral("定位已取消，请查看检查详情") : error);
    } else {
      m_pages->setCurrentIndex(0);
      m_visualNav->setChecked(true);
      showStatus(QStringLiteral("已定位所选问题步骤；修改后请重新检查"));
    }
  }
}
void GameDevUi::saveState() {
  QSettings state("AutoCode", "GameTest");
  state.setValue(SettingsKeys::kGeometry, saveGeometry());
  state.setValue(SettingsKeys::kSplitter, m_splitter->saveState());
  state.setValue(SettingsKeys::kRecent, m_package);
  state.setValue(SettingsKeys::kRunner, m_runner);
  state.setValue(SettingsKeys::kModels, m_models);
}

void GameDevUi::showStatus(const QString &text) { m_statusLabel->setText(text); }

void GameDevUi::applyStyle() {
  // 标题栏页面分段按钮：透明无边框、仅悬停高亮，样式由 AuiStyle 统一提供。
  if (m_pageSwitch) m_pageSwitch->setStyleSheet(AuiStyle::segmentButtonStyleSheet());
  // 图标颜色固化在创建时，主题切换后按当前文字色重绘；选中态自动使用高亮变体。
  if (m_visualNav) m_visualNav->setIcon(AuiIcon::createIcon("devices"));
  if (m_sourceNav) m_sourceNav->setIcon(AuiIcon::createIcon("code"));
  // 工具栏底色、图标尺寸与按钮悬停样式统一由公共工具应用。
  for (QToolBar *bar : findChildren<QToolBar *>()) AuiToolBar::applyStyle(bar);
  // 自绘标签栏与列表样式固化了创建时的主题色，切换主题后需按当前色重建。
  for (AuiTabWidget *tabs : findChildren<AuiTabWidget *>()) tabs->reloadStyle();
  for (QTreeWidget *tree : findChildren<QTreeWidget *>())
    tree->setStyleSheet(AuiTree::listStyleSheet());
  // 日志面板与主窗口输出面板同款（背景/文字/边框统一由 AuiStyle 管理）
  m_log->setStyleSheet(AuiStyle::logPanelStyleSheet());
}

bool GameDevUi::resolveUnsaved() {
  if (m_visual && !m_visual->resolveUnsaved()) return false;
  if (m_file.isEmpty() || !m_editor->document()->isModified()) return true;
  const auto answer = AuiMessageBox::question3(
      this, QStringLiteral("未保存"), QStringLiteral("保存当前文件的修改？"),
      QString::fromUtf8(CodeConstants::UiText::kSave), QStringLiteral("放弃"));
  if (answer == AuiMessageBox::Choice::kCancel) return false;
  return answer == AuiMessageBox::Choice::kSecond || saveEditor();
}

QByteArray GameDevUi::digestBytes(const QByteArray &bytes) {
  return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
}

GameDevUi::DiskVersion GameDevUi::diskVersion(const QString &path) const {
  DiskVersion version;
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return version;
  const QByteArray bytes = file.readAll();
  const QFileInfo info(path);
  version.digest = digestBytes(bytes);
  version.size = bytes.size();
  version.modifiedMs = info.lastModified().toMSecsSinceEpoch();
  version.valid = true;
  return version;
}

bool GameDevUi::readVersionedJson(const QString &path, QJsonObject *object, QString *error) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    if (error) *error = QStringLiteral("无法读取文件: ") + path;
    return false;
  }
  if (file.size() > 4 * 1024 * 1024) {
    if (error) *error = QStringLiteral("文件超过大小上限: ") + path;
    return false;
  }
  const QByteArray bytes = file.readAll();
  QJsonParseError parse;
  const auto document = QJsonDocument::fromJson(bytes, &parse);
  if (parse.error != QJsonParseError::NoError || !document.isObject()) {
    if (error)
      *error =
          parse.error != QJsonParseError::NoError
              ? QStringLiteral("%1: %2（字节 %3）").arg(path, parse.errorString()).arg(parse.offset)
              : QStringLiteral("JSON 顶层不是对象: ") + path;
    return false;
  }
  *object = document.object();
  if (!m_configVersions.contains(path))
    m_configVersions[path] = DiskVersion{digestBytes(bytes), bytes.size(),
                                         QFileInfo(path).lastModified().toMSecsSinceEpoch(), true};
  return true;
}

bool GameDevUi::saveVersionedJson(const QString &path, const QJsonObject &object, QString *error) {
  if (m_visual && m_visual->locked()) {
    if (error) *error = QStringLiteral("准备或运行期间不能修改用例配置");
    return false;
  }
  if (path == m_file && m_externalConflict) {
    if (error) *error = QStringLiteral("保存冲突未解决，请先处理编辑器缓冲: ") + path;
    return false;
  }
  const DiskVersion disk = diskVersion(path);
  const auto known = m_configVersions.value(path);
  if (known.valid && !disk.valid) {
    if (error) *error = QStringLiteral("文件已被外部删除，请重新加载: ") + path;
    return false;
  }
  if (known.valid && disk.digest != known.digest) {
    if (error) *error = QStringLiteral("文件已被外部修改，请重新加载后再保存: ") + path;
    return false;
  }
  const QByteArray bytes = QJsonDocument(object).toJson();
  if (!saveBytes(path, bytes)) {
    if (error) *error = QStringLiteral("无法保存文件: ") + path;
    return false;
  }
  const DiskVersion saved{digestBytes(bytes), bytes.size(),
                          QFileInfo(path).lastModified().toMSecsSinceEpoch(), true};
  m_configVersions[path] = saved;
  if (m_visual && (path == QDir(m_activeCase).filePath("case.json") ||
                   path == QDir(m_activeCase).filePath("manifest.json")))
    m_visual->configurationWritten(path);
  if (path == m_file) {
    m_diskContentDigest = saved.digest;
    m_fileVersion = saved;
    m_externalConflict = false;
    m_editor->document()->setModified(false);
  }
  return true;
}

/// @brief 全部源码成功写入路径使用同一通知，不把本机写入遗漏成外部冲突。
void GameDevUi::notifyFileWritten() {
  if (m_visual) m_visual->configurationWritten(m_file);
}
/// @brief 只在候选上下文已接纳后更新配置版本；双方修改的源码仍保留冲突。
void GameDevUi::acceptCaseContext(const QString &directory) {
  if (directory != m_activeCase) return;
  for (const auto &name : {"case.json", "manifest.json"}) {
    const QString path = QDir(directory).filePath(name);
    const auto version = diskVersion(path);
    m_configVersions[path] = version;
    if (path == m_file && version.valid && version.digest != m_diskContentDigest) {
      if (m_editor->document()->isModified()) {
        m_externalConflict = true;
        showStatus(QStringLiteral("配置已更新，源码缓冲仍有修改，请处理冲突"));
      } else {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) {
          m_editor->setPlainText(QString::fromUtf8(file.readAll()));
          m_editor->document()->setModified(false);
          m_diskContentDigest = version.digest;
          m_fileVersion = version;
          m_externalConflict = false;
          watchCurrentFile();
        }
      }
    }
  }
  updateContext();
}
void GameDevUi::watchCurrentFile() {
  if (!m_fileWatcher) return;
  const auto files = m_fileWatcher->files();
  if (!files.isEmpty()) m_fileWatcher->removePaths(files);
  const auto directories = m_fileWatcher->directories();
  if (!directories.isEmpty()) m_fileWatcher->removePaths(directories);
  if (m_file.isEmpty() || !QFileInfo::exists(m_file)) return;
  m_fileWatcher->addPath(m_file);
  m_fileWatcher->addPath(QFileInfo(m_file).absolutePath());
}

/// @brief 比较当前磁盘版本，区分可自动重载与双方修改冲突，保留未保存源码。
void GameDevUi::onWatchedFileChanged() {
  if (m_file.isEmpty()) return;
  const DiskVersion disk = diskVersion(m_file);
  if (!disk.valid) {
    m_externalConflict = true;
    showStatus(QStringLiteral("磁盘文件已被删除：") + m_file);
    watchCurrentFile();
    return;
  }
  if (disk.digest == m_diskContentDigest) {
    watchCurrentFile();
    return;
  }
  if (digestBytes(m_editor->toPlainText().toUtf8()) == m_diskContentDigest)
    reloadFileFromDisk();
  else {
    m_externalConflict = true;
    showStatus(QStringLiteral("磁盘文件已在外部修改，保存时将提示冲突：") + m_file);
  }
  watchCurrentFile();
}

void GameDevUi::reloadFileFromDisk() {
  if (m_file.isEmpty()) return;
  QFile file(m_file);
  if (!file.open(QIODevice::ReadOnly)) {
    m_externalConflict = true;
    showStatus(QStringLiteral("无法重新加载文件：") + m_file);
    return;
  }
  const QByteArray bytes = file.readAll();
  const int position = m_editor->textCursor().position();
  const int scroll = m_editor->verticalScrollBar()->value();
  m_editor->setPlainText(QString::fromUtf8(bytes));
  QTextCursor cursor = m_editor->textCursor();
  cursor.setPosition(
      std::clamp(position, 0, std::max(0, m_editor->document()->characterCount() - 1)));
  m_editor->setTextCursor(cursor);
  m_editor->verticalScrollBar()->setValue(scroll);
  m_editor->document()->setModified(false);
  m_diskContentDigest = digestBytes(bytes);
  m_fileVersion = diskVersion(m_file);
  if (m_visual) m_visual->configurationWritten(m_file);
  if (m_file.endsWith(".json", Qt::CaseInsensitive)) m_configVersions[m_file] = m_fileVersion;
  m_externalConflict = false;
  watchCurrentFile();
  updateContext();
  showStatus(QStringLiteral("已从磁盘重新加载：") + m_file);
}

bool GameDevUi::saveEditor() {
  if (m_file.isEmpty()) return true;
  const QByteArray editorBytes = m_editor->toPlainText().toUtf8();
  const QByteArray editorDigest = digestBytes(editorBytes);
  const bool edited = editorDigest != m_diskContentDigest;
  if (edited && m_visual && m_visual->locked()) {
    showStatus(QStringLiteral("准备或运行期间不能保存源码修改"));
    return false;
  }
  const DiskVersion disk = diskVersion(m_file);
  if (!disk.valid) {
    if (!edited) {
      m_externalConflict = true;
      AuiMessageBox::show(this, QStringLiteral("文件已删除"),
                          QStringLiteral("磁盘文件已不存在，运行前请重新打开或另存：\n") + m_file);
      return false;
    }
    const auto choice =
        AuiMessageBox::question3(this, QStringLiteral("文件冲突"),
                                 QStringLiteral("磁盘文件已被删除，但编辑器仍有修改：\n") + m_file,
                                 QStringLiteral("重新创建文件"), QStringLiteral("保留副本"));
    if (choice == AuiMessageBox::Choice::kFirst) {
      if (!saveBytes(m_file, editorBytes)) {
        AuiMessageBox::show(this, QString::fromUtf8(CodeConstants::UiText::kSaveFailed), m_file);
        return false;
      }
      m_diskContentDigest = editorDigest;
      m_fileVersion = diskVersion(m_file);
      notifyFileWritten();
      m_externalConflict = false;
      m_editor->document()->setModified(false);
      return true;
    }
    if (choice == AuiMessageBox::Choice::kSecond) {
      const QString copy =
          m_file + ".conflict-" + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmsszzz");
      if (saveBytes(copy, editorBytes))
        m_log->appendPlainText(QStringLiteral("已保留副本：") + copy);
    }
    m_externalConflict = true;
    return false;
  }
  if (disk.digest != m_diskContentDigest) {
    if (!edited) {
      reloadFileFromDisk();
      return true;
    }
    const auto choice =
        AuiMessageBox::question3(this, QStringLiteral("文件冲突"),
                                 QStringLiteral("磁盘文件与编辑器缓冲都已修改：\n") + m_file,
                                 QStringLiteral("保留副本并重载"), QStringLiteral("覆盖磁盘"));
    if (choice == AuiMessageBox::Choice::kFirst) {
      const QString copy =
          m_file + ".conflict-" + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmsszzz");
      if (!saveBytes(copy, editorBytes)) {
        AuiMessageBox::show(this, QStringLiteral("保存副本失败"), copy);
        m_externalConflict = true;
        return false;
      }
      m_log->appendPlainText(QStringLiteral("已保留副本：") + copy);
      reloadFileFromDisk();
      return true;
    }
    if (choice == AuiMessageBox::Choice::kSecond) {
      if (!saveBytes(m_file, editorBytes)) {
        AuiMessageBox::show(this, QString::fromUtf8(CodeConstants::UiText::kSaveFailed), m_file);
        return false;
      }
      m_diskContentDigest = editorDigest;
      m_fileVersion = diskVersion(m_file);
      notifyFileWritten();
      if (m_file.endsWith(".json", Qt::CaseInsensitive)) m_configVersions[m_file] = m_fileVersion;
      m_externalConflict = false;
      m_editor->document()->setModified(false);
      showStatus(QStringLiteral("已覆盖磁盘：") + m_file);
      return true;
    }
    m_externalConflict = true;
    showStatus(QStringLiteral("保存冲突未解决：") + m_file);
    return false;
  }
  if (!edited) {
    m_fileVersion = disk;
    m_externalConflict = false;
    return true;
  }
  if (!saveBytes(m_file, editorBytes)) {
    AuiMessageBox::show(this, QString::fromUtf8(CodeConstants::UiText::kSaveFailed), m_file);
    return false;
  }
  m_diskContentDigest = editorDigest;
  m_fileVersion = diskVersion(m_file);
  notifyFileWritten();
  if (m_file.endsWith(".json", Qt::CaseInsensitive)) m_configVersions[m_file] = m_fileVersion;
  m_editor->document()->setModified(false);
  m_externalConflict = false;
  return true;
}

void GameDevUi::openFile(const QString &path) {
  if (path.isEmpty() || !resolveUnsaved()) return;
  if (QFileInfo(path).isDir()) {
    setActiveCase(path);
    return;
  }
  if (!QStringList{"ac", "json"}.contains(QFileInfo(path).suffix().toLower())) {
    showStatus(QStringLiteral("显式输入位置：") + path);
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
    return;
  }
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return;
  QDir owner = QFileInfo(path).absoluteDir();
  while (owner.absolutePath().startsWith(m_package, Qt::CaseInsensitive)) {
    if (QFileInfo(owner.filePath("manifest.json")).isFile()) {
      setActiveCase(owner.absolutePath());
      break;
    }
    if (!owner.cdUp()) break;
  }
  const QByteArray bytes = file.readAll();
  m_file = path;
  m_editor->setPlainText(QString::fromUtf8(bytes));
  m_editor->setSyntaxHighlighter(
      path.endsWith(".ac")
          ? static_cast<QSyntaxHighlighter *>(new LightAc(m_editor->document()))
          : static_cast<QSyntaxHighlighter *>(new LightJson(m_editor->document())));
  m_editor->document()->setModified(false);
  m_editor->setObjectName(path);
  m_editor->setValidationMode(path.endsWith(".ac") ? CodeEditor::AcValidation
                                                   : CodeEditor::JsonValidation);
  m_diskContentDigest = digestBytes(bytes);
  m_fileVersion = diskVersion(path);
  if (path.endsWith(".json", Qt::CaseInsensitive)) m_configVersions[path] = m_fileVersion;
  m_externalConflict = false;
  watchCurrentFile();
  showStatus(path);
}

/// @brief 每次只扫描展开目录；排除生成目录，旧工作区扫描不会回填新树。
void GameDevUi::loadTreeDirectory(QTreeWidgetItem *item) {
  if (!item || !item->data(0, Qt::UserRole + 4).toBool()) return;
  item->setData(0, Qt::UserRole + 4, false);
  const auto request = ++m_treeRequest;
  item->setData(0, Qt::UserRole + 7, QVariant::fromValue(request));
  if (!m_treeCancelled || m_treeCancelled->load())
    m_treeCancelled = std::make_shared<std::atomic_bool>(false);
  const QString directory = item->data(0, Qt::UserRole).toString(), root = m_package;
  const auto generation = m_treeGeneration;
  const auto cancelled = m_treeCancelled;
  auto *watcher = new QFutureWatcher<WorkspaceDirectory>(this);
  connect(watcher, &QFutureWatcher<WorkspaceDirectory>::finished, this,
          [this, watcher, item, generation, cancelled, request] {
            const auto result = watcher->result();
            watcher->deleteLater();
            if (generation != m_treeGeneration || !cancelled) return;
            if (item->data(0, Qt::UserRole + 7).toULongLong() != request) return;
            if (cancelled->load()) {
              item->setData(0, Qt::UserRole + 4, true);
              return;
            }
            for (const auto &entry : result.entries) {
              auto *child = new QTreeWidgetItem(item, {entry.name});
              child->setData(0, Qt::UserRole, entry.path);
              if (entry.folder) {
                child->setData(0, Qt::UserRole + 4, true);
                child->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
              }
            }
            if (result.truncated) {
              auto *notice = new QTreeWidgetItem(
                  item, {QStringLiteral("已达到目录扫描/显示上限，未完整显示；请缩小工作区范围")});
              notice->setFlags(Qt::NoItemFlags);
              notice->setToolTip(
                  0, QStringLiteral("最多扫描 20000 项、显示 10000 项，显式输入另有预算"));
            }
            showStatus(
                QStringLiteral("目录%1：显示 %2 项，扫描 %3 项")
                    .arg(result.truncated ? QStringLiteral("部分加载") : QStringLiteral("已加载"))
                    .arg(result.entries.size())
                    .arg(result.scanned));
          });
  watcher->setFuture(QtConcurrent::run([directory, root, cancelled] {
    auto result = scanWorkspaceDirectory(directory, root, cancelled.get());
    QJsonObject manifest;
    QString error;
    int explicitCount = 0;
    if (readJsonObject(QDir(directory).filePath("manifest.json"), 4 * 1024 * 1024, &manifest,
                       &error))
      for (const auto &value : manifest["inputs"].toArray()) {
        if (cancelled && cancelled->load()) break;
        if (explicitCount++ >= 1000 || result.entries.size() >= 11000) {
          result.truncated = true;
          break;
        }
        const QString relative = value.toString(), path = QDir(directory).filePath(relative);
        const QString canonical = QFileInfo(path).canonicalFilePath();
        if (!relative.isEmpty() && !QDir::isAbsolutePath(relative) &&
            !relative.split('/').contains("..") &&
            canonical.startsWith(QFileInfo(directory).canonicalFilePath() + '/',
                                 Qt::CaseInsensitive) &&
            !containsLinkedComponent(path))
          result.entries.append({path, QStringLiteral("显式输入：") + relative, false});
      }
    return result;
  }));
}
void GameDevUi::openPackage(const QString &path) {
  if (!resolveUnsaved()) return;
  stopProbe();
  m_package = QDir(path).absolutePath();
  m_activeCase.clear();
  loadApiContract();
  m_tree->clear();
  m_file.clear();
  m_configVersions.clear();
  m_diskContentDigest.clear();
  m_externalConflict = false;
  watchCurrentFile();
  m_editor->clear();
  m_editor->document()->setModified(false);
  ++m_treeGeneration;
  if (m_treeCancelled) m_treeCancelled->store(true);
  m_treeCancelled = std::make_shared<std::atomic_bool>(false);
  auto *rootItem = new QTreeWidgetItem(m_tree, {QFileInfo(m_package).fileName()});
  rootItem->setData(0, Qt::UserRole, m_package);
  rootItem->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
  rootItem->setData(0, Qt::UserRole + 4, true);
  loadTreeDirectory(rootItem);
  rootItem->setExpanded(true);
  if (QFileInfo(QDir(m_package).filePath("manifest.json")).isFile()) setActiveCase(m_package);
  updateContext();
  if (QFileInfo(QDir(m_package).filePath("main.ac")).isFile())
    openFile(QDir(m_package).filePath("main.ac"));
  setWindowTitle(QStringLiteral("Auto Code · 游戏测试 · ") + QFileInfo(path).fileName());
  // 自绘标题栏的标题标签不随 windowTitle 自动更新，需同步
  if (m_titleBar)
    if (auto *label = m_titleBar->findChild<QLabel *>(CodeConstants::ObjectNames::kTitleLabel))
      label->setText(windowTitle());
}

void GameDevUi::loadApiContract(bool announce) {
  const QFileInfo info(m_runner);
  const QString identity = info.canonicalFilePath() + '|' + QString::number(info.size()) + '|' +
                           QString::number(info.lastModified().toMSecsSinceEpoch());
  const auto printContract = [this] {
    for (const auto &value : m_apiContract) {
      const auto item = value.toObject();
      QStringList parameters;
      for (const auto &parameter : item["parameters"].toArray()) {
        const auto field = parameter.toObject();
        parameters << field["name"].toString() +
                          (field["required"].toBool() ? QString() : QStringLiteral("?"));
      }
      const auto returnsValue = item["returns"];
      const QString returnsText =
          returnsValue.isObject()
              ? QString::fromUtf8(
                    QJsonDocument(returnsValue.toObject()).toJson(QJsonDocument::Compact))
              : returnsValue.toString();
      m_log->appendPlainText(item["name"].toString() + "({ " + parameters.join(", ") + " }) → " +
                             returnsText);
    }
  };
  if (!m_apiContract.isEmpty() && m_apiContractIdentity == identity) {
    if (announce) {
      printContract();
      showStatus(QStringLiteral("能力 API 已加载"));
    }
    return;
  }
  if (m_contractProcess.state() != QProcess::NotRunning) {
    m_apiContractRequested |= announce;
    return;
  }
  m_apiContractRequested |= announce;
  showStatus(QStringLiteral("正在加载能力 API…"));
  m_contractProcess.start(m_runner, {"--list-capabilities", "--json"});
  QTimer::singleShot(3000, &m_contractProcess, [this] {
    if (m_contractProcess.state() != QProcess::NotRunning) {
      m_apiContractRequested = false;
      m_contractProcess.kill();
      m_log->appendPlainText(QStringLiteral("能力 API 查询超时"));
    }
  });
}

bool GameDevUi::setActiveCase(const QString &path, QString *error) {
  if (m_visual && m_visual->locked()) {
    if (error) *error = QStringLiteral("准备或运行期间不能切换用例");
    return false;
  }
  if (m_visual && m_activeCase != path && !m_visual->resolveUnsaved()) return false;
  const QString root = QFileInfo(path).canonicalFilePath();
  QJsonObject manifest, config;
  QString reason;
  if (root.isEmpty() ||
      (root != m_package && !root.startsWith(m_package + '/', Qt::CaseInsensitive)) ||
      !readJsonObject(QDir(root).filePath("manifest.json"), 4 * 1024 * 1024, &manifest, &reason) ||
      !readJsonObject(QDir(root).filePath("case.json"), 4 * 1024 * 1024, &config, &reason)) {
    if (error) *error = reason.isEmpty() ? QStringLiteral("请选择工作区内的有效用例包") : reason;
    return false;
  }
  if (m_visual && !m_visual->openCase(root)) {
    if (error) *error = QStringLiteral("用例加载失败，保留原上下文");
    return false;
  }
  if (m_activeCase != root) {
    stopProbe();
    resetAttempts();
  }
  m_activeCase = root;
  if (!m_configVersions.contains(QDir(root).filePath("case.json")))
    m_configVersions[QDir(root).filePath("case.json")] =
        diskVersion(QDir(root).filePath("case.json"));
  if (!m_configVersions.contains(QDir(root).filePath("manifest.json")))
    m_configVersions[QDir(root).filePath("manifest.json")] =
        diskVersion(QDir(root).filePath("manifest.json"));
  updateContext();
  return true;
}

bool GameDevUi::selectProfile(const QString &name, QString *error) {
  if (m_activeCase.isEmpty() || !resolveUnsaved()) return false;
  const QString path = QDir(m_activeCase).filePath("case.json");
  QJsonObject config;
  if (!readVersionedJson(path, &config, error)) return false;
  if (!config["profiles"].toObject()[name].isObject()) {
    if (error) *error = QStringLiteral("profile 不存在：") + name;
    return false;
  }
  config["profile"] = name;
  if (!saveVersionedJson(path, config, error)) return false;
  stopProbe();
  updateContext();
  if (m_file == path) openFile(path);
  return true;
}

void GameDevUi::updateContext() {
  if (!m_contextLabel || !m_profiles) return;
  const QSignalBlocker blocker(m_profiles);
  m_profiles->clear();
  QJsonObject manifest, config;
  QString error;
  if (m_activeCase.isEmpty() ||
      !readJsonObject(QDir(m_activeCase).filePath("manifest.json"), 4 * 1024 * 1024, &manifest,
                      &error) ||
      !readJsonObject(QDir(m_activeCase).filePath("case.json"), 4 * 1024 * 1024, &config, &error)) {
    m_contextLabel->setText(QStringLiteral("未选择用例"));
    return;
  }
  m_profiles->addItems(config["profiles"].toObject().keys());
  m_profiles->setCurrentText(config["profile"].toString());
  m_profiles->setEnabled(m_profiles->count() > 0);
  const auto source = config["source"].toObject();
  QString target = source["type"].toString();
  if (target == "adb") target += ":" + source["adb"].toObject()["serial"].toString();
  if (target == "vm") target += ":" + source["vm"].toObject()["name"].toString();
  if (!m_targets.isEmpty()) target = QStringLiteral("并发:") + QFileInfo(m_targets).fileName();
  m_contextLabel->setText(manifest["gameId"].toString() + "/" + manifest["id"].toString() + " · " +
                          target);
}

void GameDevUi::createVisualPackage() {
  if (!resolveUnsaved()) return;
  const QString directory =
      QFileDialog::getSaveFileName(this, QStringLiteral("新建可视化用例目录"), {}, "*.gcase");
  if (directory.isEmpty()) return;
  const QString root = directory.endsWith(".gcase") ? directory : directory + ".gcase";
  if (QFileInfo::exists(root)) {
    AuiMessageBox::show(this, QStringLiteral("目录已存在"),
                        QStringLiteral("请选择新的用例目录，避免覆盖现有文件"));
    return;
  }
  const QString gameName = AuiInputDialog::getText(this, QStringLiteral("游戏名称"),
                                                   QStringLiteral("例如：我的游戏（可使用中文）"),
                                                   QStringLiteral("新游戏"), true)
                               .trimmed();
  if (gameName.isEmpty() || gameName.size() > 128) return;
  const QString caseName =
      AuiInputDialog::getText(this, QStringLiteral("用例名称"), QStringLiteral("例如：打开背包"),
                              QFileInfo(root).completeBaseName(), true)
          .trimmed();
  if (caseName.isEmpty() || caseName.size() > 128) return;
  const QString gameId =
      "game_" +
      QString::fromLatin1(
          QCryptographicHash::hash(gameName.toUtf8(), QCryptographicHash::Sha256).toHex().left(12));
  const QString caseId = "case_" + QUuid::createUuid().toString(QUuid::Id128).left(12);
  QDir().mkpath(root);
  const QJsonObject manifest{
      {"schemaVersion", 2},
      {"engineApiVersion", 1},
      {"capabilityVersion", 1},
      {"gameId", gameId},
      {"id", caseId},
      {"name", caseName},
      {"authoring", QJsonObject{{"mode", "visual"}, {"flow", "flow.json"}}},
      {"timeouts", QJsonObject{{"startup", 15000}, {"entry", 120000}, {"attempt", 180000}}}};
  const QJsonObject flow{
      {"schemaVersion", 1},
      {"id", caseId},
      {"steps", QJsonArray{}},
      {"variables",
       QJsonObject{{"count", 0}, {"detection", QJsonObject{}}, {"observation", QJsonObject{}}}}};
  if (!saveBytes(QDir(root).filePath("manifest.json"), QJsonDocument(manifest).toJson()) ||
      !saveBytes(QDir(root).filePath("case.json"),
                 QJsonDocument(QJsonObject{{"source", QJsonObject{{"type", "none"}}},
                                           {"params", QJsonObject{{"gameName", gameName}}}})
                     .toJson()) ||
      !saveBytes(QDir(root).filePath("flow.json"), QJsonDocument(flow).toJson())) {
    AuiMessageBox::show(this, QStringLiteral("创建失败"),
                        QStringLiteral("目录中可能有未完成文件，请检查写入权限"));
    return;
  }
  openPackage(root);
  m_pages->setCurrentIndex(0);
  m_visualNav->setChecked(true);
}

void GameDevUi::createPackage() {
  const QString path =
      QFileDialog::getSaveFileName(this, QStringLiteral("新建包目录"), {}, "*.gcase");
  if (path.isEmpty() || QFileInfo::exists(path)) return;
  const QString game = AuiInputDialog::getText(
      this, QStringLiteral("游戏 ID"),
      QStringLiteral("小写字母、数字、下划线，例如 world_of_warcraft"), QString(), true);
  if (!QRegularExpression("^[a-z0-9][a-z0-9_-]{0,63}$").match(game).hasMatch()) return;
  const QString id = AuiInputDialog::getText(this, QStringLiteral("用例 ID"),
                                             QStringLiteral("同一游戏内唯一，例如 inventory_open"),
                                             QFileInfo(path).completeBaseName(), true);
  if (!QRegularExpression("^[A-Za-z0-9][A-Za-z0-9_-]{0,63}$").match(id).hasMatch()) return;
  if (!QDir().mkpath(path)) return;
  const QJsonObject manifest{{Protocol::kSchemaVersion, 2},
                             {Protocol::kEngineApiVersion, 1},
                             {Protocol::kCapabilityVersion, 1},
                             {"gameId", game},
                             {"id", id},
                             {"name", game + " " + id},
                             {"entry", "main.ac"},
                             {"target", QJsonObject{{"title", game}, {"match", "contains"}}},
                             {"timeouts", QJsonObject{{"entry", 30000}, {"attempt", 60000}}}};
  const QJsonObject config{{"source", QJsonObject{{"type", "window"}}},
                           {"rois", QJsonObject()},
                           {"templates", QJsonObject()},
                           {"params", QJsonObject()}};
  if (!saveBytes(QDir(path).filePath("manifest.json"), QJsonDocument(manifest).toJson()) ||
      !saveBytes(QDir(path).filePath("case.json"), QJsonDocument(config).toJson()) ||
      !saveBytes(QDir(path).filePath("main.ac"),
                 "// 配置窗口与模板后，用业务状态验证结果。\n"
                 "call(\"game\", \"capture\", {});\n"
                 "call(\"game\", \"saveEvidence\", {tag:\"initial\"});\n"
                 "call(\"game\", \"assert\", {condition:false, message:\"请补充业务断言\"});\n")) {
    AuiMessageBox::show(this, QStringLiteral("新建失败"), path);
    return;
  }
  openPackage(path);
}

/// @brief 选择运行入口和有效请求；源码运行需先处理可视化未保存输入，再交接预览会话。
void GameDevUi::run(bool probe, bool suite, const RunRequest *request) {
  if (m_process.state() != QProcess::NotRunning ||
      m_versionProcess.state() != QProcess::NotRunning ||
      (!request && m_visual && m_visual->locked())) {
    showStatus(QStringLiteral("已有运行或准备任务，请先停止或等待完成"));
    return;
  }
  if (!request && m_visual && !m_visual->canInspectRunResult()) {
    showStatus(QStringLiteral("请等待录制动作完成后再离线试跑"));
    return;
  }
  if (!request && m_visual && m_visual->flowEditor()->directory() == m_activeCase &&
      !m_visual->flowEditor()->contextCurrent()) {
    showStatus(QStringLiteral("可视化配置尚未同步，请完整重新载入用例后运行"));
    return;
  }
  m_offlineRun = probe;
  if (m_package.isEmpty() || (!request && !saveEditor())) {
    if (m_visual && !m_offlineRun) m_visual->setRunning(false);
    return;
  }
  if (!request && !probe && m_visual) {
    auto *flow = m_visual->flowEditor();
    flow->flushProperties();
    if (flow->hasPendingEdits()) {
      const auto choice = AuiMessageBox::question3(
          this, QStringLiteral("可视化流程尚未保存"),
          QStringLiteral("源码/套件运行将读取磁盘。保存当前流程，或明确使用磁盘版本？"),
          QStringLiteral("保存并运行"), QStringLiteral("使用磁盘版本"));
      if (choice == AuiMessageBox::Choice::kCancel) return;
      if (choice == AuiMessageBox::Choice::kFirst) {
        QString error;
        if (!flow->save(&error)) {
          showStatus(error);
          return;
        }
      }
    }
  }
  const QString runRoot = request && !request->launchDirectory.isEmpty()
                              ? request->launchDirectory
                              : (suite && !probe ? m_package : m_activeCase);
  if (runRoot.isEmpty()) {
    showStatus(QStringLiteral("请先打开一个用例内文件以选择当前用例"));
    return;
  }
  if (suite && !m_targets.isEmpty()) {
    showStatus(QStringLiteral("并发目标仅用于运行当前用例"));
    return;
  }
  if (probe && m_session.currentImage().isEmpty()) {
    AuiMessageBox::show(this, QStringLiteral("离线试跑"), QStringLiteral("请先载入截图"));
    return;
  }
  QStringList args{probe ? "--probe" : "--run", runRoot, "--output",
                   QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
                       .filePath("game-results"),
                   "--control-stdin"};
  if (request)
    args << request->arguments();
  else if (probe)
    args << "--image" << m_session.currentImage();
  else if (m_allowInput->isChecked())
    args << "--allow-input";
  if (!request && !probe && !suite && !m_targets.isEmpty())
    args << "--multi" << "--targets" << m_targets;
  if (!m_models.isEmpty()) args << "--models-root" << m_models;
  if (!probe && !request && m_visual) {
    QJsonArray targets;
    if (!suite && !m_targets.isEmpty()) {
      QJsonObject config;
      QString reason;
      if (readJsonObject(m_targets, 1024 * 1024, &config, &reason))
        targets = config["targets"].toArray();
    } else {
      QStringList cases{m_activeCase};
      if (suite) {
        cases.clear();
        if (QFileInfo(QDir(m_package).filePath("manifest.json")).isFile())
          cases << m_package;
        else
          for (const auto &folder :
               QDir(m_package).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks))
            if (QFileInfo(QDir(folder.absoluteFilePath()).filePath("manifest.json")).isFile())
              cases << folder.absoluteFilePath();
      }
      for (const auto &directory : cases) {
        QJsonObject config, manifest;
        QString reason;
        if (readJsonObject(QDir(directory).filePath("case.json"), 4 * 1024 * 1024, &config,
                           &reason) &&
            readJsonObject(QDir(directory).filePath("manifest.json"), 4 * 1024 * 1024, &manifest,
                           &reason)) {
          auto target = config["source"].toObject();
          target["id"] = "";
          target["caseId"] = manifest["gameId"].toString() + "." + manifest["id"].toString();
          targets.append(target);
        }
      }
    }
    m_visual->setRunTargets(targets);
  }
  if (!probe && m_visual)
    m_visual->handoff([this, args] { checkRunnerForRun(args); });
  else
    checkRunnerForRun(args);
}

/// @brief 以 runner 文件版本缓存能力握手，兼容性确认完成后才启动已准备请求。
void GameDevUi::checkRunnerForRun(const QStringList &arguments) {
  const QFileInfo info(m_runner);
  const QString identity = info.canonicalFilePath() + '|' + QString::number(info.size()) + '|' +
                           QString::number(info.lastModified().toMSecsSinceEpoch());
  if (m_runnerCompatible && m_runnerIdentity == identity) {
    startRun(arguments);
    return;
  }
  if (m_versionProcess.state() != QProcess::NotRunning) {
    showStatus(QStringLiteral("正在检查 runner，请稍候"));
    return;
  }
  m_pendingRunArgs = arguments;
  if (m_visual && m_offlineRun) m_visual->setOfflineBusy(true);
  showStatus(QStringLiteral("正在检查 runner…"));
  m_versionProcess.start(m_runner, {"--version", "--json"});
  QTimer::singleShot(3000, &m_versionProcess, [this] {
    if (m_versionProcess.state() != QProcess::NotRunning) {
      m_pendingRunArgs.clear();
      if (m_visual) m_visual->setOfflineBusy(false);
      if (m_visual && !m_offlineRun) m_visual->setRunning(false);
      m_versionProcess.kill();
      m_log->appendPlainText(QStringLiteral("runner 版本检查超时或启动失败"));
    }
  });
}

/// @brief 校验准备状态后切换运行期，启动失败由进程信号统一回收 UI 状态。
void GameDevUi::startRun(const QStringList &arguments) {
  QString error;
  if (m_visual && !m_visual->validatePendingRun(&error)) {
    m_visual->cancelPreparation(true, error);
    showStatus(error);
    return;
  }
  m_offlineRun = arguments.value(0) == "--probe";
  if (m_visual && m_offlineRun) m_visual->setOfflineBusy(true);
  if (m_visual && !m_offlineRun) m_visual->setRunning(true);
  m_log->clear();
  m_diagnostics->clear();
  m_outputDecoder.clear();
  if (arguments.value(0) != "--probe") resetAttempts();
  m_stopRequested = false;
  m_runLock = std::make_unique<QEventLoopLocker>();
  m_process.start(m_runner, arguments);
  showStatus(QStringLiteral("正在运行"));
}

void GameDevUi::invalidateRunnerContract() {
  m_pendingRunArgs.clear();
  if (m_versionProcess.state() != QProcess::NotRunning) {
    m_versionProcess.kill();
    m_versionProcess.waitForFinished(1000);
  }
  if (m_contractProcess.state() != QProcess::NotRunning) {
    m_contractProcess.kill();
    m_contractProcess.waitForFinished(1000);
  }
  m_runnerCompatible = false;
  m_runnerIdentity.clear();
  m_apiContract = QJsonArray();
  m_apiContractIdentity.clear();
  m_apiContractRequested = false;
}

void GameDevUi::requestStop() {
  if (m_visual && m_visual->preparing()) {
    m_pendingRunArgs.clear();
    m_versionProcess.kill();
    m_visual->cancelPreparation();
    return;
  }
  if (m_process.state() == QProcess::NotRunning) return;
  if (m_stopRequested) {
    showStatus(QStringLiteral("已请求停止，等待清理完成"));
    return;
  }
  m_stopRequested = true;
  if (m_visual && !m_offlineRun) m_visual->setStopping();
  m_process.write(controlLine(Protocol::kCancel));
  showStatus(QStringLiteral("正在取消…"));
}

void GameDevUi::stopProbe() {
  m_probeTimeout->stop();
  m_probeIdle->stop();
  if (m_probe.state() != QProcess::NotRunning) {
    m_probe.write(controlLine(Protocol::kShutdown));
    m_probe.closeWriteChannel();
    if (!m_probe.waitForFinished(1000)) {
      m_probe.kill();
      m_probe.waitForFinished(1000);
    }
  }
  m_probeRequest.clear();
  m_probeDecoder.clear();
  m_probeIdentity.clear();
}

void GameDevUi::trial(bool detector) {
  if (m_visual && (m_visual->locked() || !m_visual->canInspectRunResult())) {
    showStatus(QStringLiteral("请等待设备运行或录制动作完成后再使用图片探针"));
    return;
  }
  if (!saveEditor() || m_activeCase.isEmpty() || m_session.currentImage().isEmpty() ||
      !m_probeRequest.isEmpty())
    return;
  QString text;
  if (!getMultiLineText(
          this, QStringLiteral("试跑参数 JSON"),
          detector ? QStringLiteral("例如 {\"conf\":0.25,\"iou\":0.45,\"classes\":[\"enemy\"]}")
                   : QStringLiteral("例如 {\"name\":\"button\",\"threshold\":0.9}"),
          detector ? "{}" : "{\"name\":\"\"}", &text))
    return;
  const auto args = QJsonDocument::fromJson(text.toUtf8());
  if (!args.isObject()) {
    AuiMessageBox::show(this, QStringLiteral("参数错误"), QStringLiteral("请输入 JSON 对象"));
    return;
  }
  const QString identity = m_runner + "|" + m_models + "|" + m_activeCase;
  if (m_probeIdentity != identity) stopProbe();
  m_probeIdentity = identity;
  m_probeContext =
      m_activeCase + "|" + m_session.currentImage() + "|" +
      fileContentHash(m_session.currentImage()) + "|" +
      QString::fromLatin1(diskVersion(QDir(m_activeCase).filePath("case.json")).digest.toHex());
  m_probeRequest = QJsonDocument(QJsonObject{{"type", Protocol::kProbe},
                                             {Protocol::kRequestId, QString::number(++m_probeId)},
                                             {"image", m_session.currentImage()},
                                             {"action", detector ? "detect" : "template"},
                                             {"args", args.object()}})
                       .toJson(QJsonDocument::Compact) +
                   '\n';
  m_probeIdle->stop();
  m_probeTimeout->start(30000);
  if (m_probe.state() == QProcess::NotRunning) {
    QStringList arguments{"--probe-session", m_activeCase};
    if (!m_models.isEmpty()) arguments << "--models-root" << m_models;
    m_probe.start(m_runner, arguments);
  } else {
    m_probe.write(m_probeRequest);
  }
}

QString GameDevUi::attemptKey(const QString &taskId, const QString &targetId,
                              const QString &attemptId) {
  return taskId + QChar(0x1f) + targetId + QChar(0x1f) + attemptId;
}

void GameDevUi::resetAttempts() {
  m_evidenceLoader->clear(true);
  m_attempts.clear();
  m_attemptOrder.clear();
  m_currentAttempt.clear();
  if (m_attemptFilter) {
    const QSignalBlocker blocker(m_attemptFilter);
    m_attemptFilter->clear();
  }
}

/// @brief 登记任务/目标/尝试复合身份；首个尝试同步两页，跟随仅推进当前目标。
QString GameDevUi::registerAttempt(const QJsonObject &event, const QJsonObject &detail) {
  const QString taskId = detail["taskId"].toString(event["taskId"].toString());
  const QString targetId = detail["targetId"].toString(event["targetId"].toString());
  const QString attemptId = detail["attemptId"].toString(event["attemptId"].toString());
  if (taskId.isEmpty() || attemptId.isEmpty()) return {};
  const QString key = attemptKey(taskId, targetId, attemptId);
  const bool firstSelection = m_currentAttempt.isEmpty();
  auto it = m_attempts.find(key);
  if (it == m_attempts.end()) {
    AttemptView view;
    view.taskId = taskId;
    view.targetId = targetId;
    view.attemptId = attemptId;
    view.round = detail["round"].toInt(event["round"].toInt(1));
    m_attempts.insert(key, view);
    m_attemptOrder << key;
    if (m_attemptFilter) {
      const QSignalBlocker blocker(m_attemptFilter);
      const QString target = targetId.isEmpty() ? QStringLiteral("单目标") : targetId;
      m_attemptFilter->addItem(
          QString("%1 · r%2 · %3").arg(target).arg(view.round).arg(attemptId.section('|', -1)),
          key);
      if (m_currentAttempt.isEmpty()) {
        m_currentAttempt = key;
        m_attemptFilter->setCurrentIndex(m_attemptFilter->count() - 1);
      }
    }
    it = m_attempts.find(key);
  }
  const QString directory =
      detail[Protocol::kResultDirectory].toString(event[Protocol::kResultDirectory].toString());
  if (!directory.isEmpty()) it->resultDirectory = directory;
  if (firstSelection ||
      (m_visual && m_visual->followLatestAttempts() && key != m_currentAttempt &&
       m_attempts[m_currentAttempt].targetId == targetId && m_attemptOrder.last() == key)) {
    selectAttempt(key);
  }
  return key;
}

bool GameDevUi::injectRunnerEvent(const QJsonObject &event) {
  handleRunnerEvent(event);
  return true;
}

QStringList GameDevUi::attemptKeys() const { return m_attempts.keys(); }

/// @brief 先保护在途录制，再同步下拉、步骤投影和证据，避免跨尝试串图。
bool GameDevUi::selectAttempt(const QString &key) {
  if (m_visual && !m_visual->canInspectRunResult()) {
    showStatus(QStringLiteral("请等待录制动作完成，再切换运行证据"));
    m_visual->selectAttemptKey(m_currentAttempt);
    if (m_attemptFilter) {
      const QSignalBlocker blocker(m_attemptFilter);
      m_attemptFilter->setCurrentIndex(m_attemptFilter->findData(m_currentAttempt));
    }
    return false;
  }
  if (!m_attempts.contains(key)) return false;
  m_currentAttempt = key;
  if (m_visual) m_visual->selectAttemptKey(key);
  if (m_visual) m_visual->selectRunAttempt(m_attempts[key].targetId, m_attempts[key].attemptId);
  if (m_attemptFilter) {
    const QSignalBlocker blocker(m_attemptFilter);
    const int index = m_attemptFilter->findData(key);
    if (index >= 0) m_attemptFilter->setCurrentIndex(index);
  }
  displayAttempt(key);
  return true;
}

QJsonObject GameDevUi::attemptObservation(const QString &key) const {
  const auto it = m_attempts.constFind(key);
  return it == m_attempts.constEnd() ? QJsonObject() : it->observation;
}

QImage GameDevUi::attemptImage(const QString &key) const {
  const auto it = m_attempts.constFind(key);
  return it == m_attempts.constEnd() ? QImage() : QImage(it->imagePath);
}

QString GameDevUi::attemptImagePath(const QString &key) const {
  const auto it = m_attempts.constFind(key);
  return it == m_attempts.constEnd() ? QString() : it->imagePath;
}

QString GameDevUi::attemptResultDirectory(const QString &key) const {
  const auto it = m_attempts.constFind(key);
  return it == m_attempts.constEnd() ? QString() : it->resultDirectory;
}

QStringList GameDevUi::previewLabels() const {
  QStringList labels;
  if (!m_preview || !m_preview->scene()) return labels;
  for (auto *item : m_preview->scene()->items())
    if (auto *text = qgraphicsitem_cast<QGraphicsSimpleTextItem *>(item)) labels << text->text();
  return labels;
}

void GameDevUi::drawObservation(const QJsonObject &result) {
  if (m_image.isNull()) return;
  const QString fallback = result.value("name").toString();
  for (const auto &value : result.value("items").toArray()) {
    const auto box = value.toObject();
    const QString name = box.value("cls").toString(fallback);
    const QString label = name.isEmpty()
                              ? QString::number(box.value("conf").toDouble(), 'f', 2)
                              : name + ' ' + QString::number(box.value("conf").toDouble(), 'f', 2);
    m_preview->box(
        QRectF(box["x"].toDouble(), box["y"].toDouble(), box["w"].toDouble(), box["h"].toDouble()),
        label, annotationColor(name));
  }
}

/// @brief 只叠加同尝试同帧观测；无截图或解码失败时撤销旧运行画面。
void GameDevUi::displayAttempt(const QString &key) {
  const auto found = m_attempts.constFind(key);
  if (found == m_attempts.constEnd()) return;
  if (m_visual) {
    m_visual->selectRunAttempt(found->targetId, found->attemptId);
    m_visual->selectAttemptKey(key);
  }
  const auto request = evidenceRequest(key);
  if (QFileInfo(request.path).isFile()) {
    // 先撤销上一选择的画面，再交给加载器；等待或命中缓存都不会显示其他尝试的证据。
    if (m_visual) m_visual->clearRunPreview(QStringLiteral("正在加载所选尝试证据…"));
    m_preview->setImage({});
    m_image = {};
    m_showingRunPreview = true;
    m_evidenceLoader->select(request);
    return;
  }
  m_evidenceLoader->clear();
  if (m_visual) m_visual->clearRunPreview(QStringLiteral("该设备/尝试暂无可用截图"));
  m_preview->setImage({});
  m_image = {};
  m_showingRunPreview = false;
  showStatus(QStringLiteral("运行预览暂无证据帧：%1").arg(key));
  if (!m_annotationImage.isNull()) {
    m_image = m_annotationImage;
    m_preview->setImage(m_image);
  }
}
/// @brief 当前选择的复合身份随帧和文件版本变化，避免复用同路径的旧证据。
EvidenceRequest GameDevUi::evidenceRequest(const QString &key) const {
  const auto found = m_attempts.constFind(key);
  if (found == m_attempts.constEnd()) return {};
  const QFileInfo file(found->imagePath);
  const auto modified = file.lastModified().toMSecsSinceEpoch();
  return {key + "|" + found->imagePath + "|" + QString::number(file.size()) + "|" +
              QString::number(modified) + "|" + QString::number(found->imageFrameId),
          found->imagePath, file.size(), modified};
}
/// @brief 加载器只交付当前选择；宿主再次核对文件身份，变化时重新请求最新版本。
void GameDevUi::evidenceLoaded(const EvidenceRequest &request, const EvidenceResult &result) {
  if (!m_attempts.contains(m_currentAttempt)) return;
  const auto current = evidenceRequest(m_currentAttempt);
  if (request.identity != current.identity) {
    displayAttempt(m_currentAttempt);
    return;
  }
  if (result.changed || result.image.isNull()) {
    const QString reason =
        result.changed ? QStringLiteral("证据文件在加载期间变化，请重新选择尝试") : result.error;
    if (m_visual) m_visual->clearRunPreview(reason);
    m_preview->setImage({});
    m_image = {};
    showStatus(reason);
    return;
  }
  applyAttemptImage(m_currentAttempt, result.image);
}
/// @brief 解码完成后仅叠加当前尝试同帧观测，图片缓存不持有所有历史尝试。
void GameDevUi::applyAttemptImage(const QString &key, const QImage &image) {
  if (key != m_currentAttempt || !m_attempts.contains(key)) return;
  const auto &view = m_attempts[key];
  m_image = image;
  m_showingRunPreview = true;
  m_preview->setImage(image);
  const bool sameFrame = view.observationFrameId < 0 || view.imageFrameId < 0 ||
                         view.observationFrameId == view.imageFrameId;
  if (sameFrame && !view.observation.isEmpty()) drawObservation(view.observation);
  if (m_visual)
    m_visual->showRunPreview(image, sameFrame ? view.observation : QJsonObject{},
                             QFileInfo(view.imagePath).lastModified().toString("HH:mm:ss"));
  showStatus(QStringLiteral("运行预览：%1").arg(key));
}
void GameDevUi::showObservation(const QJsonObject &result) {
  // 常驻试跑只针对当前标注样本，不沿用上一次运行截图。
  if (m_annotationImage.isNull()) return;
  m_image = m_annotationImage;
  m_showingRunPreview = false;
  m_preview->setImage(m_image);
  drawObservation(result);
}

void GameDevUi::consumeProbe() {
  if (!m_probeDecoder.append(m_probe.readAllStandardOutput(), 128 * 1024)) {
    stopProbe();
    return;
  }
  QJsonObject event;
  while (m_probeDecoder.next(&event)) {
    if (event.value("type") == Protocol::kProbeReady) m_probe.write(m_probeRequest);
    if (event.value("type") != Protocol::kProbeResult) continue;
    if (event[Protocol::kRequestId].toString() != QString::number(m_probeId)) continue;
    const QString current =
        m_activeCase + "|" + m_session.currentImage() + "|" +
        fileContentHash(m_session.currentImage()) + "|" +
        QString::fromLatin1(diskVersion(QDir(m_activeCase).filePath("case.json")).digest.toHex());
    m_probeRequest.clear();
    m_probeTimeout->stop();
    m_probeIdle->start(60000);
    if (current != m_probeContext) {
      showStatus(QStringLiteral("图片或用例已变化，忽略旧探针结果"));
      continue;
    }
    showObservation(event.value("result").toObject());
    m_log->appendPlainText(QString::fromUtf8(QJsonDocument(event).toJson(QJsonDocument::Compact)));
  }
}

/// @brief 按尝试身份归档事件，再更新当前选择的投影；后台目标不能覆盖当前证据。
void GameDevUi::handleRunnerEvent(const QJsonObject &event) {
  // 离线结果拥有独立消息和报告入口，不投影到设备步骤、历史尝试或录制画面。
  if (m_offlineRun) {
    const auto detail = event["type"] == Protocol::kWorker ? event["event"].toObject() : event;
    if (detail["type"] == Protocol::kLog)
      m_log->appendPlainText(detail["text"].toString());
    else
      m_log->appendPlainText(
          QString::fromUtf8(QJsonDocument(detail).toJson(QJsonDocument::Compact)));
    if (event["type"] == Protocol::kSummary)
      m_resultRoot = event[Protocol::kResultDirectory].toString();
    return;
  }
  if (m_visual && !m_offlineRun) m_visual->handleEvent(event);
  const QString type = event["type"].toString();
  if (type == "runState") {
    const QString state = event["state"].toString();
    if (state == "preparing")
      showStatus(QStringLiteral("准备运行…"));
    else if (state == "running")
      showStatus(QStringLiteral("正在运行"));
    else if (state == "cancelling")
      showStatus(QStringLiteral("正在取消…"));
    else if (state == "releasing")
      showStatus(QStringLiteral("正在释放资源…"));
    else if (state == "finished")
      showStatus(QStringLiteral("执行结束"));
    return;
  }
  if (type == Protocol::kWorkerStarted) {
    registerAttempt(event, event);
    return;
  }
  if (type == Protocol::kWorker) {
    const auto detail = event["event"].toObject();
    if (detail["type"] == Protocol::kLog) {
      m_log->appendPlainText(detail["text"].toString());
      return;
    }
    const QString key = registerAttempt(event, detail);
    if (key.isEmpty()) return;
    if (detail["type"] == Protocol::kObservation) {
      auto view = m_attempts.find(key);
      const auto result = detail["result"].toObject();
      view->observation = result;
      view->observationFrameId = result["frameId"].toInt(-1);
      if (key == m_currentAttempt) displayAttempt(key);
    } else if (detail["type"] == Protocol::kArtifact) {
      auto view = m_attempts.find(key);
      if (view->resultDirectory.isEmpty()) return;
      const QString path = QDir(view->resultDirectory).filePath(detail["path"].toString());
      if (!QFileInfo(path).isFile()) return;
      view->imagePath = path;
      view->imageFrameId = detail["frameId"].toInt(-1);
      if (key == m_currentAttempt) displayAttempt(key);
    }
    return;
  }
  if (type == Protocol::kAttempt) {
    registerAttempt(event, event);
    for (const auto &field : {"failure", "cleanupFailure"}) {
      const auto failure = event.value(field).toObject();
      if (failure.isEmpty()) continue;
      const QString file = failure.value("file").toString();
      const int line = failure.value("line").toInt();
      const QString original = file.isEmpty() ? QString() : QDir(m_package).absoluteFilePath(file);
      const QString snapshot = failure.value("snapshotFile").toString();
      // 默认打开实际执行的固定副本；有副本时单独提供原始源码入口。
      const QString target = QFileInfo::exists(snapshot) ? snapshot : original;
      const QString position = target + ":" + QString::number(line);
      auto *item = new QTreeWidgetItem(m_diagnostics, {failure.value("phase").toString() + ": " +
                                                           failure.value("message").toString(),
                                                       position});
      item->setData(0, Qt::UserRole, target);
      item->setData(1, Qt::UserRole, line);
      if (!target.isEmpty() && !original.isEmpty() && target != original) {
        auto *source = new QTreeWidgetItem(
            item, {QStringLiteral("原始源码"), original + ":" + QString::number(line)});
        source->setData(0, Qt::UserRole, original);
        source->setData(1, Qt::UserRole, line);
        source->setData(2, Qt::UserRole, failure["sourceSha256"]);
      }
    }
    m_log->appendPlainText(event["caseId"].toString() + ": " + event["status"].toString() + " " +
                           event["failure"].toObject()["message"].toString());
    return;
  }
  if (type == Protocol::kSummary) {
    m_resultRoot = event[Protocol::kResultDirectory].toString();
    m_log->appendPlainText(QStringLiteral("报告：") + m_resultRoot);
  } else if (type == Protocol::kError) {
    m_log->appendPlainText(event["message"].toString());
  } else if (type == "selection.empty" || type == "selection.warning") {
    m_log->appendPlainText(type + ": " +
                           QString::fromUtf8(QJsonDocument(event).toJson(QJsonDocument::Compact)));
  }
}

void GameDevUi::consumeOutput() {
  if (!m_outputDecoder.append(m_process.readAllStandardOutput(), 1024 * 1024)) {
    m_process.write(controlLine(Protocol::kCancel));
    return;
  }
  QJsonObject event;
  while (m_outputDecoder.next(&event)) handleRunnerEvent(event);
}

void GameDevUi::saveSelection(bool asTemplate) {
  if (!resolveUnsaved()) return;
  const QString name = AuiInputDialog::getText(
      this, QStringLiteral("资产名称"), QStringLiteral("字母、数字、下划线"), QString(), true);
  if (name.isEmpty()) return;
  QString error;
  if (!saveRegion(name, m_preview->selection(), asTemplate, &error))
    AuiMessageBox::show(this, QStringLiteral("资产保存失败"), error);
}

bool GameDevUi::saveRegion(const QString &name, const QRect &rect, bool asTemplate, QString *error,
                           const QImage &sourceImage) {
  const QImage &image = sourceImage.isNull() ? m_image : sourceImage;
  auto fail = [&](const QString &reason) {
    if (error) *error = reason;
    return false;
  };
  if (m_visual && m_visual->locked()) return fail(QStringLiteral("准备或运行期间不能修改资产"));
  if (rect.isEmpty() || image.isNull() || !image.rect().contains(rect) || m_activeCase.isEmpty() ||
      name.isEmpty() || name.size() > 64 || !std::all_of(name.begin(), name.end(), [](QChar value) {
        return value.isLetterOrNumber() || value == '_' || value == '-';
      }))
    return fail(QStringLiteral("请先选择当前用例、载入原图并选择有效区域与资产名称"));
  const QString configPath = QDir(m_activeCase).filePath("case.json");
  if (configPath == m_file && !saveEditor())
    return fail(QStringLiteral("保存冲突未解决，无法写入用例资产"));
  QJsonObject config;
  if (!readVersionedJson(configPath, &config, error)) return false;
  const QString profile = config["profile"].toString();
  auto profiles = config["profiles"].toObject();
  auto selected = profile.isEmpty() ? config : profiles[profile].toObject();
  if (!profile.isEmpty() &&
      (!profiles[profile].isObject() || selected["w"].toInt() != image.width() ||
       selected["h"].toInt() != image.height()))
    return fail(QStringLiteral("当前图片尺寸与选定 profile 不一致"));
  // profile 首次覆盖整节时继承有效内容，避免新增一项就丢掉已有模板或 ROI。
  for (const auto &key : {"templates", "rois"})
    if (!selected.contains(key)) selected[key] = config.value(key);
  if (asTemplate) {
    QByteArray pixels;
    QBuffer buffer(&pixels);
    buffer.open(QIODevice::WriteOnly);
    if (!image.copy(rect).save(&buffer, "PNG")) return fail(QStringLiteral("无法编码模板"));
    const QString hash = QString::fromLatin1(
        QCryptographicHash::hash(pixels, QCryptographicHash::Sha256).toHex().left(16));
    const QString profileHash = QString::fromLatin1(
        QCryptographicHash::hash(profile.toUtf8(), QCryptographicHash::Sha256).toHex().left(12));
    const QString relative = "assets/tpl/" + profileHash + "-" + name + "-" + hash + ".png";
    QDir().mkpath(QDir(m_activeCase).filePath("assets/tpl"));
    if (!saveBytes(QDir(m_activeCase).filePath(relative), pixels))
      return fail(QStringLiteral("无法保存模板"));
    auto templates = selected["templates"].toObject();
    templates[name] = QJsonObject{{"path", relative}, {"threshold", 0.9}};
    selected["templates"] = templates;
  } else {
    auto rois = selected["rois"].toObject();
    rois[name] =
        QJsonObject{{"x", rect.x()}, {"y", rect.y()}, {"w", rect.width()}, {"h", rect.height()}};
    selected["rois"] = rois;
  }
  if (profile.isEmpty())
    config = selected;
  else {
    profiles[profile] = selected;
    config["profiles"] = profiles;
  }
  config["calibration"] =
      QJsonObject{{"width", image.width()},
                  {"height", image.height()},
                  {"source", sourceImage.isNull() ? QFileInfo(m_session.currentImage()).fileName()
                                                  : QStringLiteral("device-preview")}};
  if (!saveVersionedJson(configPath, config, error)) {
    if (error && error->isEmpty()) *error = QStringLiteral("无法保存 case.json");
    return false;
  }
  stopProbe();
  if (m_file == configPath) openFile(configPath);
  return true;
}

/// @brief 后台任务结果（扫描/校验产物 + 错误），跨线程以值返回。
struct DatasetScanResult {
  bool ok = false;
  QString error;
  DatasetSnapshot data;
};

struct DraftRestoreResult {
  bool ok = false;
  QString error;
  DraftSnapshotData data;
};

bool GameDevUi::addAnnotation(const QRect &rectangle, const QString &category) {
  if (m_showingRunPreview) {
    showStatus(QStringLiteral("正在查看运行预览，请先切换回标注样本"));
    return false;
  }
  if (m_image.isNull() || m_session.currentImage().isEmpty() || category.isEmpty() ||
      rectangle.isEmpty() || !m_image.rect().contains(rectangle))
    return false;
  m_session.appendBox(rectangle, category);
  m_preview->box(rectangle);
  annotationChanged();
  return true;
}

void GameDevUi::annotationChanged() {
  if (m_session.currentImage().isEmpty()) return;
  if (!m_session.hasCurrentHash())
    m_session.setCurrentHash(fileContentHash(m_session.currentImage()));
  m_session.markChanged(m_image.size());
  m_draftTimer->start(500);
  showStatus(QStringLiteral("标注尚未导出，恢复草稿自动保存中"));
}

QString GameDevUi::annotationDraftPath() const { return m_draft->path(); }

bool GameDevUi::saveAnnotationDraft(QString *error) {
  m_draftTimer->stop();
  if (!m_session.hasUnsaved()) return m_draft->discard();
  m_session.flushCurrent();
  QJsonObject snapshot;
  if (!m_session.draftSnapshot(&snapshot, error)) return false;
  return m_draft->save(snapshot, error);
}

bool GameDevUi::discardAnnotationDraft() {
  if (!m_draft->discard()) return false;
  m_draftTimer->stop();
  const QString current = m_session.currentImage();
  const bool restoreCurrent = m_session.isDirty(current);
  m_session.revertDirty();
  if (restoreCurrent) {
    m_session.clearCurrent();
    showAnnotationImage(current);
  }
  return true;
}

bool GameDevUi::resolveAnnotations() {
  if (!hasUnsavedAnnotations()) return true;
  const auto answer = AuiMessageBox::question3(
      this, QStringLiteral("标注未导出"),
      QStringLiteral("保存恢复草稿并继续？草稿不会写入原数据集；正式标注请先导出。"),
      QStringLiteral("保留恢复草稿"), QStringLiteral("放弃标注"));
  if (answer == AuiMessageBox::Choice::kCancel) return false;
  QString error;
  const bool saved = answer == AuiMessageBox::Choice::kSecond ? discardAnnotationDraft()
                                                              : saveAnnotationDraft(&error);
  if (!saved)
    AuiMessageBox::show(this, QStringLiteral("草稿处理失败"),
                        error.isEmpty() ? QStringLiteral("无法移除恢复草稿") : error);
  return saved;
}

void GameDevUi::resetAnnotationContext() {
  m_draftTimer->stop();
  // 已保留的旧上下文草稿继续留在恢复目录，新上下文分配独立文件。
  m_draft = std::make_shared<AnnotationDraft>();
  m_session.clearDirty();
}

bool GameDevUi::restoreAnnotationDraft(const QString &path, QString *error) {
  DraftSnapshotData data;
  if (!validateDraftSnapshot(path, &data, error)) return false;
  return applyDraftRestore(std::move(data), error);
}

void GameDevUi::restoreDraft(const QString &path) {
  if (m_draftRestoring) return;
  m_draftRestoring = true;
  showStatus(QStringLiteral("正在后台校验标注草稿…"));
  auto *watcher = new QFutureWatcher<DraftRestoreResult>(this);
  connect(watcher, &QFutureWatcher<DraftRestoreResult>::finished, this, [this, watcher] {
    watcher->deleteLater();
    m_draftRestoring = false;
    auto result = watcher->result();
    if (!result.ok) {
      showStatus(QStringLiteral("标注草稿校验失败"));
      if (!result.error.isEmpty())
        AuiMessageBox::show(this, QStringLiteral("恢复失败"), result.error);
      return;
    }
    QString error;
    if (!applyDraftRestore(std::move(result.data), &error) && !error.isEmpty())
      AuiMessageBox::show(this, QStringLiteral("恢复失败"), error);
  });
  watcher->setFuture(QtConcurrent::run([path] {
    DraftRestoreResult result;
    result.ok = validateDraftSnapshot(path, &result.data, &result.error);
    return result;
  }));
}

bool GameDevUi::applyDraftRestore(DraftSnapshotData data, QString *error) {
  if (!resolveAnnotations()) {
    if (error) error->clear();
    return false;
  }
  if (data.dataset.root.isEmpty()) {
    resetAnnotationContext();
    m_session.reset();
  } else {
    applyDataset(std::move(data.dataset));
  }
  m_session.setClasses(data.snapshot.value("classes").toArray());
  m_session.applyRestored(std::move(data.annotations), std::move(data.baselines),
                          std::move(data.hashes), std::move(data.sizes));
  m_draft = std::move(data.draft);
  // 避免图像切换把原导入标签重新写回刚恢复的修改。
  m_session.clearCurrent();
  return showAnnotationImage(data.current);
}

bool GameDevUi::openDataset(const QString &root, QString *error) {
  DatasetSnapshot snapshot;
  if (!scanDataset(root, &snapshot, error)) return false;
  if (!resolveAnnotations()) {
    if (error) error->clear();
    return false;
  }
  applyDataset(std::move(snapshot));
  return true;
}

void GameDevUi::importDataset(const QString &root) {
  if (m_datasetScanning) return;
  m_datasetScanning = true;
  showStatus(QStringLiteral("正在后台校验数据集…"));
  auto *watcher = new QFutureWatcher<DatasetScanResult>(this);
  connect(watcher, &QFutureWatcher<DatasetScanResult>::finished, this, [this, watcher] {
    watcher->deleteLater();
    m_datasetScanning = false;
    auto result = watcher->result();
    if (!result.ok) {
      showStatus(QStringLiteral("数据集校验失败"));
      if (!result.error.isEmpty())
        AuiMessageBox::show(this, QStringLiteral("数据集错误"), result.error);
      return;
    }
    // 主线程确认未导出标注后再整体切换，后台线程只做校验。
    if (!resolveAnnotations()) {
      showStatus(QStringLiteral("已取消数据集导入"));
      return;
    }
    applyDataset(std::move(result.data));
  });
  watcher->setFuture(QtConcurrent::run([root] {
    DatasetScanResult result;
    result.ok = scanDataset(root, &result.data, &result.error);
    return result;
  }));
}

void GameDevUi::applyDataset(DatasetSnapshot snapshot) {
  resetAnnotationContext();
  m_session.setDataset(std::move(snapshot.root), std::move(snapshot.images),
                       std::move(snapshot.classes));
  m_session.setAnnotations(std::move(snapshot.annotations));
  m_session.clearCurrent();
  selectSample(0);
}

void GameDevUi::selectSample(int index) {
  const QString path = m_session.sampleAt(index);
  if (!path.isEmpty()) showAnnotationImage(path);
}

bool GameDevUi::showAnnotationImage(const QString &path) {
  QImage image(path);
  if (image.isNull()) {
    m_log->appendPlainText("Cannot decode sample: " + path);
    return false;
  }
  // 导航时暂存尚未导出的修改；只有显式导出才写数据集文件。
  m_session.openImage(path);
  m_annotationImage = image;
  m_showingRunPreview = false;
  m_image = image;
  m_preview->setImage(image);
  QJsonArray boxes;
  for (const auto &value : m_session.annotationsFor(path)) {
    auto box = value.toObject();
    AnnotationSession::toPixelBox(&box, image.size());
    boxes.append(box);
    m_preview->box(
        QRectF(box["x"].toDouble(), box["y"].toDouble(), box["w"].toDouble(), box["h"].toDouble()));
  }
  m_session.setBoxes(std::move(boxes));
  showStatus(QString("%1 / %2: %3")
                 .arg(m_session.currentIndex() + 1)
                 .arg(m_session.images().size())
                 .arg(path));
  return true;
}
void GameDevUi::exportSample() {
  if (m_image.isNull()) return;
  const QString directory = QFileDialog::getExistingDirectory(this, QStringLiteral("数据集目录"));
  if (directory.isEmpty()) return;
  const QString split = AuiInputDialog::getItem(this, QStringLiteral("数据划分"),
                                                QStringLiteral("请按采集场次划分，避免相邻帧泄漏"),
                                                {"train", "val", "test"}, 0, nullptr, true);
  if (split.isEmpty()) return;
  QString error;
  if (!exportAnnotations(directory, split, &error))
    AuiMessageBox::show(this, QStringLiteral("导出失败"), error);
}

bool GameDevUi::exportAnnotations(const QString &directory, const QString &split, QString *error) {
  const auto fail = [error](const QString &message) {
    if (error) *error = message;
    return false;
  };
  if (m_image.isNull() || directory.isEmpty() ||
      !QStringList{"train", "val", "test"}.contains(split))
    return fail("Choose an image, output directory and explicit split");
  QJsonArray classes = m_session.classes();
  const QString classPath = QDir(directory).filePath("classes.json");
  if (QFileInfo::exists(classPath)) {
    QJsonDocument document;
    QString readError;
    if (!readJsonDocument(classPath, 1024 * 1024, &document, &readError)) return fail(readError);
    if (!document.isArray()) return fail("Invalid classes.json");
    classes = document.array();
  }
  if (classes.isEmpty() && m_session.boxes().isEmpty()) {
    return fail(QStringLiteral("请先导入类别映射或在目标数据集建立 classes.json"));
  }
  const auto canonical = m_image.convertToFormat(QImage::Format_RGBA8888);
  const QByteArray pixels(reinterpret_cast<const char *>(canonical.constBits()),
                          canonical.sizeInBytes());
  const QString id =
      QString::fromLatin1(QCryptographicHash::hash(pixels, QCryptographicHash::Sha256).toHex());
  for (const auto &other : {"train", "val", "test"})
    if (split != other &&
        QFileInfo(QDir(directory).filePath("images/" + QString(other) + "/" + id + ".png"))
            .exists()) {
      return fail(QStringLiteral("相同图像已在其他划分中"));
    }
  QByteArray labels;
  for (const auto &value : m_session.boxes()) {
    const auto box = value.toObject();
    const QString name = box["class"].toString();
    int category = -1;
    for (int index = 0; index < classes.size(); ++index)
      if (classes[index] == name) category = index;
    if (category < 0) {
      category = int(classes.size());
      classes.append(name);
    }
    labels +=
        QString("%1 %2 %3 %4 %5\n")
            .arg(category)
            .arg((box["x"].toDouble() + box["w"].toDouble() / 2) / m_image.width(), 0, 'f', 8)
            .arg((box["y"].toDouble() + box["h"].toDouble() / 2) / m_image.height(), 0, 'f', 8)
            .arg(box["w"].toDouble() / m_image.width(), 0, 'f', 8)
            .arg(box["h"].toDouble() / m_image.height(), 0, 'f', 8)
            .toUtf8();
  }
  QDir().mkpath(QDir(directory).filePath("images/" + split));
  QDir().mkpath(QDir(directory).filePath("labels/" + split));
  QString yamlRoot = QDir(directory).absolutePath();
  yamlRoot.replace("'", "''");
  const QByteArray yaml = "path: '" + yamlRoot.toUtf8() +
                          "'\ntrain: images/train\nval: images/val\ntest: images/test\nnames: " +
                          QJsonDocument(classes).toJson(QJsonDocument::Compact) + '\n';
  const bool ok =
      m_image.save(QDir(directory).filePath("images/" + split + "/" + id + ".png")) &&
      saveBytes(QDir(directory).filePath("labels/" + split + "/" + id + ".txt"), labels) &&
      saveBytes(QDir(directory).filePath("classes.json"), QJsonDocument(classes).toJson()) &&
      saveBytes(QDir(directory).filePath("data.yaml"), yaml);
  if (!ok) return fail(QStringLiteral("导出失败，未清除标注修改状态"));
  m_session.dropDirty(m_session.currentImage());
  QString draftError;
  if (!saveAnnotationDraft(&draftError)) m_log->appendPlainText(draftError);
  showStatus(QStringLiteral("样本已导出，请继续保持按采集场次划分"));
  return true;
}

void GameDevUi::closeEvent(QCloseEvent *event) {
  // 与代码生成窗口一致：关闭前统一确认，防止误点关闭按钮直接退出
  if (!AuiMessageBox::confirm(this, QStringLiteral("关闭确认"),
                              QStringLiteral("您是否要关闭游戏测试工作区？"))) {
    event->ignore();
    return;
  }
  if (!resolveUnsaved()) {
    event->ignore();
    return;
  }
  if (m_process.state() != QProcess::NotRunning) {
    requestStop();
    event->ignore();
    return;
  }
  if (!resolveAnnotations()) {
    event->ignore();
    return;
  }
  stopProbe();
  saveState();
  QMainWindow::closeEvent(event);
}
}  // namespace GameTest

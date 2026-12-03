#include "game_dev_ui.h"

#include <QCheckBox>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QImageReader>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <QSet>
#include <QSettings>
#include <QSplitter>
#include <QStandardPaths>
#include <QTextBlock>
#include <QTextCursor>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <cmath>

#include "annotation_draft.h"
#include "game_automation/runner/protocol_keys.h"
#include "game_settings_keys.h"
#include "image_annotator.h"
#include "src/util/common/code_constants.h"
#include "src/util/ui/aui_window.h"
#include "src/util/ui/code/code_editor.h"
#include "src/util/ui/component/aui_menu.h"
#include "src/util/ui/component/aui_message_box.h"
#include "src/util/ui/component/aui_splitter.h"
#include "src/util/ui/component/aui_style.h"
#include "src/util/ui/component/aui_tool_button.h"
#include "src/util/ui/highlighter/light_ac.h"
#include "src/util/ui/highlighter/light_json.h"
#include "src/util/ui/setting_store.h"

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

GameDevUi::GameDevUi(QWidget *parent) : QMainWindow(parent) {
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
  m_splitter = new AuiSplitter(Qt::Horizontal, this);
  m_tree = new QTreeWidget(m_splitter);
  m_tree->setHeaderLabel(QStringLiteral("游戏 / 用例文件"));
  m_editor = new CodeEditor(m_splitter);
  auto *right = new AuiSplitter(Qt::Vertical, m_splitter);
  m_preview = new ImageAnnotator(right);
  m_log = new QPlainTextEdit(right);
  m_log->setReadOnly(true);
  m_log->setMaximumBlockCount(2000);
  m_diagnostics = new QTreeWidget(right);
  m_diagnostics->setObjectName(CodeConstants::ObjectNames::kGameDiagnostics);
  m_diagnostics->setHeaderLabels({QStringLiteral("阶段 / 问题"), QString::fromUtf8(CodeConstants::UiText::kPosition)});
  connect(m_diagnostics, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item, int) {
    const QString path = item->data(0, Qt::UserRole).toString();
    if (!QFileInfo::exists(path)) return;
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
            const auto path =
                QFileDialog::getOpenFileName(this, QStringLiteral("game_runner.exe"), {}, "*.exe");
            if (!path.isEmpty()) m_runner = path;
          });
  connect(workspaceMenu->addAction(QStringLiteral("模型目录"), "folder"), &QAction::triggered,
          this, [this] {
            const auto path = QFileDialog::getExistingDirectory(this, QStringLiteral("模型根目录"));
            if (!path.isEmpty()) m_models = path;
          });
  connect(workspaceMenu->addAction(QStringLiteral("打开报告目录"), "notebook"),
          &QAction::triggered, this, [this] {
            if (!m_resultRoot.isEmpty())
              QDesktopServices::openUrl(QUrl::fromLocalFile(m_resultRoot));
          });
  auto *menuBtn = new AuiToolButton;
  menuBtn->setText(QStringLiteral("工作区"));
  menuBtn->setPopupMode(QToolButton::InstantPopup);
  AuiStyle::applyMenuButtonStyle(menuBtn);
  menuBtn->setMenu(workspaceMenu);
  AuiStyle::applyMenuStyle(workspaceMenu);
  if (auto *titleLayout = qobject_cast<QHBoxLayout *>(m_titleBar->layout()))
    titleLayout->insertWidget(tb.contentInsertIndex, menuBtn);

  // ── 内容容器：工具栏作普通控件入布局（QMainWindow 停靠区会被 applyWindowFrame
  //    的 centralWidget 覆盖，不再使用 addToolBar/menuBar/statusBar）──
  auto *content = new QWidget;
  auto *contentLayout = new QVBoxLayout(content);
  contentLayout->setContentsMargins(0, 0, 0, 0);
  contentLayout->setSpacing(0);
  auto *tools = new QToolBar(QStringLiteral("用例"), content);
  tools->setMovable(false);
  tools->setFloatable(false);
  contentLayout->addWidget(tools);
  auto *assets = new QToolBar(QStringLiteral("资产"), content);
  assets->setMovable(false);
  assets->setFloatable(false);
  contentLayout->addWidget(assets);
  contentLayout->addWidget(m_splitter, 1);
  // 项目统一状态栏：状态文字 + 尺寸抓手
  m_statusLabel = new QLabel;
  m_statusLabel->setContentsMargins(4, 0, 4, 0);
  contentLayout->addWidget(AuiWindow::createStatusBar(content, m_statusLabel));
  AuiWindow::applyWindowFrame(this, m_titleBar, content);
  // 边框拉伸/命中测试由 setupFramelessWindow 统一安装

  tools->addAction(QStringLiteral("新建包"), this, &GameDevUi::createPackage);
  tools->addAction(QStringLiteral("打开包"), this, [this] {
    const auto directory =
        QFileDialog::getExistingDirectory(this, QStringLiteral("打开用例包或套件"));
    if (!directory.isEmpty()) openPackage(directory);
  });
  auto *save = tools->addAction(QString::fromUtf8(CodeConstants::UiText::kSave), this, [this] { saveEditor(); });
  save->setShortcut(QKeySequence::Save);
  tools->addAction(QStringLiteral("运行用例"), this, [this] { run(false); });
  tools->addAction(QStringLiteral("停止"), this, [this] {
    if (m_process.state() != QProcess::NotRunning)
      m_process.write(controlLine(Protocol::kCancel));
  });
  m_allowInput = new QCheckBox(QStringLiteral("允许真实输入"), this);
  tools->addWidget(m_allowInput);
  assets->addAction(QStringLiteral("载入截图"), this, [this] {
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
    m_datasetRoot.clear();
    m_datasetImages.clear();
    m_datasetClasses = {};
    m_annotations.clear();
    m_imagePath.clear();
    m_boxes = {};
    showAnnotationImage(path);
  });
  assets->addAction(QStringLiteral("保存 ROI"), this, [this] { saveSelection(false); });
  assets->addAction(QStringLiteral("提取模板"), this, [this] { saveSelection(true); });
  assets->addAction(QStringLiteral("离线用例"), this, [this] { run(true); });
  assets->addAction(QStringLiteral("试匹配模板"), this, [this] { trial(false); });
  assets->addAction(QStringLiteral("试跑模型"), this, [this] { trial(true); });
  assets->addAction(QStringLiteral("添加目标框"), this, [this] {
    const QRect rect = m_preview->selection();
    if (rect.isEmpty()) return;
    const QString label =
        QInputDialog::getText(this, QStringLiteral("目标类别"), QStringLiteral("类别名"));
    if (label.isEmpty()) return;
    addAnnotation(rect, label);
  });
  assets->addAction(QStringLiteral("导入 YOLO 数据集"), this, [this] {
    const auto root = QFileDialog::getExistingDirectory(this, QStringLiteral("YOLO 数据集"));
    if (root.isEmpty()) return;
    QString error;
    if (!openDataset(root, &error) && !error.isEmpty())
      AuiMessageBox::show(this, QStringLiteral("数据集错误"), error);
  });
  auto *previous = assets->addAction(QStringLiteral("上一张"), this,
                                     [this] { selectSample(m_sampleIndex - 1); });
  previous->setShortcut(QKeySequence("Alt+Left"));
  auto *next = assets->addAction(QStringLiteral("下一张"), this,
                                 [this] { selectSample(m_sampleIndex + 1); });
  next->setShortcut(QKeySequence("Alt+Right"));
  assets->addAction(QStringLiteral("撤销目标框"), this, [this] {
    if (m_boxes.isEmpty()) return;
    m_boxes.removeLast();
    annotationChanged();
    m_preview->setImage(m_image);
    for (const auto &value : m_boxes) {
      const auto box = value.toObject();
      m_preview->box(QRectF(box["x"].toDouble(), box["y"].toDouble(), box["w"].toDouble(),
                            box["h"].toDouble()));
    }
  });
  assets->addAction(QStringLiteral("导出 YOLO 样本"), this, &GameDevUi::exportSample);
  assets->addAction(QStringLiteral("恢复标注草稿"), this, [this] {
    const auto candidates = AnnotationDraft::available();
    if (candidates.isEmpty()) {
      AuiMessageBox::show(this, QStringLiteral("标注草稿"), QStringLiteral("没有可恢复草稿"));
      return;
    }
    const auto path =
        QInputDialog::getItem(this, QStringLiteral("恢复标注草稿"),
                              QStringLiteral("选择上次保存的草稿"), candidates, 0, false);
    if (path.isEmpty()) return;
    QString error;
    if (!restoreAnnotationDraft(path, &error) && !error.isEmpty())
      AuiMessageBox::show(this, QStringLiteral("恢复失败"), error);
  });
  connect(m_tree, &QTreeWidget::itemDoubleClicked, this,
          [this](QTreeWidgetItem *item, int) { openFile(item->data(0, Qt::UserRole).toString()); });
  connect(&m_process, &QProcess::readyReadStandardOutput, this, &GameDevUi::consumeOutput);
  connect(&m_process, &QProcess::readyReadStandardError, this, [this] {
    m_log->appendPlainText(QString::fromUtf8(m_process.readAllStandardError()).left(8192));
  });
  connect(&m_process, &QProcess::errorOccurred, this, [this] {
    if (m_process.state() == QProcess::NotRunning) m_runLock.reset();
    m_log->appendPlainText(m_process.errorString());
  });
  connect(&m_process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) {
    consumeOutput();
    m_runLock.reset();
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
  const QString recent = state.value(SettingsKeys::kRecent).toString();
  if (QDir(recent).exists() && !recent.isEmpty()) openPackage(recent);
  QTimer::singleShot(0, this, [this] {
    const auto candidates = AnnotationDraft::available();
    if (hasUnsavedAnnotations() || candidates.isEmpty()) return;
    if (!AuiMessageBox::confirm(this, QStringLiteral("发现标注草稿"),
                                QStringLiteral("恢复上次未导出的标注？也可以稍后从工具栏恢复。")))
      return;
    QString error;
    if (!restoreAnnotationDraft(candidates.first(), &error) && !error.isEmpty())
      AuiMessageBox::show(this, QStringLiteral("恢复失败"), error);
  });
}

GameDevUi::~GameDevUi() {
  if (hasUnsavedAnnotations()) saveAnnotationDraft();
  stopProbe();
  if (m_process.state() != QProcess::NotRunning) {
    m_process.write(controlLine(Protocol::kCancel));
    m_process.waitForFinished(5000);
  }
  saveState();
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
  // 工具栏底色与窗口一致、去掉原生边框；分隔线用主题边框色。
  // 子按钮的 hover/文字色由 qApp 级 QToolButton 规则 + Fusion 调色板管理
  const QString barQss = QStringLiteral(
                             "QToolBar { background: %1; border: none; spacing: 2px; padding: 2px 4px; }"
                             "QToolBar::separator { background: %2; width: 1px; margin: 3px 4px; }")
                             .arg(AuiStyle::background().name(), AuiStyle::borderColor().name());
  for (QToolBar *bar : findChildren<QToolBar *>()) bar->setStyleSheet(barQss);
  // 日志面板与主窗口输出面板同款（背景/文字/边框统一由 AuiStyle 管理）
  m_log->setStyleSheet(AuiStyle::logPanelStyleSheet());
}

bool GameDevUi::resolveUnsaved() {
  if (m_file.isEmpty() || !m_editor->document()->isModified()) return true;
  const auto answer = AuiMessageBox::question3(this, QStringLiteral("未保存"),
                                               QStringLiteral("保存当前文件的修改？"),
                                               QString::fromUtf8(CodeConstants::UiText::kSave), QStringLiteral("放弃"));
  if (answer == AuiMessageBox::Choice::kCancel) return false;
  return answer == AuiMessageBox::Choice::kSecond || saveEditor();
}

bool GameDevUi::saveEditor() {
  if (m_file.isEmpty()) return true;
  if (!saveBytes(m_file, m_editor->toPlainText().toUtf8())) {
    AuiMessageBox::show(this, QString::fromUtf8(CodeConstants::UiText::kSaveFailed), m_file);
    return false;
  }
  m_editor->document()->setModified(false);
  return true;
}

void GameDevUi::openFile(const QString &path) {
  if (path.isEmpty() || !resolveUnsaved()) return;
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return;
  m_file = path;
  m_editor->setPlainText(QString::fromUtf8(file.readAll()));
  m_editor->setSyntaxHighlighter(
      path.endsWith(".ac")
          ? static_cast<QSyntaxHighlighter *>(new LightAc(m_editor->document()))
          : static_cast<QSyntaxHighlighter *>(new LightJson(m_editor->document())));
  m_editor->document()->setModified(false);
  showStatus(path);
}

void GameDevUi::openPackage(const QString &path) {
  if (!resolveUnsaved()) return;
  stopProbe();
  m_package = QDir(path).absolutePath();
  m_tree->clear();
  m_file.clear();
  m_editor->clear();
  m_editor->document()->setModified(false);
  QDirIterator entries(m_package, {"*.ac", "*.json"}, QDir::Files, QDirIterator::Subdirectories);
  while (entries.hasNext()) {
    const auto file = entries.next();
    auto *item = new QTreeWidgetItem(m_tree, {QDir(m_package).relativeFilePath(file)});
    item->setData(0, Qt::UserRole, file);
  }
  if (QFileInfo(QDir(m_package).filePath("main.ac")).isFile())
    openFile(QDir(m_package).filePath("main.ac"));
  setWindowTitle(QStringLiteral("Auto Code · 游戏测试 · ") + QFileInfo(path).fileName());
  // 自绘标题栏的标题标签不随 windowTitle 自动更新，需同步
  if (m_titleBar)
    if (auto *label =
            m_titleBar->findChild<QLabel *>(CodeConstants::ObjectNames::kTitleLabel))
      label->setText(windowTitle());
}

void GameDevUi::createPackage() {
  const QString path =
      QFileDialog::getSaveFileName(this, QStringLiteral("新建包目录"), {}, "*.gcase");
  if (path.isEmpty() || QFileInfo::exists(path)) return;
  const QString game =
      QInputDialog::getText(this, QStringLiteral("游戏 ID"),
                            QStringLiteral("小写字母、数字、下划线，例如 world_of_warcraft"));
  if (!QRegularExpression("^[a-z0-9][a-z0-9_-]{0,63}$").match(game).hasMatch()) return;
  if (!QDir().mkpath(path)) return;
  const QJsonObject manifest{{Protocol::kSchemaVersion, 1},
                             {Protocol::kEngineApiVersion, 1},
                             {Protocol::kCapabilityVersion, 1},
                             {"gameId", game},
                             {"id", "smoke"},
                             {"name", game + " smoke"},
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

void GameDevUi::run(bool probe) {
  if (m_package.isEmpty() || m_process.state() != QProcess::NotRunning || !saveEditor()) return;
  if (probe && m_imagePath.isEmpty()) {
    AuiMessageBox::show(this, QStringLiteral("离线试跑"), QStringLiteral("请先载入截图"));
    return;
  }
  // 启动前检查兼容版本，避免 GUI 与用户选择的其他 runner 静默误解协议。
  QProcess version;
  version.start(m_runner, {"--version", "--json"});
  if (!version.waitForFinished(3000)) {
    version.kill();
    version.waitForFinished(1000);
    m_log->appendPlainText(QStringLiteral("runner 版本检查超时或启动失败"));
    return;
  }
  const auto info = QJsonDocument::fromJson(version.readAllStandardOutput()).object();
  if (version.exitCode() != 0 || info.value("protocolVersion").toInt() != 1 ||
      info.value(Protocol::kCapabilityVersion).toInt() != 1 ||
      info.value(Protocol::kEngineApiVersion).toInt() != 1) {
    m_log->appendPlainText(QStringLiteral("runner 与工作区版本不兼容"));
    return;
  }
  QStringList args{probe ? "--probe" : "--run", m_package, "--output",
                   QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
                       .filePath("game-results")};
  if (probe)
    args << "--image" << m_imagePath;
  else if (m_allowInput->isChecked())
    args << "--allow-input";
  if (!m_models.isEmpty()) args << "--models-root" << m_models;
  m_log->clear();
  m_diagnostics->clear();
  m_pending.clear();
  m_runLock = std::make_unique<QEventLoopLocker>();
  m_process.start(m_runner, args);
  showStatus(QStringLiteral("正在运行"));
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
  m_probePending.clear();
  m_probeIdentity.clear();
}

void GameDevUi::trial(bool detector) {
  if (!saveEditor() || m_package.isEmpty() || m_imagePath.isEmpty() || !m_probeRequest.isEmpty())
    return;
  bool accepted = false;
  const QString text = QInputDialog::getMultiLineText(
      this, QStringLiteral("试跑参数 JSON"),
      detector ? QStringLiteral("例如 {\"conf\":0.25,\"iou\":0.45,\"classes\":[\"enemy\"]}")
               : QStringLiteral("例如 {\"name\":\"button\",\"threshold\":0.9}"),
      detector ? "{}" : "{\"name\":\"\"}", &accepted);
  if (!accepted) return;
  const auto args = QJsonDocument::fromJson(text.toUtf8());
  if (!args.isObject()) {
    AuiMessageBox::show(this, QStringLiteral("参数错误"), QStringLiteral("请输入 JSON 对象"));
    return;
  }
  const QString identity = m_runner + "|" + m_models + "|" + m_package;
  if (m_probeIdentity != identity) stopProbe();
  m_probeIdentity = identity;
  m_probeRequest = QJsonDocument(QJsonObject{{"type", Protocol::kProbe},
                                             {Protocol::kRequestId, QString::number(++m_probeId)},
                                             {"image", m_imagePath},
                                             {"action", detector ? "detect" : "template"},
                                             {"args", args.object()}})
                       .toJson(QJsonDocument::Compact) +
                   '\n';
  m_probeIdle->stop();
  m_probeTimeout->start(30000);
  if (m_probe.state() == QProcess::NotRunning) {
    QStringList arguments{"--probe-session", m_package};
    if (!m_models.isEmpty()) arguments << "--models-root" << m_models;
    m_probe.start(m_runner, arguments);
  } else {
    m_probe.write(m_probeRequest);
  }
}

void GameDevUi::consumeProbe() {
  m_probePending += m_probe.readAllStandardOutput();
  if (m_probePending.size() > 128 * 1024) {
    stopProbe();
    return;
  }
  qsizetype end = 0;
  while ((end = m_probePending.indexOf('\n')) >= 0) {
    const auto event = QJsonDocument::fromJson(m_probePending.left(end)).object();
    m_probePending.remove(0, end + 1);
    if (event.value("type") == Protocol::kProbeReady) m_probe.write(m_probeRequest);
    if (event.value("type") != Protocol::kProbeResult) continue;
    m_probeRequest.clear();
    m_probeTimeout->stop();
    m_probeIdle->start(60000);
    const auto result = event.value("result").toObject();
    m_preview->setImage(m_image);
    for (const auto &value : result.value("items").toArray()) {
      const auto box = value.toObject();
      m_preview->box(QRectF(box["x"].toDouble(), box["y"].toDouble(), box["w"].toDouble(),
                            box["h"].toDouble()));
    }
    m_log->appendPlainText(QString::fromUtf8(QJsonDocument(event).toJson(QJsonDocument::Compact)));
  }
}

void GameDevUi::consumeOutput() {
  m_pending += m_process.readAllStandardOutput();
  if (m_pending.size() > 1024 * 1024) {
    m_process.write(controlLine(Protocol::kCancel));
    m_pending.clear();
    return;
  }
  qsizetype index = 0;
  while ((index = m_pending.indexOf('\n')) >= 0) {
    const auto event = QJsonDocument::fromJson(m_pending.left(index)).object();
    m_pending.remove(0, index + 1);
    if (event.isEmpty()) continue;
    if (event["type"] == Protocol::kWorkerStarted)
      m_attemptRoot = event[Protocol::kResultDirectory].toString();
    if (event["type"] == Protocol::kWorker) {
      const auto detail = event["event"].toObject();
      if (detail["type"] == Protocol::kObservation && !m_image.isNull()) {
        m_preview->setImage(m_image);
        for (const auto &value : detail["result"].toObject()["items"].toArray()) {
          const auto box = value.toObject();
          m_preview->box(QRectF(box["x"].toDouble(), box["y"].toDouble(), box["w"].toDouble(),
                                box["h"].toDouble()));
        }
      } else if (detail["type"] == Protocol::kArtifact && !m_attemptRoot.isEmpty()) {
        QImage image(QDir(m_attemptRoot).filePath(detail["path"].toString()));
        if (!image.isNull() && !hasUnsavedAnnotations())
          showAnnotationImage(QDir(m_attemptRoot).filePath(detail["path"].toString()));
      }
    }
    if (event["type"] == Protocol::kWorker &&
        event["event"].toObject()["type"] == Protocol::kLog)
      m_log->appendPlainText(event["event"].toObject()["text"].toString());
    else if (event["type"] == Protocol::kAttempt) {
      for (const auto &key : {"failure", "cleanupFailure"}) {
        const auto failure = event.value(key).toObject();
        if (failure.isEmpty()) continue;
        const QString file = failure.value("file").toString();
        const int line = failure.value("line").toInt();
        auto *item = new QTreeWidgetItem(m_diagnostics, {failure.value("phase").toString() + ": " +
                                                             failure.value("message").toString(),
                                                         file + ":" + QString::number(line)});
        item->setData(0, Qt::UserRole, QDir(m_package).absoluteFilePath(file));
        item->setData(1, Qt::UserRole, line);
      }
      m_log->appendPlainText(event["caseId"].toString() + ": " + event["status"].toString() + " " +
                             event["failure"].toObject()["message"].toString());
    } else if (event["type"] == Protocol::kSummary) {
      m_resultRoot = event[Protocol::kResultDirectory].toString();
      m_log->appendPlainText(QStringLiteral("报告：") + m_resultRoot);
    } else if (event["type"] == Protocol::kError)
      m_log->appendPlainText(event["message"].toString());
  }
}

void GameDevUi::saveSelection(bool asTemplate) {
  const QRect rect = m_preview->selection();
  if (rect.isEmpty() || m_image.isNull() || m_package.isEmpty() || !resolveUnsaved()) return;
  const QString name =
      QInputDialog::getText(this, QStringLiteral("资产名称"), QStringLiteral("字母、数字、下划线"));
  if (!QRegularExpression("^[A-Za-z0-9_-]{1,64}$").match(name).hasMatch()) return;
  const QString configPath = QDir(m_package).filePath("case.json");
  QFile configFile(configPath);
  if (!configFile.open(QIODevice::ReadOnly)) return;
  auto config = QJsonDocument::fromJson(configFile.readAll()).object();
  configFile.close();
  if (asTemplate) {
    QDir().mkpath(QDir(m_package).filePath("assets/tpl"));
    const QString relative = "assets/tpl/" + name + ".png";
    if (!m_image.copy(rect).save(QDir(m_package).filePath(relative))) return;
    auto templates = config["templates"].toObject();
    templates[name] = QJsonObject{{"path", relative}, {"threshold", 0.9}};
    config["templates"] = templates;
  } else {
    auto rois = config["rois"].toObject();
    rois[name] =
        QJsonObject{{"x", rect.x()}, {"y", rect.y()}, {"w", rect.width()}, {"h", rect.height()}};
    config["rois"] = rois;
  }
  config["calibration"] = QJsonObject{{"width", m_image.width()},
                                      {"height", m_image.height()},
                                      {"source", QFileInfo(m_imagePath).fileName()}};
  if (!saveBytes(configPath, QJsonDocument(config).toJson()))
    AuiMessageBox::show(this, QStringLiteral("资产保存失败"), configPath);
  if (m_file == configPath) openFile(configPath);
}

/// @brief 草稿绑定原图内容，避免恢复时把旧坐标套到已被替换的图片。
static QString annotationImageHash(const QString &path) {
  QFile file(path);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file)) return {};
  return QString::fromLatin1(hash.result().toHex());
}

bool GameDevUi::addAnnotation(const QRect &rectangle, const QString &category) {
  if (m_image.isNull() || m_imagePath.isEmpty() || category.isEmpty() || rectangle.isEmpty() ||
      !m_image.rect().contains(rectangle))
    return false;
  m_boxes.append(QJsonObject{{"class", category},
                             {"x", rectangle.x()},
                             {"y", rectangle.y()},
                             {"w", rectangle.width()},
                             {"h", rectangle.height()}});
  m_preview->box(rectangle);
  annotationChanged();
  return true;
}

void GameDevUi::annotationChanged() {
  if (m_imagePath.isEmpty()) return;
  if (!m_dirtyImages.contains(m_imagePath)) {
    QJsonArray baseline;
    for (const auto &value : m_annotations.value(m_imagePath)) {
      auto box = value.toObject();
      if (box.contains("cx")) {
        box["x"] = (box["cx"].toDouble() - box["nw"].toDouble() / 2) * m_image.width();
        box["y"] = (box["cy"].toDouble() - box["nh"].toDouble() / 2) * m_image.height();
        box["w"] = box["nw"].toDouble() * m_image.width();
        box["h"] = box["nh"].toDouble() * m_image.height();
        for (const auto &key : {"cx", "cy", "nw", "nh"}) box.remove(key);
      }
      baseline.append(box);
    }
    m_annotationBaselines[m_imagePath] = baseline;
  }
  m_annotations[m_imagePath] = m_boxes;
  m_dirtyImages.insert(m_imagePath);
  if (!m_annotationHashes.contains(m_imagePath))
    m_annotationHashes[m_imagePath] = annotationImageHash(m_imagePath);
  m_annotationSizes[m_imagePath] = m_image.size();
  m_draftTimer->start(500);
  showStatus(QStringLiteral("标注尚未导出，恢复草稿自动保存中"));
}

QString GameDevUi::annotationDraftPath() const { return m_draft->path(); }

bool GameDevUi::saveAnnotationDraft(QString *error) {
  m_draftTimer->stop();
  if (m_dirtyImages.isEmpty()) return m_draft->discard();
  if (m_dirtyImages.contains(m_imagePath)) m_annotations[m_imagePath] = m_boxes;
  auto paths = m_dirtyImages.values();
  paths.sort();
  QJsonArray entries;
  QJsonArray classes = m_datasetClasses;
  for (const auto &path : paths) {
    const QString hash = m_annotationHashes.value(path);
    if (hash.isEmpty()) {
      if (error) *error = "Cannot hash original annotation image";
      return false;
    }
    const auto size = m_annotationSizes.value(path);
    const auto boxes = m_annotations.value(path);
    for (const auto &value : boxes) {
      const auto name = value.toObject().value("class");
      if (!classes.contains(name)) classes.append(name);
    }
    entries.append(QJsonObject{{"path", path},
                               {"imageHash", hash},
                               {"width", size.width()},
                               {"height", size.height()},
                               {"boxes", boxes},
                               {"baselineBoxes", m_annotationBaselines.value(path)}});
  }
  return m_draft->save(
      QJsonObject{
          {"datasetRoot", m_datasetRoot},
          {"classes", classes},
          {"currentImage", m_dirtyImages.contains(m_imagePath) ? m_imagePath : paths.first()},
          {"entries", entries}},
      error);
}

bool GameDevUi::discardAnnotationDraft() {
  if (!m_draft->discard()) return false;
  m_draftTimer->stop();
  const QString current = m_imagePath;
  const bool restoreCurrent = m_dirtyImages.contains(current);
  for (const auto &image : m_dirtyImages) m_annotations[image] = m_annotationBaselines.value(image);
  m_dirtyImages.clear();
  m_annotationHashes.clear();
  m_annotationSizes.clear();
  m_annotationBaselines.clear();
  if (restoreCurrent) {
    m_imagePath.clear();
    m_boxes = {};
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
  m_draft = std::make_unique<AnnotationDraft>();
  m_dirtyImages.clear();
  m_annotationHashes.clear();
  m_annotationSizes.clear();
  m_annotationBaselines.clear();
}

bool GameDevUi::restoreAnnotationDraft(const QString &path, QString *error) {
  const auto fail = [error](const QString &message) {
    if (error) *error = message;
    return false;
  };
  auto candidate = std::make_unique<AnnotationDraft>();
  QJsonObject snapshot;
  if (!candidate->load(path, &snapshot, error)) return false;
  const auto entries = snapshot.value("entries").toArray();
  if (entries.isEmpty() || entries.size() > 10000) return fail("Invalid draft entry count");
  QMap<QString, QJsonArray> annotations;
  QMap<QString, QString> hashes;
  QMap<QString, QSize> sizes;
  QMap<QString, QJsonArray> baselines;
  int count = 0;
  // 全部原图及坐标验证成立后才替换当前上下文，失败不会删除恢复文件。
  for (const auto &value : entries) {
    const auto entry = value.toObject();
    const QString image = entry.value("path").toString();
    const QString hash = entry.value("imageHash").toString();
    const QSize size(entry.value("width").toInt(), entry.value("height").toInt());
    if (image.isEmpty() || hash.isEmpty() || hashes.contains(image) || !size.isValid() ||
        annotationImageHash(image) != hash || QImageReader(image).size() != size)
      return fail("Original image is missing or changed: " + image);
    if (!entry.value("boxes").isArray()) return fail("Invalid annotation boxes");
    const auto boxes = entry.value("boxes").toArray();
    if (entry.contains("baselineBoxes") && !entry.value("baselineBoxes").isArray())
      return fail("Invalid baseline annotation boxes");
    QJsonArray checkedBoxes = boxes;
    for (const auto &baseline : entry.value("baselineBoxes").toArray())
      checkedBoxes.append(baseline);
    for (const auto &boxValue : checkedBoxes) {
      const auto box = boxValue.toObject();
      const double x = box.value("x").toDouble(-1), y = box.value("y").toDouble(-1);
      const double w = box.value("w").toDouble(-1), h = box.value("h").toDouble(-1);
      if (++count > 200000 || box.value("class").toString().isEmpty() ||
          !std::isfinite(x + y + w + h) || x < 0 || y < 0 || w <= 0 || h <= 0 ||
          x + w > size.width() || y + h > size.height())
        return fail("Draft box outside original image");
    }
    annotations[image] = boxes;
    if (entry.value("baselineBoxes").isArray())
      baselines[image] = entry.value("baselineBoxes").toArray();
    hashes[image] = hash;
    sizes[image] = size;
  }
  QString current = snapshot.value("currentImage").toString();
  if (!annotations.contains(current)) current = annotations.firstKey();
  if (QImage(current).isNull()) return fail("Cannot decode recovery image");
  if (!resolveAnnotations()) {
    if (error) error->clear();
    return false;
  }
  const QString root = snapshot.value("datasetRoot").toString();
  if (!root.isEmpty()) {
    QScopedValueRollback<bool> restoring(m_restoringDraft, true);
    if (!openDataset(root, error)) return false;
  } else {
    resetAnnotationContext();
    m_datasetRoot.clear();
    m_datasetImages.clear();
    m_annotations.clear();
    m_imagePath.clear();
    m_boxes = {};
  }
  m_datasetClasses = snapshot.value("classes").toArray();
  for (auto it = annotations.begin(); it != annotations.end(); ++it) {
    if (!baselines.contains(it.key())) baselines[it.key()] = m_annotations.value(it.key());
    m_annotations[it.key()] = it.value();
  }
  m_annotationBaselines = baselines;
  m_dirtyImages = QSet<QString>(hashes.keyBegin(), hashes.keyEnd());
  m_annotationHashes = hashes;
  m_annotationSizes = sizes;
  m_draft = std::move(candidate);
  // 避免图像切换把原导入标签重新写回刚恢复的修改。
  m_imagePath.clear();
  m_boxes = {};
  return showAnnotationImage(current);
}

bool GameDevUi::openDataset(const QString &root, QString *error) {
  const auto fail = [error](const QString &message) {
    if (error) *error = message;
    return false;
  };
  QFile classFile(QDir(root).filePath("classes.json"));
  if (!classFile.open(QIODevice::ReadOnly) || classFile.size() > 1024 * 1024)
    return fail("Cannot read classes.json");
  const auto document = QJsonDocument::fromJson(classFile.readAll());
  if (!document.isArray() || document.array().isEmpty()) return fail("Expected nonempty classes");
  if (document.array().size() > 1000) return fail("Too many classes");
  QSet<QString> classes;
  for (const auto &name : document.array()) {
    if (!name.isString() || name.toString().isEmpty() || classes.contains(name.toString()))
      return fail("Classes must have unique nonempty names");
    classes.insert(name.toString());
  }
  // 导入先整体校验，全部成立后再切换当前样本，避免部分导入破坏编辑状态。
  QStringList images;
  qint64 labelBytes = 0;
  int boxCount = 0;
  QMap<QString, QString> contentSplit;
  QMap<QString, QJsonArray> annotations;
  for (const auto &split : {"train", "val", "test"}) {
    const QDir directory(QDir(root).filePath("images/" + QString(split)));
    for (const auto &file : directory.entryInfoList(QDir::Files, QDir::Name)) {
      if (!QStringList{"png", "jpg", "jpeg", "bmp"}.contains(file.suffix().toLower())) continue;
      if (images.size() >= 10000) return fail("Dataset exceeds 10000-image UI limit");
      QFile image(file.absoluteFilePath());
      QCryptographicHash hash(QCryptographicHash::Sha256);
      if (!image.open(QIODevice::ReadOnly) || !hash.addData(&image))
        return fail("Cannot hash image");
      const QString digest = QString::fromLatin1(hash.result().toHex());
      if (contentSplit.contains(digest) && contentSplit[digest] != split)
        return fail("Image occurs in multiple splits: " + file.fileName());
      contentSplit[digest] = split;
      QFile labels(
          QDir(root).filePath("labels/" + QString(split) + "/" + file.completeBaseName() + ".txt"));
      if (!labels.open(QIODevice::ReadOnly) || labels.size() > 1024 * 1024)
        return fail("Missing or oversized label: " + file.fileName());
      labelBytes += labels.size();
      if (labelBytes > 16 * 1024 * 1024) return fail("Labels exceed 16 MiB UI limit");
      QJsonArray boxes;
      const auto lines = QString::fromUtf8(labels.readAll()).split('\n', Qt::SkipEmptyParts);
      for (const auto &line : lines) {
        const auto fields = line.simplified().split(' ');
        if (fields.size() != 5) return fail("Expected class cx cy w h: " + file.fileName());
        bool valid = false;
        const int category = fields[0].toInt(&valid);
        if (!valid || category < 0 || category >= document.array().size())
          return fail("Invalid class id");
        double values[4]{};
        for (int index = 0; index < 4; ++index) {
          values[index] = fields[index + 1].toDouble(&valid);
          if (!valid || !std::isfinite(values[index])) return fail("Invalid box number");
        }
        const double cx = values[0], cy = values[1], w = values[2], h = values[3];
        if (w <= 0 || h <= 0 || cx - w / 2 < -1e-6 || cy - h / 2 < -1e-6 || cx + w / 2 > 1 + 1e-6 ||
            cy + h / 2 > 1 + 1e-6)
          return fail("Box outside normalized image");
        if (++boxCount > 100000) return fail("Labels exceed 100000-box UI limit");
        boxes.append(QJsonObject{
            {"class", document.array()[category]}, {"cx", cx}, {"cy", cy}, {"nw", w}, {"nh", h}});
      }
      images.append(file.absoluteFilePath());
      annotations[file.absoluteFilePath()] = boxes;
    }
  }
  if (images.isEmpty()) return fail("No dataset images");
  if (!m_restoringDraft && !resolveAnnotations()) {
    if (error) error->clear();
    return false;
  }
  resetAnnotationContext();
  m_datasetRoot = QDir(root).absolutePath();
  m_datasetImages = images;
  m_datasetClasses = document.array();
  m_annotations = annotations;
  m_imagePath.clear();
  m_boxes = {};
  selectSample(0);
  return true;
}

void GameDevUi::selectSample(int index) {
  if (index >= 0 && index < m_datasetImages.size()) showAnnotationImage(m_datasetImages[index]);
}

bool GameDevUi::showAnnotationImage(const QString &path) {
  QImage image(path);
  if (image.isNull()) {
    m_log->appendPlainText("Cannot decode sample: " + path);
    return false;
  }
  // 导航时暂存尚未导出的修改；只有显式导出才写数据集文件。
  if (!m_imagePath.isEmpty()) m_annotations[m_imagePath] = m_boxes;
  m_sampleIndex = m_datasetImages.indexOf(path);
  m_imagePath = path;
  m_image = image;
  m_boxes = {};
  m_preview->setImage(image);
  for (const auto &value : m_annotations.value(m_imagePath)) {
    auto box = value.toObject();
    if (box.contains("cx")) {
      box["x"] = (box["cx"].toDouble() - box["nw"].toDouble() / 2) * image.width();
      box["y"] = (box["cy"].toDouble() - box["nh"].toDouble() / 2) * image.height();
      box["w"] = box["nw"].toDouble() * image.width();
      box["h"] = box["nh"].toDouble() * image.height();
      for (const auto &key : {"cx", "cy", "nw", "nh"}) box.remove(key);
    }
    m_boxes.append(box);
    m_preview->box(
        QRectF(box["x"].toDouble(), box["y"].toDouble(), box["w"].toDouble(), box["h"].toDouble()));
  }
  showStatus(
      QString("%1 / %2: %3").arg(m_sampleIndex + 1).arg(m_datasetImages.size()).arg(m_imagePath));
  return true;
}
void GameDevUi::exportSample() {
  if (m_image.isNull()) return;
  const QString directory = QFileDialog::getExistingDirectory(this, QStringLiteral("数据集目录"));
  if (directory.isEmpty()) return;
  const QString split = QInputDialog::getItem(this, QStringLiteral("数据划分"),
                                              QStringLiteral("请按采集场次划分，避免相邻帧泄漏"),
                                              {"train", "val", "test"}, 0, false);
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
  QJsonArray classes = m_datasetClasses;
  QFile classFile(QDir(directory).filePath("classes.json"));
  if (classFile.exists()) {
    if (!classFile.open(QIODevice::ReadOnly)) return fail("Cannot read classes.json");
    const auto document = QJsonDocument::fromJson(classFile.readAll());
    if (!document.isArray()) return fail("Invalid classes.json");
    classes = document.array();
  }
  classFile.close();
  if (classes.isEmpty() && m_boxes.isEmpty()) {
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
  for (const auto &value : m_boxes) {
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
  m_dirtyImages.remove(m_imagePath);
  m_annotationHashes.remove(m_imagePath);
  m_annotationSizes.remove(m_imagePath);
  m_annotationBaselines.remove(m_imagePath);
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
    m_process.write(controlLine(Protocol::kCancel));
    event->ignore();
    showStatus(QStringLiteral("正在停止用例，请在完成后关闭"));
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

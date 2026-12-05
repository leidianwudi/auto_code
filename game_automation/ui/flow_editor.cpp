/**
 * @file flow_editor.cpp
 * @brief 流程文档的编辑协调、冲突保护、后台诊断及运行准备。
 */
#include "flow_editor.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLockFile>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTimer>
#include <QToolBar>
#include <QTreeWidget>
#include <QUuid>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include "background_task.h"
#include "flow_value_editor.h"
#include "game_automation/authoring/flow_compiler.h"
#include "game_automation/authoring/package_inputs.h"
#include "game_automation/common/json_io.h"
#include "game_automation/common/path_safety.h"
#include "game_automation/runner/game_types.h"
#include "src/util/ui/component/aui_button.h"
#include "src/util/ui/component/aui_combo_box.h"
#include "src/util/ui/component/aui_config_dialog.h"
#include "src/util/ui/component/aui_input_dialog.h"
#include "src/util/ui/component/aui_message_box.h"
#include "src/util/ui/component/aui_number_edit.h"
#include "src/util/ui/component/aui_spin_box.h"
#include "src/util/ui/component/aui_splitter.h"
#include "src/util/ui/component/aui_tab_widget.h"
#include "src/util/ui/component/aui_tool_bar.h"
#include "src/util/ui/component/aui_tree.h"

namespace GameTest {
namespace {
QByteArray digest(const QByteArray &bytes) {
  return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
}
QByteArray fileBytes(const QString &path) {
  QFile file(path);
  if (QFileInfo(path).size() > 4 * 1024 * 1024) return {};
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
QByteArray watchSignature(const QString &path) {
  const QFileInfo info(path);
  return digest(QByteArray::number(info.size()) + ':' +
                QByteArray::number(info.lastModified().toMSecsSinceEpoch()));
}
QString newId() { return "s_" + QUuid::createUuid().toString(QUuid::Id128); }
QJsonObject cloneIds(QJsonObject value) {
  value["id"] = newId();
  for (const auto &key : {"children", "elseSteps"})
    if (value[key].isArray()) {
      QJsonArray result;
      for (const auto &child : value[key].toArray()) result.append(cloneIds(child.toObject()));
      value[key] = result;
    }
  return value;
}
/// @brief 保留原父分支与执行顺序，在原节点后插入重新分配 ID 的完整副本。
bool insertCopy(QJsonArray &steps, const QString &id, QString *selection) {
  for (int i = 0; i < steps.size(); ++i) {
    auto node = steps[i].toObject();
    if (node["id"] == id) {
      auto copy = cloneIds(node);
      *selection = copy["id"].toString();
      steps.insert(i + 1, copy);
      return true;
    }
    for (const auto &key : {"children", "elseSteps"}) {
      auto children = node[key].toArray();
      if (insertCopy(children, id, selection)) {
        node[key] = children;
        steps[i] = node;
        return true;
      }
    }
  }
  return false;
}
QJsonObject effectiveConfig(const QString &root, const QString &profile = {}) {
  QJsonObject result;
  QString error;
  readJsonObject(QDir(root).filePath("case.json"), 4 * 1024 * 1024, &result, &error);
  if (!profile.isEmpty()) result["profile"] = profile;
  const auto selected = result["profiles"].toObject()[result["profile"].toString()].toObject();
  for (const auto &key : {"templates", "rois", "detector"})
    if (selected.contains(key)) result[key] = selected[key];
  return result;
}
}  // namespace
FlowEditor::~FlowEditor() {
  if (m_editTimer.isActive()) saveDraft();
}
FlowEditor::FlowEditor(QWidget *parent) : QWidget(parent) {
  auto diskChanged = [this](const QString &changedPath) {
    if (m_directory.isEmpty() || (!changedPath.startsWith(m_directory + '/', Qt::CaseInsensitive) &&
                                  changedPath != m_directory))
      return;
    bool changed = false;
    if (!QFileInfo(changedPath).isDir()) {
      const auto expected = m_localWrites.constFind(changedPath);
      changed = expected == m_localWrites.constEnd() ||
                digest(fileBytes(changedPath)) != expected.value();
    }
    for (auto it = m_watchedDigests.begin(); it != m_watchedDigests.end(); ++it)
      changed |= watchSignature(it.key()) != it.value();
    if (QFileInfo(changedPath).isDir() && !m_directory.isEmpty()) {
      QSet<QString> current;
      QDirIterator entries(m_directory, {"*.json", "*.ac"}, QDir::Files | QDir::NoSymLinks,
                           QDirIterator::Subdirectories);
      while (entries.hasNext() && current.size() <= 1024) {
        const auto path = entries.next();
        if (!PackageInputs::excluded(QDir(m_directory).relativeFilePath(path)))
          current.insert(path);
      }
      changed |= current != QSet<QString>(m_watchedDigests.keyBegin(), m_watchedDigests.keyEnd());
    }
    if (changed && !m_externalChanged) {
      ++m_revision;
      m_externalChanged = true;
      m_status->setText(QStringLiteral("磁盘已变化，请重新载入；未覆盖当前编辑"));
      emit message(QStringLiteral("用例文件在外部发生变化，请核对并重新载入"));
    }
    if (!m_directory.isEmpty()) {
      const QStringList files = m_watchedDigests.keys();
      for (const auto &file : files)
        if (QFileInfo::exists(file) && !m_watcher.files().contains(file)) m_watcher.addPath(file);
    }
  };
  connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, diskChanged);
  connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, diskChanged);
  m_editTimer.setSingleShot(true);
  m_editTimer.setInterval(250);
  connect(&m_editTimer, &QTimer::timeout, this, [this] {
    saveDraft();
    preview();
  });
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  auto *tools = new QToolBar(this);
  layout->addWidget(tools);
  auto *runTools = new QToolBar(this);
  layout->addWidget(runTools);
  AuiToolBar::addIconAction(tools, this, "new", QStringLiteral("新建可视化用例"),
                            [this] { emit createRequested(); });
  AuiToolBar::addIconAction(tools, this, "insert", QStringLiteral("添加步骤"), [this] {
    const auto actions = FlowCompiler::actions();
    QStringList names;
    for (const auto &action : actions) names << action.toObject()["name"].toString();
    bool ok = false;
    const auto name = AuiInputDialog::getItem(this, QStringLiteral("添加步骤"),
                                              QStringLiteral("选择动作"), names, 0, &ok, true);
    if (!ok) return;
    const auto action = actions[names.indexOf(name)].toObject();
    appendAction(action["type"].toString());
  });
  AuiToolBar::addTextAction(
      tools, this, QStringLiteral("升级目标"), QStringLiteral("坐标升级为图片目标"), [this] {
        const auto node = selectedNode();
        const QString relative = node["recording"].toObject()["image"].toString();
        if (node["type"] != "click" || relative.isEmpty()) {
          emit message(QStringLiteral("请选择带操作前截图的录制点击步骤"));
          return;
        }
        emit recordedTargetRequested(QDir(m_directory).filePath(relative));
      });
  AuiToolBar::addIconAction(tools, this, "copy", QStringLiteral("复制选中步骤"), [this] {
    auto *item = m_tree->currentItem();
    if (m_readOnly || !item) return;
    const auto value = item->data(0, Qt::UserRole).toJsonObject();
    if (value["type"] == "__else") return;
    auto all = document();
    auto steps = all["steps"].toArray();
    QString selection;
    if (!insertCopy(steps, value["id"].toString(), &selection)) return;
    all["steps"] = steps;
    rebuild(all, selection);
    changed();
  });
  AuiToolBar::addIconAction(tools, this, "delete", QStringLiteral("删除选中步骤"), [this] {
    auto *item = m_tree->currentItem();
    if (m_readOnly || !item || item->data(0, Qt::UserRole).toJsonObject()["type"] == "__else")
      return;
    delete item;
    changed();
    properties();
  });
  AuiToolBar::addIconAction(tools, this, "undo", QStringLiteral("撤销"),
                            [this] { restoreHistory(-1); });
  AuiToolBar::addIconAction(tools, this, "redo", QStringLiteral("恢复"),
                            [this] { restoreHistory(1); });
  AuiToolBar::addTextAction(tools, this, QStringLiteral("变量"), QStringLiteral("编辑流程变量"),
                            [this] { variablesDialog(); });
  AuiToolBar::addTextAction(tools, this, QStringLiteral("子流程"),
                            QStringLiteral("编辑或新建子流程"), [this] { editSubflow(); });
  AuiToolBar::addTextAction(tools, this, QStringLiteral("主流程"), QStringLiteral("返回主流程"),
                            [this] { returnToEntry(); });
  AuiToolBar::addTextAction(
      tools, this, QStringLiteral("存副本"), QStringLiteral("另存流程副本"), [this] {
        flushProperties();
        const QString path =
            QFileDialog::getSaveFileName(this, QStringLiteral("保存当前流程副本"),
                                         QDir(m_directory).filePath("copy.flow.json"), "*.json");
        if (path.isEmpty()) return;
        QString error;
        if (!saveCopy(path, document(), &error)) emit message(error);
      });
  AuiToolBar::addIconAction(tools, this, "refresh", QStringLiteral("完整重新载入用例"),
                            [this] { reloadCase(); });
  AuiToolBar::addIconAction(tools, this, "restore", QStringLiteral("恢复流程草稿"),
                            [this] { chooseDraft(); });
  AuiToolBar::addIconAction(runTools, this, "save", QStringLiteral("保存流程"), [this] {
    QString error;
    if (!save(&error)) emit message(error);
  });
  AuiToolBar::addIconAction(runTools, this, "play", QStringLiteral("运行流程"), [this] {
    if (!m_readOnly) emit runRequested(false);
  });
  AuiToolBar::addTextAction(runTools, this, QStringLiteral("调试"),
                            QStringLiteral("调试流程（运行前暂停）"), [this] {
                              clearDebugTarget();
                              if (!m_readOnly) emit runRequested(true);
                            });
  AuiToolBar::addTextAction(runTools, this, QStringLiteral("到选中"),
                            QStringLiteral("运行到选中步骤"), [this] {
                              if (m_readOnly) return;
                              flushProperties();
                              m_debugSelection = selectedStep();
                              if (m_debugSelection.isEmpty()) {
                                emit message(QStringLiteral("请选择可执行步骤"));
                                return;
                              }
                              emit runRequested(true);
                            });
  auto *split = new AuiSplitter(Qt::Horizontal, this);
  layout->addWidget(split, 1);
  m_tree = AuiTree::createListTree();
  m_tree->setObjectName("visualFlowSteps");
  m_tree->setHeaderLabels({QStringLiteral("步骤（拖拽排序 / 分组）"), QStringLiteral("执行状态")});
  m_tree->setDragDropMode(QAbstractItemView::InternalMove);
  m_tree->setDefaultDropAction(Qt::MoveAction);
  m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
  split->addWidget(m_tree);
  auto *tabs = new AuiTabWidget(split);
  m_properties = new QWidget(tabs);
  m_form = new QFormLayout(m_properties);
  auto *propertyScroll = new QScrollArea(tabs);
  propertyScroll->setWidgetResizable(true);
  propertyScroll->setWidget(m_properties);
  tabs->addTab(propertyScroll, QStringLiteral("步骤属性"));
  m_code = new QPlainTextEdit(tabs);
  m_code->setReadOnly(true);
  tabs->addTab(m_code, QStringLiteral("生成代码（只读）"));
  split->setSizes({500, 340});
  m_status = new QLabel(QStringLiteral("打开或新建可视化用例，在画面取图后添加步骤。"), this);
  m_status->setWordWrap(true);
  layout->addWidget(m_status);
  m_problems = AuiTree::createListTree();
  m_problems->setParent(this);
  m_problems->setObjectName("flowProblems");
  m_problems->setHeaderLabels({QStringLiteral("类型"), QStringLiteral("步骤"),
                               QStringLiteral("字段"), QStringLiteral("说明")});
  m_problems->setMaximumHeight(130);
  m_problems->hide();
  layout->addWidget(m_problems);
  connect(m_problems, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *issue, int) {
    QString error;
    if (!focusProblem(m_path, issue->data(0, Qt::UserRole).toString(),
                      issue->data(1, Qt::UserRole).toString(), &error))
      emit message(error);
  });
  connect(m_tree, &QTreeWidget::itemSelectionChanged, this, &FlowEditor::properties);
  connect(m_tree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *, int column) {
    if (column == 0) changed();
  });
  for (const auto signal : {&QAbstractItemModel::rowsInserted, &QAbstractItemModel::rowsRemoved})
    connect(m_tree->model(), signal, this, [this] {
      if (!m_loading) QTimer::singleShot(0, this, [this] { changed(); });
    });
}
QJsonArray FlowEditor::collect(QTreeWidgetItem *parent) const {
  QJsonArray result;
  const int count = parent ? parent->childCount() : m_tree->topLevelItemCount();
  for (int index = 0; index < count; ++index) {
    auto *item = parent ? parent->child(index) : m_tree->topLevelItem(index);
    auto value = item->data(0, Qt::UserRole).toJsonObject();
    if (value["type"] == "__else") continue;
    value["enabled"] = item->checkState(0) == Qt::Checked;
    value["name"] = item->text(0);
    if (value["type"] == "if" || value["type"] == "repeat" || value["type"] == "until")
      value["children"] = collect(item);
    if (value["type"] == "if") {
      QJsonArray alternative;
      for (int child = 0; child < item->childCount(); ++child)
        if (item->child(child)->data(0, Qt::UserRole).toJsonObject()["type"] == "__else")
          alternative = collect(item->child(child));
      value["elseSteps"] = alternative;
    }
    result.append(value);
  }
  return result;
}
QJsonObject FlowEditor::document() const {
  return {{"schemaVersion", 1}, {"id", m_flowId}, {"variables", m_variables}, {"steps", collect()}};
}
QJsonObject FlowEditor::runVariables() const {
  if (m_path == m_entryPath) return m_variables;
  QJsonObject entry;
  QString error;
  if (!readJsonObject(m_entryPath, 4 * 1024 * 1024, &entry, &error)) return {};
  return entry["variables"].toObject();
}
bool FlowEditor::modified() const {
  return !m_path.isEmpty() && m_documentModel.modified(document());
}
bool FlowEditor::hasPendingEdits() const {
  if (modified() || !pendingInputProblems().isEmpty()) return true;
  for (auto *field : m_properties->findChildren<QLineEdit *>())
    if (field->property("flowInvalidNumber").toBool()) return true;
  for (auto *number : m_properties->findChildren<AuiNumberEdit *>())
    if (number->isVisible() && !number->readNumber(nullptr)) return true;
  return false;
}
void FlowEditor::discardChanges() {
  if (m_readOnly) return;
  flushProperties();
  if (m_editTimer.isActive()) saveDraft();
  const auto original = m_documentModel.saved();
  m_pendingInputs = {};
  m_propertyStep.clear();
  rebuild(original);
  m_documentModel.reset(original);
  properties();
}
QString FlowEditor::selectedStep() const {
  return m_tree->currentItem()
             ? m_tree->currentItem()->data(0, Qt::UserRole).toJsonObject()["id"].toString()
             : QString();
}
void FlowEditor::populate(const QJsonArray &steps, QTreeWidgetItem *parent) {
  for (const auto &entry : steps) {
    auto value = entry.toObject();
    auto *item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
    item->setText(0, value.value("name").toString(value["type"].toString()));
    item->setData(0, Qt::UserRole, value);
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsEditable);
    item->setCheckState(0, value.value("enabled").toBool(true) ? Qt::Checked : Qt::Unchecked);
    const QString type = value["type"].toString();
    if (type != "if" && type != "repeat" && type != "until")
      item->setFlags(item->flags() & ~Qt::ItemIsDropEnabled);
    populate(value["children"].toArray(), item);
    if (type == "if") {
      auto *alternative = new QTreeWidgetItem(item);
      alternative->setText(0, QStringLiteral("否则"));
      alternative->setData(0, Qt::UserRole, QJsonObject{{"type", "__else"}});
      alternative->setFlags((alternative->flags() | Qt::ItemIsDropEnabled) &
                            ~Qt::ItemIsDragEnabled);
      populate(value["elseSteps"].toArray(), alternative);
    }
    item->setExpanded(true);
  }
}
void FlowEditor::rebuild(const QJsonObject &value, const QString &selection) {
  QScopedValueRollback<bool> guard(m_loading, true);
  m_variables = value["variables"].toObject();
  m_flowId = value["id"].toString("visual");
  m_tree->clear();
  m_indexDirty = true;
  populate(value["steps"].toArray());
  QTreeWidgetItemIterator iterator(m_tree);
  while (*iterator) {
    if ((*iterator)->data(0, Qt::UserRole).toJsonObject()["id"] == selection)
      m_tree->setCurrentItem(*iterator);
    ++iterator;
  }
  preview();
}
/// @brief 先解析候选 manifest/config/flow，再一次发布编辑上下文。
FlowEditor::OpenResult FlowEditor::loadCase(const QString &directory, bool reload) {
  if (m_readOnly) return OpenResult::Failed;
  flushProperties();
  if (m_editTimer.isActive()) saveDraft();
  if (!reload && directory == m_directory && !m_path.isEmpty()) {
    refreshAssets();
    return OpenResult::VisualLoaded;
  }
  if (hasPendingEdits()) {
    emit message(QStringLiteral("请先保存当前流程或保留草稿再切换"));
    return OpenResult::Failed;
  }
  auto clear = [this] {
    ++m_revision;
    m_editTimer.stop();
    m_propertyStep.clear();
    m_pendingInputs = {};
    m_path.clear();
    m_directory.clear();
    m_contextValid = false;
    m_entryPath.clear();
    m_runtimeMap = {};
    m_variables = {};
    m_config = {};
    m_preparedDigests.clear();
    m_preparedDocument = {};
    m_preparedCompilation = {};
    clearDebugTarget();
    QScopedValueRollback<bool> guard(m_loading, true);
    m_tree->clear();
    m_indexDirty = true;
    m_problems->clear();
    m_problems->hide();
    m_code->clear();
    m_documentModel.reset(document());
    watchCaseFiles();
    properties();
  };
  if (directory.isEmpty()) {
    clear();
    m_status->setText(QStringLiteral("请打开用例"));
    return OpenResult::Cleared;
  }
  QJsonObject manifest, flow, config;
  QString error;
  if (!readJsonObject(QDir(directory).filePath("manifest.json"), 4 * 1024 * 1024, &manifest,
                      &error) ||
      !readJsonObject(QDir(directory).filePath("case.json"), 4 * 1024 * 1024, &config, &error)) {
    emit message(error);
    return OpenResult::Failed;
  }
  const auto authoring = manifest["authoring"].toObject();
  if (authoring["mode"] != "visual") {
    clear();
    // 源码模式仍属于当前用例；保留目录和配置基线，后续 manifest 改成可视化可完整重载。
    m_directory = directory;
    m_config = effectiveConfig(directory);
    m_manifestDigest = digest(fileBytes(QDir(directory).filePath("manifest.json")));
    m_configDigest = digest(fileBytes(QDir(directory).filePath("case.json")));
    m_contextValid = true;
    watchCaseFiles();
    m_status->setText(QStringLiteral("当前是源码用例，请在源码页运行"));
    return OpenResult::SourceOnly;
  }
  const QString root = QFileInfo(directory).canonicalFilePath();
  const QString path =
      QFileInfo(QDir(root).filePath(authoring["flow"].toString())).canonicalFilePath();
  if (root.isEmpty() || !path.startsWith(root + '/', Qt::CaseInsensitive) ||
      !readJsonObject(path, 4 * 1024 * 1024, &flow, &error)) {
    emit message(error.isEmpty() ? QStringLiteral("流程入口不在用例内或不存在") : error);
    return OpenResult::Failed;
  }
  try {
    FlowCompiler::validateEditable(flow);
  } catch (const Error &failure) {
    emit message(failure.message);
    return OpenResult::Failed;
  }
  // 候选文档校验完成后才更新上下文，失败时原用例及缓冲保持完整。
  m_propertyStep.clear();
  m_pendingInputs = {};
  m_directory = directory;
  m_path = path;
  m_entryPath = path;
  watchCaseFiles();
  m_diskDigest = digest(fileBytes(path));
  m_config = effectiveConfig(directory);
  m_manifestDigest = digest(fileBytes(QDir(directory).filePath("manifest.json")));
  m_configDigest = digest(fileBytes(QDir(directory).filePath("case.json")));
  m_contextValid = true;
  clearDebugTarget();
  rebuild(flow);
  m_documentModel.reset(document());
  preview();
  properties();
  return OpenResult::VisualLoaded;
}
bool FlowEditor::resolvePendingEdits() {
  flushProperties();
  if (!hasPendingEdits()) return true;
  const auto choice = AuiMessageBox::question3(
      this, QStringLiteral("流程有未提交输入"),
      QStringLiteral("保存当前修改，或保留草稿并放弃？非法输入需先修正才能保存。"),
      QStringLiteral("保存"), QStringLiteral("保留草稿并放弃"));
  if (choice == AuiMessageBox::Choice::kCancel) return false;
  if (choice == AuiMessageBox::Choice::kSecond) {
    discardChanges();
    return true;
  }
  QString error;
  if (!save(&error)) {
    emit message(error);
    return false;
  }
  return true;
}
bool FlowEditor::reloadCase() {
  if (m_readOnly || m_directory.isEmpty() || !resolvePendingEdits()) return false;
  const QString directory = m_directory;
  const QString child = m_path == m_entryPath ? QString() : m_path;
  const QString oldEntry = m_entryPath;
  const auto result = loadCase(directory, true);
  if (result == OpenResult::Failed) return false;
  if (result != OpenResult::VisualLoaded) {
    emit caseReloaded(directory);
    return true;
  }
  if (!child.isEmpty() && oldEntry == m_entryPath && QFileInfo(child).isFile()) {
    QJsonObject value;
    QString error;
    if (readJsonObject(child, 4 * 1024 * 1024, &value, &error)) {
      try {
        FlowCompiler::validateEditable(value);
        m_path = child;
        m_diskDigest = digest(fileBytes(child));
        rebuild(value);
        m_documentModel.reset(document());
        properties();
      } catch (const Error &failure) {
        emit message(failure.message);
      }
    }
  }
  watchCaseFiles();
  preview();
  emit caseReloaded(directory);
  return true;
}
void FlowEditor::acceptLocalWrite(const QString &path) {
  if (m_directory.isEmpty() || !QDir(m_directory).exists() ||
      !QFileInfo(path).absoluteFilePath().startsWith(
          QFileInfo(m_directory).absoluteFilePath() + '/', Qt::CaseInsensitive))
    return;
  m_localWrites[path] = digest(fileBytes(path));
  m_watchedDigests[path] = watchSignature(path);
  if (QFileInfo(path).exists() && !m_watcher.files().contains(path)) m_watcher.addPath(path);
  const QString parent = QFileInfo(path).absolutePath();
  if (!m_watcher.directories().contains(parent)) m_watcher.addPath(parent);
}
void FlowEditor::invalidateContext() {
  m_contextValid = false;
  ++m_revision;
  m_status->setText(QStringLiteral("配置尚未同步，请完整重新载入后运行"));
}
bool FlowEditor::contextCurrent(QString *error) const {
  const bool valid =
      m_contextValid && !m_externalChanged && !m_directory.isEmpty() &&
      digest(fileBytes(QDir(m_directory).filePath("manifest.json"))) == m_manifestDigest &&
      digest(fileBytes(QDir(m_directory).filePath("case.json"))) == m_configDigest;
  if (!valid && error)
    *error = QStringLiteral("配置尚未同步或磁盘版本已改变，请完整重新载入后运行");
  return valid;
}
void FlowEditor::refreshAssets(bool acceptConfiguration) {
  if (!m_directory.isEmpty()) {
    if (acceptConfiguration &&
        digest(fileBytes(QDir(m_directory).filePath("manifest.json"))) == m_manifestDigest &&
        m_contextValid && !m_externalChanged) {
      QJsonObject candidate;
      QString error;
      if (readJsonObject(QDir(m_directory).filePath("case.json"), 4 * 1024 * 1024, &candidate,
                         &error))
        m_configDigest = digest(fileBytes(QDir(m_directory).filePath("case.json")));
      else
        invalidateContext();
    }
    m_config = effectiveConfig(m_directory);
    // 只更新配置视图；外部冲突只能通过完整重载解决，不能由刷新清除。
    preview();
    properties();
  }
}
bool FlowEditor::save(QString *error) {
  if (m_readOnly) {
    if (error) *error = QStringLiteral("运行期间不能保存流程");
    return false;
  }
  flushProperties();
  if (!pendingInputProblems().isEmpty()) {
    if (error) *error = QStringLiteral("其他步骤仍有未提交的非法输入，请在问题面板定位并修正");
    updateProblems();
    return false;
  }
  for (auto *field : m_properties->findChildren<QLineEdit *>())
    if (field->property("flowInvalidNumber").toBool()) {
      if (error) *error = QStringLiteral("条件比较数值无效，未保存");
      return false;
    }
  for (auto *number : m_properties->findChildren<AuiNumberEdit *>())
    if (number->isVisible() && !number->readNumber(nullptr)) {
      if (error) *error = QStringLiteral("数值输入无效，未保存；请修正当前步骤");
      return false;
    }
  auto fail = [&](const QString &message) {
    if (error) *error = message;
    return false;
  };
  if (m_path.isEmpty()) return fail(QStringLiteral("请先新建或打开可视化用例"));
  if (digest(fileBytes(m_path)) != m_diskDigest)
    return fail(QStringLiteral("flow.json 已被外部修改；请保留当前草稿后重新载入，未覆盖磁盘文件"));
  try {
    FlowCompiler::validateEditable(document());
  } catch (const Error &failure) {
    return fail(failure.message);
  }
  if (!modified()) return true;
  QSaveFile file(m_path);
  const auto data = QJsonDocument(document()).toJson(QJsonDocument::Indented);
  if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
    return fail(QStringLiteral("无法保存可视化流程"));
  m_diskDigest = digest(data);
  acceptLocalWrite(m_path);
  m_editTimer.stop();
  m_drafts.saved(m_path);
  m_documentModel.markSaved(document());
  preview();
  m_status->setText(QStringLiteral("流程已保存"));
  return true;
}
void FlowEditor::changed() {
  if (m_loading || m_readOnly || m_path.isEmpty()) return;
  ++m_revision;
  m_indexDirty = true;
  if (!m_documentModel.update(document())) return;
  m_editTimer.start();
}
void FlowEditor::saveDraft() {
  capturePendingInputs();
  m_editTimer.stop();
  if (m_path.isEmpty()) return;
  QString error;
  if (!m_drafts.save(m_path, m_diskDigest, document(), &error, m_pendingInputs))
    emit message(error);
}
/// @brief 从主入口编译当前缓冲，记录输入摘要；确认前不重写流程文件。
bool FlowEditor::prepareRun(QString *error, const QString &profile, const QJsonObject &parameters) {
  return prepareTargets(QJsonArray{QJsonObject{{"profile", profile}}}, parameters, error,
                        std::make_shared<std::atomic_bool>(false));
}
bool FlowEditor::prepareTargets(const QJsonArray &targets, const QJsonObject &parameters,
                                QString *error, std::shared_ptr<std::atomic_bool> cancelled) {
  flushProperties();
  if (!pendingInputProblems().isEmpty()) {
    if (error) *error = QStringLiteral("步骤中仍有未提交输入，请修正问题面板列出的字段");
    updateProblems();
    return false;
  }
  for (auto *number : m_properties->findChildren<AuiNumberEdit *>()) {
    if (number->isVisible() && !number->readNumber(nullptr)) {
      if (error) *error = QStringLiteral("当前步骤包含非法数值，请先修正");
      return false;
    }
  }
  if (!contextCurrent(error)) return false;
  if (m_externalChanged || m_path.isEmpty() || digest(fileBytes(m_path)) != m_diskDigest) {
    if (error) *error = QStringLiteral("流程未打开或磁盘内容已改变，请重新载入后运行");
    return false;
  }
  for (auto *field : m_properties->findChildren<QLineEdit *>())
    if (field->property("flowInvalidNumber").toBool()) {
      if (error) *error = QStringLiteral("条件比较数值无效，请先修正");
      return false;
    }
  const QString root = m_directory, path = m_path, entryPath = m_entryPath;
  const auto value = document();
  const auto api = m_api;
  struct Prepared {
    FlowCompilation compilation;
    QMap<QString, QByteArray> digests;
    QStringList dependencies;
    QJsonObject statistics;
    QString error;
  };
  auto result = backgroundTask(
      [root, path, entryPath, value, api, targets, parameters, cancelled] {
        Prepared out;
        QElapsedTimer timer;
        timer.start();
        try {
          QJsonObject entry = value;
          if (path != entryPath) {
            QString reason;
            if (!readJsonObject(entryPath, 4 * 1024 * 1024, &entry, &reason))
              throw Error(ExitPackage, "flow", reason);
          }
          const QMap<QString, QJsonObject> overrides{{QFileInfo(path).canonicalFilePath(), value}};
          QMap<QByteArray, FlowCompilation> compiled;
          for (const auto &item : targets) {
            if (cancelled->load()) return out;
            const auto target = item.toObject();
            auto config = effectiveConfig(root, target["profile"].toString());
            if (!target["profile"].toString().isEmpty() &&
                !config["profiles"].toObject().contains(target["profile"].toString()))
              throw Error(ExitPackage, "flow",
                          QStringLiteral("分辨率方案不存在：") + target["profile"].toString());
            auto params = config["params"].toObject();
            for (auto it = parameters.begin(); it != parameters.end(); ++it)
              params[it.key()] = it.value();
            const auto device = target["params"].toObject();
            for (auto it = device.begin(); it != device.end(); ++it) params[it.key()] = it.value();
            config["params"] = params;
            const auto key = QJsonDocument(config).toJson(QJsonDocument::Compact);
            if (!compiled.contains(key))
              compiled[key] = FlowCompiler::compile(
                  entry, config, api, root, QDir(root).relativeFilePath(entryPath), overrides);
            out.compilation = compiled[key];
            out.dependencies.append(out.compilation.dependencies);
          }
          out.statistics["compileMs"] = timer.elapsed();
          out.statistics["compileGroups"] = compiled.size();
          out.statistics["targets"] = targets.size();
          timer.restart();
          out.dependencies.removeDuplicates();
          QStringList paths{entryPath, path, QDir(root).filePath("manifest.json"),
                            QDir(root).filePath("case.json")};
          for (const auto &relative : out.dependencies) paths << QDir(root).filePath(relative);
          for (const auto &input : paths) {
            if (cancelled->load()) return out;
            QFile file(input);
            if (!file.open(QIODevice::ReadOnly))
              throw Error(ExitPackage, "flow", QStringLiteral("无法读取流程依赖：") + input);
            QCryptographicHash hash(QCryptographicHash::Sha256);
            while (!file.atEnd()) {
              if (cancelled->load()) return out;
              const auto bytes = file.read(256 * 1024);
              if (bytes.isEmpty() && file.error() != QFileDevice::NoError)
                throw Error(ExitPackage, "flow", QStringLiteral("读取流程依赖失败：") + input);
              hash.addData(bytes);
            }
            out.digests[input] = hash.result();
          }
          out.statistics["dependencyHashMs"] = timer.elapsed();
        } catch (const Error &failure) {
          out.error = FlowCompiler::diagnosticMessage(failure.kind, failure.message);
        } catch (const std::exception &failure) {
          out.error = QString::fromUtf8(failure.what());
        }
        return out;
      },
      cancelled);
  if (!result || !cancelled || cancelled->load()) {
    if (error) *error = QStringLiteral("准备已取消");
    return false;
  }
  if (!result->error.isEmpty()) {
    if (error) *error = result->error;
    return false;
  }
  if (path != m_path || value != document() || !contextCurrent(error)) return false;
  m_preparationStats = result->statistics;
  m_preparedCancelled = cancelled;
  m_preparedCompilation = result->compilation;
  m_preparedDependencies = result->dependencies;
  m_preparedDigests = result->digests;
  m_preparedPath = path;
  m_preparedDocument = value;
  m_runtimeMap = m_preparedCompilation.sourceMap;
  m_indexDirty = true;
  return true;
}
bool FlowEditor::resolveDebugSelection(QString *error) {
  if (m_debugSelection.isEmpty()) return true;
  QStringList ids, names;
  for (const auto &entry : m_preparedCompilation.sourceMap) {
    const auto map = entry.toObject();
    if (map["sourceStepId"] == m_debugSelection &&
        QFileInfo(QDir(m_directory).filePath(map["flow"].toString())).canonicalFilePath() ==
            m_path &&
        !ids.contains(map["stepId"].toString())) {
      ids << map["stepId"].toString();
      names << map["stepId"].toString();
    }
  }
  if (ids.isEmpty()) {
    if (error) *error = QStringLiteral("所选步骤未启用或未被主流程引用");
    return false;
  }
  if (ids.size() == 1)
    m_debugUntil = ids.first();
  else {
    bool ok = false;
    m_debugUntil = AuiInputDialog::getItem(this, QStringLiteral("选择子流程调用位置"),
                                           QStringLiteral("同一步骤被多处调用，请选择本次运行位置"),
                                           names, 0, &ok, true);
    if (!ok) return false;
  }
  return true;
}
QByteArray FlowEditor::preparedFingerprint() const {
  QJsonObject files;
  for (auto it = m_preparedDigests.begin(); it != m_preparedDigests.end(); ++it)
    files[it.key()] = QString::fromLatin1(it.value().toHex());
  return digest(QJsonDocument(QJsonObject{{"document", m_preparedDocument}, {"files", files}})
                    .toJson(QJsonDocument::Compact));
}
bool FlowEditor::verifyPreparedRun(QString *error) const {
  if (!contextCurrent(error) || m_path != m_preparedPath || document() != m_preparedDocument)
    return false;
  const auto inputs = m_preparedDigests;
  const auto cancelled =
      m_preparedCancelled ? m_preparedCancelled : std::make_shared<std::atomic_bool>(false);
  const auto result = backgroundTask(
      [inputs, cancelled] {
        for (auto it = inputs.begin(); it != inputs.end(); ++it) {
          QFile file(it.key());
          if (!file.open(QIODevice::ReadOnly)) return false;
          QCryptographicHash hash(QCryptographicHash::Sha256);
          while (!file.atEnd()) {
            if (cancelled->load()) return false;
            const auto bytes = file.read(256 * 1024);
            if (bytes.isEmpty() && file.error() != QFileDevice::NoError) return false;
            hash.addData(bytes);
          }
          if (hash.result() != it.value()) return false;
        }
        return true;
      },
      cancelled);
  if (!result || !*result || cancelled->load() || m_preparedCancelled != cancelled ||
      !contextCurrent(error) || m_path != m_preparedPath || document() != m_preparedDocument) {
    if (error) *error = QStringLiteral("准备已取消或确认期间用例文件已改变，请重新核对运行配置");
    return false;
  }
  return true;
}
/// @brief 只提交已确认的文档版本，保存后仍核对其他依赖，不能接纳外部新版本。
bool FlowEditor::commitPreparedRun(QString *error) {
  const auto cancelled = m_preparedCancelled;
  if (!verifyPreparedRun(error)) return false;
  if (!cancelled || cancelled->load() || m_preparedCancelled != cancelled) return false;
  // 只有运行协调器在用户确认后调用；运行锁继续阻止其他界面入口写入。
  bool result = false;
  {
    QScopedValueRollback<bool> guard(m_readOnly, false);
    const bool edited = modified();
    const auto savedDigest = digest(QJsonDocument(document()).toJson(QJsonDocument::Indented));
    result = save(error);
    if (result && edited) m_preparedDigests[m_path] = savedDigest;
  }
  // 临时放开只读只覆盖同步写盘；后台复核等待期间恢复运行锁，不能影响下一代任务。
  m_properties->setEnabled(!m_readOnly);
  if (result) result = verifyPreparedRun(error);
  if (!cancelled || cancelled->load() || m_preparedCancelled != cancelled) return false;
  if (result) {
    m_runtimeMap = m_preparedCompilation.sourceMap;
    m_indexDirty = true;
  }
  return result;
}
void FlowEditor::setReadOnly(bool value) {
  if (m_readOnly == value) return;
  const QSignalBlocker blocker(m_tree);
  m_readOnly = value;
  for (auto *bar : findChildren<QToolBar *>()) bar->setEnabled(!value);
  m_properties->setEnabled(!value);
  m_tree->setDragDropMode(value ? QAbstractItemView::NoDragDrop : QAbstractItemView::InternalMove);
  m_tree->setEditTriggers(value ? QAbstractItemView::NoEditTriggers
                                : QAbstractItemView::DoubleClicked |
                                      QAbstractItemView::EditKeyPressed);
  QTreeWidgetItemIterator it(m_tree);
  while (*it) {
    auto *item = *it;
    if (value) {
      if (!item->data(0, Qt::UserRole + 8).isValid())
        item->setData(0, Qt::UserRole + 8, int(item->flags()));
      item->setFlags(item->flags() & ~(Qt::ItemIsEditable | Qt::ItemIsUserCheckable |
                                       Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled));
    } else if (item->data(0, Qt::UserRole + 8).isValid()) {
      item->setFlags(Qt::ItemFlags(item->data(0, Qt::UserRole + 8).toInt()));
      item->setData(0, Qt::UserRole + 8, QVariant());
    }
    ++it;
  }
}
void FlowEditor::clearRunStates() {
  m_followStep.clear();
  const QSignalBlocker blocker(m_tree);
  if (m_problems)
    for (int i = m_problems->topLevelItemCount() - 1; i >= 0; --i)
      if (m_problems->topLevelItem(i)->data(2, Qt::UserRole).toBool())
        delete m_problems->takeTopLevelItem(i);
  QTreeWidgetItemIterator iterator(m_tree);
  while (*iterator) {
    (*iterator)->setText(1, {});
    ++iterator;
  }
  m_problems->setVisible(m_problems->topLevelItemCount() > 0);
}
void FlowEditor::updateProblems(const QJsonArray &diagnostics) {
  if (!m_problems) return;
  if (m_path.isEmpty()) {
    m_problems->clear();
    m_problems->hide();
    return;
  }
  for (int i = m_problems->topLevelItemCount() - 1; i >= 0; --i)
    if (!m_problems->topLevelItem(i)->data(2, Qt::UserRole).toBool())
      delete m_problems->takeTopLevelItem(i);
  auto issues = diagnostics;
  for (const auto &issue : pendingInputProblems()) issues.append(issue);
  for (auto *number : m_properties->findChildren<AuiNumberEdit *>())
    if (number->isVisible() && !number->readNumber(nullptr)) {
      QWidget *field = number;
      while (field && !field->objectName().startsWith("flowArg_")) field = field->parentWidget();
      const auto node = selectedNode();
      issues.append(
          QJsonObject{{"id", node["id"]},
                      {"name", node["name"]},
                      {"field", field ? field->objectName().mid(8) : QString("args")},
                      {"message", QStringLiteral("数值输入无效，请输入有限数字；当前文本未提交")}});
    }
  for (auto *field : m_properties->findChildren<QLineEdit *>())
    if (field->property("flowInvalidNumber").toBool()) {
      const auto node = selectedNode();
      issues.append(QJsonObject{{"id", node["id"]},
                                {"name", node["name"]},
                                {"field", "condition.value"},
                                {"message", QStringLiteral("条件比较数值无效，当前文本未提交")}});
    }
  for (const auto &value : issues) {
    const auto issue = value.toObject();
    auto *row = new QTreeWidgetItem(m_problems);
    row->setText(0, issue.value("severity").toString(QStringLiteral("待完善")));
    row->setText(1, issue["name"].toString(issue["id"].toString()));
    row->setText(2, issue["field"].toString());
    row->setText(3, issue["message"].toString());
    row->setToolTip(3, issue.value("rawMessage").toString(issue["message"].toString()));
    row->setData(0, Qt::UserRole, issue["id"]);
    row->setData(1, Qt::UserRole, issue["field"]);
  }
  m_problems->setVisible(m_problems->topLevelItemCount() > 0);
}
void FlowEditor::watchCaseFiles() {
  const auto paths = m_watcher.files() + m_watcher.directories();
  if (!paths.isEmpty()) m_watcher.removePaths(paths);
  m_watchedDigests.clear();
  m_externalChanged = false;
  if (m_directory.isEmpty()) return;
  QStringList watch{m_directory};
  QDirIterator entries(m_directory, {"*.json", "*.ac"}, QDir::Files | QDir::NoSymLinks,
                       QDirIterator::Subdirectories);
  while (entries.hasNext() && m_watchedDigests.size() < 1024) {
    const QString path = entries.next();
    if (PackageInputs::excluded(QDir(m_directory).relativeFilePath(path))) continue;
    m_watchedDigests[path] = watchSignature(path);
    watch << path;
    const QString directory = QFileInfo(path).absolutePath();
    if (!watch.contains(directory)) watch << directory;
  }
  m_watcher.addPaths(watch);
}
/// @brief 一个在途诊断合并后续修改；返回时同时核对用例、路径、文档和修订。
void FlowEditor::preview() {
  const auto revision = ++m_revision;
  if (m_path.isEmpty()) {
    updateProblems();
    return;
  }
  if (m_externalChanged || !m_contextValid) {
    m_status->setText(QStringLiteral("磁盘已变化，请重新载入；未覆盖当前编辑"));
    return;
  }
  if (m_analysisRunning) {
    m_analysisPending = true;
    return;
  }
  const auto value = document(), config = m_config;
  const auto api = m_api;
  const QString root = m_directory, path = m_path, entryPath = m_entryPath;
  struct Analysis {
    QString source, error;
    QJsonArray issues, map;
  };
  auto *watcher = new QFutureWatcher<Analysis>(this);
  m_analysisRunning = true;
  m_analysisPending = false;
  connect(watcher, &QFutureWatcher<Analysis>::finished, this,
          [this, watcher, revision, root, path, value] {
            const auto result = watcher->result();
            watcher->deleteLater();
            m_analysisRunning = false;
            // 旧用例、旧修订或外部变更后的结果不允许覆盖当前问题和调试映射。
            if (revision == m_revision && root == m_directory && path == m_path &&
                value == document() && !m_externalChanged && m_contextValid) {
              m_code->setPlainText(result.source);
              m_runtimeMap = result.map;
              m_indexDirty = true;
              updateProblems(result.issues);
              m_status->setText(result.error.isEmpty()
                                    ? (modified() ? QStringLiteral("流程有未保存修改")
                                                  : QStringLiteral("流程校验通过"))
                                    : QStringLiteral("可保存，运行前请完善：") + result.error);
            }
            if (m_analysisPending) {
              m_analysisPending = false;
              preview();
            }
          });
  watcher->setFuture(QtConcurrent::run([value, config, api, root, path, entryPath] {
    Analysis result;
    auto localConfig = config;
    if (path != entryPath) localConfig.remove("params");
    const QString relative = QDir(root).relativeFilePath(path);
    try {
      const auto compiled = FlowCompiler::compile(value, localConfig, api, root, relative);
      result.source = compiled.source;
      if (path == entryPath)
        result.map = compiled.sourceMap;
      else {
        QJsonObject entry;
        QString error;
        if (readJsonObject(entryPath, 4 * 1024 * 1024, &entry, &error))
          result.map = FlowCompiler::compile(entry, config, api, root,
                                             QDir(root).relativeFilePath(entryPath),
                                             {{QFileInfo(path).canonicalFilePath(), value}})
                           .sourceMap;
      }
    } catch (const Error &error) {
      result.error = FlowCompiler::diagnosticMessage(error.kind, error.message);
      result.issues = FlowCompiler::diagnose(value, localConfig, api, root, relative);
    } catch (const std::exception &error) {
      result.error = QString::fromUtf8(error.what());
    }
    return result;
  }));
}
bool FlowEditor::restoreDraft(QString *error) {
  if (m_readOnly) return false;
  m_editTimer.stop();
  QJsonObject flow;
  if (m_path.isEmpty() ||
      !m_drafts.restore(m_path, digest(fileBytes(m_path)), &flow, error, {}, &m_pendingInputs))
    return false;
  m_propertyStep.clear();
  rebuild(flow);
  changed();
  properties();
  return true;
}
void FlowEditor::chooseDraft() {
  if (m_readOnly) return;
  flushProperties();
  if (m_editTimer.isActive()) saveDraft();
  QDialog dialog(this);
  auto frame =
      beginConfigDialog(&dialog, QStringLiteral("选择草稿：确定恢复匹配版本，旧版本可先另存副本"));
  auto *tree = AuiTree::createListTree();
  tree->setParent(&dialog);
  tree->setHeaderLabels(
      {QStringLiteral("保存时间"), QStringLiteral("源文件"), QStringLiteral("状态")});
  frame.contentLayout->addWidget(tree);
  auto *preview = new QPlainTextEdit(&dialog);
  preview->setReadOnly(true);
  frame.contentLayout->addWidget(preview);
  auto reload = [&] {
    tree->clear();
    for (const auto &value : m_drafts.candidates(m_path, digest(fileBytes(m_path)))) {
      const auto data = value.toObject();
      auto *row = new QTreeWidgetItem(tree);
      row->setText(0, data["savedAt"].toString());
      row->setText(
          1, data["matches"].toBool() ? QStringLiteral("匹配") : QStringLiteral("旧版本/内容损坏"));
      row->setText(2, data["available"].toBool() ? QStringLiteral("可查看")
                                                 : QStringLiteral("其他窗口占用"));
      row->setData(0, Qt::UserRole, data);
    }
    if (tree->topLevelItemCount()) tree->setCurrentItem(tree->topLevelItem(0));
  };
  connect(tree, &QTreeWidget::itemSelectionChanged, &dialog, [&] {
    if (!tree->currentItem()) {
      preview->clear();
      return;
    }
    const auto data = tree->currentItem()->data(0, Qt::UserRole).toJsonObject();
    QJsonObject flow;
    QString error;
    if (m_drafts.read(data["path"].toString(), &flow, &error))
      preview->setPlainText(QString::fromUtf8(QJsonDocument(flow).toJson()).left(100000));
    else
      preview->setPlainText(error);
  });
  auto *copy = makeCompactButton(QStringLiteral("另存选中草稿副本"), &dialog);
  auto *remove = makeCompactButton(QStringLiteral("删除选中草稿"), &dialog);
  frame.contentLayout->addWidget(copy);
  frame.contentLayout->addWidget(remove);
  connect(copy, &QPushButton::clicked, &dialog, [&] {
    if (!tree->currentItem()) return;
    QJsonObject flow;
    QString error;
    const auto data = tree->currentItem()->data(0, Qt::UserRole).toJsonObject();
    if (!m_drafts.read(data["path"].toString(), &flow, &error)) {
      emit message(error);
      return;
    }
    const QString path =
        QFileDialog::getSaveFileName(&dialog, QStringLiteral("草稿副本"),
                                     QDir(m_directory).filePath("recovered.flow.json"), "*.json");
    if (path.isEmpty()) return;
    QString copyError;
    if (!saveCopy(path, flow, &copyError)) emit message(copyError);
  });
  connect(remove, &QPushButton::clicked, &dialog, [&] {
    if (!tree->currentItem()) return;
    const auto data = tree->currentItem()->data(0, Qt::UserRole).toJsonObject();
    if (!data["available"].toBool() ||
        !AuiMessageBox::confirm(&dialog, QStringLiteral("删除草稿"),
                                QStringLiteral("删除当前选择的恢复文件？")))
      return;
    QString error;
    if (!m_drafts.remove(data["path"].toString(), &error)) emit message(error);
    reload();
  });
  finishConfigDialog(&dialog, frame);
  reload();
  dialog.resize(780, 540);
  while (dialog.exec() == QDialog::Accepted) {
    if (!tree->currentItem()) continue;
    const auto data = tree->currentItem()->data(0, Qt::UserRole).toJsonObject();
    QJsonObject flow;
    QString error;
    if (!data["matches"].toBool() || !data["available"].toBool()) {
      AuiMessageBox::show(&dialog, QStringLiteral("无法直接恢复"),
                          QStringLiteral("请选择匹配且未占用的草稿；旧版本可另存副本进行合并"));
      continue;
    }
    if (!m_drafts.restore(m_path, digest(fileBytes(m_path)), &flow, &error, data["path"].toString(),
                          &m_pendingInputs)) {
      AuiMessageBox::show(&dialog, QStringLiteral("未恢复"), error);
      continue;
    }
    m_propertyStep.clear();
    rebuild(flow);
    changed();
    properties();
    return;
  }
}
void FlowEditor::returnToEntry() {
  if (m_readOnly || !resolvePendingEdits()) return;
  if (m_directory.isEmpty() || m_path == m_entryPath) return;
  QString error;
  if (modified() && !save(&error)) {
    emit message(error);
    return;
  }
  const QString directory = m_directory;
  m_directory.clear();
  openCase(directory);
}
void FlowEditor::editSubflow() {
  if (m_readOnly || !resolvePendingEdits()) return;
  auto *item = m_tree->currentItem();
  if (!item) return;
  const auto step = item->data(0, Qt::UserRole).toJsonObject();
  if (step["type"] != "subflow") {
    emit message(QStringLiteral("请先选择调用可视化子流程步骤"));
    return;
  }
  const QString relative = step["args"].toObject()["file"].toString();
  const QString absolute = QDir::cleanPath(QDir(m_directory).absoluteFilePath(relative));
  const QString parent = QFileInfo(QFileInfo(absolute).absolutePath()).canonicalFilePath();
  const QString root = QFileInfo(m_directory).canonicalFilePath();
  if (relative.isEmpty() || QDir::isAbsolutePath(relative) || relative.split('/').contains("..") ||
      (parent != root && !parent.startsWith(root + '/', Qt::CaseInsensitive))) {
    emit message(QStringLiteral("请选择当前包内、父目录已经存在的子流程路径"));
    return;
  }
  if (!QFileInfo::exists(absolute)) {
    if (!AuiMessageBox::confirm(this, QStringLiteral("创建子流程"),
                                QStringLiteral("创建 %1？").arg(relative)))
      return;
    QSaveFile file(absolute);
    const auto data = QJsonDocument(QJsonObject{{"schemaVersion", 1},
                                                {"id", "subflow"},
                                                {"variables", QJsonObject{}},
                                                {"steps", QJsonArray{}}})
                          .toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
      emit message(QStringLiteral("无法创建子流程"));
      return;
    }
    acceptLocalWrite(absolute);
  }
  QString error;
  if (modified() && !save(&error)) {
    emit message(error);
    return;
  }
  QJsonObject document;
  if (!readJsonObject(absolute, 4 * 1024 * 1024, &document, &error)) {
    emit message(error);
    return;
  }
  try {
    FlowCompiler::validateEditable(document);
  } catch (const Error &failure) {
    emit message(failure.message);
    return;
  }
  m_path = absolute;
  m_diskDigest = digest(fileBytes(absolute));
  rebuild(document);
  m_documentModel.reset(this->document());
  properties();
  m_status->setText(QStringLiteral("正在编辑子流程 %1；运行按钮执行整个用例").arg(relative));
}
void FlowEditor::restoreHistory(int delta) {
  if (m_readOnly) return;
  flushProperties();
  QJsonObject value;
  if (!m_documentModel.move(delta, &value)) return;
  rebuild(value);
  saveDraft();
  preview();
  properties();
}
void FlowEditor::appendTemplateCheck(const QString &target) {
  if (m_readOnly || m_path.isEmpty()) return;
  m_tree->setCurrentItem(nullptr);
  appendAction("assertTemplate");
  updateSelected([&](QJsonObject &node) { node["target"] = target; });
  properties();
}
void FlowEditor::appendTargetSequence(const QString &target) {
  if (m_readOnly || m_path.isEmpty()) return;
  // 插入到根序列，避免引导意外把后续动作放入已选条件或循环。
  m_tree->clearSelection();
  m_tree->setCurrentItem(nullptr);
  appendAction("waitTemplate");
  updateSelected([&](QJsonObject &node) { node["target"] = target; });
  m_tree->setCurrentItem(nullptr);
  appendAction("tapTarget");
  updateSelected([&](QJsonObject &node) { node["target"] = target; });
  m_tree->setCurrentItem(nullptr);
  appendAction("saveEvidence", {{"tag", QStringLiteral("目标点击后")}});
  properties();
}
void FlowEditor::appendAction(const QString &type, const QJsonObject &args) {
  if (m_readOnly) return;
  if (m_path.isEmpty()) {
    emit message(QStringLiteral("请先新建可视化用例"));
    return;
  }
  QJsonObject step;
  for (const auto &value : FlowCompiler::actions())
    if (value.toObject()["type"] == type) step = value.toObject();
  if (step.isEmpty()) return;
  step["id"] = newId();
  if (!args.isEmpty()) step["args"] = args;
  auto *parent = m_tree->currentItem();
  if (parent) {
    const QString selected = parent->data(0, Qt::UserRole).toJsonObject()["type"].toString();
    if (selected != "if" && selected != "repeat" && selected != "until" && selected != "__else")
      parent = parent->parent();
  }
  {
    QScopedValueRollback<bool> guard(m_loading, true);
    populate(QJsonArray{step}, parent);
  }
  changed();
  QTreeWidgetItemIterator iterator(m_tree);
  while (*iterator) {
    if ((*iterator)->data(0, Qt::UserRole).toJsonObject()["id"] == step["id"])
      m_tree->setCurrentItem(*iterator);
    ++iterator;
  }
}
QJsonObject FlowEditor::selectedNode() const {
  return m_tree->currentItem() ? m_tree->currentItem()->data(0, Qt::UserRole).toJsonObject()
                               : QJsonObject{};
}
void FlowEditor::appendRecorded(const QString &type, const QJsonObject &args,
                                const QJsonObject &recording) {
  if (m_readOnly) return;
  appendAction(type, args);
  updateSelected([&](QJsonObject &node) { node["recording"] = recording; });
}
void FlowEditor::convertSelectedTarget(const QString &target) {
  updateSelected([&](QJsonObject &node) {
    node["type"] = "tapTarget";
    node["target"] = target;
    node["args"] = QJsonObject{};
    node["name"] = QStringLiteral("点击 ") + target;
  });
  properties();
}
void FlowEditor::updateSelected(const std::function<void(QJsonObject &)> &change) {
  auto *item = m_tree->currentItem();
  const QString owner = sender() ? sender()->property("flowOwnerId").toString() : QString();
  if (!owner.isEmpty()) {
    QTreeWidgetItemIterator iterator(m_tree);
    item = nullptr;
    while (*iterator) {
      if ((*iterator)->data(0, Qt::UserRole).toJsonObject()["id"] == owner) {
        item = *iterator;
        break;
      }
      ++iterator;
    }
  }
  if (!item || m_loading || m_readOnly) return;
  auto value = item->data(0, Qt::UserRole).toJsonObject();
  if (value["type"] == "__else") return;
  change(value);
  {
    QScopedValueRollback<bool> guard(m_loading, true);
    item->setData(0, Qt::UserRole, value);
    item->setText(0, value.value("name").toString(value["type"].toString()));
  }
  changed();
}
void FlowEditor::indexSteps() {
  if (!m_indexDirty) return;
  m_items.clear();
  m_runtimeSources.clear();
  QTreeWidgetItemIterator it(m_tree);
  while (*it) {
    m_items.insert((*it)->data(0, Qt::UserRole).toJsonObject()["id"].toString(), *it);
    ++it;
  }
  for (const auto &value : m_runtimeMap) {
    const auto map = value.toObject();
    if (QDir(m_directory).filePath(map["flow"].toString()) == m_path)
      m_runtimeSources.insert(map["stepId"].toString(), map["sourceStepId"].toString());
  }
  m_indexDirty = false;
}
QString FlowEditor::stepName(const QString &runtimeId) {
  indexSteps();
  auto *item = m_items.value(m_runtimeSources.value(runtimeId, runtimeId));
  return item ? item->text(0) : runtimeId;
}
void FlowEditor::reportInputFailure(const QJsonObject &diagnostic) {
  const auto detail = diagnostic["details"].toObject();
  updateProblems(QJsonArray{QJsonObject{{"id", detail["stepId"]},
                                        {"field", detail["path"]},
                                        {"severity", QStringLiteral("输入错误")},
                                        {"message", diagnostic["message"]},
                                        {"rawMessage", diagnostic["kind"]}}});
}
void FlowEditor::focusFirstProblem() {
  if (m_problems->topLevelItemCount()) {
    auto *item = m_problems->topLevelItem(0);
    m_problems->setCurrentItem(item);
    emit m_problems->itemClicked(item, 0);
  } else
    emit message(QStringLiteral("当前问题面板没有可定位步骤，请查看检查详情"));
}
/// @brief 问题面板与离线自检共用定位路径，跨流程不绕过未提交内容保护。
bool FlowEditor::focusProblem(const QString &flow, const QString &step, const QString &field,
                              QString *error) {
  const QString root = QFileInfo(m_directory).canonicalFilePath();
  const QString path = QFileInfo(QDir(m_directory).filePath(flow)).canonicalFilePath();
  if (m_directory.isEmpty() || root.isEmpty() || step.isEmpty() || path.isEmpty() ||
      containsLinkedComponent(QDir(m_directory).filePath(flow)) ||
      !path.startsWith(root + '/', Qt::CaseInsensitive)) {
    if (error) *error = QStringLiteral("该问题没有可定位的包内流程步骤，请查看检查详情");
    return false;
  }
  if (path != QFileInfo(m_path).canonicalFilePath()) {
    if (m_readOnly || !contextCurrent(error)) return false;
    QJsonObject document;
    QString reason;
    if (!readJsonObject(path, 4 * 1024 * 1024, &document, &reason)) {
      if (error) *error = reason;
      return false;
    }
    try {
      FlowCompiler::validateEditable(document);
    } catch (const Error &failure) {
      if (error) *error = failure.message;
      return false;
    }
    // 候选流程中先确认目标仍存在，失败不重建树或改变用户正在查看的流程。
    std::function<bool(const QJsonArray &)> containsStep = [&](const QJsonArray &steps) {
      for (const auto &value : steps) {
        const auto node = value.toObject();
        if (node["id"] == step || containsStep(node["children"].toArray()) ||
            containsStep(node["elseSteps"].toArray()))
          return true;
      }
      return false;
    };
    if (!containsStep(document["steps"].toArray())) {
      if (error) *error = QStringLiteral("问题步骤已不存在，请重新检查");
      return false;
    }
    const auto candidateDigest = digest(fileBytes(path));
    if (!resolvePendingEdits() || !contextCurrent(error)) return false;
    if (digest(fileBytes(path)) != candidateDigest) {
      if (error) *error = QStringLiteral("定位期间流程已变化，请重新检查");
      return false;
    }
    m_propertyStep.clear();
    m_pendingInputs = {};
    m_path = path;
    m_diskDigest = candidateDigest;
    rebuild(document);
    m_documentModel.reset(this->document());
    preview();
  }
  indexSteps();
  auto *item = m_items.value(step);
  if (!item) {
    if (error) *error = QStringLiteral("问题步骤已不存在或编辑内容已变化，请重新检查");
    return false;
  }
  m_tree->setCurrentItem(item);
  m_tree->scrollToItem(item);
  properties();
  auto *widget = m_properties->findChild<QWidget *>("flowArg_" + field);
  if (!widget && field == "condition.value")
    widget = m_properties->findChild<QWidget *>("flowConditionValue");
  if (widget) widget->setFocus(Qt::OtherFocusReason);
  return true;
}
void FlowEditor::setFollowExecution(bool value) {
  m_followExecution = value;
  if (!value || m_followStep.isEmpty()) return;
  indexSteps();
  if (auto *item = m_items.value(m_followStep)) m_tree->scrollToItem(item);
}
bool FlowEditor::showStep(const QString &stepId, const QString &state) {
  indexSteps();
  const QString sourceId = m_runtimeSources.value(stepId, stepId);
  auto *item = m_items.value(sourceId);
  if (!item) return false;
  const QSignalBlocker blocker(m_tree);
  if (!state.isEmpty()) m_followStep = sourceId;
  if (item->text(1) == state) return true;
  item->setText(1, state);
  if (m_problems) {
    for (int i = m_problems->topLevelItemCount() - 1; i >= 0; --i) {
      auto *row = m_problems->topLevelItem(i);
      if (row->data(2, Qt::UserRole).toBool() && row->data(0, Qt::UserRole) == sourceId)
        delete m_problems->takeTopLevelItem(i);
    }
    if (state.startsWith(QStringLiteral("失败"))) {
      auto *row = new QTreeWidgetItem(m_problems);
      row->setText(0, QStringLiteral("运行失败"));
      row->setText(1, item->text(0));
      row->setText(3, state);
      row->setData(0, Qt::UserRole, sourceId);
      row->setData(2, Qt::UserRole, true);
    }
    m_problems->setVisible(m_problems->topLevelItemCount() > 0);
  }
  if (m_followExecution && !state.isEmpty()) m_tree->scrollToItem(item);
  return true;
}
void FlowEditor::flushProperties() {
  // 菜单动作和离屏窗口不一定触发焦点离开；保存前主动提交实际编辑过的文本。
  for (auto *edit : m_properties->findChildren<QLineEdit *>()) {
    if (!edit->isModified()) continue;
    edit->setModified(false);
    QMetaObject::invokeMethod(edit, "editingFinished", Qt::DirectConnection);
  }
  auto *focused = QApplication::focusWidget();
  if (focused && m_properties->isAncestorOf(focused)) focused->clearFocus();
  capturePendingInputs();
}
/// @brief 保存当前属性中的非法原文，合法值仍由原提交路径进入文档和撤销历史。
void FlowEditor::capturePendingInputs() {
  if (m_propertyStep.isEmpty() || m_loading || m_path.isEmpty()) return;
  QJsonObject fields;
  for (auto *number : m_properties->findChildren<AuiNumberEdit *>()) {
    if (!number->isVisibleTo(m_properties) || number->readNumber(nullptr)) continue;
    QWidget *field = number;
    while (field && !field->objectName().startsWith("flowArg_")) field = field->parentWidget();
    if (field) fields[field->objectName()] = number->text();
  }
  if (auto *field = m_properties->findChild<QLineEdit *>("flowConditionValue"))
    if (field->property("flowInvalidNumber").toBool()) fields["condition.value"] = field->text();
  if (fields.isEmpty())
    m_pendingInputs.remove(m_propertyStep);
  else
    m_pendingInputs[m_propertyStep] = fields;
}
QJsonArray FlowEditor::pendingInputProblems() const {
  QJsonArray result;
  QTreeWidgetItemIterator it(m_tree);
  while (*it) {
    const auto node = (*it)->data(0, Qt::UserRole).toJsonObject();
    const auto pending = m_pendingInputs[node["id"].toString()].toObject();
    for (auto field = pending.begin(); field != pending.end(); ++field)
      result.append(QJsonObject{
          {"id", node["id"]},
          {"name", node["name"]},
          {"field", field.key().startsWith("flowArg_") ? field.key().mid(8) : field.key()},
          {"message",
           QStringLiteral("数值输入无效，原始文本已保留：") + field.value().toString()}});
    ++it;
  }
  return result;
}
/// @brief 副本成功提交才登记本机写入；保留对其他文件的真正外部冲突。
bool FlowEditor::saveCopy(const QString &path, const QJsonObject &flow, QString *error) {
  const QString target = QFileInfo(path).absoluteFilePath();
  if (target == QFileInfo(m_path).absoluteFilePath() ||
      QStringList{"manifest.json", "case.json"}.contains(QFileInfo(path).fileName())) {
    if (error) *error = QStringLiteral("副本不能覆盖当前流程或用例配置，请选择新文件名");
    return false;
  }
  QSaveFile file(path);
  const auto bytes = QJsonDocument(flow).toJson();
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
    if (error) *error = QStringLiteral("流程副本保存失败");
    return false;
  }
  acceptLocalWrite(target);
  emit message(QStringLiteral("已保存副本，当前编辑入口不变：") + target);
  return true;
}
void FlowEditor::properties() {
  m_properties->setEnabled(!m_readOnly);
  flushProperties();
  QScopedValueRollback<bool> guard(m_loading, true);
  while (auto *item = m_form->takeAt(0)) {
    if (item->widget()) {
      item->widget()->setParent(nullptr);
      item->widget()->deleteLater();
    }
    delete item;
  }
  auto *selected = m_tree->currentItem();
  if (!selected) {
    m_propertyStep.clear();
    return;
  }
  const auto step = selected->data(0, Qt::UserRole).toJsonObject();
  m_propertyStep = step["id"].toString();
  if (step["type"] == "__else") return;
  auto *name = new QLineEdit(step["name"].toString(), m_properties);
  name->setObjectName("flowStepName");
  m_form->addRow(QStringLiteral("名称"), name);
  connect(name, &QLineEdit::editingFinished, this, [this, name] {
    updateSelected([&](QJsonObject &value) { value["name"] = name->text(); });
  });
  if (step.contains("target")) {
    auto *target = AuiComboBox::create(m_properties);
    target->setObjectName("flowArg_target");
    target->addItem(QStringLiteral("请选择目标图片"), "");
    const auto images = m_config["templates"].toObject();
    for (auto it = images.begin(); it != images.end(); ++it)
      target->addItem(QIcon(QDir(m_directory).filePath(it.value().toObject()["path"].toString())),
                      it.value().toObject().value("displayName").toString(it.key()), it.key());
    target->setCurrentIndex(qMax(0, target->findData(step["target"].toString())));
    m_form->addRow(QStringLiteral("目标图片"), target);
    connect(target, &QComboBox::activated, this, [this, target] {
      updateSelected(
          [&](QJsonObject &value) { value["target"] = target->currentData().toString(); });
    });
    auto *state = AuiComboBox::create(m_properties);
    state->addItem(QStringLiteral("出现"), "present");
    state->addItem(QStringLiteral("消失"), "absent");
    state->setCurrentIndex(step["state"] == "absent" ? 1 : 0);
    if (step["type"] != "tapTarget") {
      m_form->addRow(QStringLiteral("目标状态"), state);
      connect(state, &QComboBox::activated, this, [this, state] {
        updateSelected(
            [&](QJsonObject &value) { value["state"] = state->currentData().toString(); });
      });
    } else
      state->deleteLater();
  }
  for (const auto &key : {"timeoutMs", "count", "retry"}) {
    if (!step.contains(key) && QString(key) != "retry") continue;
    if (QString(key) == "retry" && !FlowCompiler::canRetry(step["type"].toString())) {
      if (step[key].toInt() > 0) {
        auto *clear = new QPushButton(QStringLiteral("移除不安全的旧重试设置"), m_properties);
        AuiButton::applyCompactDialogButtonStyle(clear);
        m_form->addRow(clear);
        connect(clear, &QPushButton::clicked, this, [this] {
          updateSelected([](QJsonObject &node) { node.remove("retry"); });
          properties();
        });
      }
      continue;
    }
    auto *number = AuiSpinBox::create(m_properties);
    number->setRange(QString(key) == "retry" ? 0 : 1,
                     QString(key) == "retry" ? 1 : (QString(key) == "count" ? 1000 : 60000));
    number->setValue(step[key].toInt());
    m_form->addRow(QString(key) == "timeoutMs"
                       ? QStringLiteral("超时（毫秒）")
                       : (QString(key) == "count" ? QStringLiteral("次数上限")
                                                  : QStringLiteral("失败重试次数")),
                   number);
    connect(number, &QSpinBox::valueChanged, this, [this, number, key] {
      updateSelected([&](QJsonObject &value) { value[key] = number->value(); });
    });
  }
  const QMap<QString, QString> labels{{"x", "横坐标"},
                                      {"y", "纵坐标"},
                                      {"x1", "起点 X"},
                                      {"y1", "起点 Y"},
                                      {"x2", "终点 X"},
                                      {"y2", "终点 Y"},
                                      {"durationMs", "时长（100–2000ms）"},
                                      {"ms", "等待毫秒"},
                                      {"code", "按键（BACK/HOME）"},
                                      {"text", "英文数字文本"},
                                      {"package", "游戏包名"},
                                      {"tag", "证据名称"},
                                      {"file", "包内脚本路径"},
                                      {"function", "导出函数"},
                                      {"name", "变量名"},
                                      {"value", "变量值"}};
  const auto args = step["args"].toObject();
  for (auto it = args.begin(); it != args.end(); ++it) {
    const QString key = it.key();
    if (key != "file" && key != "function" && key != "name" && key != "inputs") {
      auto *editor = createFlowValueEditor(m_properties, this, it.value(), m_variables,
                                           [this, key](const QJsonValue &field) {
                                             updateSelected([&](QJsonObject &node) {
                                               auto args = node["args"].toObject();
                                               args[key] = field;
                                               node["args"] = args;
                                             });
                                           });
      if (QStringList{"x", "y", "x1", "y1", "x2", "y2", "durationMs", "ms", "timeoutMs", "minCount",
                      "maxCount", "intervalMs", "stableFrames", "stableNewFrames", "maxAgeMs"}
              .contains(key))
        for (auto *number : editor->findChildren<AuiNumberEdit *>()) number->setIntegerOnly(true);
      editor->setObjectName("flowArg_" + key);
      m_form->addRow(labels.value(key, key), editor);
    } else if (key == "inputs") {
      continue;
    } else if (it.value().isDouble()) {
      auto *number = AuiSpinBox::create(m_properties);
      number->setObjectName("flowArg_" + key);
      if (QStringList{"x", "y", "x1", "y1", "x2", "y2"}.contains(key))
        number->setRange(0, 32768);
      else if (key == "durationMs")
        number->setRange(100, 2000);
      else
        number->setRange(-32768, 3600000);
      number->setValue(it.value().toInt());
      m_form->addRow(labels.value(key, key), number);
      connect(number, &QSpinBox::valueChanged, this, [this, key, number] {
        updateSelected([&](QJsonObject &value) {
          auto args = value["args"].toObject();
          args[key] = number->value();
          value["args"] = args;
        });
      });
    } else {
      auto *edit = new QLineEdit(it.value().toString(), m_properties);
      m_form->addRow(labels.value(key, key), edit);
      if (key == "file") {
        auto *browse = makeCompactButton(QStringLiteral("选择包内文件"), m_properties);
        m_form->addRow(browse);
        connect(browse, &QPushButton::clicked, this, [this, edit] {
          const QString path =
              QFileDialog::getOpenFileName(this, QStringLiteral("选择包内流程或脚本"), m_directory);
          if (path.isEmpty()) return;
          const QString relative = QDir(m_directory).relativeFilePath(path);
          if (relative.startsWith("../") || QDir::isAbsolutePath(relative)) {
            emit message(QStringLiteral("请选择当前用例包内文件"));
            return;
          }
          edit->setText(relative);
          updateSelected([&](QJsonObject &node) {
            auto args = node["args"].toObject();
            args["file"] = relative;
            node["args"] = args;
          });
          properties();
        });
      }
      connect(edit, &QLineEdit::editingFinished, this, [this, key, edit] {
        updateSelected([&](QJsonObject &value) {
          auto args = value["args"].toObject();
          args[key] = edit->text();
          value["args"] = args;
        });
      });
    }
  }
  if (step["type"] == "subflow") {
    QJsonObject child;
    QString error;
    const QString relative = args["file"].toString();
    const QString root = QFileInfo(m_directory).canonicalFilePath();
    const QString path = QFileInfo(QDir(root).filePath(relative)).canonicalFilePath();
    if (path.startsWith(root + '/', Qt::CaseInsensitive) &&
        readJsonObject(path, 4 * 1024 * 1024, &child, &error)) {
      const auto defaults = child["variables"].toObject(), inputs = args["inputs"].toObject();
      for (auto it = defaults.begin(); it != defaults.end(); ++it) {
        const QString key = it.key();
        if (it.value().isObject() || it.value().isArray()) continue;
        auto *editor = createFlowValueEditor(
            m_properties, this, (inputs.contains(key) ? inputs.value(key) : it.value()),
            m_variables, [this, key](const QJsonValue &field) {
              updateSelected([&](QJsonObject &node) {
                auto args = node["args"].toObject();
                auto inputs = args["inputs"].toObject();
                inputs[key] = field;
                args["inputs"] = inputs;
                node["args"] = args;
              });
            });
        m_form->addRow(QStringLiteral("子流程输入：") + key, editor);
      }
    }
  }
  if (step.contains("condition")) {
    const auto condition = step["condition"].toObject();
    auto *kind = AuiComboBox::create(m_properties);
    kind->setObjectName("flowConditionKind");
    kind->addItems(
        {QStringLiteral("变量比较"), QStringLiteral("图片存在"), QStringLiteral("图片消失")});
    kind->setCurrentIndex(condition.contains("target") ? (condition["state"] == "absent" ? 2 : 1)
                                                       : 0);
    m_form->addRow(QStringLiteral("判断方式"), kind);
    auto *target = AuiComboBox::create(m_properties);
    for (const auto &key : m_config["templates"].toObject().keys()) target->addItem(key, key);
    target->setCurrentText(condition["target"].toString());
    m_form->addRow(QStringLiteral("判断图片"), target);
    auto *variable = AuiComboBox::create(m_properties);
    variable->setEditable(true);
    variable->addItems(m_variables.keys());
    variable->setCurrentText(condition["variable"].toString());
    m_form->addRow(QStringLiteral("条件变量/字段"), variable);
    auto *op = AuiComboBox::create(m_properties);
    const QStringList keys{"eq", "ne", "gt", "ge", "lt", "le"},
        names{QStringLiteral("等于"),     QStringLiteral("不等于"), QStringLiteral("大于"),
              QStringLiteral("大于等于"), QStringLiteral("小于"),   QStringLiteral("小于等于")};
    for (int index = 0; index < keys.size(); ++index) op->addItem(names[index], keys[index]);
    op->setCurrentIndex(qMax(0, op->findData(condition["op"].toString())));
    m_form->addRow(QStringLiteral("比较"), op);
    const auto current = condition["value"];
    auto *type = AuiComboBox::create(m_properties);
    type->addItems({QStringLiteral("数字"), QStringLiteral("文本"), QStringLiteral("是/否")});
    type->setCurrentIndex(current.isBool() ? 2 : (current.isString() ? 1 : 0));
    m_form->addRow(QStringLiteral("预期值类型"), type);
    auto *expected = new QLineEdit(
        current.isDouble() ? QString::number(current.toDouble(), 'g', 17) : current.toString(),
        m_properties);
    expected->setObjectName("flowConditionValue");
    m_form->addRow(QStringLiteral("预期值"), expected);
    auto *boolean = AuiComboBox::create(m_properties);
    boolean->addItem(QStringLiteral("是"), true);
    boolean->addItem(QStringLiteral("否"), false);
    boolean->setCurrentIndex(current.toBool() ? 0 : 1);
    m_form->addRow(QStringLiteral("预期布尔值"), boolean);
    auto update = [this, kind, target, variable, op, type, expected, boolean] {
      expected->setProperty("flowInvalidNumber", false);
      updateSelected([&](QJsonObject &value) {
        if (kind->currentIndex() != 0) {
          value["condition"] =
              QJsonObject{{"target", target->currentData().toString()},
                          {"state", kind->currentIndex() == 1 ? "present" : "absent"}};
        } else {
          QJsonValue comparison = expected->text();
          if (type->currentIndex() == 0) {
            double number = 0;
            if (!AuiNumberEdit::parseNumber(expected->text(), &number)) {
              expected->setProperty("flowInvalidNumber", true);
              m_editTimer.start();
              return;
            }
            comparison = number;
          } else if (type->currentIndex() == 2)
            comparison = boolean->currentData().toBool();
          value["condition"] = QJsonObject{{"variable", variable->currentText()},
                                           {"op", op->currentData().toString()},
                                           {"value", comparison}};
        }
      });
    };
    auto enabled = [kind, target, variable, op, type, expected, boolean] {
      const bool numeric = kind->currentIndex() == 0;
      target->setEnabled(!numeric);
      variable->setEnabled(numeric);
      op->setEnabled(numeric);
      type->setEnabled(numeric);
      expected->setEnabled(numeric && type->currentIndex() != 2);
      boolean->setEnabled(numeric && type->currentIndex() == 2);
    };
    enabled();
    connect(kind, &QComboBox::activated, this, [update, enabled] {
      enabled();
      update();
    });
    connect(type, &QComboBox::activated, this, [update, enabled] {
      enabled();
      update();
    });
    connect(target, &QComboBox::activated, this, update);
    connect(variable, &QComboBox::currentTextChanged, this, update);
    connect(op, &QComboBox::activated, this, update);
    connect(expected, &QLineEdit::editingFinished, this, update);
    connect(boolean, &QComboBox::activated, this, update);
  }
  auto *output = AuiComboBox::create(m_properties);
  output->addItem(QStringLiteral("不保存"), "");
  for (const auto &key : m_variables.keys()) output->addItem(key, key);
  output->setCurrentIndex(qMax(0, output->findData(step["saveAs"].toString())));
  m_form->addRow(QStringLiteral("输出保存到变量"), output);
  connect(output, &QComboBox::activated, this, [this, output] {
    updateSelected([&](QJsonObject &value) {
      if (output->currentData().toString().isEmpty())
        value.remove("saveAs");
      else
        value["saveAs"] = output->currentData().toString();
    });
  });
  for (auto *number : m_properties->findChildren<AuiNumberEdit *>())
    connect(number, &QLineEdit::textEdited, this, [this] { m_editTimer.start(); });
  for (auto *widget : m_properties->findChildren<QWidget *>())
    widget->setProperty("flowOwnerId", step["id"].toString());
  const auto pending = m_pendingInputs[m_propertyStep].toObject();
  for (auto it = pending.begin(); it != pending.end(); ++it) {
    if (it.key() == "condition.value") {
      if (auto *field = m_properties->findChild<QLineEdit *>("flowConditionValue")) {
        field->setText(it.value().toString());
        field->setProperty("flowInvalidNumber", true);
      }
    } else if (auto *field = m_properties->findChild<QWidget *>(it.key())) {
      if (auto *number = field->findChild<AuiNumberEdit *>())
        number->setText(it.value().toString());
    }
  }
}
void FlowEditor::variablesDialog() {
  if (m_readOnly) return;
  QDialog dialog(this);
  auto frame = beginConfigDialog(&dialog, QStringLiteral("流程变量"));
  auto *layout = frame.contentLayout;
  auto *table = makeConfigTable({{QStringLiteral("名称"), QHeaderView::Interactive, 140},
                                 {QStringLiteral("类型"), QHeaderView::Interactive, 160},
                                 {QStringLiteral("初始值"), QHeaderView::Stretch, 0}},
                                &dialog, 200);
  layout->addWidget(table);
  auto add = [&](const QString &name, const QJsonValue &value) {
    const int row = table->rowCount();
    table->insertRow(row);
    table->setItem(row, 0, new QTableWidgetItem(name));
    table->item(row, 0)->setData(Qt::UserRole, value);
    auto *type = AuiComboBox::createForTable(table);
    type->addItems({QStringLiteral("数字"), QStringLiteral("文本"), QStringLiteral("布尔"),
                    QStringLiteral("对象（步骤输出）")});
    type->setCurrentIndex(value.isObject() ? 3 : (value.isBool() ? 2 : (value.isString() ? 1 : 0)));
    table->setCellWidget(row, 1, type);
    table->setItem(row, 2,
                   new QTableWidgetItem(value.isDouble()
                                            ? QString::number(value.toDouble(), 'g', 17)
                                            : (value.isBool() ? (value.toBool() ? "true" : "false")
                                                              : value.toString())));
  };
  for (auto it = m_variables.begin(); it != m_variables.end(); ++it) add(it.key(), it.value());
  auto *button = makeCompactButton(QStringLiteral("添加变量"), &dialog);
  layout->addWidget(button);
  connect(button, &QPushButton::clicked, &dialog,
          [&] { add("variable" + QString::number(table->rowCount() + 1), 0); });
  auto *remove = makeCompactButton(QStringLiteral("删除选中变量"), &dialog);
  layout->addWidget(remove);
  connect(remove, &QPushButton::clicked, &dialog, [table] {
    if (table->currentRow() >= 0) table->removeRow(table->currentRow());
  });
  finishConfigDialog(&dialog, frame, [&]() -> bool {
    if (m_readOnly) return false;
    QJsonObject variables;
    for (int row = 0; row < table->rowCount(); ++row) {
      const QString name = table->item(row, 0)->text(), text = table->item(row, 2)->text();
      const int type = qobject_cast<QComboBox *>(table->cellWidget(row, 1))->currentIndex();
      bool numberValid = false;
      double number = 0;
      numberValid = AuiNumberEdit::parseNumber(text, &number);
      static const QRegularExpression variableName("^[A-Za-z][A-Za-z0-9_]{0,63}$");
      if (!variableName.match(name).hasMatch() || variables.contains(name) ||
          (type == 0 && !numberValid) || (type == 2 && text != "true" && text != "false")) {
        table->setCurrentCell(row, 0);
        table->scrollToItem(table->item(row, 0));
        AuiMessageBox::show(
            &dialog, QStringLiteral("变量未保存"),
            QStringLiteral("第 %1 行：名称重复/非法，或初始值类型不正确").arg(row + 1));
        return false;
      }
      variables[name] =
          type == 3 ? QJsonValue(table->item(row, 0)->data(Qt::UserRole).toJsonValue().toObject())
                    : (type == 2 ? QJsonValue(text == "true")
                                 : (type == 1 ? QJsonValue(text) : QJsonValue(number)));
    }
    m_variables = variables;
    changed();
    properties();
    return true;
  });
  dialog.exec();
}
}  // namespace GameTest

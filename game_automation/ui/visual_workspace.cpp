/**
 * @file visual_workspace.cpp
 * @brief 连接与编辑的界面协调层：固定本次请求，再交接会话并投影执行证据。
 */
#include "visual_workspace.h"

#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QDirIterator>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QToolBar>
#include <QTreeWidget>
#include <QUuid>
#include <QVBoxLayout>
#include <QWidgetAction>
#include <QtConcurrent/QtConcurrentRun>
#include <utility>

#include "background_task.h"
#include "device_canvas.h"
#include "device_workspace_settings.h"
#include "flow_editor.h"
#include "game_automation/authoring/visual_assets.h"
#include "game_automation/common/json_io.h"
#include "game_automation/runner/game_types.h"
#include "parameter_dialog.h"
#include "runner_query.h"
#include "src/util/ui/component/aui_button.h"
#include "src/util/ui/component/aui_combo_box.h"
#include "src/util/ui/component/aui_config_dialog.h"
#include "src/util/ui/component/aui_input_dialog.h"
#include "src/util/ui/component/aui_message_box.h"
#include "src/util/ui/component/aui_spin_box.h"
#include "src/util/ui/component/aui_splitter.h"
#include "src/util/ui/component/aui_style.h"
#include "src/util/ui/component/aui_tool_bar.h"
#include "src/util/ui/component/aui_tree.h"

namespace GameTest {
VisualWorkspace::VisualWorkspace(QWidget *parent) : QWidget(parent), m_client(this) {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(4, 4, 4, 4);
  auto *connections = new QHBoxLayout;
  layout->addLayout(connections);
  m_install = AuiComboBox::create(this);
  m_install->setEditable(true);
  m_install->setMinimumContentsLength(20);
  m_install->addItem(QSettings().value("gamedev/ldplayerRoot").toString());
  connections->addWidget(new QLabel(QStringLiteral("雷电目录"), this));
  connections->addWidget(m_install, 1);
  auto button = [&](const QString &label, const QString &tooltip,
                    const std::function<void()> &callback) {
    auto *value = makeCompactButton(label, this);
    value->setToolTip(tooltip);
    connections->addWidget(value);
    m_editWidgets << value;
    connect(value, &QPushButton::clicked, this, callback);
    return value;
  };
  button(QStringLiteral("用例"), QStringLiteral("打开用例"), [this] {
    if (!locked()) emit openRequested();
  });
  button(QStringLiteral("目录"), QStringLiteral("选择包含 ldconsole.exe 与 adb.exe 的雷电目录"),
         [this] {
           const QString root = QFileDialog::getExistingDirectory(
               this, QStringLiteral("选择包含 ldconsole.exe 与 adb.exe 的雷电目录"));
           if (!root.isEmpty()) {
             m_install->setCurrentText(root);
             scan();
           }
         });
  button(QStringLiteral("引导"), QStringLiteral("首次使用与完整用例引导"), [this] { showGuide(); });
  button(QStringLiteral("刷新"), QStringLiteral("发现设备并刷新列表"), [this] { scan(); });
  button(QStringLiteral("启动"), QStringLiteral("启动当前实例"), [this] {
    if (m_client.connected() || locked() || m_discovery.state() != QProcess::NotRunning ||
        m_instances->currentIndex() < 0)
      return;
    m_discoveryBytes.clear();
    m_discovery.start(
        m_runner, {"--start-instance", m_install->currentText(), "--instance",
                   QString::number(m_instances->currentData().toJsonObject()["index"].toInt())});
    m_scanDeadline.start(15000);
  });
  m_instances = AuiComboBox::create(this);
  connections->addWidget(m_instances);
  m_serial = AuiComboBox::create(this);
  m_serial->setMinimumContentsLength(12);
  connections->addWidget(m_serial);
  m_connectButton =
      button(QStringLiteral("连接"), QStringLiteral("连接所选实例"), [this] { connectSelected(); });
  button(QStringLiteral("断开"), QStringLiteral("断开当前设备会话"), [this] {
    if (locked()) return;
    clearRestoreReservation();
    m_refresh.stop();
    m_client.stop();
  });
  connect(m_instances, &QComboBox::activated, this, [this] { selectInstance(); });
  connect(m_serial, &QComboBox::activated, this, [this] {
    const int row = m_instances->currentIndex();
    if (row < 0) return;
    auto item = m_instances->itemData(row).toJsonObject();
    item["serial"] = m_serial->currentData().toString();
    item["mapping"] = "manual";
    m_instances->setItemData(row, item);
    auto *device = m_devices->topLevelItem(row);
    if (device) {
      device->setData(0, Qt::UserRole, item);
      device->setText(2, item["serial"].toString());
    }
    if (device) device->setData(0, Qt::UserRole + 3, QString());
    rememberDevices();
    updateDeviceDetails();
    refreshState();
  });
  auto *split = new AuiSplitter(Qt::Horizontal, this);
  layout->addWidget(split, 1);
  auto *devices = new QWidget(split);
  auto *deviceLayout = new QVBoxLayout(devices);
  deviceLayout->setContentsMargins(0, 0, 0, 0);
  deviceLayout->addWidget(new QLabel(QStringLiteral("勾选批量运行设备；双击切换当前设备"), this));
  m_devices = AuiTree::createListTree();
  m_devices->setObjectName("visualDevices");
  m_devices->setHeaderLabels({QStringLiteral("雷电实例"), QStringLiteral("状态"),
                              QStringLiteral("实际串号"), QStringLiteral("分辨率方案"),
                              QStringLiteral("执行状态"), QStringLiteral("当前步骤")});
  deviceLayout->addWidget(m_devices);
  auto *parameters = makeCompactButton(QStringLiteral("运行参数"), devices);
  auto *deviceParameters = m_deviceParameters =
      makeCompactButton(QStringLiteral("设备参数"), devices);
  parameters->setToolTip(QStringLiteral("当前运行参数"));
  deviceParameters->setToolTip(QStringLiteral("选中设备参数"));
  deviceLayout->addWidget(parameters);
  deviceLayout->addWidget(deviceParameters);
  m_editWidgets << parameters << deviceParameters;
  connect(parameters, &QPushButton::clicked, this, [this] {
    if (!locked()) editRunParameters(this, m_flow->runVariables(), &m_parameters);
  });
  connect(deviceParameters, &QPushButton::clicked, this, [this] {
    auto *row = m_devices->currentItem();
    if (locked()) return;
    if (!row) {
      emit message(QStringLiteral("请先在设备列表选择一行"));
      return;
    }
    auto values = row->data(0, Qt::UserRole + 1).toJsonObject();
    if (editRunParameters(this, m_flow->runVariables(), &values)) {
      row->setData(0, Qt::UserRole + 1, values);
      updateDeviceDetails();
      rememberDevices();
    }
  });
  connect(m_devices, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item, int) {
    if (m_client.active()) {
      emit message(QStringLiteral("请先断开当前会话，再切换实例"));
      return;
    }
    const int index = m_devices->indexOfTopLevelItem(item);
    if (locked()) {
      const QString serial = item->data(0, Qt::UserRole).toJsonObject()["serial"].toString();
      for (const auto &value : m_executionTargets) {
        const auto target = value.toObject();
        if (target["adb"].toObject()["serial"] == serial) {
          emit targetSelected(target["id"].toString());
          return;
        }
      }
      emit message(QStringLiteral("该设备未参与本轮运行"));

      return;
    }
    m_instances->setCurrentIndex(index);
    selectInstance();
  });
  m_deviceDetails = new QLabel(devices);
  m_deviceDetails->setWordWrap(true);
  deviceLayout->addWidget(m_deviceDetails);
  connect(m_devices, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *row) {
    if (!row || locked() || m_syncingSelection) return;
    if (m_client.active()) {
      updateDeviceDetails();
      return;
    }
    const QSignalBlocker blocker(m_instances);
    m_instances->setCurrentIndex(m_devices->indexOfTopLevelItem(row));
    if (!m_client.active()) selectInstance();
    updateDeviceDetails();
  });
  m_scope = AuiComboBox::create(devices);
  m_scope->setObjectName("visualRunScope");
  m_scope->addItem(QStringLiteral("运行当前设备"), "current");
  m_scope->addItem(QStringLiteral("运行勾选设备"), "checked");
  deviceLayout->addWidget(m_scope);
  auto *columns = makeCompactButton(QStringLiteral("显示串号与步骤列"), devices);
  deviceLayout->addWidget(columns);
  connect(columns, &QPushButton::clicked, this, [this, columns] {
    const bool show = m_devices->isColumnHidden(2);
    m_devices->setColumnHidden(2, !show);
    m_devices->setColumnHidden(5, !show);
    columns->setText(show ? QStringLiteral("隐藏串号与步骤列")
                          : QStringLiteral("显示串号与步骤列"));
  });
  connect(m_devices, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *, int column) {
    if (column == 0 || column == 2) updateDeviceDetails();
  });
  m_concurrency = AuiSpinBox::create(devices);
  m_concurrency->setRange(1, 64);
  m_concurrency->setValue(4);
  m_concurrency->setPrefix(QStringLiteral("并发数 "));
  deviceLayout->addWidget(m_concurrency);
  m_execution = AuiComboBox::create(devices);
  m_execution->addItem(QStringLiteral("独立进程（默认）"), "isolated_workers");
  m_execution->addItem(QStringLiteral("共享模型组进程"), "in_process_lanes");
  deviceLayout->addWidget(m_execution);
  auto *center = new AuiSplitter(Qt::Vertical, split);
  auto *screen = new QWidget(center);
  auto *screenLayout = new QVBoxLayout(screen);
  screenLayout->setContentsMargins(0, 0, 0, 0);
  auto *tools = new QToolBar(screen);
  screenLayout->addWidget(tools);
  auto *deviceTools = new QToolBar(screen);
  screenLayout->addWidget(deviceTools);
  m_mode = AuiComboBox::create(this);
  m_mode->addItems({QStringLiteral("查看画面"), QStringLiteral("操作设备"),
                    QStringLiteral("取点添加步骤"), QStringLiteral("取图（冻结）")});
  tools->addWidget(m_mode);
  connect(m_mode, &QComboBox::activated, this, [this](int mode) {
    if (locked() || ((mode == 2 || mode == 3) && !canEditFrame())) {
      setViewMode();
      emit message(QStringLiteral("请获取当前用例的新画面，或明确使用当前证据取图"));
      return;
    }
    m_canvas->setMode(static_cast<DeviceCanvas::Mode>(mode));
    m_frozen = mode == 2 || mode == 3;
    if (m_frozen && m_frameOrigin == FrameOrigin::Live)
      m_frameDetails->setText(QStringLiteral("冻结画面 · %1 · %2")
                                  .arg(QFileInfo(m_case).fileName(),
                                       m_frameSource["adb"].toObject()["serial"].toString()));
    updateRefreshInterval();
    if (mode == 1) m_client.request("capture");
    refreshState();
  });
  AuiToolBar::addIconAction(tools, this, "focus", QStringLiteral("适应画面"), [this] {
    m_canvas->fitInView(m_canvas->sceneRect(), Qt::KeepAspectRatio);
  });
  AuiToolBar::addIconAction(tools, this, "refresh", QStringLiteral("刷新截图"), [this] {
    if (locked() || m_canvas->interacting()) return;
    m_frozen = false;
    m_convertingTarget = false;
    setViewMode();
    updateRefreshInterval();
    m_client.request("capture");
  });
  m_frameActions << AuiToolBar::addTextAction(
      tools, this, QStringLiteral("存目标"), QStringLiteral("保存目标图片"), [this] {
        if (!canEditFrame() || !saveTarget || m_image.isNull() || m_canvas->selection().isEmpty()) {
          emit message(QStringLiteral("请选择取图模式，在画面中框选目标区域"));
          return;
        }
        const QString name = AuiInputDialog::getText(this, QStringLiteral("保存目标图片"),
                                                     QStringLiteral("目标名称（例如：背包按钮）"),
                                                     QStringLiteral("新目标"), true);
        if (name.isEmpty()) return;
        QString error;
        if (!saveTarget(m_image, m_canvas->selection(), name, &error)) {
          emit message(error);
          return;
        }
        m_flow->refreshAssets();
        if (m_convertingTarget) {
          m_flow->convertSelectedTarget(name);
          m_convertingTarget = false;
        }
        emit message(QStringLiteral("目标图片已保存，可添加等待、点击或验证步骤"));
      });
  m_frameActions << AuiToolBar::addTextAction(
      tools, this, QStringLiteral("存范围"), QStringLiteral("保存查找范围"), [this] {
        if (!canEditFrame() || !saveRoi || m_image.isNull() || m_canvas->selection().isEmpty()) {
          emit message(QStringLiteral("请在取图模式框选查找范围"));
          return;
        }
        const QString name = AuiInputDialog::getText(this, QStringLiteral("查找范围名称"),
                                                     QStringLiteral("例如：屏幕右上区域"),
                                                     QStringLiteral("查找区域"), true);
        if (name.isEmpty()) return;
        QString error;
        if (!saveRoi(m_image, m_canvas->selection(), name, &error)) {
          emit message(error);
          return;
        }
        m_flow->refreshAssets();
      });
  m_editActions << AuiToolBar::addTextAction(tools, this, QStringLiteral("管理目标"),
                                             QStringLiteral("管理目标图片"),
                                             [this] { manageAssets(); });
  m_editActions << AuiToolBar::addIconAction(
      tools, this, "search", QStringLiteral("试匹配图片"), [this] {
        if (locked() || !m_client.connected() || m_case.isEmpty()) return;
        QJsonObject config;
        QString error;
        if (!readJsonObject(QDir(m_case).filePath("case.json"), 4 * 1024 * 1024, &config, &error)) {
          emit message(error);
          return;
        }
        auto images = config["templates"].toObject();
        const auto selected =
            config["profiles"].toObject()[config["profile"].toString()].toObject();
        if (selected.contains("templates")) images = selected["templates"].toObject();
        bool ok = false;
        const QString target =
            AuiInputDialog::getItem(this, QStringLiteral("试匹配目标图片"),
                                    QStringLiteral("选择图片"), images.keys(), 0, &ok, true);
        if (ok) {
          if (m_displayedFrame.isEmpty() ||
              !m_client.request("match", {{"caseDirectory", m_case}, {"name", target}},
                                m_displayedFrame)) {
            emit message(QStringLiteral("设备忙或当前画面不可用，请稍后重新试匹配"));
            return;
          }
          m_frozen = true;
        }
      });
  AuiToolBar::addTextAction(
      deviceTools, this, QStringLiteral("输入"), QStringLiteral("输入英文数字文本"), [this] {
        if (m_mode->currentIndex() != 1 || locked()) {
          emit message(QStringLiteral("请先选择操作设备模式"));
          return;
        }
        const QString text = AuiInputDialog::getText(
            this, QStringLiteral("输入英文数字文本"),
            QStringLiteral("支持英文、数字、空格及 .,_@:/+-；中文输入通道后续扩展"), QString(),
            true);
        if (!text.isEmpty()) operate("text", {{"text", text}});
      });
  m_editActions << AuiToolBar::addTextAction(
      tools, this, QStringLiteral("使用证据取图"),
      QStringLiteral("将当前运行证据明确用于本用例取图"), [this] {
        if (locked() || m_image.isNull() || m_frameOrigin != FrameOrigin::Evidence) return;
        m_frameOrigin = FrameOrigin::Imported;
        m_frameCase = m_case;
        m_frozen = true;
        m_mode->setCurrentIndex(3);
        m_canvas->setMode(DeviceCanvas::Mode::kRegion);
        refreshState();
        emit message(QStringLiteral("当前证据已用于本用例取图；请核对设备分辨率后保存目标"));
      });
  m_record = new QCheckBox(QStringLiteral("录制操作为步骤"), tools);
  tools->addWidget(m_record);
  connect(m_record, &QCheckBox::toggled, this, [this](bool enabled) {
    if (enabled && (locked() || !m_client.connected() || m_flow->directory().isEmpty())) {
      m_record->setChecked(false);
      emit message(QStringLiteral("请先新建可视化用例，再开始录制"));
      return;
    }
    if (enabled) {
      m_lastRecorded = 0;
      m_recordCount = 0;
      m_recordBytes = 0;
      m_mode->setCurrentIndex(1);
      m_canvas->setMode(DeviceCanvas::Mode::kOperate);
      m_frozen = false;
      m_client.request("capture");
    }
    updateRefreshInterval();
  });
  for (const auto &key : {QStringLiteral("BACK"), QStringLiteral("HOME")})
    AuiToolBar::addTextAction(
        deviceTools, this, key == "BACK" ? QStringLiteral("返回") : QStringLiteral("主页"),
        key == "BACK" ? QStringLiteral("Android 返回键") : QStringLiteral("Android 主页键"),
        [this, key] {
          if (m_mode->currentIndex() != 1) {
            emit message(QStringLiteral("请先选择操作设备模式"));
            return;
          }
          operate("key", {{"code", key}});
        });
  m_editActions << AuiToolBar::addTextAction(
      deviceTools, this, QStringLiteral("核对设备画面"),
      QStringLiteral("确认当前画面与所选实例对应"), [this] {
        if (!m_client.connected() || m_frameOrigin != FrameOrigin::Live || locked()) {
          emit message(QStringLiteral("先连接并取得当前设备画面"));
          return;
        }
        const QString serial = m_client.source()["adb"].toObject()["serial"].toString();
        if (!AuiMessageBox::confirm(this, QStringLiteral("核对设备映射"),
                                    QStringLiteral("请确认当前画面来自实例 %1，实际串号 %2")
                                        .arg(m_instances->currentText(), serial)))
          return;
        for (int i = 0; i < m_devices->topLevelItemCount(); ++i) {
          auto *row = m_devices->topLevelItem(i);
          if (row->data(0, Qt::UserRole).toJsonObject()["serial"] == serial) {
            row->setData(0, Qt::UserRole + 3, serial);
            row->setData(0, Qt::UserRole + 6, mappingIdentity(row));
          }
        }
        updateDeviceDetails();
        rememberDevices();
      });
  m_apps = AuiComboBox::create(deviceTools);
  m_apps->setMinimumContentsLength(16);
  connect(m_apps, &QComboBox::activated, this, [this] {
    m_selectedApp = m_apps->currentData().toString();
    savePreferences();
    updateDeviceDetails();
  });
  deviceTools->addWidget(m_apps);
  m_editActions << AuiToolBar::addTextAction(deviceTools, this, QStringLiteral("应用"),
                                             QStringLiteral("读取已安装应用列表"), [this] {
                                               if (!locked()) loadApplications();
                                             });
  AuiToolBar::addTextAction(
      deviceTools, this, QStringLiteral("启动游戏"), QStringLiteral("启动所选游戏"), [this] {
        if (m_mode->currentIndex() == 1 && !m_apps->currentData().toString().isEmpty())
          operate("launchApp", {{"package", m_apps->currentData().toString()}});
        else
          emit message(QStringLiteral("选择操作设备模式并选择游戏包名"));
      });
  auto editPackage = [this](bool perDevice) {
    if (locked()) return;
    auto *row = m_devices->currentItem();
    if (perDevice && !row) {
      emit message(QStringLiteral("请先选择设备行"));
      return;
    }
    const QString current =
        perDevice ? row->data(0, Qt::UserRole + 5).toString() : m_defaultPackage;
    bool accepted = false;
    const QString value =
        AuiInputDialog::getText(
            this, perDevice ? QStringLiteral("设备应用覆盖") : QStringLiteral("批量默认应用"),
            QStringLiteral("填写 Android 包名；留空表示继承或不指定，例如 com.example.game"),
            current, true, &accepted)
            .trimmed();
    if (!accepted) return;
    static const QRegularExpression packageName(
        "^[A-Za-z][A-Za-z0-9_]*(\\.[A-Za-z][A-Za-z0-9_]*)+$");
    if (!value.isEmpty() && !packageName.match(value).hasMatch()) {
      emit message(QStringLiteral("包名格式无效，请按应用实际包名填写"));
      return;
    }
    if (perDevice)
      row->setData(0, Qt::UserRole + 5, value);
    else
      m_defaultPackage = value;
    rememberDevices();
    savePreferences();
    updateDeviceDetails();
  };
  m_editActions << AuiToolBar::addTextAction(deviceTools, this, QStringLiteral("批量默认应用"),
                                             QStringLiteral("不连接预览也可设置批量自动重启的应用"),
                                             [editPackage] { editPackage(false); });
  m_editActions << AuiToolBar::addTextAction(deviceTools, this, QStringLiteral("设备应用"),
                                             QStringLiteral("设置所选设备的应用包名覆盖"),
                                             [editPackage] { editPackage(true); });
  m_editActions << AuiToolBar::addTextAction(
      deviceTools, this, QStringLiteral("加启动"), QStringLiteral("添加启动游戏步骤"), [this] {
        if (!m_apps->currentData().toString().isEmpty())
          m_flow->appendAction("launchApp", {{"package", m_apps->currentData().toString()}});
      });
  m_editActions << AuiToolBar::addTextAction(
      deviceTools, this, QStringLiteral("游戏名称"), QStringLiteral("为应用包名设置本机显示名称"),
      [this] {
        if (locked() || m_apps->currentIndex() < 0) return;
        const QString package = m_apps->currentData().toString();
        const QString name =
            AuiInputDialog::getText(
                this, QStringLiteral("游戏显示名称"), QStringLiteral("包名：") + package,
                QSettings("AutoCode", "GameTest").value("gamedev/appNames/" + package).toString(),
                true)
                .trimmed();
        if (name.isEmpty()) return;
        QSettings("AutoCode", "GameTest").setValue("gamedev/appNames/" + package, name);
        m_apps->setItemText(m_apps->currentIndex(), name + " (" + package + ")");
      });
  m_canvas = new DeviceCanvas(screen);
  m_canvas->setObjectName("visualDeviceCanvas");
  m_frameDetails = new QLabel(QStringLiteral("暂无画面"), screen);
  screenLayout->addWidget(m_frameDetails);
  screenLayout->addWidget(m_canvas, 1);
  m_canvas->onAction = [this](const QString &type, const QJsonObject &args) {
    operate(type, args);
  };
  m_canvas->onPoint = [this](const QPoint &point) {
    if (!canEditFrame()) return;
    m_flow->appendAction("click", {{"x", point.x()}, {"y", point.y()}});
  };
  m_flow = new FlowEditor(center);
  connect(m_flow, &FlowEditor::message, this, &VisualWorkspace::message);
  connect(m_flow, &FlowEditor::caseReloaded, this, [this](const QString &directory) {
    if (directory == m_case) {
      configurationWritten(QString());
      emit caseContextAccepted(directory);
    }
  });
  connect(m_flow, &FlowEditor::recordedTargetRequested, this, [this](const QString &path) {
    if (locked() || m_client.busy()) {
      emit message(QStringLiteral("请等待设备命令完成"));
      return;
    }
    const QString file = QFileInfo(path).canonicalFilePath();
    if (!file.startsWith(QFileInfo(m_case).canonicalFilePath() + '/', Qt::CaseInsensitive)) {
      emit message(QStringLiteral("录制截图路径不在当前用例内"));
      return;
    }
    QImage image(file);
    if (image.isNull()) {
      emit message(QStringLiteral("录制截图不存在或无法解码"));
      return;
    }
    m_frozen = true;
    m_convertingTarget = true;
    m_displayedFrame.clear();
    m_frameDetails->setText(QStringLiteral("录制截图 · ") + m_case);
    m_frameOrigin = FrameOrigin::Recorded;
    m_frameCase = m_case;
    m_image = image;
    m_canvas->displayFrame(image);
    m_mode->setCurrentIndex(3);
    m_canvas->setMode(DeviceCanvas::Mode::kRegion);
    refreshState();
    emit message(QStringLiteral("请框选录制截图中的目标，保存目标图片后会升级当前点击步骤"));
  });
  connect(m_flow, &FlowEditor::createRequested, this, &VisualWorkspace::createRequested);
  connect(m_flow, &FlowEditor::runRequested, this, &VisualWorkspace::runFlow);
  auto *runTools = new QToolBar(this);
  layout->addWidget(runTools);
  m_messages = new QPlainTextEdit(this);
  m_messages->setReadOnly(true);
  m_messages->setMaximumBlockCount(300);
  m_messages->setMaximumHeight(100);
  m_messages->setPlaceholderText(
      QStringLiteral("设备、步骤和运行结果；详细报告可从工作区菜单打开"));
  layout->addWidget(m_messages);
  connect(this, &VisualWorkspace::message, m_messages, &QPlainTextEdit::appendPlainText);
  m_stopAction = AuiToolBar::addIconAction(runTools, this, "stop", QStringLiteral("停止运行"),
                                           [this] { requestStop(); });
  m_continueAction = AuiToolBar::addIconAction(runTools, this, "play", QStringLiteral("继续执行"),
                                               [this] { sendDebug("continue"); });
  m_nextAction = AuiToolBar::addIconAction(runTools, this, "step", QStringLiteral("执行下一步"),
                                           [this] { sendDebug("next"); });
  m_frameActions << AuiToolBar::addTextAction(
      runTools, this, QStringLiteral("新建方案"), QStringLiteral("按当前画面尺寸新建分辨率方案"),
      [this] {
        if (!canEditFrame() || !createProfile) return;
        if (createProfile(m_image.width(), m_image.height())) openCase(m_case);
      });
  m_editActions << AuiToolBar::addTextAction(
      runTools, this, QStringLiteral("保存默认设备"),
      QStringLiteral("明确将当前设备及分辨率方案写入用例"), [this] {
        if (locked() || !m_client.connected() || !bindSource) return;
        if (!AuiMessageBox::confirm(
                this, QStringLiteral("保存默认设备"),
                QStringLiteral(
                    "将本机 ADB "
                    "路径、串号和当前尺寸方案保存到用例？共享用例时可继续使用本机设备覆盖。")))
          return;
        if (bindSource(m_client.source(), m_image.width(), m_image.height())) openCase(m_case);
      });
  m_profile = AuiComboBox::create(runTools);
  runTools->addWidget(m_profile);
  connect(m_profile, &QComboBox::activated, this, [this] {
    if (selectProfile && selectProfile(m_profile->currentText()))
      m_flow->refreshAssets();
    else {
      QJsonObject config;
      QString error;
      readJsonObject(QDir(m_case).filePath("case.json"), 4 * 1024 * 1024, &config, &error);
      const QSignalBlocker blocker(m_profile);
      m_profile->setCurrentText(config["profile"].toString());
    }
  });
  m_rate = AuiComboBox::create(runTools);
  m_rate->addItem(QStringLiteral("1 FPS"), 1000);
  m_rate->addItem(QStringLiteral("2 FPS"), 500);
  m_rate->addItem(QStringLiteral("5 FPS"), 200);
  m_rate->setToolTip(QStringLiteral("预览截图频率；操作、取图、录制时自动锁到 1 FPS"));
  runTools->addWidget(m_rate);
  connect(m_rate, &QComboBox::activated, this, [this] { updateRefreshInterval(); });
  AuiToolBar::addTextAction(runTools, this, QStringLiteral("恢复预览"),
                            QStringLiteral("连接刚才的设备，仅恢复查看模式"), [this] {
                              m_preparationReason.clear();
                              restorePreview();
                            });
  m_restorePreview = new QCheckBox(QStringLiteral("结束后恢复预览"), runTools);
  m_restorePreview->setChecked(
      QSettings("AutoCode", "GameTest").value("gamedev/restorePreview", true).toBool());
  connect(m_restorePreview, &QCheckBox::toggled, this, [](bool value) {
    QSettings("AutoCode", "GameTest").setValue("gamedev/restorePreview", value);
  });
  runTools->addWidget(m_restorePreview);
  m_repeat = AuiSpinBox::create(runTools);
  m_repeat->setRange(1, 1000);
  m_repeat->setPrefix(QStringLiteral("轮次 "));
  runTools->addWidget(m_repeat);
  m_runInput = new QCheckBox(QStringLiteral("运行时操作设备"), runTools);
  m_runInput->setChecked(true);
  runTools->addWidget(m_runInput);
  m_autoRestart = new QCheckBox(QStringLiteral("游戏失联自动重启"), runTools);
  runTools->addWidget(m_autoRestart);
  m_restartAttempts = AuiSpinBox::create(runTools);
  m_restartAttempts->setRange(0, 5);
  m_restartAttempts->setValue(1);
  m_restartAttempts->setPrefix(QStringLiteral("重启次数 "));
  runTools->addWidget(m_restartAttempts);
  m_healthTimeout = AuiSpinBox::create(runTools);
  m_healthTimeout->setRange(1000, 60000);
  m_healthTimeout->setValue(15000);
  m_healthTimeout->setPrefix(QStringLiteral("就绪预算 ms "));
  runTools->addWidget(m_healthTimeout);
  m_attempts = AuiComboBox::create(this);
  m_attempts->setObjectName("visualAttempts");
  m_attempts->setMinimumContentsLength(18);
  m_attempts->setToolTip(QStringLiteral("选择设备、轮次和尝试，查看对应步骤状态与证据"));
  runTools->addWidget(m_attempts);
  connect(m_attempts, &QComboBox::activated, this,
          [this](int index) { emit attemptSelected(m_attempts->itemData(index).toString()); });
  m_followAttempts = new QCheckBox(QStringLiteral("跟随该设备最新尝试"), runTools);
  m_followAttempts->setChecked(true);
  runTools->addWidget(m_followAttempts);
  connect(m_followAttempts, &QCheckBox::toggled, this, [this](bool value) {
    if (value && !m_runTarget.isEmpty()) emit targetSelected(m_runTarget);
  });
  auto *followStep = new QCheckBox(QStringLiteral("跟随执行步骤"), runTools);
  followStep->setChecked(true);
  runTools->addWidget(followStep);
  connect(followStep, &QCheckBox::toggled, this,
          [this](bool value) { m_flow->setFollowExecution(value); });
  auto *advanced = new QCheckBox(QStringLiteral("高级设置"), runTools);
  runTools->addWidget(advanced);
  const QList<QWidget *> advancedWidgets{m_execution, m_autoRestart, m_restartAttempts,
                                         m_healthTimeout};
  QList<QAction *> advancedActions;
  for (auto *bar : findChildren<QToolBar *>())
    for (auto *action : bar->actions())
      if (auto *widgetAction = qobject_cast<QWidgetAction *>(action))
        if (advancedWidgets.contains(widgetAction->defaultWidget())) advancedActions << action;
  for (auto *action : advancedActions) action->setVisible(false);
  m_execution->hide();
  connect(advanced, &QCheckBox::toggled, this, [this, advancedActions](bool value) {
    m_execution->setVisible(value);
    for (auto *action : advancedActions) action->setVisible(value);
  });
  m_variablesView = AuiTree::createListTree();
  m_variablesView->setHeaderLabels({QStringLiteral("调试变量"), QStringLiteral("实际值")});
  m_variablesView->setMaximumHeight(130);
  m_variablesView->hide();
  layout->addWidget(m_variablesView);
  m_status = new QLabel(this);
  m_status->setWordWrap(true);
  m_status->setTextFormat(Qt::RichText);
  m_statusText = QStringLiteral("首次使用：发现雷电 → 选择实例与实际串号 → 连接 → 新建可视化用例");
  layout->addWidget(m_status);
  m_preparationTimer.setInterval(100);
  connect(&m_preparationTimer, &QTimer::timeout, this, [this] {
    if (!preparing() || !m_progress) {
      m_preparationTimer.stop();
      return;
    }
    const int phase = m_progress->stage.load();
    const QString stage = phase == 0 ? QStringLiteral("目标预检与流程校验")
                                     : (phase == 1 ? QStringLiteral("发现并校验输入")
                                                   : (phase == 3 ? QStringLiteral("复核已确认输入")
                                                                 : QStringLiteral("复制运行包")));
    if (m_progress->stage.load() == 0) {
      setStatusText(QStringLiteral("准备中：%1 · 已等待 %2 秒")
                        .arg(stage)
                        .arg(m_preparationClock.elapsed() / 1000));
      return;
    }
    setStatusText(QStringLiteral("准备中：%1 · %2 文件 · %3 MiB")
                      .arg(stage)
                      .arg(m_progress->files.load())
                      .arg(m_progress->bytes.load() / 1048576.0, 0, 'f', 1));
  });
  m_metricsTimer.setInterval(500);
  connect(&m_metricsTimer, &QTimer::timeout, this, &VisualWorkspace::updateMetricsText);
  m_metricsTimer.start();
  updateMetricsText();
  split->setSizes({390, 850});
  m_devices->setColumnHidden(2, true);
  m_devices->setColumnHidden(5, true);
  m_devices->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  center->setSizes({420, 350});
  m_debugHeartbeat.setInterval(2000);
  connect(&m_debugHeartbeat, &QTimer::timeout, this, [this] {
    if (locked()) emit debugRequested("heartbeat");
  });
  updateRefreshInterval();
  connect(&m_refresh, &QTimer::timeout, this, [this] {
    if (!m_frozen && !locked() && !m_canvas->interacting()) m_client.request("capture");
  });
  connect(&m_client, &DeviceClient::frameReceived, this, [this](const QJsonObject &frame) {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    m_frameStamps.append(now);
    while (!m_frameStamps.isEmpty() && now - m_frameStamps.first() > 5000)
      m_frameStamps.removeFirst();
    const qint64 bytes = QFileInfo(frame["image"].toString()).size();
    if (bytes > 0) {
      m_lastFrameBytes = bytes;
      m_bandwidthBytes += bytes;
      if (!m_bandwidthClock.isValid()) m_bandwidthClock.start();
    }
    bool frameValid = false;
    const int frameNumber = frame["frameId"].toString().toInt(&frameValid);
    if (frameValid) {
      if (m_lastFrameNumber >= 0 && frameNumber > m_lastFrameNumber + 1)
        m_droppedFrames += frameNumber - m_lastFrameNumber - 1;
      m_lastFrameNumber = frameNumber;
    }
    // 接收流量与实际显示帧分开计量；冻结/拖拽/旧用例帧不进入 PNG 解码。
    if (locked() || frame["requestSequence"].toInteger() < m_minFrameSequence ||
        m_canvas->interacting() || (m_frozen && !m_image.isNull()))
      return;
    QImage image(frame["image"].toString());
    if (image.isNull()) {
      emit message(QStringLiteral("设备截图无法解码"));
      return;
    }
    m_lastSampledAt = frame["sampledAt"].toInteger();
    m_lastFrameAgeMs = m_lastSampledAt > 0 ? now - m_lastSampledAt : -1;
    m_frameDetails->setText(QStringLiteral("实时画面 · %1 · %2 · %3")
                                .arg(QFileInfo(m_case).fileName(),
                                     m_client.source()["adb"].toObject()["serial"].toString(),
                                     QDateTime::fromMSecsSinceEpoch(frame["sampledAt"].toInteger())
                                         .toString("HH:mm:ss")));
    m_frameOrigin = FrameOrigin::Live;
    m_convertingTarget = false;
    m_frameCase = m_case;
    m_frameSession = m_client.sessionId();
    m_frameSource = m_client.source();
    m_image = image;
    m_displayedFrame = frame["frameId"].toString();
    m_canvas->displayFrame(image);
    refreshState();
    updateMetricsText();
  });
  connect(
      &m_client, &DeviceClient::completed, this,
      [this](const QString &action, const QJsonObject &args, const QJsonObject &result) {
        const qint64 elapsed = m_client.lastRequestMs();
        if (action == "match")
          m_lastMatchMs = elapsed;
        else if (action != "capture" && action != "connect")
          m_lastCommandMs = elapsed;
        if (action == "match") {
          if (args["caseDirectory"].toString() != m_case ||
              result["frameId"].toString() != m_displayedFrame) {
            emit message(QStringLiteral("匹配画面已切换，忽略旧结果"));
            return;
          }
          m_canvas->clearObservations();
          const auto observation = result["observation"].toObject();
          for (const auto &value : observation["items"].toArray()) {
            const auto item = value.toObject();
            m_canvas->box(QRectF(item["x"].toDouble(), item["y"].toDouble(), item["w"].toDouble(),
                                 item["h"].toDouble()),
                          QString("%1 %2")
                              .arg(item["name"].toString())
                              .arg(item["score"].toDouble(item["conf"].toDouble()), 0, 'f', 3));
          }
          emit message(QStringLiteral("试匹配完成，候选数 %1；切换查看模式恢复刷新")
                           .arg(observation["items"].toArray().size()));
        } else if (action == "apps") {
          const QString previous =
              m_appSerial == m_client.source()["adb"].toObject()["serial"].toString()
                  ? m_selectedApp
                  : QString();
          m_apps->clear();
          for (const auto &name : result["apps"].toArray()) {
            const QString package = name.toString();
            const QString label =
                QSettings("AutoCode", "GameTest").value("gamedev/appNames/" + package).toString();
            m_apps->addItem(label.isEmpty() ? package : label + " (" + package + ")", package);
          }
          m_apps->setCurrentIndex(m_apps->findData(previous));
          updateDeviceDetails();
        } else if (action == "connect" && m_client.connected()) {
          m_selectedApp =
              QSettings("AutoCode", "GameTest")
                  .value("gamedev/application/" +
                         QString::fromLatin1(
                             QCryptographicHash::hash(
                                 (m_case + "|" +
                                  m_client.source()["adb"].toObject()["serial"].toString())
                                     .toUtf8(),
                                 QCryptographicHash::Sha256)
                                 .toHex()))
                  .toString();
          m_appSerial = m_client.source()["adb"].toObject()["serial"].toString();
          m_apps->clear();
          m_deviceOffline = false;
          m_offlineNotice = false;
          m_refresh.start();
          m_statusText =
              (m_preparationReason.isEmpty() ? QString()
                                             : m_preparationReason + QStringLiteral("；")) +
              QStringLiteral("设备已连接");
          m_flow->refreshAssets();
          m_client.request("apps");
        } else if (!m_recordAction.isEmpty() && m_recordAction == action)
          recordCompleted(action, args);
        if (result.contains("previewError")) {
          m_displayedFrame.clear();
          setViewMode();
          m_frozen = true;
          setStatusText(QStringLiteral("动作已执行，截图更新失败；请刷新画面，勿重复操作"));
          emit message(result["previewError"].toString());
        }
        if (!locked() && m_client.connected() && m_image.isNull()) m_client.request("capture");
        refreshState();
        updateMetricsText();
      });
  connect(&m_client, &DeviceClient::stateChanged, this, &VisualWorkspace::refreshState);
  connect(&m_client, &DeviceClient::deviceLost, this, [this](const QString &text) {
    if (m_deviceOffline) return;
    m_deviceOffline = true;
    m_offlineNotice = true;
    clearRestoreReservation();
    m_recordAction.clear();
    m_recordFrame = {};
    m_refresh.stop();
    m_statusText = QStringLiteral("设备已离线，正在关闭会话…");
    updateMetricsText();
    emit message(
        QStringLiteral("设备已离线或连接已断开，正在关闭会话；请确认模拟器运行后重新连接（%1）")
            .arg(text.left(240)));
    m_client.stop();
  });
  connect(&m_client, &DeviceClient::requestFailed, this, [this](const QJsonObject &failure) {
    if (failure["sessionId"] != m_client.sessionId()) return;
    if (failure["category"] == "frame" || failure["actionState"] == "unknown") {
      m_structuredFailurePending = true;
      m_displayedFrame.clear();
      setViewMode();
      m_frozen = true;
      setStatusText(failure["actionState"] == "unknown"
                        ? QStringLiteral("动作结果未知，请核对并刷新")
                        : QStringLiteral("画面已失效，请刷新截图"));
      emit message(failure["actionState"] == "unknown"
                       ? QStringLiteral("动作结果未知，请核对画面后刷新，勿直接重复")
                       : QStringLiteral("画面已过期或尺寸改变，请刷新截图后操作"));
      refreshState();
    }
  });
  connect(&m_client, &DeviceClient::failed, this, [this](const QString &text) {
    if (m_deviceOffline) return;
    if (std::exchange(m_structuredFailurePending, false)) {
      m_recordAction.clear();
      m_recordFrame = {};
      emit message(text);
      return;
    }
    m_recordAction.clear();
    m_recordFrame = {};
    m_statusText = QStringLiteral("设备操作失败：") + text;
    updateMetricsText();
    emit message(text);
  });
  connect(&m_client, &DeviceClient::stopped, this, [this] {
    const bool offline = m_deviceOffline;
    m_deviceOffline = false;
    m_refresh.stop();
    setViewMode();
    m_record->setChecked(false);
    m_frameStamps.clear();
    m_lastSampledAt = 0;
    m_lastFrameAgeMs = -1;
    m_lastFrameBytes = 0;
    m_bandwidthBytes = 0;
    m_bandwidthKBps = 0;
    m_bandwidthClock.invalidate();
    m_lastFrameNumber = -1;
    m_droppedFrames = 0;
    m_lastCommandMs = 0;
    m_lastMatchMs = 0;
    m_displayedFps = 0;
    m_displayedBandwidthKBps = 0;
    m_statusText = offline ? QStringLiteral("设备已离线或连接已断开；请确认模拟器运行后重新连接")
                           : QStringLiteral("设备会话已断开；可查看保留画面或重新连接");
    updateMetricsText();
    refreshState();
    if (offline) {
      clearRestoreReservation();
      // 设备已消失，不能把这次停止当作运行交接继续启动任务。
      m_afterStop = {};
      if (preparing()) cancelPreparation(false, m_statusText);
      QTimer::singleShot(1000, this, &VisualWorkspace::scan);
    }
    if (m_restorePending && !offline && m_client.stoppedCleanly() && !locked()) {
      m_restorePending = false;
      restorePreview();
    }
    if (m_afterStop) {
      auto callback = std::move(m_afterStop);
      m_afterStop = {};
      if (m_client.stoppedCleanly())
        callback();
      else {
        cancelPreparation();
        emit message(QStringLiteral("设备会话被强制中断，未启动运行；请重新连接核对状态"));
      }
    }
  });
  connect(&m_discovery, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
    m_scanDeadline.stop();
    emit message(QStringLiteral("设备查询/实例启动失败：") + m_discovery.errorString());
    if (error == QProcess::FailedToStart)
      setStatusText(QStringLiteral("runner 无法启动，请检查路径"));
    refreshState();
  });
  m_scanDeadline.setSingleShot(true);
  connect(&m_scanDeadline, &QTimer::timeout, this, [this] {
    m_discovery.kill();
    emit message(QStringLiteral("雷电查询超时，请检查安装目录或选择实际设备串号"));
  });
  connect(&m_discovery, &QProcess::readyReadStandardOutput, this, [this] {
    m_discoveryBytes += m_discovery.readAllStandardOutput();
    if (m_discoveryBytes.size() > 1024 * 1024) m_discovery.kill();
  });
  connect(&m_discovery, &QProcess::readyReadStandardError, this,
          [this] { m_discovery.readAllStandardError(); });
  connect(&m_discovery, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) {
    m_scanDeadline.stop();
    m_discoveryBytes += m_discovery.readAllStandardOutput();
    const auto event = QJsonDocument::fromJson(m_discoveryBytes.trimmed()).object();
    if (code != 0) {
      emit message(event.value("message").toString(
          QStringLiteral("发现设备失败，请检查 runner 与雷电目录")));
      return;
    }
    if (event["type"] == "instanceStarted") {
      emit message(
          QStringLiteral("实例启动命令已发送，正在刷新；Android 尚未就绪时可稍后再次刷新"));
      QTimer::singleShot(2000, this, &VisualWorkspace::scan);
      return;
    }
    const auto result = event["result"].toObject();
    if (result.contains("installations")) {
      m_install->clear();
      for (const auto &root : result["installations"].toArray())
        m_install->addItem(root.toString());
      if (m_install->count())
        QTimer::singleShot(0, this, &VisualWorkspace::scan);
      else
        emit message(QStringLiteral("未发现雷电，请点击选择目录"));
    } else
      applyDiscovery(result);
  });
  loadPreferences();
  refreshState();
}
VisualWorkspace::~VisualWorkspace() {
  if (m_appQueryCancelled) m_appQueryCancelled->store(true);
  m_preparation.cancel();
  savePreferences();
  rememberDevices();
  m_afterStop = {};
  m_refresh.stop();
  m_scanDeadline.stop();
  m_discovery.disconnect(this);
  if (m_discovery.state() != QProcess::NotRunning) {
    m_discovery.kill();
    m_discovery.waitForFinished(1000);
  }
}
/// @brief 录制动作必须先完成；只有本次会话正常释放后，才允许宿主取得设备。
void VisualWorkspace::handoff(std::function<void()> callback) {
  if (!m_recordAction.isEmpty()) {
    emit message(QStringLiteral("请等待当前录制动作完成后再运行"));
    return;
  }
  const auto ticket = preparing() ? m_preparation.ticket() : beginPreparation();
  if (!m_client.active()) {
    if (preparationCurrent(ticket)) callback();
    return;
  }
  m_refresh.stop();
  m_afterStop = [this, ticket, callback = std::move(callback)] {
    if (preparationCurrent(ticket)) callback();
  };
  m_client.stop();
}
void VisualWorkspace::scan() {
  if (locked() || m_discovery.state() != QProcess::NotRunning || m_client.active()) {
    emit message(QStringLiteral("先断开会话再刷新设备列表"));
    return;
  }
  if (m_runner.isEmpty()) {
    emit message(QStringLiteral("请先在工作区菜单选择 runner"));
    return;
  }
  m_discoveryBytes.clear();
  m_discovery.start(
      m_runner,
      {"--devices", m_install->currentText().isEmpty() ? "auto" : m_install->currentText()});
  m_scanDeadline.start(20000);
}
/// @brief 发现结果替换列表前保存选择，回填后按稳定实例身份恢复。
void VisualWorkspace::applyDiscovery(const QJsonObject &result) {
  if (locked() || m_client.active()) return;
  const auto previous = m_instances->currentData().toJsonObject();
  const QString previousInstallation = m_discovered["installation"].toString();
  rememberDevices();
  m_discovered = result;
  m_instances->clear();
  m_serial->clear();
  m_serial->addItem(QStringLiteral("未绑定串号"), "");
  m_devices->clear();
  QSettings().setValue("gamedev/ldplayerRoot", result["installation"].toString());
  for (const auto &value : result["devices"].toArray()) {
    const auto item = value.toObject();
    if (item["state"] == "device")
      m_serial->addItem(item["serial"].toString(), item["serial"].toString());
  }
  for (const auto &value : result["instances"].toArray()) {
    const auto item = value.toObject();
    m_instances->addItem(item["name"].toString(), item);
    auto *row = new QTreeWidgetItem(m_devices);
    row->setData(0, Qt::UserRole + 2,
                 DeviceWorkspaceSettings::identity(result["installation"].toString(),
                                                   item["index"].toInt()));
    row->setText(0, item["name"].toString());
    row->setText(1, item["running"].toBool() ? QStringLiteral("运行中") : QStringLiteral("未启动"));
    row->setText(2, item["serial"].toString());
    row->setToolTip(0, item["name"].toString() + "\nADB: " + item["serial"].toString());
    row->setData(0, Qt::UserRole, item);
    row->setFlags(row->flags() | Qt::ItemIsUserCheckable);
    row->setCheckState(0, Qt::Unchecked);
  }
  if (!previous.isEmpty() && previousInstallation == result["installation"].toString()) {
    int restored = -1;
    for (int i = 0; i < m_instances->count(); ++i)
      if (m_instances->itemData(i).toJsonObject()["index"] == previous["index"]) restored = i;
    m_instances->setCurrentIndex(restored);
  }
  selectInstance();
  openCase(m_case);
  updateDeviceDetails();
  m_statusText = (m_offlineNotice ? QStringLiteral("设备已离线，请重新连接。") : QString()) +
                 QStringLiteral("已发现 %1 个实例；关联串号为空时，请选择实际设备并核对首帧")
                     .arg(m_instances->count());
  updateMetricsText();
}
void VisualWorkspace::selectInstance() {
  const QString serial = m_instances->currentData().toJsonObject()["serial"].toString();
  m_serial->setCurrentIndex(m_serial->findData(serial));
  if (m_instances->currentIndex() >= 0) {
    m_syncingSelection = true;
    m_devices->setCurrentItem(m_devices->topLevelItem(m_instances->currentIndex()));
    m_syncingSelection = false;
  }
  updateDeviceDetails();
  refreshState();
}
QJsonObject VisualWorkspace::selectedSource() const {
  const auto item = m_instances->currentData().toJsonObject();
  if (m_serial->currentData().toString().isEmpty() || !item["running"].toBool()) return {};
  return {{"type", "adb"},
          {"adb", QJsonObject{{"path", m_discovered["adb"]},
                              {"serial", m_serial->currentData().toString()}}}};
}
bool VisualWorkspace::validateDeviceMap(QString *error) const {
  QMap<QString, QString> serials;
  for (int i = 0; i < m_devices->topLevelItemCount(); ++i) {
    auto *row = m_devices->topLevelItem(i);
    const QString serial = row->data(0, Qt::UserRole).toJsonObject()["serial"].toString().trimmed();
    if (serial.isEmpty()) continue;
    if (serials.contains(serial)) {
      if (error)
        *error = QStringLiteral("串号 %1 同时绑定 %2 和 %3，请先修正映射")
                     .arg(serial, serials[serial], row->text(0));
      return false;
    }
    serials[serial] = row->text(0);
  }
  return true;
}
QJsonObject VisualWorkspace::currentTarget() const {
  auto target = m_client.source();
  target["id"] = "current";
  const QString serial = target["adb"].toObject()["serial"].toString();
  for (int i = 0; i < m_devices->topLevelItemCount(); ++i) {
    auto *row = m_devices->topLevelItem(i);
    if (row->data(0, Qt::UserRole).toJsonObject()["serial"] != serial) continue;
    target["params"] = row->data(0, Qt::UserRole + 1).toJsonObject();
    target["androidPackage"] = row->data(0, Qt::UserRole + 5).toString();
    if (auto *combo = qobject_cast<QComboBox *>(m_devices->itemWidget(row, 3)))
      if (!combo->currentData().toString().isEmpty())
        target["profile"] = combo->currentData().toString();
    break;
  }
  return target;
}
/// @brief 核对标记绑定安装、实例进程和串号，实例重启后重新确认人工映射。
QString VisualWorkspace::mappingIdentity(QTreeWidgetItem *row) const {
  const auto instance = row->data(0, Qt::UserRole).toJsonObject();
  const QJsonObject identity{{"installation", m_discovered["installation"]},
                             {"index", instance["index"]},
                             {"pid", instance["pid"]},
                             {"serial", instance["serial"]}};
  return QString::fromLatin1(
      QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),
                               QCryptographicHash::Sha256)
          .toHex());
}
/// @brief 统一生成行提示与覆盖摘要，避免把其他预览设备的应用当成本行设置。
void VisualWorkspace::updateDeviceDetails() {
  if (!m_deviceDetails || m_syncingSelection) return;
  m_syncingSelection = true;
  const QSignalBlocker blocker(m_devices);
  int checked = 0;
  for (int i = 0; i < m_devices->topLevelItemCount(); ++i) {
    auto *row = m_devices->topLevelItem(i);
    const auto instance = row->data(0, Qt::UserRole).toJsonObject();
    const QString serial = instance["serial"].toString();
    checked += row->checkState(0) == Qt::Checked;
    auto *profile = qobject_cast<QComboBox *>(m_devices->itemWidget(row, 3));
    row->setToolTip(
        0, QStringLiteral("%1\nADB: %2\n方案: %3\n参数覆盖: %4\n%5")
               .arg(row->text(0), serial,
                    profile ? profile->currentText() : QStringLiteral("用例默认"))
               .arg(row->data(0, Qt::UserRole + 1).toJsonObject().size())
               .arg(row->data(0, Qt::UserRole + 3).toString() == serial && !serial.isEmpty() &&
                            row->data(0, Qt::UserRole + 6).toString() == mappingIdentity(row)
                        ? QStringLiteral("画面已由用户核对")
                        : (instance["mapping"] == "manual" ? QStringLiteral("手工映射待核对")
                                                           : QStringLiteral("自动发现串号"))));
  }
  m_scope->setItemText(1, QStringLiteral("运行勾选设备（%1）").arg(checked));
  auto *row = m_devices->currentItem();
  m_deviceDetails->setText(
      row ? row->toolTip(0) + QStringLiteral("\n设备应用覆盖: ") +
                (row->data(0, Qt::UserRole + 5).toString().isEmpty()
                     ? QStringLiteral("继承")
                     : row->data(0, Qt::UserRole + 5).toString()) +
                QStringLiteral("\n批量默认应用: ") +
                (m_defaultPackage.isEmpty() ? QStringLiteral("未设置") : m_defaultPackage)
          : QStringLiteral("请选择设备行查看串号、方案和参数"));
  m_deviceParameters->setEnabled(!locked() && row);
  m_syncingSelection = false;
}
void VisualWorkspace::setViewMode() {
  m_mode->setCurrentIndex(0);
  m_canvas->setMode(DeviceCanvas::Mode::kView);
  m_frozen = false;
  updateRefreshInterval();
}
/// @brief 全局保存预览习惯；运行配置按用例覆盖，应用按用例和实际串号隔离。
void VisualWorkspace::savePreferences() {
  QSettings state("AutoCode", "GameTest");
  const QJsonObject options{{"concurrency", m_concurrency->value()},
                            {"repeat", m_repeat->value()},
                            {"execution", m_execution->currentData().toString()},
                            {"restart", m_restartAttempts->value()},
                            {"timeout", m_healthTimeout->value()},
                            {"rate", m_rate->currentData().toInt()}};
  state.setValue("gamedev/visualOptions", QJsonDocument(options).toJson());
  if (m_case.isEmpty()) return;
  const auto caseKey =
      QString::fromLatin1(QCryptographicHash::hash(QDir::cleanPath(m_case).toCaseFolded().toUtf8(),
                                                   QCryptographicHash::Sha256)
                              .toHex());
  auto localOptions = options;
  localOptions["application"] = m_defaultPackage;
  state.setValue("gamedev/caseOptions/" + caseKey, QJsonDocument(localOptions).toJson());
  if (!m_client.connected() ||
      m_appSerial != m_client.source()["adb"].toObject()["serial"].toString())
    return;
  state.setValue(
      "gamedev/application/" +
          QString::fromLatin1(
              QCryptographicHash::hash(
                  (m_case + "|" + m_client.source()["adb"].toObject()["serial"].toString())
                      .toUtf8(),
                  QCryptographicHash::Sha256)
                  .toHex()),
      m_apps->currentData().toString());
}
/// @brief 缺失项继承全局默认，并对恢复值执行控件范围校验；输入授权不持久化。
void VisualWorkspace::loadPreferences() {
  QSettings state("AutoCode", "GameTest");
  auto options =
      QJsonDocument::fromJson(state.value("gamedev/visualOptions").toByteArray()).object();
  options.remove("application");
  if (!m_case.isEmpty()) {
    const auto caseKey = QString::fromLatin1(
        QCryptographicHash::hash(QDir::cleanPath(m_case).toCaseFolded().toUtf8(),
                                 QCryptographicHash::Sha256)
            .toHex());
    const auto local =
        QJsonDocument::fromJson(state.value("gamedev/caseOptions/" + caseKey).toByteArray())
            .object();
    for (auto it = local.begin(); it != local.end(); ++it) options[it.key()] = it.value();
  }
  m_defaultPackage = options["application"].toString();
  m_concurrency->setValue(qBound(1, options.value("concurrency").toInt(4), 64));
  m_repeat->setValue(qBound(1, options.value("repeat").toInt(1), 1000));
  m_restartAttempts->setValue(qBound(0, options.value("restart").toInt(1), 5));
  m_healthTimeout->setValue(qBound(1000, options.value("timeout").toInt(15000), 60000));
  const int execution = m_execution->findData(options["execution"].toString());
  if (execution >= 0) m_execution->setCurrentIndex(execution);
  const int rate = m_rate->findData(options.value("rate").toInt(1000));
  if (rate >= 0) m_rate->setCurrentIndex(rate);
  updateRefreshInterval();
}
void VisualWorkspace::connectSelected() {
  if (locked()) return;
  if (m_client.active()) {
    emit message(QStringLiteral("请先断开当前设备会话"));
    return;
  }
  QString mappingError;
  if (!validateDeviceMap(&mappingError)) {
    emit message(mappingError);
    return;
  }
  const auto source = selectedSource();
  if (source.isEmpty()) {
    emit message(QStringLiteral("请先启动实例并选择其实际 ADB 串号"));
    return;
  }
  if (!QFileInfo::exists(m_runner)) {
    emit message(QStringLiteral("runner 不存在，请重新选择"));
    return;
  }
  clearRestoreReservation();
  clearFrame();
  m_deviceOffline = false;
  m_offlineNotice = false;
  m_preparationReason.clear();
  setStatusText(QStringLiteral("正在连接设备，冷启动预算最多 75 秒…"));
  m_client.connectDevice(m_runner, source);
}
void VisualWorkspace::operate(const QString &action, const QJsonObject &args) {
  if (locked() || m_mode->currentIndex() != 1 || m_frozen) {
    emit message(QStringLiteral("请先选择操作设备模式并刷新当前画面"));
    return;
  }
  if (m_displayedFrame.isEmpty() || !m_client.request(action, args, m_displayedFrame)) {
    emit message(QStringLiteral("设备正在处理上一条命令，或连接已断开，请刷新后重试"));
    return;
  }
  if (m_record->isChecked()) {
    m_recordFrame = m_image;
    m_recordAction = action;
    m_recordAt = QDateTime::currentMSecsSinceEpoch();
    refreshState();
  }
}
void VisualWorkspace::recordCompleted(const QString &action, const QJsonObject &args) {
  const QString pending = std::exchange(m_recordAction, QString());
  if (locked()) {
    m_recordFrame = {};
    return;
  }
  if (pending != action || m_recordFrame.isNull() || m_flow->directory().isEmpty()) return;
  QByteArray encoded;
  QBuffer buffer(&encoded);
  buffer.open(QIODevice::WriteOnly);
  if (!m_recordFrame.save(&buffer, "PNG") || ++m_recordCount > 200 ||
      (m_recordBytes += encoded.size()) > 64 * 1024 * 1024) {
    m_record->setChecked(false);
    emit message(QStringLiteral("操作已完成，但录制超过 200 帧/64MiB 或编码失败；已停止录制"));
    return;
  }
  const QString relative =
      "assets/recordings/" +
      QString::fromLatin1(QCryptographicHash::hash(encoded, QCryptographicHash::Sha256).toHex()) +
      ".png";
  const QString path = QDir(m_flow->directory()).filePath(relative);
  QDir().mkpath(QFileInfo(path).absolutePath());
  if (QFileInfo::exists(path)) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.readAll() != encoded) {
      m_record->setChecked(false);
      emit message(QStringLiteral("录制图片已被外部修改，未覆盖原图"));
      return;
    }
  } else {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(encoded) != encoded.size() ||
        !file.commit()) {
      m_record->setChecked(false);
      emit message(QStringLiteral("操作已完成，但录制截图保存失败；已停止录制"));
      return;
    }
  }
  const qint64 gap = m_lastRecorded ? qMax<qint64>(0, m_recordAt - m_lastRecorded) : 0;
  if (gap >= 300) m_flow->appendAction("sleep", {{"ms", int(qMin<qint64>(gap, 10000))}});
  m_flow->appendRecorded(action, args,
                         {{"image", relative}, {"recordedAt", m_recordAt}, {"delayMs", gap}});
  m_lastRecorded = QDateTime::currentMSecsSinceEpoch();
  m_recordFrame = {};
  emit message(QStringLiteral("操作已录为步骤；可删除固定等待或升级为等待图片出现"));
  refreshState();
}
void VisualWorkspace::refreshState() {
  const bool connected = m_client.connected();
  m_scope->setEnabled(!locked());
  m_install->setEnabled(!m_client.active() && !locked());
  m_instances->setEnabled(!m_client.active() && !locked());
  m_serial->setEnabled(!m_client.active() && !locked());
  const bool viewOnly = m_canvas->mode() != DeviceCanvas::Mode::kOperate;
  m_canvas->setEnabled((viewOnly && !m_image.isNull()) ||
                       (connected && !m_client.busy() && !locked()));
  m_mode->setEnabled(!locked());
  m_flow->setEnabled(m_recordAction.isEmpty());
  m_flow->setReadOnly(locked());
  emit interactionLockedChanged(locked());
  m_devices->setEnabled(!preparing());
  m_profile->setEnabled(!locked());
  m_repeat->setEnabled(!locked());
  m_runInput->setEnabled(!locked());
  m_concurrency->setEnabled(!locked());
  m_execution->setEnabled(!locked());
  m_autoRestart->setEnabled(!locked());
  m_apps->setEnabled(!locked() && m_client.connected() &&
                     m_appSerial == m_client.source()["adb"].toObject()["serial"].toString());
  m_restartAttempts->setEnabled(!locked());
  m_healthTimeout->setEnabled(!locked());
  m_attempts->setEnabled(m_recordAction.isEmpty());
  m_record->setEnabled(!locked() && connected && !m_flow->directory().isEmpty());
  for (auto *action : m_editActions) action->setEnabled(!locked());
  for (auto *action : m_frameActions) action->setEnabled(canEditFrame());
  for (auto *widget : m_editWidgets) widget->setEnabled(!locked());
  for (int i = 0; i < m_devices->topLevelItemCount(); ++i) {
    auto *row = m_devices->topLevelItem(i);
    auto flags = row->flags();
    row->setFlags(locked() ? flags & ~Qt::ItemIsUserCheckable : flags | Qt::ItemIsUserCheckable);
    if (auto *widget = m_devices->itemWidget(row, 3)) widget->setEnabled(!locked());
  }
  m_deviceParameters->setEnabled(!locked() && m_devices->currentItem());
  m_connectButton->setEnabled(!locked() && !m_client.active() && !selectedSource().isEmpty());
  m_stopAction->setEnabled(m_offlineBusy || (locked() && m_phase != RunPhase::Stopping));
  m_continueAction->setEnabled(m_phase == RunPhase::Paused);
  m_nextAction->setEnabled(m_phase == RunPhase::Paused);
  if (!connected) m_refresh.stop();
}
void VisualWorkspace::updateRefreshInterval() {
  if (!m_rate || !m_mode) return;
  // 操作、取图、录制都要求画面稳定，统一锁到 1 FPS；查看模式才使用所选频率。
  const bool locked = m_mode->currentIndex() != 0 || (m_record && m_record->isChecked());
  m_refresh.setInterval(locked ? 1000 : m_rate->currentData().toInt());
}
void VisualWorkspace::setStatusText(const QString &text) {
  m_statusText = text;
  updateMetricsText();
}
void VisualWorkspace::updateMetricsText() {
  if (!m_status || !m_serial) return;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  while (!m_frameStamps.isEmpty() && now - m_frameStamps.first() > 5000)
    m_frameStamps.removeFirst();
  if (m_lastSampledAt > 0) m_lastFrameAgeMs = now - m_lastSampledAt;

  if (!m_bandwidthClock.isValid()) m_bandwidthClock.start();
  const qint64 bandwidthElapsed = m_bandwidthClock.restart();
  if (bandwidthElapsed > 0) m_bandwidthKBps = m_bandwidthBytes * 1000.0 / bandwidthElapsed / 1024.0;
  m_bandwidthBytes = 0;
  // 带宽为空闲时保留最近一次非零值，避免指标反复出现/消失。
  if (m_bandwidthKBps > 0) m_displayedBandwidthKBps = m_bandwidthKBps;

  QStringList parts;
  // 帧龄数值位数会持续变化，放到状态行最末尾，避免后续指标和状态文字反复位移。
  QString frameAge;
  if (m_client.connected()) {
    parts << QStringLiteral("已连接 ") + (m_serial->currentText().isEmpty()
                                              ? QStringLiteral("设备")
                                              : m_serial->currentText());
    if (m_image.width() > 0)
      parts << QStringLiteral("%1×%2").arg(m_image.width()).arg(m_image.height());
    double fps = 0;
    if (m_frameStamps.size() >= 2) {
      const qint64 span = m_frameStamps.last() - m_frameStamps.first();
      if (span > 0) fps = (m_frameStamps.size() - 1) * 1000.0 / span;
    }
    // 新帧未到时沿用上次帧率，避免 FPS 反复出现/消失导致整行抖动。
    if (fps > 0) m_displayedFps = fps;
    if (m_displayedFps > 0)
      parts << QString::number(m_displayedFps, 'f', 1) + QStringLiteral(" FPS");
    if (m_frozen) {
      frameAge = QStringLiteral("已冻结");
    } else if (m_lastFrameAgeMs >= 0) {
      const QColor color = m_lastFrameAgeMs > 2500   ? AuiStyle::errorTextColor()
                           : m_lastFrameAgeMs > 1200 ? AuiStyle::warningColor()
                                                     : AuiStyle::secondaryTextColor();
      frameAge = QStringLiteral("<span style=\"color:%1\">帧龄 %2ms</span>")
                     .arg(color.name())
                     .arg(m_lastFrameAgeMs);
    } else {
      frameAge = QStringLiteral("等待画面…");
    }
    if (m_lastCommandMs > 0) parts << QStringLiteral("命令 %1ms").arg(m_lastCommandMs);
    if (m_lastMatchMs > 0) parts << QStringLiteral("检测 %1ms").arg(m_lastMatchMs);
    if (m_lastFrameBytes > 0)
      parts << QStringLiteral("帧 %1KB").arg(m_lastFrameBytes / 1024.0, 0, 'f', 0);
    if (m_displayedBandwidthKBps > 0.5)
      parts << QStringLiteral("%1KB/s").arg(m_displayedBandwidthKBps, 0, 'f', 0);
    if (m_droppedFrames > 0) parts << QStringLiteral("丢帧 %1").arg(m_droppedFrames);
  }
  QString html = parts.join(QStringLiteral(" · "));
  if (!m_statusText.isEmpty()) {
    if (!html.isEmpty()) html += QStringLiteral(" · ");
    html += m_statusText.toHtmlEscaped();
  }
  if (!frameAge.isEmpty()) {
    if (!html.isEmpty()) html += QStringLiteral(" · ");
    html += frameAge;
  }
  m_status->setText(html);
}
bool VisualWorkspace::openCase(const QString &path) {
  if (locked()) return false;
  rememberDevices();
  const bool changed = m_case != path;
  if (m_flow->loadCase(path) == FlowEditor::OpenResult::Failed) return false;
  if (changed) {
    savePreferences();
    for (int i = 0; i < m_devices->topLevelItemCount(); ++i) {
      m_devices->topLevelItem(i)->setText(4, {});
      m_devices->topLevelItem(i)->setText(5, {});
    }
    m_parameters = {};
    clearRestoreReservation();
    m_confirmedFingerprint.clear();
    m_runStates.reset();
    m_runTarget.clear();
    m_runAttempt.clear();
    m_renderedStates.clear();
    clearFrame();
    m_minFrameSequence = m_client.requestSequence() + 1;
  }
  m_case = path;
  if (changed) {
    m_preparationReason.clear();
    loadPreferences();
  }
  m_selectedApp =
      QSettings("AutoCode", "GameTest")
          .value("gamedev/application/" +
                 QString::fromLatin1(
                     QCryptographicHash::hash(
                         (m_case + "|" + m_client.source()["adb"].toObject()["serial"].toString())
                             .toUtf8(),
                         QCryptographicHash::Sha256)
                         .toHex()))
          .toString();
  m_apps->setCurrentIndex(m_apps->findData(m_selectedApp));
  if (path.isEmpty()) {
    m_profile->clear();
    for (int i = 0; i < m_devices->topLevelItemCount(); ++i) {
      auto *row = m_devices->topLevelItem(i);
      row->setData(0, Qt::UserRole + 1, QJsonObject());
      row->setCheckState(0, Qt::Unchecked);
      if (auto *combo = qobject_cast<QComboBox *>(m_devices->itemWidget(row, 3))) {
        combo->clear();
        combo->addItem(QStringLiteral("用例默认"), "");
      }
    }
    m_parameters = {};
    m_parameterFile.clear();
    refreshState();
    setStatusText(QStringLiteral("请打开用例"));
    return true;
  }
  QJsonObject config;
  QString error;
  readJsonObject(QDir(path).filePath("case.json"), 4 * 1024 * 1024, &config, &error);
  const auto profiles = config["profiles"].toObject();
  {
    QSignalBlocker guard(m_profile);
    m_profile->clear();
    m_profile->addItems(profiles.keys());
    m_profile->setCurrentText(config["profile"].toString());
  }
  for (int index = 0; index < m_devices->topLevelItemCount(); ++index) {
    auto *combo = AuiComboBox::createForTable(m_devices);
    combo->addItem(QStringLiteral("用例默认"), "");
    for (const auto &name : profiles.keys()) combo->addItem(name, name);
    auto *row = m_devices->topLevelItem(index);
    const auto saved =
        DeviceWorkspaceSettings::load(row->data(0, Qt::UserRole + 2).toString(), path);
    combo->setCurrentIndex(qMax(0, combo->findData(saved["profile"].toString())));
    row->setData(0, Qt::UserRole + 1, saved["params"].toObject());
    row->setData(0, Qt::UserRole + 3, saved["verifiedSerial"].toString());
    row->setData(0, Qt::UserRole + 5, saved["application"].toString());
    row->setData(0, Qt::UserRole + 6, saved["verifiedIdentity"].toString());
    row->setCheckState(0, saved["checked"].toBool() ? Qt::Checked : Qt::Unchecked);
    const QString serial = saved["serial"].toString();
    if ((saved["manual"].toBool() ||
         row->data(0, Qt::UserRole).toJsonObject()["serial"].toString().isEmpty()) &&
        !serial.isEmpty() && m_serial->findData(serial) >= 0) {
      auto instance = row->data(0, Qt::UserRole).toJsonObject();
      if (!instance["serial"].toString().isEmpty() && instance["serial"] != serial)
        row->setData(0, Qt::UserRole + 3, QString());
      instance["serial"] = serial;
      instance["mapping"] = "manual";
      row->setData(0, Qt::UserRole, instance);
      row->setText(2, serial);
      m_instances->setItemData(index, instance);
    }
    m_devices->setItemWidget(row, 3, combo);
    AuiComboBox::connectValueCommitted(combo, this, [this] {
      updateDeviceDetails();
      rememberDevices();
    });
  }
  selectInstance();
  if (changed) {
    setStatusText(m_client.connected() ? QStringLiteral("用例已切换，正在获取新画面")
                                       : QStringLiteral("用例已切换，请连接设备获取新画面"));
    if (m_client.connected()) {
      m_client.request("capture");
      m_refresh.start();
    }
  }
  refreshState();
  return true;
}
void VisualWorkspace::rememberDevices() {
  if (!m_devices || m_case.isEmpty()) return;
  for (int index = 0; index < m_devices->topLevelItemCount(); ++index) {
    auto *row = m_devices->topLevelItem(index);
    const QString id = row->data(0, Qt::UserRole + 2).toString();
    if (id.isEmpty()) continue;
    auto *combo = qobject_cast<QComboBox *>(m_devices->itemWidget(row, 3));
    if (!combo) continue;
    DeviceWorkspaceSettings::save(
        id, m_case,
        {{"serial", row->data(0, Qt::UserRole).toJsonObject()["serial"]},
         {"params", row->data(0, Qt::UserRole + 1).toJsonObject()},
         {"profile", combo->currentData().toString()},
         {"checked", row->checkState(0) == Qt::Checked},
         {"verifiedSerial", row->data(0, Qt::UserRole + 3).toString()},
         {"verifiedIdentity", row->data(0, Qt::UserRole + 6).toString()},
         {"manual", row->data(0, Qt::UserRole).toJsonObject()["mapping"] == "manual"},
         {"application", row->data(0, Qt::UserRole + 5).toString()}});
  }
}
void VisualWorkspace::configurationWritten(const QString &path) {
  // 其他文件的本机保存不能重载或接纳当前用例的配置版本。
  const QString root = QFileInfo(m_case).absoluteFilePath();
  const QString written = path.isEmpty() ? QString() : QFileInfo(path).absoluteFilePath();
  if (!path.isEmpty() && (m_case.isEmpty() || !written.startsWith(root + '/', Qt::CaseInsensitive)))
    return;
  m_flow->acceptLocalWrite(path);
  if (QFileInfo(path).fileName() == "manifest.json" ||
      (!path.isEmpty() && path == m_flow->currentFile())) {
    m_flow->invalidateContext();
    if (!m_flow->reloadCase())
      emit message(QStringLiteral("源码已写入，可视化缓冲未重载；请处理未提交内容或重新载入用例"));
  } else
    m_flow->refreshAssets(written == QDir(root).filePath("case.json"));
  if (m_flow->contextCurrent()) emit caseContextAccepted(m_case);
  QJsonObject config;
  QString error;
  if (!m_case.isEmpty() &&
      readJsonObject(QDir(m_case).filePath("case.json"), 4 * 1024 * 1024, &config, &error)) {
    const QSignalBlocker blocker(m_profile);
    m_profile->clear();
    m_profile->addItems(config["profiles"].toObject().keys());
    m_profile->setCurrentText(config["profile"].toString());
    for (int i = 0; i < m_devices->topLevelItemCount(); ++i) {
      auto *row = m_devices->topLevelItem(i);
      if (auto *combo = qobject_cast<QComboBox *>(m_devices->itemWidget(row, 3))) {
        const auto selected = combo->currentData();
        const QSignalBlocker guard(combo);
        combo->clear();
        combo->addItem(QStringLiteral("用例默认"), "");
        for (const auto &name : config["profiles"].toObject().keys()) combo->addItem(name, name);
        combo->setCurrentIndex(qMax(0, combo->findData(selected)));
      }
    }
  }
  updateDeviceDetails();
}
bool VisualWorkspace::resolveUnsaved() {
  if (locked()) {
    emit message(QStringLiteral("请先结束准备或运行"));
    return false;
  }
  if (!m_recordAction.isEmpty()) {
    emit message(QStringLiteral("请等待当前录制动作完成"));
    return false;
  }
  return m_flow->resolvePendingEdits();
}
void VisualWorkspace::runFlow(bool debug) {
  if (m_offlineBusy) {
    emit message(QStringLiteral("请先停止或等待离线试跑结束"));
    return;
  }
  // 校验设备映射和运行范围；调试始终固定当前会话，不隐式使用批量勾选。
  const bool checked = !debug && m_scope->currentData() == "checked";
  QString mappingError;
  if (!validateDeviceMap(&mappingError)) {
    emit message(mappingError);
    return;
  }
  if ((!m_client.connected() || m_image.isNull()) && (debug || !checked)) {
    emit message(QStringLiteral("调试/当前设备运行需要连接；批量运行可勾选已绑定设备后直接预检"));
    return;
  }
  if (locked()) return;
  if (!m_recordAction.isEmpty()) {
    emit message(QStringLiteral("请等待当前录制动作完成后再运行"));
    return;
  }
  QString runError;
  rememberDevices();
  QJsonArray targets;
  QSet<QString> serials;
  for (int index = 0; index < m_devices->topLevelItemCount(); ++index) {
    auto *row = m_devices->topLevelItem(index);
    if (!checked || row->checkState(0) != Qt::Checked) continue;
    const auto instance = row->data(0, Qt::UserRole).toJsonObject();
    const QString serial = instance["serial"].toString();
    if (!instance["running"].toBool() || serial.isEmpty() || serials.contains(serial)) {
      emit message(QStringLiteral("批量设备未启动、串号未绑定或重复，请先逐个连接核对"));
      return;
    }
    serials.insert(serial);
    QJsonObject source{{"type", "adb"},
                       {"adb", QJsonObject{{"path", m_discovered["adb"]}, {"serial", serial}}}};
    source["id"] = "ld-" + QString::number(instance["index"].toInt());
    auto *profile = qobject_cast<QComboBox *>(m_devices->itemWidget(row, 3));
    if (profile && !profile->currentData().toString().isEmpty())
      source["profile"] = profile->currentData().toString();
    source["params"] = row->data(0, Qt::UserRole + 1).toJsonObject();
    source["androidPackage"] = row->data(0, Qt::UserRole + 5).toString();
    targets.append(source);
  }
  if (checked && targets.isEmpty()) {
    emit message(QStringLiteral("请勾选至少一个批量设备"));
    return;
  }
  if (targets.isEmpty()) {
    targets.append(currentTarget());
  }
  if (m_autoRestart->isChecked()) {
    if (debug) {
      emit message(QStringLiteral("自动重启需要选择游戏；步骤调试时请先关闭自动重启"));
      return;
    }
    for (int index = 0; index < targets.size(); ++index) {
      auto target = targets[index].toObject();
      if (target["androidPackage"].toString().isEmpty())
        target["androidPackage"] = checked ? m_defaultPackage : m_apps->currentData().toString();
      if (target["androidPackage"].toString().isEmpty()) {
        emit message(QStringLiteral("请为目标设置设备应用或批量默认应用"));
        return;
      }
      target["restartAttempts"] = m_restartAttempts->value();
      target["healthTimeoutMs"] = m_healthTimeout->value();
      targets[index] = target;
    }
  }
  if (!m_autoRestart->isChecked()) {
    for (int i = 0; i < targets.size(); ++i) {
      auto target = targets[i].toObject();
      target.remove("androidPackage");
      targets[i] = target;
    }
  }
  const auto ticket = beginPreparation();
  // 后续所有等待只持有本次票据；取消后即使新任务已进入 Preparing，也不能接管它。
  const auto current = [this, ticket] { return preparationCurrent(ticket); };
  m_progress = std::make_shared<PreparationProgress>();
  m_progress->stage = 0;
  m_preparationTimer.start();
  if (!preflightTargets(targets, ticket, &runError) || !current()) {
    if (current()) cancelPreparation(true, runError);
    return;
  }
  setStatusText(QStringLiteral("准备中：按有效方案与参数校验流程…"));
  if (!m_flow->prepareTargets(targets, m_parameters, &runError, ticket.cancelled) || !current()) {
    if (current()) cancelPreparation(true, runError);
    return;
  }
  if (debug && !m_flow->resolveDebugSelection(&runError)) {
    if (current())
      cancelPreparation(true, runError.isEmpty() ? QStringLiteral("调试准备已取消") : runError);
    return;
  }
  if (!current()) return;
  // 准备阶段冻结交互上下文，后台收集实际输入，再让用户确认摘要。
  if (!prepareInputPlan(targets, ticket) || !current()) return;
  if (!confirmRun(targets, debug) || !current()) {
    if (current()) cancelPreparation(true);
    return;
  }
  m_progress->stage = 3;
  m_preparationTimer.start();
  const bool committed = m_flow->commitPreparedRun(&runError);
  if (!current()) return;
  if (!committed) {
    m_confirmedFingerprint.clear();
    cancelPreparation(true, QStringLiteral("运行准备失败：") + runError);
    emit message(runError);
    return;
  }
  for (auto it = m_inputPlan->files.begin(); it != m_inputPlan->files.end(); ++it)
    if (it.value() == m_flow->m_preparedPath)
      m_inputPlan->hashes[it.key()] = m_inputPlan->frozenHashes.value(it.key());
  if (!m_confirmedFingerprint.isEmpty())
    m_confirmedFingerprint = confirmationFingerprint(targets, debug);
  // 临时覆盖由本次运行持有，直到进程退出/准备取消；报告与录制证据不放在此目录。
  m_runTemporary = std::make_shared<QTemporaryDir>(QDir::tempPath() + "/game-run-XXXXXX");
  auto writeConfig = [this](const QString &name, const QJsonObject &value) {
    if (!m_runTemporary->isValid()) return QString();
    const QString path = m_runTemporary->filePath(name);
    const auto data = QJsonDocument(value).toJson();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
      return QString();
    return path;
  };
  RunRequest request;
  request.caseDirectory = m_case;
  request.runner = m_runner;
  request.sourceKind =
      debug ? RunRequest::SourceKind::SourceOverride : RunRequest::SourceKind::TargetsFile;
  request.targetPath =
      debug
          ? writeConfig("source.json", m_client.source())
          : writeConfig("targets.json", {{"targets", targets},
                                         {"concurrency", m_concurrency->value()},
                                         {"executionMode", m_execution->currentData().toString()}});
  auto requestParameters = m_parameters;
  if (debug) {
    const auto extra = targets.first().toObject()["params"].toObject();
    for (auto it = extra.begin(); it != extra.end(); ++it) requestParameters[it.key()] = it.value();
  }
  m_parameterFile =
      requestParameters.isEmpty() ? QString() : writeConfig("params.json", requestParameters);
  if (request.targetPath.isEmpty() || (!requestParameters.isEmpty() && m_parameterFile.isEmpty())) {
    cancelPreparation(true, QStringLiteral("无法生成本次运行的临时配置"));
    return;
  }
  request.parameterPath = m_parameterFile;
  request.profile = debug ? targets.first().toObject()["profile"].toString() : QString();
  request.debug = debug;
  request.until = debug ? m_flow->debugUntil() : QString();
  request.repeat = repeatCount();
  request.allowInput = allowRunInput();
  setRunTargets(targets);
  if (debug) {
    auto target = targets.first().toObject();
    target["id"] = "";
    setRunTargets(QJsonArray{target});
  }
  m_refresh.stop();
  if (debug) m_debugHeartbeat.start();
  // 复制任务独立持有目录所有权；取消只撤销当前工作区的继续执行资格。
  const auto owner = m_runTemporary;
  const auto cancelled = ticket.cancelled;
  const auto plan = m_inputPlan;
  const auto progress = m_progress;
  progress->stage = 2;
  progress->files = 0;
  progress->bytes = 0;
  m_preparationTimer.start();
  const QString frozen = owner->filePath("package/" + QFileInfo(m_case).fileName());
  auto *copy = new QFutureWatcher<QString>(this);
  connect(copy, &QFutureWatcher<QString>::finished, this,
          [this, copy, owner, request, frozen, ticket]() mutable {
            const QString error = copy->result();
            copy->deleteLater();
            if (!preparationCurrent(ticket) || m_runTemporary != owner) return;
            m_preparationTimer.stop();
            if (!error.isEmpty()) {
              m_confirmedFingerprint.clear();
              cancelPreparation(true, error);
              return;
            }
            request.launchDirectory = frozen;
            m_afterStop = [this, request, ticket] {
              if (preparationCurrent(ticket)) emit runRequested(request);
            };
            setStatusText(QStringLiteral("准备中：依赖包已校验并冻结，正在释放预览"));
            m_client.stop();
          });
  copy->setFuture(QtConcurrent::run([owner, plan, frozen, cancelled, progress] {
    try {
      plan->copyTo(frozen, cancelled.get(), [progress](int files, qint64 bytes) {
        progress->files = files;
        progress->bytes = bytes;
      });
      return QString();
    } catch (const Error &error) {
      return error.message;
    } catch (const std::exception &error) {
      return QString::fromUtf8(error.what());
    }
  }));
}
void VisualWorkspace::setRunTargets(const QJsonArray &targets) { m_executionTargets = targets; }
/// @brief 查询参数与临时文件由任务持有，取消或旧上下文不会回填设备信息。
QJsonObject VisualWorkspace::queryTargets(const QJsonArray &targets, bool includeApps,
                                          std::shared_ptr<std::atomic_bool> cancelled,
                                          QString *error) {
  const auto owner = std::make_shared<QTemporaryDir>(QDir::tempPath() + "/game-query-XXXXXX");
  const QString path = owner->filePath("targets.json");
  QSaveFile file(path);
  const auto bytes =
      QJsonDocument(QJsonObject{{"targets", targets}, {"includeApps", includeApps}}).toJson();
  if (!owner->isValid() || !file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
      !file.commit()) {
    if (error) *error = QStringLiteral("无法保存只读设备查询");
    return {};
  }
  const QString runner = m_runner;
  const auto value = backgroundTask(
      [owner, path, runner, cancelled, targets] {
        try {
          const auto info = runnerQuery(runner, {"--version", "--json"}, 5000, cancelled.get());
          if (!info["features"].toArray().contains("targetInspect.v1"))
            throw Error(ExitEnvironment, "query.version",
                        QStringLiteral("runner 不支持当前只读设备检查，请选择 0.5.6 或更新版本"));
          return QJsonObject{
              {"ok", true},
              {"value", runnerQuery(runner, {"--inspect-targets", path},
                                    30000 + targets.size() * 12000, cancelled.get())["result"]}};
        } catch (const Error &failure) {
          return QJsonObject{{"ok", false}, {"error", failure.message}};
        }
      },
      cancelled);
  if (!value || cancelled->load()) {
    if (error) *error = QStringLiteral("设备查询已取消");
    return {};
  }
  if (!(*value)["ok"].toBool()) {
    if (error) *error = (*value)["error"].toString();
    return {};
  }
  return (*value)["value"].toObject();
}
bool VisualWorkspace::preflightTargets(const QJsonArray &targets, const PreparationTicket &ticket,
                                       QString *error) {
  const auto report = queryTargets(targets, false, ticket.cancelled, error);
  if (report.isEmpty() || !preparationCurrent(ticket)) return false;
  const auto rows = report["targets"].toArray();
  if (rows.size() != targets.size()) {
    if (error) *error = QStringLiteral("设备查询结果不完整");
    return false;
  }
  for (const auto &value : rows) {
    const auto row = value.toObject();
    const QString serial = row["serial"].toString();
    auto locate = [&](const QString &state) {
      for (int i = 0; i < m_devices->topLevelItemCount(); ++i) {
        auto *item = m_devices->topLevelItem(i);
        if (item->data(0, Qt::UserRole).toJsonObject()["serial"] == serial) {
          m_devices->setCurrentItem(item);
          m_devices->scrollToItem(item);
          item->setText(4, state);
          item->setToolTip(4, QStringLiteral("本轮准备检查失败"));
        }
      }
    };
    if (row["state"] != "device") {
      locate(QStringLiteral("设备不可用"));
      const QMap<QString, QString> states{{"offline", QStringLiteral("离线")},
                                          {"unauthorized", QStringLiteral("未授权")},
                                          {"missing", QStringLiteral("未发现")}};
      if (error)
        *error = QStringLiteral("设备 %1 当前%2，请检查模拟器及 ADB 授权")
                     .arg(serial, states.value(row["state"].toString(), row["state"].toString()));
      return false;
    }
    if (row.contains("queryError") ||
        (row.contains("packageInstalled") && !row["packageInstalled"].toBool())) {
      locate(QStringLiteral("恢复应用不可用"));
      if (error)
        *error = QStringLiteral("设备 %1 无法确认应用 %2 已安装：%3")
                     .arg(serial, row["androidPackage"].toString(), row["queryError"].toString());
      return false;
    }
  }
  emit message(QStringLiteral("已完成 %1 个目标的只读在线检查；采样时间 %2")
                   .arg(rows.size())
                   .arg(QDateTime::fromMSecsSinceEpoch(report["sampledAt"].toInteger())
                            .toString("HH:mm:ss")));
  return true;
}
void VisualWorkspace::loadApplications() {
  if (locked()) return;
  if (m_client.connected()) {
    m_client.request("apps");
    return;
  }
  const auto source = selectedSource();
  if (source.isEmpty()) {
    emit message(QStringLiteral("请先选择已启动且已绑定串号的设备"));
    return;
  }
  if (m_appQueryCancelled) m_appQueryCancelled->store(true);
  const auto cancelled = m_appQueryCancelled = std::make_shared<std::atomic_bool>(false);
  const QString directory = m_case, serial = source["adb"].toObject()["serial"].toString();
  setStatusText(QStringLiteral("正在只读加载所选设备应用，不占用预览会话…"));
  QString error;
  auto target = source;
  target["id"] = "apps";
  const auto report = queryTargets(QJsonArray{target}, true, cancelled, &error);
  if (cancelled->load() || directory != m_case || locked() || selectedSource() != source) return;
  if (report["targets"].toArray().isEmpty() || !error.isEmpty()) {
    emit message(error);
    return;
  }
  const auto result = report["targets"].toArray().first().toObject();
  if (result["state"] != "device" || result.contains("queryError")) {
    emit message(QStringLiteral("设备不可用或应用枚举失败：") + serial);
    return;
  }
  QStringList packages;
  for (const auto &value : result["apps"].toArray()) packages << value.toString();
  if (packages.isEmpty()) {
    emit message(QStringLiteral("设备未返回可用应用"));
    return;
  }
  bool accepted = false;
  const QString package = AuiInputDialog::getItem(
      this, QStringLiteral("批量应用"),
      QStringLiteral("为当前用例设置默认包名，来源设备：") + serial, packages, 0, &accepted, true);
  if (accepted) {
    m_defaultPackage = package;
    savePreferences();
    updateDeviceDetails();
  }
}
/// @brief 收集任务只读值拷贝，进度通过原子计数回传，不跨线程访问控件。
bool VisualWorkspace::prepareInputPlan(const QJsonArray &targets, const PreparationTicket &ticket) {
  const auto cancelled = ticket.cancelled;
  const auto progress = m_progress;
  progress->files = 0;
  progress->bytes = 0;
  progress->stage = 1;
  m_preparationTimer.start();
  const QString root = m_case, models = m_modelsRoot;
  QStringList profiles;
  for (const auto &value : targets) profiles << value.toObject()["profile"].toString();
  // 缺省方案按用例配置解释，不能把空串误判成不存在的 profile。
  if (profiles.contains(QString())) {
    QJsonObject config;
    QString error;
    if (readJsonObject(QDir(root).filePath("case.json"), 4 * 1024 * 1024, &config, &error))
      for (auto &profile : profiles)
        if (profile.isEmpty()) profile = config["profile"].toString();
  }
  const QMap<QString, QJsonObject> overrides{{m_flow->m_preparedPath, m_flow->m_preparedDocument}};
  const QStringList dependencies = m_flow->m_preparedDependencies;
  struct Result {
    std::shared_ptr<PackageInputs> plan;
    QString error;
    QJsonObject diagnostic;
  };
  QFutureWatcher<Result> watcher;
  QEventLoop loop;
  connect(&watcher, &QFutureWatcher<Result>::finished, &loop, &QEventLoop::quit);
  watcher.setFuture(
      QtConcurrent::run([root, models, profiles, overrides, cancelled, progress, dependencies] {
        Result result;
        try {
          result.plan = std::make_shared<PackageInputs>(PackageInputs::collect(
              root, profiles, overrides, models, cancelled.get(),
              [progress](int files, qint64 bytes) {
                progress->files = files;
                progress->bytes = bytes;
              },
              dependencies));
        } catch (const PackageInputError &error) {
          result.error = error.message;
          result.diagnostic = QJsonObject{
              {"kind", error.kind}, {"message", error.message}, {"details", error.details}};
        } catch (const Error &error) {
          result.error = error.message;
        } catch (const std::exception &error) {
          result.error = QString::fromUtf8(error.what());
        }
        return result;
      }));
  QTimer cancellation;
  cancellation.setInterval(50);
  connect(&cancellation, &QTimer::timeout, &loop, [&] {
    if (cancelled->load()) loop.quit();
  });
  cancellation.start();
  if (!watcher.isFinished()) loop.exec();
  if (!watcher.isFinished() || cancelled->load()) return false;
  const auto result = watcher.result();
  if (!preparationCurrent(ticket)) return false;
  if (!result.error.isEmpty()) {
    if (!result.diagnostic.isEmpty()) m_flow->reportInputFailure(result.diagnostic);
    cancelPreparation(true, result.error);
    return false;
  }
  m_inputPlan = result.plan;
  m_inputPlan->preparationStats = m_flow->preparedStatistics();
  m_preparationTimer.stop();
  return true;
}
bool VisualWorkspace::validatePendingRun(QString *error) const {
  // 冻结线程已经校验所有字节；runner 在发布报告快照前独立复核输入清单。
  if (m_runTemporary && !m_flow->contextCurrent(error)) return false;
  if (m_runTemporary &&
      !QFileInfo(m_runTemporary->filePath("package/" + QFileInfo(m_case).fileName() +
                                          "/.game-inputs.json"))
           .isFile()) {
    if (error) *error = QStringLiteral("冻结输入清单丢失，启动已取消");
    return false;
  }
  return true;
}
int VisualWorkspace::repeatCount() const { return m_repeat->value(); }
bool VisualWorkspace::allowRunInput() const { return m_runInput->isChecked(); }
void VisualWorkspace::clearRestoreReservation() {
  ++m_restoreGeneration;
  m_restorePending = false;
  m_resumeSource = {};
  m_resumeCase.clear();
}
void VisualWorkspace::clearFrame() {
  m_frameDetails->setText(QStringLiteral("暂无画面"));
  m_image = {};
  m_displayedFrame.clear();
  m_frameCase.clear();
  m_frameSession.clear();
  m_frameSource = {};
  m_frameOrigin = FrameOrigin::None;
  m_lastSampledAt = 0;
  m_lastFrameAgeMs = -1;
  m_convertingTarget = false;
  m_frozen = false;
  m_recordFrame = {};
  m_recordAction.clear();
  m_record->setChecked(false);
  m_recordCount = 0;
  m_recordBytes = 0;
  m_lastRecorded = 0;
  m_canvas->displayFrame({});
  setViewMode();
}
bool VisualWorkspace::canEditFrame() const {
  if (locked() || m_case.isEmpty() || m_image.isNull() || m_frameCase != m_case) return false;
  if (m_frameOrigin == FrameOrigin::Recorded || m_frameOrigin == FrameOrigin::Imported) return true;
  return m_frameOrigin == FrameOrigin::Live && m_client.connected() &&
         m_frameSession == m_client.sessionId() && m_frameSource == m_client.source() &&
         !m_displayedFrame.isEmpty();
}
PreparationTicket VisualWorkspace::beginPreparation() {
  const auto ticket = m_preparation.begin();
  clearRestoreReservation();
  m_resumeSource = m_client.connected() ? m_client.source() : QJsonObject();
  m_resumeCase = m_case;
  m_flow->flushProperties();
  m_preparationClock.start();
  m_preparationReason.clear();
  m_phase = RunPhase::Preparing;
  m_record->setChecked(false);
  m_variablesView->hide();
  m_refresh.stop();
  refreshState();
  setStatusText(QStringLiteral("准备中：确认配置后释放预览会话并检查运行环境"));
  return ticket;
}
/// @brief 清理准备资源并保留终止原因；恢复存活预览不能抹掉失败信息。
void VisualWorkspace::cancelPreparation(bool restore, const QString &reason) {
  if (!preparing()) return;
  m_afterStop = {};
  m_phase = RunPhase::Idle;
  m_debugHeartbeat.stop();
  m_preparation.cancel();
  m_preparationTimer.stop();
  m_inputPlan.reset();
  m_runTemporary.reset();
  m_parameterFile.clear();
  m_variablesView->hide();
  refreshState();
  m_preparationReason = reason;
  if (!reason.isEmpty()) {
    emit message(reason);
    setStatusText(reason);
  }
  if (m_client.connected() || (restore && m_restorePreview->isChecked()))
    restorePreview();
  else
    clearRestoreReservation();
}
void VisualWorkspace::setOfflineBusy(bool value) {
  m_offlineBusy = value;
  m_stopAction->setText(value ? QStringLiteral("停止离线试跑") : QStringLiteral("停止运行"));
  refreshState();
}
void VisualWorkspace::setRunning(bool value) {
  const bool wasActive = locked();
  if (!value && !wasActive) return;
  m_phase = value ? RunPhase::Running : RunPhase::Idle;
  m_variablesView->clear();
  m_variablesView->hide();
  if (value) {
    m_runStates.reset();
    m_runTarget.clear();
    m_runAttempt.clear();
    m_renderedStates.clear();
    for (int i = 0; i < m_devices->topLevelItemCount(); ++i) {
      auto *row = m_devices->topLevelItem(i);
      bool participating = false;
      const QString serial = row->data(0, Qt::UserRole).toJsonObject()["serial"].toString();
      for (const auto &value : m_executionTargets)
        participating |=
            value.toObject()["adb"].toObject()["serial"].toString() == serial && !serial.isEmpty();
      row->setText(4, participating ? QStringLiteral("等待执行") : QString());
      row->setText(5, {});
      row->setToolTip(4, {});
      row->setToolTip(5, {});
    }
    m_flow->clearRunStates();
    clearFrame();
    m_frameDetails->setText(QStringLiteral("本次运行等待证据"));
    setViewMode();
    setStatusText(QStringLiteral("运行中：步骤状态与证据由 runner 返回"));
  } else {
    m_preparation.cancel();
    m_debugHeartbeat.stop();
    m_runTemporary.reset();
    m_inputPlan.reset();
    m_parameterFile.clear();
    const bool restore = wasActive && !m_resumeSource.isEmpty() && m_client.stoppedCleanly() &&
                         m_restorePreview->isChecked();
    if (wasActive)
      setStatusText(restore ? QStringLiteral("执行已结束，正在恢复预览")
                            : QStringLiteral("执行已结束，预览已断开；可查看运行证据"));
    if (restore) {
      const auto generation = m_restoreGeneration;
      QTimer::singleShot(0, this, [this, generation] {
        if (generation == m_restoreGeneration) restorePreview();
      });
    } else {
      clearRestoreReservation();
    }
  }
  updateRefreshInterval();
  refreshState();
}
void VisualWorkspace::setStopping() {
  if (!locked() || preparing()) return;
  m_phase = RunPhase::Stopping;
  m_variablesView->clear();
  m_variablesView->hide();
  setStatusText(QStringLiteral("正在停止，等待当前操作清理完成"));
  refreshState();
}
void VisualWorkspace::requestStop() {
  if (m_offlineBusy) {
    emit stopRequested();
    return;
  }
  if (!locked() || m_phase == RunPhase::Stopping) return;
  const bool preparation = preparing();
  if (!preparation) m_phase = RunPhase::Stopping;
  m_variablesView->hide();
  setStatusText(QStringLiteral("正在停止，等待当前操作清理完成"));
  refreshState();
  emit stopRequested();
}
void VisualWorkspace::sendDebug(const QString &command) {
  if (m_phase != RunPhase::Paused) return;
  m_phase = RunPhase::Running;
  m_variablesView->clear();
  m_variablesView->hide();
  setStatusText(QStringLiteral("运行中：正在执行步骤"));
  refreshState();
  emit debugRequested(command);
}
void VisualWorkspace::restorePreview() {
  if (locked()) return;
  if (m_client.connected()) {
    m_restorePending = false;
    setViewMode();
    m_frozen = false;
    m_refresh.start();
    setStatusText(
        (m_preparationReason.isEmpty() ? QString() : m_preparationReason + QStringLiteral("；")) +
        QStringLiteral("预览已恢复（查看模式）"));
    return;
  }
  if (m_client.active()) {
    m_restorePending = true;
    return;
  }
  m_restorePending = false;
  if (m_resumeSource.isEmpty()) {
    if (!selectedSource().isEmpty()) connectSelected();
    return;
  }
  if (m_case != m_resumeCase || selectedSource() != m_resumeSource) {
    emit message(QStringLiteral("设备或用例选择已改变，请明确连接当前设备"));
    return;
  }
  setViewMode();
  m_frozen = false;
  m_record->setChecked(false);
  setStatusText(QStringLiteral("正在恢复预览，冷启动预算最多 75 秒…"));
  m_client.connectDevice(m_runner, m_resumeSource);
}
bool VisualWorkspace::followLatestAttempts() const { return m_followAttempts->isChecked(); }
void VisualWorkspace::setFollowLatestAttempts(bool value) { m_followAttempts->setChecked(value); }
void VisualWorkspace::clearRunPreview(const QString &reason) {
  clearFrame();
  m_frameDetails->setText(reason);
  m_frozen = true;
  refreshState();
}
void VisualWorkspace::showRunPreview(const QImage &image, const QJsonObject &observation,
                                     const QString &timestamp) {
  if (image.isNull()) return;
  m_displayedFrame.clear();
  m_frameDetails->setText(QStringLiteral("运行证据 · %1 · %2 · %3 · %4")
                              .arg(QFileInfo(m_case).fileName(), m_runTarget, m_runAttempt,
                                   timestamp.isEmpty() ? QStringLiteral("时间未知") : timestamp));
  m_frameOrigin = FrameOrigin::Evidence;
  m_frameCase.clear();
  m_lastSampledAt = 0;
  m_image = image;
  setViewMode();
  m_frozen = true;
  m_canvas->displayFrame(image);
  QJsonArray items = observation["items"].toArray();
  if (items.isEmpty() && observation["found"].toBool()) items.append(observation);
  for (const auto &value : items) {
    const auto item = value.toObject();
    m_canvas->box(QRectF(item["x"].toDouble(), item["y"].toDouble(), item["w"].toDouble(),
                         item["h"].toDouble()),
                  item["name"].toString());
  }
  refreshState();
}
QString VisualWorkspace::caseLabel() const {
  if (m_case.isEmpty()) return QStringLiteral("未打开用例");
  QJsonObject manifest;
  QString error;
  readJsonObject(QDir(m_case).filePath("manifest.json"), 4 * 1024 * 1024, &manifest, &error);
  return manifest.value("name").toString(QFileInfo(m_case).fileName());
}
void VisualWorkspace::showGuide() {
  if (locked() || !m_recordAction.isEmpty()) {
    emit message(QStringLiteral("请等待当前操作完成后再打开引导"));
    return;
  }
  QDialog dialog(this);
  auto frame = beginConfigDialog(&dialog, QStringLiteral("首次使用：从连接到第一个用例"));
  auto *status = new QLabel(
      QStringLiteral("1. 设备：%1\n2. 用例：%2\n3. 目标：框选稳定按钮并保存图片\n4. 编排：等待目标 "
                     "→ 点击目标 → 保存截图\n5. 调试：逐步执行，再补充面板验证")
          .arg(m_client.connected() ? QStringLiteral("已连接，请核对画面")
                                    : QStringLiteral("未连接，先选择实例并连接"),
               m_case.isEmpty() ? QStringLiteral("尚未创建") : caseLabel()),
      &dialog);
  status->setWordWrap(true);
  frame.contentLayout->addWidget(status);
  auto add = [&](const QString &text, const std::function<void()> &callback) {
    auto *button = makeCompactButton(text, &dialog);
    frame.contentLayout->addWidget(button);
    connect(button, &QPushButton::clicked, &dialog, [&, callback] {
      dialog.reject();
      callback();
    });
  };
  add(QStringLiteral("1 连接所选实例（只查看）"), [this] { connectSelected(); });
  auto *games = AuiComboBox::create(&dialog);
  frame.contentLayout->addWidget(games);
  for (int i = 0; i < m_apps->count(); ++i)
    games->addItem(m_apps->itemText(i), m_apps->itemData(i));
  games->setCurrentIndex(games->findData(m_apps->currentData()));
  add(QStringLiteral("选择此游戏并返回画布"), [this, games] {
    const int index = m_apps->findData(games->currentData());
    if (index < 0) {
      emit message(QStringLiteral("请先连接设备并等待应用列表"));
      return;
    }
    m_apps->setCurrentIndex(index);
    m_mode->setCurrentIndex(1);
    m_frozen = false;
    m_canvas->setMode(DeviceCanvas::Mode::kOperate);
    m_client.request("capture");
    emit message(QStringLiteral("已选择游戏；核对新画面后可点击启动游戏"));
  });
  add(QStringLiteral("为所选游戏添加启动步骤"), [this, games] {
    if (games->currentData().toString().isEmpty() || m_flow->directory().isEmpty()) {
      emit message(QStringLiteral("请先选择游戏并打开用例"));
      return;
    }
    m_flow->appendAction("launchApp", {{"package", games->currentData().toString()}});
  });
  add(QStringLiteral("2 新建可视化用例"), [this] { emit createRequested(); });
  add(QStringLiteral("2 打开已有用例"), [this] { emit openRequested(); });
  add(QStringLiteral("3 冻结画面并框选"), [this] {
    if (!canEditFrame()) {
      emit message(QStringLiteral("请先获取当前用例画面，或明确使用证据取图"));
      return;
    }
    m_mode->setCurrentIndex(3);
    m_frozen = true;
    m_canvas->setMode(DeviceCanvas::Mode::kRegion);
    emit message(QStringLiteral("框选后点击保存目标；再打开引导生成步骤"));
  });
  auto *targets = AuiComboBox::create(&dialog);
  frame.contentLayout->addWidget(targets);
  const auto images =
      !m_case.isEmpty() && assetConfig ? assetConfig()["templates"].toObject() : QJsonObject();
  for (auto it = images.begin(); it != images.end(); ++it)
    targets->addItem(it.value().toObject().value("displayName").toString(it.key()), it.key());
  add(QStringLiteral("4 为所选目标生成等待、点击、截图步骤"), [this, targets] {
    if (m_flow->directory().isEmpty() || targets->currentData().toString().isEmpty()) {
      emit message(QStringLiteral("请先创建用例并保存目标图片"));
      return;
    }
    m_flow->appendTargetSequence(targets->currentData().toString());
    emit message(QStringLiteral("已添加步骤；请另取面板图片并添加验证步骤"));
  });
  add(QStringLiteral("4 为所选面板目标添加验证步骤"), [this, targets] {
    if (targets->currentData().toString().isEmpty()) return;
    m_flow->appendTemplateCheck(targets->currentData().toString());
  });
  add(QStringLiteral("5 调试整个用例"), [this] {
    m_flow->clearDebugTarget();
    runFlow(true);
  });
  finishConfigDialog(&dialog, frame);
  dialog.resize(600, 480);
  dialog.exec();
}
/// @brief 确认快照同时包含设备进程身份与人工核对状态，重启或重新绑定会使免确认失效。
QJsonArray VisualWorkspace::mappingConfirmation(const QJsonArray &targets) const {
  QJsonArray mappings;
  for (const auto &value : targets) {
    const QString serial = value.toObject()["adb"].toObject()["serial"].toString();
    for (int i = 0; i < m_devices->topLevelItemCount(); ++i) {
      auto *row = m_devices->topLevelItem(i);
      const auto instance = row->data(0, Qt::UserRole).toJsonObject();
      if (instance["serial"] != serial) continue;
      mappings.append(QJsonObject{
          {"serial", serial},
          {"name", row->text(0)},
          {"manual", instance["mapping"] == "manual"},
          {"identity", mappingIdentity(row)},
          {"verified", !serial.isEmpty() && row->data(0, Qt::UserRole + 3).toString() == serial &&
                           row->data(0, Qt::UserRole + 6).toString() == mappingIdentity(row)}});
    }
  }
  return mappings;
}
QByteArray VisualWorkspace::confirmationFingerprint(const QJsonArray &targets, bool debug) const {
  QJsonObject config;
  QString error;
  readJsonObject(QDir(m_case).filePath("case.json"), 4 * 1024 * 1024, &config, &error);
  const QFileInfo runner(m_runner);
  const QJsonObject identity{
      {"case", m_case},
      {"runner", m_runner},
      {"runnerSize", runner.size()},
      {"runnerModified", runner.lastModified().toMSecsSinceEpoch()},
      {"targets", targets},
      {"mapping", mappingConfirmation(targets)},
      {"parameters", m_parameters},
      {"config", config},
      {"flow", m_flow->document()},
      {"prepared", QString::fromLatin1(m_flow->preparedFingerprint().toHex())},
      {"inputs", m_inputPlan ? m_inputPlan->description() : QJsonObject()},
      {"until", m_flow->debugUntil()},
      {"debug", debug},
      {"repeat", repeatCount()},
      {"allowInput", allowRunInput()},
      {"concurrency", m_concurrency->value()},
      {"execution", m_execution->currentData().toString()},
      {"application", m_apps->currentData().toString()}};
  return QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),
                                  QCryptographicHash::Sha256);
}
bool VisualWorkspace::confirmRun(const QJsonArray &targets, bool debug) {
  const auto ticket = m_preparation.ticket();
  const auto fingerprint = confirmationFingerprint(targets, debug);
  QStringList unverified;
  for (const auto &value : mappingConfirmation(targets)) {
    const auto mapping = value.toObject();
    if (mapping["manual"].toBool() && !mapping["verified"].toBool())
      unverified << mapping["name"].toString() + " (" + mapping["serial"].toString() + ")";
  }
  // 未核对映射始终显式展示，不受旧配置的免确认设置影响。
  if (unverified.isEmpty() && fingerprint == m_confirmedFingerprint)
    return preparationCurrent(ticket);
  QDialog dialog(this);
  dialog.setObjectName("visualRunConfirmation");
  auto frame = beginConfigDialog(&dialog, QStringLiteral("确认本次运行"));
  if (!unverified.isEmpty()) {
    auto *notice =
        new QLabel(QStringLiteral("本次包含未人工核对的手工映射，确认即表示已核实目标：\n") +
                       unverified.join("\n"),
                   &dialog);
    notice->setWordWrap(true);
    frame.contentLayout->addWidget(notice);
  }
  auto *label = new QLabel(
      QStringLiteral("用例：%1\n方式：%2；轮次：%3\n所选应用：%4\n设备输入：%5")
          .arg(caseLabel(), debug ? QStringLiteral("步骤调试") : m_execution->currentText())
          .arg(repeatCount())
          .arg(m_apps->currentData().toString(),
               allowRunInput() ? QStringLiteral("允许") : QStringLiteral("只读")),
      &dialog);
  label->setWordWrap(true);
  frame.contentLayout->addWidget(label);
  auto *tree = AuiTree::createListTree();
  tree->setParent(&dialog);
  tree->setHeaderLabels({QStringLiteral("设备"), QStringLiteral("实际串号"), QStringLiteral("方案"),
                         QStringLiteral("参数覆盖"), QStringLiteral("恢复应用")});
  frame.contentLayout->addWidget(tree);
  auto *parameters = new QPlainTextEdit(&dialog);
  parameters->setReadOnly(true);
  frame.contentLayout->addWidget(parameters);
  QJsonObject config;
  QString error;
  readJsonObject(QDir(m_case).filePath("case.json"), 4 * 1024 * 1024, &config, &error);
  for (const auto &value : targets) {
    const auto target = value.toObject();
    auto *row = new QTreeWidgetItem(tree);
    QString deviceName;
    if (target["id"] == "current")
      deviceName = m_instances->currentText();
    else
      for (int index = 0; index < m_devices->topLevelItemCount(); ++index) {
        auto *device = m_devices->topLevelItem(index);
        if (target["id"] ==
            "ld-" + QString::number(device->data(0, Qt::UserRole).toJsonObject()["index"].toInt()))
          deviceName = device->text(0);
      }
    row->setText(0, deviceName + " [" + target["id"].toString() + "]");
    row->setText(1, target["adb"].toObject()["serial"].toString());
    row->setText(2, target.value("profile").toString(config["profile"].toString()));
    auto effective = m_flow->runVariables();
    for (const auto &layer :
         QList<QJsonObject>{config["params"].toObject(), m_parameters, target["params"].toObject()})
      for (auto it = layer.begin(); it != layer.end(); ++it) effective[it.key()] = it.value();
    row->setData(0, Qt::UserRole, effective);
    row->setText(4, target["androidPackage"].toString());
    row->setText(3, QStringLiteral("本次 %1 / 设备 %2")
                        .arg(m_parameters.size())
                        .arg(target["params"].toObject().size()));
  }
  connect(tree, &QTreeWidget::itemSelectionChanged, &dialog, [&] {
    if (tree->currentItem())
      parameters->setPlainText(QString::fromUtf8(
          QJsonDocument(tree->currentItem()->data(0, Qt::UserRole).toJsonObject()).toJson()));
  });
  if (tree->topLevelItemCount()) tree->setCurrentItem(tree->topLevelItem(0));
  auto *skip = new QCheckBox(QStringLiteral("本次会话内，相同运行配置不再提示"), &dialog);
  skip->setObjectName("visualSkipRunConfirmation");
  skip->setEnabled(unverified.isEmpty());
  if (!unverified.isEmpty())
    skip->setToolTip(QStringLiteral("请先在设备栏核对手工映射；未核对设备每次运行均需确认"));
  frame.contentLayout->addWidget(skip);
  finishConfigDialog(&dialog, frame);
  dialog.resize(760, 500);
  const bool accepted = dialog.exec() == QDialog::Accepted;
  if (!preparationCurrent(ticket)) return false;
  if (accepted) m_confirmedFingerprint = skip->isChecked() ? fingerprint : QByteArray();
  return accepted;
}
void VisualWorkspace::manageAssets() {
  if (locked() || !assetConfig || !commitAssets || m_case.isEmpty()) {
    emit message(QStringLiteral("请先打开用例"));
    return;
  }
  QDialog dialog(this);
  auto frame = beginConfigDialog(&dialog, QStringLiteral("目标图片与查找范围（确定后统一保存）"));
  auto draft = assetConfig();
  QJsonArray operations;
  auto *layout = frame.contentLayout;
  auto *target = AuiComboBox::create(&dialog);
  layout->addWidget(target);
  auto *preview = new QLabel(&dialog);
  preview->setMinimumSize(240, 100);
  preview->setAlignment(Qt::AlignCenter);
  layout->addWidget(preview);
  auto *form = new QFormLayout;
  layout->addLayout(form);
  auto *name = new QLineEdit(&dialog);
  name->setObjectName("assetDisplayName");
  form->addRow(QStringLiteral("显示名称（引用 ID 保持不变）"), name);
  auto *threshold = AuiSpinBox::createDecimal(&dialog);
  threshold->setRange(0, 1);
  threshold->setDecimals(3);
  threshold->setSingleStep(.01);
  form->addRow(QStringLiteral("匹配阈值"), threshold);
  auto *roi = AuiComboBox::create(&dialog);
  form->addRow(QStringLiteral("查找范围"), roi);
  QString editingId;
  auto reload = [&] {
    const QSignalBlocker blocker(target);
    const QString previous = target->currentData().toString();
    target->clear();
    const auto images = VisualAssets::effective(draft)["templates"].toObject();
    for (auto it = images.begin(); it != images.end(); ++it)
      target->addItem(it.value().toObject().value("displayName").toString(it.key()), it.key());
    const int index = target->findData(previous);
    if (index >= 0) target->setCurrentIndex(index);
  };
  auto selected = [&] {
    const auto config = VisualAssets::effective(draft);
    editingId = target->currentData().toString();
    const auto item = config["templates"].toObject()[target->currentData().toString()].toObject();
    name->setText(item.value("displayName").toString(target->currentData().toString()));
    threshold->setValue(item.value("threshold").toDouble(.9));
    roi->clear();
    roi->addItem(QStringLiteral("整幅画面"), "");
    for (const auto &key : config["rois"].toObject().keys()) roi->addItem(key, key);
    roi->setCurrentIndex(qMax(0, roi->findData(item["roi"].toString())));
    preview->setPixmap(QPixmap(QDir(m_case).filePath(item["path"].toString()))
                           .scaled(360, 180, Qt::KeepAspectRatio, Qt::SmoothTransformation));
  };

  auto *apply = makeCompactButton(QStringLiteral("暂存当前目标修改"), &dialog);
  auto *remove = makeCompactButton(QStringLiteral("移除目标"), &dialog);
  layout->addWidget(apply);
  layout->addWidget(remove);
  auto applyChanges = [&]() -> bool {
    if (locked()) return false;
    if (target->currentIndex() < 0) return true;
    const QString id = editingId;
    const QJsonObject changes{{"displayName", name->text()},
                              {"threshold", threshold->value()},
                              {"roi", roi->currentData().toString()}};
    QString error;
    if (!VisualAssets::edit(draft, m_case, "update", id, changes, m_flow->document(), &error)) {
      AuiMessageBox::show(&dialog, QStringLiteral("修改未暂存"), error);
      return false;
    }
    operations.append(QJsonObject{{"action", "update"}, {"id", id}, {"changes", changes}});
    return true;
  };
  connect(target, &QComboBox::currentIndexChanged, &dialog, [&] {
    if (!editingId.isEmpty() && !applyChanges()) {
      const QSignalBlocker blocker(target);
      target->setCurrentIndex(target->findData(editingId));
      return;
    }
    selected();
  });
  connect(apply, &QPushButton::clicked, &dialog, [&] { applyChanges(); });
  connect(remove, &QPushButton::clicked, &dialog, [&] {
    if (locked() || target->currentIndex() < 0 ||
        !AuiMessageBox::confirm(
            &dialog, QStringLiteral("移除目标图片"),
            QStringLiteral("从当前分辨率方案中移除该目标？有流程引用时会拒绝移除。")))
      return;
    QString error;
    const QString id = target->currentData().toString();
    if (!VisualAssets::edit(draft, m_case, "remove", id, {}, m_flow->document(), &error)) {
      AuiMessageBox::show(&dialog, QStringLiteral("目标仍被引用"), error);
      return;
    }
    operations.append(QJsonObject{{"action", "remove"}, {"id", id}});
    reload();
    selected();
  });
  finishConfigDialog(&dialog, frame, [&] {
    if (!applyChanges()) return false;
    QString error;
    if (!commitAssets(operations, &error)) {
      AuiMessageBox::show(&dialog, QStringLiteral("目标未保存"), error);
      return false;
    }
    m_flow->refreshAssets();
    return true;
  });
  reload();
  selected();
  dialog.resize(500, 430);
  dialog.exec();
}
void VisualWorkspace::setAttemptModel(QAbstractItemModel *model) { m_attempts->setModel(model); }
void VisualWorkspace::selectAttemptKey(const QString &key) {
  const QSignalBlocker blocker(m_attempts);
  m_attempts->setCurrentIndex(m_attempts->findData(key));
}
void VisualWorkspace::selectRunAttempt(const QString &target, const QString &attempt) {
  const auto previous = m_runStates.selectedKey();
  m_runTarget = target;
  m_runAttempt = attempt;
  m_runStates.select(target, attempt);
  if (previous != m_runStates.selectedKey()) renderRunStates();
}
void VisualWorkspace::renderRunStates() {
  const auto states = m_runStates.selected();
  for (auto it = m_renderedStates.begin(); it != m_renderedStates.end(); ++it)
    if (!states.contains(it.key())) m_flow->showStep(it.key(), {});
  for (auto it = states.begin(); it != states.end(); ++it)
    if (m_renderedStates.value(it.key()) != it.value()) m_flow->showStep(it.key(), it.value());
  m_renderedStates = states;
}
void VisualWorkspace::handleEvent(const QJsonObject &event) {
  const auto detail = event["type"] == "worker" ? event["event"].toObject() : event;
  const QString eventType = detail["type"].toString();
  if (eventType == "flowStep" || eventType == "debugState" || eventType == "attempt" ||
      eventType == "result") {
    const auto previous = m_runStates.selectedKey();
    m_runStates.consume(event);
    m_runStates.select(m_runTarget, m_runAttempt);
    if (previous != m_runStates.selectedKey()) {
      renderRunStates();
    } else {
      const QString step =
          detail["stepId"].toString(detail["failure"].toObject()["flowStepId"].toString());
      if (!step.isEmpty()) {
        const QString state = m_runStates.selectedState(step);
        if (m_renderedStates.value(step) != state) {
          m_flow->showStep(step, state);
          m_renderedStates.insert(step, state);
        }
      }
    }
  }
  if (detail["type"] == "debugState" && detail["state"] == "paused" &&
      m_phase == RunPhase::Running) {
    m_phase = RunPhase::Paused;
    refreshState();
    m_statusText = QStringLiteral("已暂停在步骤 %1；执行下一步、继续或停止")
                       .arg(m_flow->stepName(detail["stepId"].toString()));
    updateMetricsText();

    m_variablesView->clear();
    m_variablesView->show();
    const auto variables = detail["variables"].toObject();
    for (auto it = variables.begin(); it != variables.end(); ++it) {
      auto *row = new QTreeWidgetItem(m_variablesView);
      row->setText(0, it.key());
      const auto encoded = QJsonDocument(QJsonArray{it.value()}).toJson(QJsonDocument::Compact);
      row->setText(1, QString::fromUtf8(encoded.mid(1, encoded.size() - 2)));
    }
  }
  const QString targetId = event["targetId"].toString(detail["targetId"].toString());
  if (eventType == "debugState" && detail["state"] == "running" && m_phase == RunPhase::Paused) {
    m_phase = RunPhase::Running;
    m_variablesView->clear();
    m_variablesView->hide();
    setStatusText(QStringLiteral("运行中：正在执行步骤"));
    refreshState();
  }
  if (eventType == "flowStep" || eventType == "targetHealth" || eventType == "attempt" ||
      eventType == "result") {
    QString state = detail["state"].toString(detail["status"].toString());
    const QMap<QString, QString> labels{
        {"started", QStringLiteral("执行中")},      {"finished", QStringLiteral("执行中")},
        {"passed", QStringLiteral("完成")},         {"failed", QStringLiteral("失败")},
        {"cancelled", QStringLiteral("已取消")},    {"skipped", QStringLiteral("已跳过")},
        {"restarting", QStringLiteral("正在重启")}, {"healthy", QStringLiteral("游戏已就绪")},
        {"recovering", QStringLiteral("恢复中")},   {"running", QStringLiteral("执行中")}};
    state = labels.value(state, QStringLiteral("执行中"));
    for (int index = 0; index < m_devices->topLevelItemCount(); ++index) {
      auto *row = m_devices->topLevelItem(index);
      const auto instance = row->data(0, Qt::UserRole).toJsonObject();
      QString actualSerial;
      for (const auto &value : m_executionTargets) {
        const auto target = value.toObject();
        if (target["id"].toString() == targetId &&
            (target["caseId"].toString().isEmpty() || target["caseId"] == event["caseId"] ||
             target["caseId"] == detail["caseId"]))
          actualSerial = target["adb"].toObject()["serial"].toString();
      }
      if (!actualSerial.isEmpty() && instance["serial"] == actualSerial) {
        row->setText(4, state);
        if (eventType == "flowStep") {
          row->setText(5, m_flow->stepName(detail["stepId"].toString()));
          row->setToolTip(5, detail["stepId"].toString());
          row->setToolTip(4, row->text(5) + "\n" + detail["stepId"].toString());
        }
      }
    }
  }
  if (eventType == "summary")
    emit message(QStringLiteral("执行结果：%1；报告：%2")
                     .arg(detail["status"].toString(), detail["resultDirectory"].toString()));
  if (eventType == "attempt") {
    const auto failure = detail["failure"].toObject();
    emit message(QStringLiteral("%1 %2：%3 %4")
                     .arg(targetId, detail["caseId"].toString(), detail["status"].toString(),
                          failure["message"].toString()));
  }
  if (eventType == "log") emit message(detail["text"].toString());
}
}  // namespace GameTest

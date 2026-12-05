#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFontDatabase>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <cstdio>

#include "game_automation/authoring/flow_run_state.h"
#include "game_automation/common/device_session_policy.h"
#include "game_automation/common/json_io.h"
#include "game_automation/ui/device_canvas.h"
#include "game_automation/ui/device_client.h"
#include "game_automation/ui/flow_draft_store.h"
#include "game_automation/ui/flow_editor.h"
#include "game_automation/ui/run_request.h"
#include "game_automation/ui/visual_workspace.h"
#include "src/util/ui/component/aui_config_dialog.h"
#include "src/util/ui/component/aui_number_edit.h"
#include "src/util/ui/setting_store.h"

namespace {
bool spin(const std::function<bool()> &ready, int timeout = 8000) {
  QElapsedTimer clock;
  clock.start();
  while (!ready() && clock.elapsed() < timeout) {
    QApplication::processEvents();
    QThread::msleep(5);
  }
  return ready();
}
bool write(const QString &path, const QJsonObject &value) {
  QFile file(path);
  const auto data = QJsonDocument(value).toJson();
  return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}
QAction *action(QWidget *root, const QString &text) {
  for (auto *value : root->findChildren<QAction *>())
    if (value->text() == text) return value;
  return nullptr;
}
void mouse(GameTest::DeviceCanvas &canvas, QEvent::Type type, QPoint point) {
  const QPoint local = canvas.mapFromScene(point);
  QMouseEvent event(type, local, canvas.viewport()->mapToGlobal(local), Qt::LeftButton,
                    type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                    Qt::NoModifier);
  QApplication::sendEvent(canvas.viewport(), &event);
}
}  // namespace

/// @brief 使用离屏窗口和命令夹具验收编辑、坐标、录制和设备交接，不连接用户模拟器。
int main(int argc, char **argv) {
  QApplication app(argc, argv);
  QFontDatabase::addApplicationFont(
      QDir(qEnvironmentVariable("WINDIR")).filePath("Fonts/msyh.ttc"));
  QApplication::setFont(QFont(QStringLiteral("Microsoft YaHei"), 10));
  QCoreApplication::setOrganizationName("AutoCodeTests");
  QCoreApplication::setApplicationName("VisualUiTests");
  SettingStore::ins().init();
  SettingStore::ins().applyGlobalStyle();
  QTemporaryDir temporary;
  if (!temporary.isValid()) return 1;
  const QString root = temporary.filePath("visual.gcase");
  QDir().mkpath(root);
  const QJsonObject flow{{"schemaVersion", 1},
                         {"id", "visual"},
                         {"variables", QJsonObject{{"count", 0}, {"output", QJsonObject{}}}},
                         {"steps", QJsonArray{}}};
  if (!write(root + "/manifest.json",
             {{"authoring", QJsonObject{{"mode", "visual"}, {"flow", "flow.json"}}}}) ||
      !write(root + "/case.json", {{"params", QJsonObject{}}}) || !write(root + "/flow.json", flow))
    return 2;
  {
    GameTest::FlowEditor editor;
    editor.resize(1100, 650);
    editor.show();
    if (!editor.openCase(root) || editor.modified()) return 3;
    editor.appendAction("sleep", {{"ms", 0}});
    editor.appendAction("sleep", {{"ms", 1}});
    auto *tree = editor.findChild<QTreeWidget *>("visualFlowSteps");
    if (!tree || tree->topLevelItemCount() != 2) return 4;
    tree->setCurrentItem(tree->topLevelItem(0));
    app.processEvents();
    auto *name = editor.findChild<QLineEdit *>("flowStepName");
    if (!name) return 5;
    name->setFocus();
    name->setText(QStringLiteral("第一步"));
    name->setModified(true);
    tree->setCurrentItem(tree->topLevelItem(1));
    app.processEvents();
    const auto steps = editor.document()["steps"].toArray();
    if (steps[0].toObject()["name"] != QStringLiteral("第一步") ||
        steps[1].toObject()["name"] == QStringLiteral("第一步")) {
      std::puts(QJsonDocument(editor.document()).toJson().constData());
      return 6;
    }
    tree->topLevelItem(1)->setCheckState(0, Qt::Unchecked);
    action(&editor, QStringLiteral("撤销"))->trigger();
    if (!editor.document()["steps"].toArray()[1].toObject()["enabled"].toBool()) return 7;
    QString error;
    if (!editor.save(&error) || editor.modified()) {
      std::puts(qPrintable(error));
      return 8;
    }
    // 磁盘摘要阻止另一个窗口覆盖；当前窗口的草稿独立持锁。
    GameTest::FlowEditor other;
    if (!other.openCase(root)) return 9;
    other.appendAction("sleep", {{"ms", 2}});
    editor.appendAction("sleep", {{"ms", 3}});
    if (!editor.save(&error) || other.save(&error) || error.isEmpty()) return 10;
    if (other.restoreDraft(&error)) return 11;
    other.discardChanges();
    editor.appendAction("sleep", {{"ms", 4}});
  }
  {
    GameTest::FlowEditor restored;
    QString error;
    if (!restored.openCase(root) || !restored.restoreDraft(&error) || !restored.modified())
      return 12;
    if (restored.document()["steps"].toArray().size() != 4 || !restored.save(&error)) return 13;
  }
  // 尚未选目标的编辑也必须可恢复，严格业务校验留在运行入口。
  {
    GameTest::FlowEditor incomplete;
    if (!incomplete.openCase(root)) return 30;
    incomplete.appendAction("waitTemplate");
  }
  {
    GameTest::FlowEditor restored;
    QString error;
    if (!restored.openCase(root) || !restored.restoreDraft(&error) || !restored.save(&error))
      return 31;
    if (restored.prepareRun(&error) || error.isEmpty()) return 32;
  }
  // 子流程默认值不能被同名父用例参数污染。
  {
    write(root + "/case.json", {{"params", QJsonObject{{"count", "parent"}}}});
    write(root + "/child.json", {{"schemaVersion", 1},
                                 {"id", "child"},
                                 {"variables", QJsonObject{{"count", 0}}},
                                 {"steps", QJsonArray{}}});
    auto parent = flow;
    parent["variables"] = QJsonObject{{"parentCount", 0}};
    write(root + "/flow.json", parent);
    GameTest::FlowEditor editor;
    if (!editor.openCase(root)) return 33;
    editor.appendAction("subflow", {{"file", "child.json"}});
    action(&editor, QStringLiteral("子流程"))->trigger();
    auto *preview = editor.findChild<QPlainTextEdit *>();
    if (!preview || !spin([&] { return preview->toPlainText().contains("\"count\":0"); }))
      return 34;
    QString error;
    editor.appendAction("sleep", {{"ms", 2}});
    const QString newStep = editor.selectedStep();
    if (!editor.prepareRun(&error)) return 101;
    bool mapped = false;
    for (const auto &value : editor.preparedCompilation().sourceMap)
      mapped |=
          value.toObject()["sourceStepId"] == newStep && value.toObject()["flow"] == "child.json";
    if (!mapped || !editor.modified()) return 102;
    if (!editor.save(&error) || !editor.prepareRun(&error)) return 35;
    write(root + "/case.json", {{"params", QJsonObject{}}});
    write(root + "/flow.json", flow);
  }
  // A 的失败终态不被 B 的完成以及 A 的迟到步骤事件覆盖。
  {
    GameTest::FlowRunState states;
    auto event = [](const QString &target, const QString &attempt, const QJsonObject &detail) {
      auto child = detail;
      child["attemptId"] = attempt;
      return QJsonObject{{"type", "worker"},
                         {"runId", "run"},
                         {"targetId", target},
                         {"attemptId", ""},
                         {"event", child}};
    };
    states.consume(
        event("a", "a1", {{"type", "flowStep"}, {"stepId", "step"}, {"state", "started"}}));
    states.consume(event("a", "a1",
                         {{"type", "result"},
                          {"failure", QJsonObject{{"flowStepId", "step"}, {"message", "bad"}}}}));
    states.consume(
        event("b", "b1", {{"type", "flowStep"}, {"stepId", "step"}, {"state", "finished"}}));
    states.consume(
        event("a", "a1", {{"type", "flowStep"}, {"stepId", "step"}, {"state", "finished"}}));
    states.select("a", "a1");
    if (!states.selected()["step"].startsWith(QStringLiteral("失败"))) return 36;
    states.select("b", "b1");
    if (states.selected()["step"] != QStringLiteral("完成")) return 37;
  }
  // 数值往返、草稿选择和多项编辑诊断均不需要实际设备。
  {
    AuiNumberEdit number;
    for (double expected : QList<double>{1e12, 1e-12, 0.12345678901234566}) {
      number.setNumber(expected);
      double actual = 0;
      if (!number.readNumber(&actual) || actual != expected) return 40;
    }
    number.setText("nan");
    if (number.readNumber(nullptr)) return 41;
    number.setText("1e9999");
    if (number.readNumber(nullptr)) return 42;
    number.setIntegerOnly(true);
    number.setText("1.5");
    if (number.readNumber(nullptr)) return 43;
    auto incomplete = flow;
    incomplete["steps"] =
        QJsonArray{QJsonObject{{"id", "missing1"}, {"type", "waitTemplate"}, {"target", "one"}},
                   QJsonObject{{"id", "missing2"}, {"type", "waitTemplate"}, {"target", "two"}}};
    const auto problems = GameTest::FlowCompiler::diagnose(incomplete, {}, {}, root, "flow.json");
    if (problems.size() != 2) return 44;
    const QString source = temporary.filePath("draft-source.json");
    QString error;
    {
      GameTest::FlowDraftStore first, second;
      if (!first.save(source, "original", flow, &error) ||
          !second.save(source, "stale", incomplete, &error))
        return 45;
    }
    GameTest::FlowDraftStore recovered;
    QJsonObject draft;
    if (!recovered.restore(source, "original", &draft, &error) || draft != flow) return 46;
    const auto candidates = recovered.candidates(source, "original");
    if (candidates.size() != 2) return 47;
    recovered.saved(source);
    for (const auto &candidate : candidates) {
      const auto path = candidate.toObject()["path"].toString();
      if (QFileInfo::exists(path) && !recovered.remove(path, &error)) return 48;
    }
  }
  // 缩放和黑边不改变原图坐标，取点/取图不产生操作。
  {
    GameTest::DeviceCanvas canvas;
    canvas.resize(640, 480);
    canvas.show();
    QImage image(320, 200, QImage::Format_RGB32);
    image.fill(Qt::darkBlue);
    canvas.displayFrame(image);
    canvas.scale(1.25, 1.25);
    app.processEvents();
    int operations = 0;
    QPoint point;
    canvas.onAction = [&](const QString &, const QJsonObject &) { ++operations; };
    canvas.onPoint = [&](const QPoint &value) { point = value; };
    canvas.setMode(GameTest::DeviceCanvas::Mode::kPoint);
    mouse(canvas, QEvent::MouseButtonPress, {100, 80});
    mouse(canvas, QEvent::MouseButtonRelease, {100, 80});
    if ((point - QPoint(100, 80)).manhattanLength() > 1 || operations) return 14;
    canvas.setMode(GameTest::DeviceCanvas::Mode::kRegion);
    mouse(canvas, QEvent::MouseButtonPress, {40, 30});
    mouse(canvas, QEvent::MouseMove, {120, 90});
    mouse(canvas, QEvent::MouseButtonRelease, {120, 90});
    if (operations || canvas.selection().width() < 78) return 15;
    const auto selection = canvas.selection();
    const auto transform = canvas.transform();
    const int items = canvas.scene()->items().size();
    canvas.box(QRectF(10, 10, 20, 20), "old");
    canvas.clearObservations();
    if (canvas.scene()->items().size() != items || canvas.selection() != selection ||
        canvas.transform() != transform)
      return 49;
    canvas.setMode(GameTest::DeviceCanvas::Mode::kOperate);
    mouse(canvas, QEvent::MouseButtonPress, {100, 80});
    mouse(canvas, QEvent::MouseButtonRelease, {100, 80});
    if (operations != 1) return 16;
    mouse(canvas, QEvent::MouseButtonPress, {-20, -20});
    mouse(canvas, QEvent::MouseButtonRelease, {100, 80});
    if (operations != 1) return 17;
  }
  // 运行请求类型与设备错误分类必须独立于调试开关、错误英文和界面残留。
  {
    GameTest::RunRequest request;
    request.targetPath = "override.json";
    request.sourceKind = GameTest::RunRequest::SourceKind::SourceOverride;
    request.debug = true;
    if (!request.arguments().contains("--source") || request.arguments().contains("--targets"))
      return 60;
    request.debug = false;
    if (!request.arguments().contains("--source")) return 61;
    request.sourceKind = GameTest::RunRequest::SourceKind::PackageDefault;
    if (request.arguments().contains("--source") || request.arguments().contains("--targets"))
      return 62;
    using Policy = GameTest::DeviceSessionPolicy;
    if (Policy::requestBudget("connect") < 60000 || Policy::requestBudget("click") < 45000 ||
        Policy::errorCategory("stale_frame", "device offline") != "frame" ||
        Policy::errorCategory("geometry_changed", "changed") != "frame" ||
        Policy::errorCategory("flow.target_missing", "offline.png not found") != "request" ||
        Policy::errorCategory("command_failed", "adb: error: closed") != "deviceLost")
      return 63;
  }
  const QString reviewRoot = temporary.filePath("review.gcase");
  QDir().mkpath(reviewRoot);
  write(reviewRoot + "/manifest.json",
        {{"authoring", QJsonObject{{"mode", "visual"}, {"flow", "flow.json"}}}});
  write(reviewRoot + "/case.json", {});
  auto reviewFlow = flow;
  reviewFlow["steps"] =
      QJsonArray{QJsonObject{{"id", "first"}, {"type", "sleep"}, {"args", QJsonObject{{"ms", 1}}}}};
  write(reviewRoot + "/flow.json", reviewFlow);
  auto contents = [](const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
  };
  // 校验不保存缓冲；只读保护覆盖外部插入、录制、升级、历史与保存接口。
  {
    GameTest::FlowEditor editor;
    if (!editor.openCase(reviewRoot)) return 64;
    const auto disk = contents(reviewRoot + "/flow.json");
    editor.appendAction("sleep", {{"ms", 2}});
    QString error;
    if (!editor.prepareRun(&error) || contents(reviewRoot + "/flow.json") != disk ||
        !editor.modified())
      return 65;
    const auto document = editor.document();
    editor.setReadOnly(true);
    editor.appendAction("launchApp", {{"package", "game.app"}});
    editor.appendRecorded("click", {{"x", 1}, {"y", 1}}, {{"image", "old.png"}});
    editor.convertSelectedTarget("other");
    editor.discardChanges();
    action(&editor, QStringLiteral("撤销"))->trigger();
    if (editor.document() != document || editor.save(&error)) return 66;
    editor.setReadOnly(false);
    if (!editor.save(&error) || editor.modified()) return 67;
    const auto saved = contents(reviewRoot + "/flow.json");
    const auto modifiedAt = QFileInfo(reviewRoot + "/flow.json").lastModified();
    if (!editor.prepareRun(&error) || contents(reviewRoot + "/flow.json") != saved ||
        QFileInfo(reviewRoot + "/flow.json").lastModified() != modifiedAt)
      return 68;
    editor.showStep("first", QStringLiteral("执行中"));
    editor.showStep("first", QStringLiteral("完成"));
    editor.clearRunStates();
    if (editor.modified() || contents(reviewRoot + "/flow.json") != saved) return 69;
  }
  // 复制 else 分支中的步骤留在同一分支，副本紧随原步骤且 ID 独立。
  {
    auto nested = flow;
    nested["steps"] = QJsonArray{QJsonObject{
        {"id", "condition"},
        {"type", "if"},
        {"condition", QJsonObject{{"variable", "count"}, {"op", "eq"}, {"value", 0}}},
        {"children", QJsonArray{}},
        {"elseSteps",
         QJsonArray{QJsonObject{
             {"id", "alternative"}, {"type", "sleep"}, {"args", QJsonObject{{"ms", 1}}}}}}}};
    write(reviewRoot + "/flow.json", nested);
    GameTest::FlowEditor editor;
    if (!editor.openCase(reviewRoot)) return 70;
    auto *tree = editor.findChild<QTreeWidget *>("visualFlowSteps");
    tree->setCurrentItem(tree->topLevelItem(0)->child(0)->child(0));
    action(&editor, QStringLiteral("复制选中步骤"))->trigger();
    const auto roots = editor.document()["steps"].toArray();
    const auto alternatives = roots[0].toObject()["elseSteps"].toArray();
    if (roots.size() != 1 || alternatives.size() != 2 ||
        alternatives[0].toObject()["id"] == alternatives[1].toObject()["id"])
      return 71;
    editor.discardChanges();
  }
  write(reviewRoot + "/flow.json", reviewFlow);
  // 驱动真实运行协调入口：取消不写流程；接受后临时文件仅存活到运行结束。
  {
    GameTest::VisualWorkspace workspace;
    workspace.openCase(reviewRoot);
    workspace.applyDiscovery(
        {{"installation", temporary.path()},
         {"adb", "test-adb"},
         {"instances",
          QJsonArray{QJsonObject{
              {"index", 0}, {"name", "device"}, {"running", true}, {"serial", "review-device"}}}},
         {"devices", QJsonArray{QJsonObject{{"serial", "review-device"}, {"state", "device"}}}}});
    auto *devices = workspace.findChild<QTreeWidget *>("visualDevices");
    devices->topLevelItem(0)->setCheckState(0, Qt::Checked);
    auto *editor = workspace.flowEditor();
    editor->appendAction("sleep", {{"ms", 3}});
    const auto disk = contents(reviewRoot + "/flow.json");
    QTimer answer;
    answer.setSingleShot(true);
    bool accept = false, sawDialog = false, tamper = false;
    QObject::connect(&answer, &QTimer::timeout, &workspace, [&] {
      auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog) return;
      sawDialog = true;
      for (auto *box : dialog->findChildren<QCheckBox *>())
        if (box->text().contains(QStringLiteral("不再提示"))) box->setChecked(true);
      if (tamper) write(reviewRoot + "/case.json", {{"params", QJsonObject{{"count", 7}}}});
      if (accept)
        dialog->accept();
      else
        dialog->reject();
    });
    auto *run = action(editor, QStringLiteral("运行流程"));
    answer.start(0);
    run->trigger();
    answer.stop();
    if (!sawDialog || workspace.locked() || !editor->modified() ||
        contents(reviewRoot + "/flow.json") != disk || !workspace.parameterFile().isEmpty())
      return 72;
    int requests = 0;
    QString targetFile, frozenPackage;
    QObject::connect(&workspace, &GameTest::VisualWorkspace::runRequested, &workspace,
                     [&](const GameTest::RunRequest &request) {
                       ++requests;
                       targetFile = request.targetPath;
                       frozenPackage = request.launchDirectory;
                       workspace.setRunning(true);
                     });
    devices->topLevelItem(0)->setText(4, QStringLiteral("失败"));
    devices->topLevelItem(0)->setText(5, "old-step");
    accept = true;
    tamper = true;
    answer.start(0);
    run->trigger();
    answer.stop();
    if (requests != 0 || workspace.locked() || !editor->modified() ||
        contents(reviewRoot + "/flow.json") != disk)
      return 85;
    tamper = false;
    write(reviewRoot + "/case.json", {});
    answer.start(0);
    run->trigger();
    answer.stop();
    if (!spin([&] { return requests == 1; }) || !QFileInfo::exists(targetFile) ||
        !workspace.locked())
      return 73;
    if (frozenPackage.isEmpty() ||
        contents(frozenPackage + "/flow.json") != contents(reviewRoot + "/flow.json"))
      return 107;
    {
      const auto frozenBytes = contents(frozenPackage + "/flow.json");
      if (!write(frozenPackage + "/flow.json", {})) return 108;
      QString error;
      if (workspace.validatePendingRun(&error) || error.isEmpty()) return 109;
      QFile restore(frozenPackage + "/flow.json");
      if (!restore.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
          restore.write(frozenBytes) != frozenBytes.size())
        return 110;
      restore.close();
      if (!workspace.validatePendingRun(&error)) return 111;
    }
    if (!action(&workspace, QStringLiteral("停止运行"))->isEnabled() ||
        action(&workspace, QStringLiteral("继续执行"))->isEnabled())
      return 74;
    if (devices->topLevelItem(0)->text(4).contains(QStringLiteral("失败")) ||
        !devices->topLevelItem(0)->text(5).isEmpty())
      return 100;
    workspace.handleEvent({{"type", "debugState"}, {"state", "paused"}, {"stepId", "first"}});
    if (!action(&workspace, QStringLiteral("继续执行"))->isEnabled() ||
        !action(&workspace, QStringLiteral("执行下一步"))->isEnabled())
      return 75;
    action(&workspace, QStringLiteral("继续执行"))->trigger();
    if (action(&workspace, QStringLiteral("继续执行"))->isEnabled()) return 76;
    workspace.setRunning(false);
    workspace.setRunning(false);
    if (QFileInfo::exists(targetFile) || workspace.locked() ||
        action(&workspace, QStringLiteral("停止运行"))->isEnabled())
      return 77;
    // 相同配置免确认；改变输入权限必须再次确认，取消不会发出运行请求。
    sawDialog = false;
    answer.start(0);
    run->trigger();
    answer.stop();
    if (!spin([&] { return requests == 2; }) || sawDialog) return 78;
    workspace.setRunning(false);
    for (auto *box : workspace.findChildren<QCheckBox *>())
      if (box->text() == QStringLiteral("运行时操作设备")) box->setChecked(false);
    accept = false;
    answer.start(0);
    run->trigger();
    answer.stop();
    if (!sawDialog || requests != 2 || workspace.locked()) return 79;
    QImage evidence(100, 60, QImage::Format_RGB32);
    evidence.fill(Qt::blue);
    workspace.showRunPreview(evidence);
    if (action(&workspace, QStringLiteral("存目标"))->isEnabled()) return 80;
    action(&workspace, QStringLiteral("使用证据取图"))->trigger();
    if (!action(&workspace, QStringLiteral("存目标"))->isEnabled()) return 81;
    workspace.openCase(root);
    auto *canvas = workspace.findChild<QWidget *>("visualDeviceCanvas");
    auto *deviceCanvas = static_cast<GameTest::DeviceCanvas *>(canvas);
    const auto before = editor->document();
    deviceCanvas->onPoint({10, 10});
    if (!deviceCanvas->sceneRect().isEmpty() || editor->document() != before ||
        action(&workspace, QStringLiteral("存目标"))->isEnabled())
      return 82;
  }
  // 通用提交校验失败保留窗口；用例候选失败不破坏旧编辑上下文。
  {
    QDialog dialog;
    const auto frame = beginConfigDialog(&dialog, QStringLiteral("提交校验"));
    bool valid = false;
    int commits = 0;
    finishConfigDialog(&dialog, frame, [&] {
      ++commits;
      return valid;
    });
    QTimer::singleShot(0, &dialog, [&] {
      QPushButton *ok = nullptr;
      for (auto *button : dialog.findChildren<QPushButton *>())
        if (button->text() == QStringLiteral("确定")) ok = button;
      if (!ok) {
        dialog.reject();
        return;
      }
      ok->click();
      if (!dialog.isVisible()) return;
      valid = true;
      ok->click();
    });
    if (dialog.exec() != QDialog::Accepted || commits != 2) return 90;
    GameTest::FlowEditor editor;
    if (!editor.openCase(reviewRoot)) return 91;
    const auto previous = editor.document();
    if (editor.loadCase(temporary.filePath("missing.gcase")) !=
            GameTest::FlowEditor::OpenResult::Failed ||
        editor.directory() != reviewRoot || editor.document() != previous)
      return 92;
    if (editor.loadCase("") != GameTest::FlowEditor::OpenResult::Cleared ||
        !editor.directory().isEmpty() ||
        !editor.findChild<QTreeWidget *>("flowProblems")->isHidden())
      return 93;
  }
  // 资产修改先留在对话框草稿；取消不调用落盘，确定统一提交一次。
  {
    GameTest::VisualWorkspace workspace;
    workspace.openCase(reviewRoot);
    QJsonObject config{{"templates", QJsonObject{{"target", QJsonObject{{"path", "missing.png"},
                                                                        {"threshold", 0.9}}}}}};
    workspace.assetConfig = [&] { return config; };
    int commits = 0;
    workspace.commitAssets = [&](const QJsonArray &operations, QString *) {
      ++commits;
      if (operations.isEmpty()) return false;
      config["saved"] = true;
      return true;
    };
    bool accept = false;
    QTimer answer;
    answer.setSingleShot(true);
    QObject::connect(&answer, &QTimer::timeout, &workspace, [&] {
      auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog) return;
      dialog->findChild<QLineEdit *>("assetDisplayName")->setText(QStringLiteral("新名称"));
      for (auto *button : dialog->findChildren<QPushButton *>())
        if (button->text().contains(QStringLiteral("暂存当前"))) button->click();
      if (accept) {
        for (auto *button : dialog->findChildren<QPushButton *>())
          if (button->text() == QStringLiteral("确定")) {
            button->click();
            return;
          }
      } else
        dialog->reject();
    });
    answer.start(0);
    action(&workspace, QStringLiteral("管理目标"))->trigger();
    if (commits != 0 || config.contains("saved")) return 103;
    accept = true;
    answer.start(0);
    action(&workspace, QStringLiteral("管理目标"))->trigger();
    if (commits != 1 || !config["saved"].toBool()) return 104;
  }
  // 外部配置变更立即提示；不能静默套用到旧缓冲继续准备运行。
  {
    GameTest::FlowEditor editor;
    if (!editor.openCase(reviewRoot)) return 94;
    write(reviewRoot + "/case.json", {{"params", QJsonObject{{"count", 9}}}});
    if (!spin([&] {
          for (auto *label : editor.findChildren<QLabel *>())
            if (label->text().contains(QStringLiteral("磁盘已变化"))) return true;
          return false;
        }))
      return 95;
    QString error;
    if (editor.prepareRun(&error)) return 96;
    write(reviewRoot + "/case.json", {});
  }
  if (argc >= 3) {
    const QString runner = QString::fromLocal8Bit(argv[1]),
                  fixture = QString::fromLocal8Bit(argv[2]);
    GameTest::VisualWorkspace workspace;
    workspace.resize(1500, 1000);
    workspace.setRunner(runner);
    workspace.openCase(root);
    workspace.show();
    QJsonObject discovery{
        {"installation", temporary.path()},
        {"adb", fixture},
        {"instances", QJsonArray{QJsonObject{{"index", 0},
                                             {"name", QStringLiteral("测试实例")},
                                             {"running", true},
                                             {"serial", "test-device"}}}},
        {"devices", QJsonArray{QJsonObject{{"serial", "test-device"}, {"state", "device"}}}}};
    workspace.applyDiscovery(discovery);
    auto *devices = workspace.findChild<QTreeWidget *>("visualDevices");
    auto *row = devices->topLevelItem(0);
    row->setData(0, Qt::UserRole + 1, QJsonObject{{"count", 7}});
    row->setCheckState(0, Qt::Checked);
    workspace.applyDiscovery(discovery);
    if (devices->topLevelItem(0)->data(0, Qt::UserRole + 1).toJsonObject()["count"].toInt() != 7 ||
        devices->topLevelItem(0)->checkState(0) != Qt::Checked)
      return 38;
    devices->topLevelItem(0)->setCheckState(0, Qt::Unchecked);
    QString problem;
    QObject::connect(&workspace, &GameTest::VisualWorkspace::message, &workspace,
                     [&](const QString &message) { problem = message; });
    auto clickButton = [&](const QString &text) {
      for (auto *button : workspace.findChildren<QPushButton *>())
        if (button->text() == text) {
          button->click();
          return true;
        }
      return false;
    };
    clickButton(QStringLiteral("连接"));
    auto *client = workspace.findChild<GameTest::DeviceClient *>();
    if (!client || !spin([&] { return client->connected() && !client->busy(); })) {
      std::puts(qPrintable(problem));
      return 18;
    }
    QComboBox *mode = nullptr;
    for (auto *combo : workspace.findChildren<QComboBox *>())
      if (combo->findText(QStringLiteral("操作设备")) >= 0) mode = combo;
    if (!mode) return 19;
    // 自动恢复关闭也不能让取消确认后的存活会话停止刷新。
    for (auto *box : workspace.findChildren<QCheckBox *>())
      if (box->text() == QStringLiteral("结束后恢复预览")) box->setChecked(false);
    mode->setCurrentIndex(3);
    QMetaObject::invokeMethod(mode, "activated", Q_ARG(int, 3));
    QTimer::singleShot(0, &workspace, [&] {
      if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
        dialog->reject();
    });
    action(workspace.flowEditor(), QStringLiteral("运行流程"))->trigger();
    int freshFrames = 0;
    const auto framesConnection =
        QObject::connect(client, &GameTest::DeviceClient::frameReceived, &workspace,
                         [&](const QJsonObject &) { ++freshFrames; });
    if (mode->currentIndex() != 0 || !spin([&] { return freshFrames >= 2; }, 6000)) return 97;
    QObject::disconnect(framesConnection);
    for (auto *button : workspace.findChildren<QPushButton *>())
      if (button->text() == QStringLiteral("连接") && button->isEnabled()) return 98;
    mode->setCurrentIndex(1);
    QMetaObject::invokeMethod(mode, "activated", Q_ARG(int, 1));
    if (!spin([&] { return !client->busy(); })) return 20;
    for (auto *box : workspace.findChildren<QCheckBox *>())
      if (box->text().contains(QStringLiteral("录制"))) box->setChecked(true);
    if (!spin([&] { return !client->busy(); })) return 20;
    auto *canvas =
        static_cast<GameTest::DeviceCanvas *>(workspace.findChild<QWidget *>("visualDeviceCanvas"));
    if (!canvas) return 21;
    const int before = workspace.flowEditor()->document()["steps"].toArray().size();
    canvas->onAction("click", {{"x", 4}, {"y", 5}});
    if (!spin([&] {
          return workspace.flowEditor()->document()["steps"].toArray().size() > before;
        })) {
      std::puts(qPrintable(problem));
      return 22;
    }
    const auto recorded = workspace.flowEditor()->selectedNode();
    if (recorded["type"] != "click" ||
        !QFileInfo::exists(root + '/' + recorded["recording"].toObject()["image"].toString()))
      return 23;
    QString error;
    if (!workspace.flowEditor()->save(&error)) {
      std::puts(qPrintable(error));
      return 24;
    }
    if (!workspace.openCase(reviewRoot)) return 105;
    for (auto *box : workspace.findChildren<QCheckBox *>())
      if (box->text().contains(QStringLiteral("录制")) && box->isChecked()) return 106;
    for (auto *box : workspace.findChildren<QCheckBox *>())
      if (box->text() == QStringLiteral("结束后恢复预览")) box->setChecked(true);
    bool handedOff = false;
    workspace.handoff([&] { handedOff = true; });
    if (!spin([&] { return handedOff; }) || client->active() || !workspace.preparing()) return 25;
    if (workspace.resolveUnsaved()) return 50;
    workspace.setRunning(true);
    workspace.setRunning(false);
    if (!spin([&] { return client->connected() && !client->busy(); })) return 51;
    client->deviceLost("adb: error: closed");
    if (!spin([&] { return !client->active(); })) return 52;
    bool offlineShown = false;
    for (auto *label : workspace.findChildren<QLabel *>())
      offlineShown |= label->text().contains(QStringLiteral("设备已离线"));
    if (!offlineShown) return 83;
    if (argc >= 4 && !workspace.grab().save(QString::fromLocal8Bit(argv[3]))) return 26;
    // 失败启动必须结束状态等待，不能遗留“连接中”。
    bool failed = false, stopped = false;
    GameTest::DeviceClient invalid;
    QObject::connect(&invalid, &GameTest::DeviceClient::failed, &invalid, [&] { failed = true; });
    QObject::connect(&invalid, &GameTest::DeviceClient::stopped, &invalid, [&] { stopped = true; });
    const QString fake = temporary.filePath("invalid.exe");
    QFile file(fake);
    if (!file.open(QIODevice::WriteOnly)) return 84;
    file.write("invalid");
    file.close();
    invalid.connectDevice(
        fake,
        {{"type", "adb"}, {"adb", QJsonObject{{"path", fixture}, {"serial", "test-device"}}}});
    if (!spin([&] { return failed && stopped; }) || invalid.active()) return 27;
    invalid.stop();
    if (invalid.stopResult() != GameTest::DeviceClient::StopResult::NoSession ||
        !invalid.stoppedCleanly())
      return 99;
  }
  std::puts(
      "game_visual_ui_tests: editor conflicts/drafts, coordinates, recording and clean handoff "
      "passed");
  return 0;
}

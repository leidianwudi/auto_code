#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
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
#include <QSemaphore>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>
#include <cstdio>

#include "game_automation/authoring/flow_run_state.h"
#include "game_automation/authoring/package_inputs.h"
#include "game_automation/common/device_session_policy.h"
#include "game_automation/common/json_io.h"
#include "game_automation/runner/game_types.h"
#include "game_automation/ui/background_task.h"
#include "game_automation/ui/device_canvas.h"
#include "game_automation/ui/device_client.h"
#include "game_automation/ui/evidence_loader.h"
#include "game_automation/ui/flow_draft_store.h"
#include "game_automation/ui/flow_editor.h"
#include "game_automation/ui/game_dev_ui.h"
#include "game_automation/ui/run_request.h"
#include "game_automation/ui/visual_workspace.h"
#include "game_automation/ui/workspace_directory.h"
#include "src/util/ui/component/aui_config_dialog.h"
#include "src/util/ui/component/aui_input_dialog.h"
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
  // O01：等待持有旧令牌的值；取消后开启新任务不能把旧结果重新授予执行资格。
  {
    GameTest::PreparationSession session;
    const auto old = session.begin();
    auto mutableToken = old.cancelled;
    GameTest::PreparationTicket next;
    QTimer::singleShot(0, &app, [&] {
      session.cancel();
      next = session.begin();
      mutableToken = next.cancelled;
    });
    const auto result = GameTest::backgroundTask(
        [old] {
          for (int i = 0; i < 1000 && !old.cancelled->load(); ++i) QThread::msleep(1);
          return 1;
        },
        mutableToken);
    if (result || session.current(old) || !session.current(next) || next.cancelled->load())
      return 150;
  }
  // O03/O04：缓存切换不能遗留加载标记；连续请求最多运行一个解码、保留一个最新请求。
  {
    auto gate = std::make_shared<QSemaphore>();
    auto entered = std::make_shared<QSemaphore>();
    auto calls = std::make_shared<std::atomic_int>(0);
    auto concurrent = std::make_shared<std::atomic_int>(0);
    auto exceeded = std::make_shared<std::atomic_bool>(false);
    GameTest::EvidenceLoader loader(nullptr, [=](const GameTest::EvidenceRequest &request) {
      ++*calls;
      if (++*concurrent > 1) exceeded->store(true);
      if (request.identity == "A" || request.identity == "C") {
        entered->release();
        gate->tryAcquire(1, 4000);
      }
      QImage image(2, 2, QImage::Format_RGB32);
      image.fill(Qt::red);
      --*concurrent;
      return GameTest::EvidenceResult{image, {}, false};
    });
    QString delivered;
    loader.completed = [&](const auto &request, const auto &) { delivered = request.identity; };
    loader.select({"B", {}, 0, 0});
    if (!spin([&] { return delivered == "B"; })) return 151;
    loader.select({"A", {}, 0, 0});
    if (!spin([&] { return entered->available() > 0; })) return 152;
    entered->acquire();
    loader.select({"B", {}, 0, 0});
    gate->release();
    if (!spin([&] { return loader.activeCount() == 0; }) || delivered != "B") return 153;
    loader.select({"A", {}, 0, 0});
    if (delivered != "A" || calls->load() != 2) return 154;
    loader.select({"C", {}, 0, 0});
    if (!spin([&] { return entered->available() > 0; })) return 155;
    entered->acquire();
    loader.select({"D", {}, 0, 0});
    loader.select({"E", {}, 0, 0});
    loader.select({"F", {}, 0, 0});
    if (loader.activeCount() != 1 || loader.pendingCount() != 1) return 156;
    gate->release();
    if (!spin([&] { return delivered == "F"; }) || calls->load() != 4 || exceeded->load())
      return 157;
    // 清理上下文后同名请求属于新代次，旧回执既不能交付，也不能吞掉新请求。
    loader.clear(true);
    loader.select({"C", {}, 0, 0});
    if (!spin([&] { return entered->available() > 0; })) return 177;
    entered->acquire();
    loader.clear(true);
    loader.select({"C", {}, 0, 0});
    gate->release(2);
    if (!spin([&] { return loader.activeCount() == 0 && delivered == "C"; }) || calls->load() != 6)
      return 178;
    const QString huge = temporary.filePath("huge.ppm");
    QFile header(huge);
    if (!header.open(QIODevice::WriteOnly)) return 158;
    header.write("P6\n100000 100000\n255\n");
    header.close();
    if (GameTest::EvidenceLoader::readImage({"huge", huge, QFileInfo(huge).size(),
                                             QFileInfo(huge).lastModified().toMSecsSinceEpoch()})
            .error.isEmpty())
      return 159;
  }
  // O08：不可见文件同样消耗扫描预算；取消和显示截断不先枚举整个目录。
  {
    const QString directory = temporary.filePath("large-directory");
    QDir().mkpath(directory);
    for (int i = 0; i < 12; ++i) {
      QFile file(QDir(directory).filePath(QString::number(i) + ".bin"));
      if (!file.open(QIODevice::WriteOnly)) return 160;
    }
    std::atomic_bool cancelled{false};
    const auto partial = GameTest::scanWorkspaceDirectory(directory, directory, &cancelled, 10, 3);
    if (!partial.truncated || partial.scanned != 3 || !partial.entries.isEmpty()) return 161;
    cancelled = true;
    if (GameTest::scanWorkspaceDirectory(directory, directory, &cancelled).scanned != 0) return 162;
    cancelled = false;
    for (int i = 0; i < 4; ++i) write(QDir(directory).filePath(QString::number(i) + ".json"), {});
    const auto visible = GameTest::scanWorkspaceDirectory(directory, directory, &cancelled, 2, 100);
    if (!visible.truncated || visible.entries.size() != 2) return 163;
  }
  QSettings::setDefaultFormat(QSettings::IniFormat);
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temporary.filePath("settings"));
  qputenv("GAME_AUTOMATION_DRAFT_ROOT", temporary.filePath("annotation-drafts").toUtf8());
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
  // O05/O06：模式往返保留用例归属；定位使用选中错误的步骤，不回退到第一条问题。
  {
    const QString package = temporary.filePath("mode-switch.gcase");
    QDir().mkpath(package);
    write(package + "/manifest.json", {});
    write(package + "/case.json", {});
    auto document = flow;
    document["steps"] = QJsonArray{
        QJsonObject{{"id", "one"}, {"type", "assertTemplate"}, {"target", "missingOne"}},
        QJsonObject{{"id", "two"}, {"type", "assertTemplate"}, {"target", "missingTwo"}}};
    write(package + "/flow.json", document);
    GameTest::VisualWorkspace workspace;
    if (!workspace.openCase(package) || workspace.flowEditor()->directory() != package ||
        !workspace.flowEditor()->contextCurrent())
      return 164;
    const QJsonObject manifest{
        {"authoring", QJsonObject{{"mode", "visual"}, {"flow", "flow.json"}}}};
    write(package + "/manifest.json", manifest);
    workspace.configurationWritten(package + "/manifest.json");
    auto *editor = workspace.flowEditor();
    QString error;
    if (editor->currentFile().isEmpty() || !editor->contextCurrent() ||
        !editor->focusProblem("flow.json", "two", "target", &error) ||
        editor->selectedStep() != "two")
      return 165;
    if (editor->focusProblem("flow.json", "absent", "target", &error) ||
        editor->selectedStep() != "two" || error.isEmpty())
      return 166;
    write(package + "/manifest.json", {});
    workspace.configurationWritten(package + "/manifest.json");
    if (!editor->currentFile().isEmpty() || editor->directory() != package ||
        !editor->contextCurrent())
      return 167;
    write(package + "/manifest.json", manifest);
    workspace.configurationWritten(package + "/manifest.json");
    if (editor->document() != document || !editor->contextCurrent()) return 168;
    write(package + "/child.json", document);
    editor->acceptLocalWrite(package + "/child.json");
    const QString previousFile = editor->currentFile();
    if (editor->focusProblem("child.json", "absent", "target", &error) ||
        editor->currentFile() != previousFile)
      return 179;
    if (!editor->focusProblem("child.json", "two", "target", &error) ||
        editor->selectedStep() != "two")
      return 180;
  }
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
  // O07：自检明确检查磁盘版本；点击第二条错误定位第二步，不保存编辑缓冲。
  if (argc >= 3) {
    const QString package = temporary.filePath("check.gcase");
    QDir().mkpath(package);
    write(package + "/manifest.json",
          {{"schemaVersion", 2},
           {"engineApiVersion", 1},
           {"capabilityVersion", 1},
           {"gameId", "demo"},
           {"id", "check"},
           {"authoring", QJsonObject{{"mode", "visual"}, {"flow", "flow.json"}}}});
    write(package + "/case.json", {{"source", QJsonObject{{"type", "none"}}}});
    auto document = flow;
    document["steps"] = QJsonArray{
        QJsonObject{{"id", "one"}, {"type", "assertTemplate"}, {"target", "missingOne"}},
        QJsonObject{{"id", "two"}, {"type", "assertTemplate"}, {"target", "missingTwo"}}};
    write(package + "/flow.json", document);
    QSettings("AutoCode", "GameTest").setValue("gamedev/runner", QString::fromLocal8Bit(argv[1]));
    GameTest::GameDevUi host;
    host.openPackage(package);
    auto *visual = host.findChild<GameTest::VisualWorkspace *>();
    if (!visual) return 173;
    visual->flowEditor()->appendAction("sleep", {{"ms", 0}});
    bool scopeShown = false, located = false;
    QElapsedTimer budget;
    budget.start();
    QTimer answer;
    QObject::connect(&answer, &QTimer::timeout, &host, [&] {
      auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog) return;
      auto *scope = dialog->findChild<QLabel *>("packageCheckScope");
      auto *tree = dialog->findChild<QTreeWidget *>("packageCheckResults");
      auto *locate = dialog->findChild<QPushButton *>("packageCheckLocate");
      if (!scope || !tree || !locate) return;
      scopeShown = scope->text().contains(QStringLiteral("未保存修改"));
      QTreeWidgetItemIterator it(tree);
      while (*it) {
        if ((*it)->data(0, Qt::UserRole).toJsonObject()["stepId"] == "two") {
          tree->setCurrentItem(*it);
          located = locate->isEnabled();
          locate->click();
          return;
        }
        ++it;
      }
      if (budget.elapsed() > 15000) dialog->reject();
    });
    answer.start(5);
    auto *check = action(&host, QStringLiteral("运行前检查"));
    if (!check) return 174;
    check->trigger();
    answer.stop();
    if (!scopeShown || !located || visual->flowEditor()->selectedStep() != "two" ||
        !visual->flowEditor()->hasPendingEdits())
      return 175;
    QJsonObject disk;
    QString error;
    if (!GameTest::readJsonObject(package + "/flow.json", 4 * 1024 * 1024, &disk, &error) ||
        disk != document)
      return 176;
  }
  // O01/O02：驱动真实运行准备入口，实例重启重新确认，旧取消不能清理嵌套启动的新任务。
  if (argc >= 3) {
    const QString package = temporary.filePath("lifecycle.gcase");
    QDir().mkpath(package);
    write(package + "/manifest.json",
          {{"authoring", QJsonObject{{"mode", "visual"}, {"flow", "flow.json"}}}});
    write(package + "/case.json", {});
    write(package + "/flow.json", flow);
    GameTest::VisualWorkspace workspace;
    workspace.setRunner(QString::fromLocal8Bit(argv[1]));
    workspace.openCase(package);
    QJsonObject instance{{"index", 0},
                         {"name", "mapped"},
                         {"running", true},
                         {"serial", "test-device"},
                         {"pid", 100}};
    QJsonObject discovery{
        {"installation", temporary.path()},
        {"adb", QString::fromLocal8Bit(argv[2])},
        {"instances", QJsonArray{instance}},
        {"devices", QJsonArray{QJsonObject{{"serial", "test-device"}, {"state", "device"}}}}};
    workspace.applyDiscovery(discovery);
    auto *devices = workspace.findChild<QTreeWidget *>("visualDevices");
    auto *row = devices->topLevelItem(0);
    auto manual = row->data(0, Qt::UserRole).toJsonObject();
    manual["mapping"] = "manual";
    row->setData(0, Qt::UserRole, manual);
    row->setData(0, Qt::UserRole + 3, "test-device");
    const QJsonObject identity{
        {"installation", temporary.path()}, {"index", 0}, {"pid", 100}, {"serial", "test-device"}};
    row->setData(0, Qt::UserRole + 6,
                 QString::fromLatin1(QCryptographicHash::hash(
                                         QJsonDocument(identity).toJson(QJsonDocument::Compact),
                                         QCryptographicHash::Sha256)
                                         .toHex()));
    row->setCheckState(0, Qt::Checked);
    workspace.findChild<QComboBox *>("visualRunScope")->setCurrentIndex(1);
    int requests = 0;
    QObject::connect(&workspace, &GameTest::VisualWorkspace::runRequested, &workspace,
                     [&](const GameTest::RunRequest &) {
                       ++requests;
                       workspace.setRunning(true);
                     });
    bool sawDialog = false, sawUnverified = false, skipDisabled = false;
    QTimer answer;
    QObject::connect(&answer, &QTimer::timeout, &workspace, [&] {
      auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog || dialog->objectName() != "visualRunConfirmation") return;
      sawDialog = true;
      auto *skip = dialog->findChild<QCheckBox *>("visualSkipRunConfirmation");
      if (skip) {
        skipDisabled = !skip->isEnabled();
        if (skip->isEnabled()) skip->setChecked(true);
      }
      for (auto *label : dialog->findChildren<QLabel *>())
        sawUnverified |= label->text().contains(QStringLiteral("未人工核对"));
      dialog->accept();
    });
    answer.start(5);
    auto *run = action(workspace.flowEditor(), QStringLiteral("运行流程"));
    run->trigger();
    if (!spin([&] { return requests == 1; }) || !sawDialog || sawUnverified) return 169;
    workspace.setRunning(false);
    sawDialog = false;
    run->trigger();
    if (!spin([&] { return requests == 2; }) || sawDialog) return 170;
    workspace.setRunning(false);
    instance["pid"] = 200;
    discovery["instances"] = QJsonArray{instance};
    workspace.applyDiscovery(discovery);
    run->trigger();
    if (!spin([&] { return requests == 3; }) || !sawDialog || !sawUnverified || !skipDisabled)
      return 171;
    workspace.setRunning(false);
    bool restarted = false;
    QTimer::singleShot(0, &workspace, [&] {
      workspace.cancelPreparation();
      run->trigger();
      restarted = workspace.locked();
    });
    run->trigger();
    if (!restarted || !workspace.locked() || !spin([&] { return requests == 4; })) return 172;
    workspace.setRunning(false);
    answer.stop();
  }
  if (argc >= 3) {
    GameTest::VisualWorkspace workspace;
    workspace.setRunner(QString::fromLocal8Bit(argv[1]));
    workspace.openCase(reviewRoot);
    workspace.applyDiscovery(
        {{"installation", temporary.path()},
         {"adb", QString::fromLocal8Bit(argv[2])},
         {"instances",
          QJsonArray{QJsonObject{
              {"index", 0}, {"name", "device"}, {"running", true}, {"serial", "test-device"}}}},
         {"devices", QJsonArray{QJsonObject{{"serial", "test-device"}, {"state", "device"}}}}});
    auto *devices = workspace.findChild<QTreeWidget *>("visualDevices");
    devices->topLevelItem(0)->setCheckState(0, Qt::Checked);
    workspace.findChild<QComboBox *>("visualRunScope")->setCurrentIndex(1);
    auto *editor = workspace.flowEditor();
    editor->appendAction("sleep", {{"ms", 3}});
    const auto disk = contents(reviewRoot + "/flow.json");
    QTimer answer;
    answer.setSingleShot(false);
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
    answer.start(5);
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
    answer.start(5);
    run->trigger();
    answer.stop();
    if (requests != 0 || workspace.locked() || !editor->modified() ||
        contents(reviewRoot + "/flow.json") != disk)
      return 85;
    tamper = false;
    write(reviewRoot + "/case.json", {});
    editor->discardChanges();
    if (!editor->reloadCase()) return 133;
    editor->appendAction("sleep", {{"ms", 3}});
    answer.start(5);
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
      bool rejected = false;
      try {
        GameTest::PackageInputs::verify(frozenPackage);
      } catch (const GameTest::Error &) {
        rejected = true;
      }
      if (!rejected) return 109;
      QFile restore(frozenPackage + "/flow.json");
      if (!restore.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
          restore.write(frozenBytes) != frozenBytes.size())
        return 110;
      restore.close();
      GameTest::PackageInputs::verify(frozenPackage);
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
    answer.start(5);
    run->trigger();
    answer.stop();
    if (!spin([&] { return requests == 2; }) || sawDialog) return 78;
    workspace.setRunning(false);
    for (auto *box : workspace.findChildren<QCheckBox *>())
      if (box->text() == QStringLiteral("运行时操作设备")) box->setChecked(false);
    accept = false;
    answer.start(5);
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
    answer.start(5);
    action(&workspace, QStringLiteral("管理目标"))->trigger();
    if (commits != 0 || config.contains("saved")) return 103;
    accept = true;
    answer.start(5);
    action(&workspace, QStringLiteral("管理目标"))->trigger();
    if (commits != 1 || !config["saved"].toBool()) return 104;
  }
  // 输入计划不自动收录历史/凭据，复制按依赖清单进行且能拒绝字节变化。
  {
    QDir().mkpath(reviewRoot + "/results");
    write(reviewRoot + "/results/history.json", {{"unused", true}});
    QFile secret(reviewRoot + "/.env");
    if (!secret.open(QIODevice::WriteOnly)) return 112;
    secret.write("credential");
    secret.close();
    auto plan = GameTest::PackageInputs::collect(reviewRoot, {}, {}, {});
    if (plan.files.contains(".env") || plan.files.contains("results/history.json") ||
        !GameTest::PackageInputs::excluded("cache/model.bin"))
      return 113;
    const QString output = temporary.filePath("input-copy");
    plan.copyTo(output);
    GameTest::PackageInputs::verify(output);
    if (QFileInfo::exists(output + "/.env") || QFileInfo::exists(output + "/results/history.json"))
      return 114;
    std::atomic_bool cancelled{true};
    bool rejected = false;
    try {
      plan.copyTo(temporary.filePath("cancel-copy"), &cancelled);
    } catch (const GameTest::Error &) {
      rejected = true;
    }
    if (!rejected) return 115;
  }
  // 输入框取消与明确提交空值必须区分，取消不能清除已有设备应用配置。
  {
    bool accepted = true;
    QTimer::singleShot(0, [] {
      if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
        dialog->reject();
    });
    AuiInputDialog::getText(nullptr, QStringLiteral("取消测试"), QStringLiteral("应用"),
                            "com.example.game", true, &accepted);
    if (accepted) return 134;
  }
  // N01/N02：录制图片和 builtin 按实际执行位置冻结，副本可再次严格编译。
  {
    const QString package = temporary.filePath("recorded-inputs.gcase");
    QDir().mkpath(package + "/assets/recordings");
    QImage image(32, 24, QImage::Format_RGB32);
    image.fill(Qt::white);
    if (!image.save(package + "/assets/recordings/click.png")) return 121;
    auto document = flow;
    document["steps"] =
        QJsonArray{QJsonObject{{"id", "recorded"},
                               {"type", "click"},
                               {"args", QJsonObject{{"x", 4}, {"y", 5}}},
                               {"recording", QJsonObject{{"image", "assets/recordings/click.png"},
                                                         {"recordedAt", 1},
                                                         {"delayMs", 0}}}}};
    write(package + "/manifest.json",
          {{"authoring", QJsonObject{{"mode", "visual"}, {"flow", "flow.json"}}}});
    write(package + "/case.json", {});
    write(package + "/flow.json", document);
    const auto compiled = GameTest::FlowCompiler::compile(document, {}, {}, package);
    if (!compiled.dependencies.contains("assets/recordings/click.png")) return 122;
    const auto plan =
        GameTest::PackageInputs::collect(package, {}, {}, {}, nullptr, {}, compiled.dependencies);
    const QString frozen = temporary.filePath("recorded-frozen");
    plan.copyTo(frozen);
    GameTest::PackageInputs::verify(frozen);
    if (!QFileInfo::exists(frozen + "/assets/recordings/click.png")) return 123;
    GameTest::FlowCompiler::compile(document, {}, {}, frozen);
    if (plan.files.contains("builtin.d.ac") && !QFileInfo::exists(frozen + "/builtin.d.ac"))
      return 124;
    // N03：新 manifest 写入被识别成本机操作，重载失败也不能按旧入口运行。
    GameTest::VisualWorkspace workspace;
    if (!workspace.openCase(package)) return 125;
    write(package + "/manifest.json",
          {{"authoring", QJsonObject{{"mode", "visual"}, {"flow", "missing.json"}}}});
    workspace.configurationWritten(package + "/manifest.json");
    QString reason;
    if (workspace.flowEditor()->contextCurrent(&reason) ||
        workspace.flowEditor()->prepareRun(&reason) || reason.isEmpty())
      return 126;
  }
  // N13：非法原文跨步骤和草稿恢复保留，停在另一条步骤也不能保存/准备。
  {
    const QString package = temporary.filePath("pending-inputs.gcase");
    QDir().mkpath(package);
    auto document = flow;
    document["steps"] = QJsonArray{
        QJsonObject{{"id", "first"}, {"type", "sleep"}, {"args", QJsonObject{{"ms", 1}}}},
        QJsonObject{{"id", "second"}, {"type", "sleep"}, {"args", QJsonObject{{"ms", 2}}}}};
    write(package + "/manifest.json",
          {{"authoring", QJsonObject{{"mode", "visual"}, {"flow", "flow.json"}}}});
    write(package + "/case.json", {});
    write(package + "/flow.json", document);
    GameTest::FlowEditor editor;
    editor.show();
    if (!editor.openCase(package)) return 127;
    QTreeWidget *steps = nullptr;
    for (auto *tree : editor.findChildren<QTreeWidget *>())
      if (tree->topLevelItemCount() == 2 &&
          tree->topLevelItem(0)->data(0, Qt::UserRole).toJsonObject()["id"] == "first")
        steps = tree;
    if (!steps) return 128;
    steps->setCurrentItem(steps->topLevelItem(0));
    app.processEvents();
    auto *field = editor.findChild<QWidget *>("flowArg_ms");
    auto *number = field ? field->findChild<AuiNumberEdit *>() : nullptr;
    if (!number) return 129;
    number->setText("1e");
    number->setModified(true);
    steps->setCurrentItem(steps->topLevelItem(1));
    app.processEvents();
    QString reason;
    if (!editor.hasPendingEdits() || editor.save(&reason) || editor.prepareRun(&reason)) return 130;
    steps->setCurrentItem(steps->topLevelItem(0));
    app.processEvents();
    field = editor.findChild<QWidget *>("flowArg_ms");
    number = field ? field->findChild<AuiNumberEdit *>() : nullptr;
    if (!number || number->text() != "1e") return 131;
    number->setText("10");
    number->setModified(true);
    editor.flushProperties();
    if (!editor.save(&reason)) return 132;
  }
  // 同一文档按不同目标方案编译，设备覆盖优先于用例参数；重载必须跟随 manifest 新入口。
  {
    const QString package = temporary.filePath("profile.gcase");
    QDir().mkpath(package);
    write(package + "/manifest.json",
          {{"authoring", QJsonObject{{"mode", "visual"}, {"flow", "flow.json"}}}});
    auto document = flow;
    document["steps"] =
        QJsonArray{QJsonObject{{"id", "check"}, {"type", "assertTemplate"}, {"target", "onlyB"}}};
    write(package + "/flow.json", document);
    write(
        package + "/case.json",
        {{"profile", "A"},
         {"params", QJsonObject{{"count", 1}}},
         {"profiles",
          QJsonObject{
              {"A", QJsonObject{{"templates", QJsonObject{}}}},
              {"B", QJsonObject{{"templates",
                                 QJsonObject{{"onlyB", QJsonObject{{"path", "button.png"}}}}}}}}}});
    GameTest::FlowEditor editor;
    QString error;
    if (!editor.openCase(package) || !editor.prepareRun(&error, "B", {{"count", 7}}) ||
        !editor.preparedCompilation().source.contains("\"count\":7"))
      return 116;
    if (editor.prepareRun(&error, "A")) return 117;
    auto newEntry = flow;
    newEntry["id"] = "changedEntry";
    write(package + "/alternate.json", newEntry);
    write(package + "/manifest.json",
          {{"authoring", QJsonObject{{"mode", "visual"}, {"flow", "alternate.json"}}}});
    app.processEvents();
    if (!editor.reloadCase() || editor.document()["id"] != "changedEntry") return 118;
  }
  // 本机创建子流程更新监听基线，无关历史输出不产生用例冲突。
  {
    const QString package = temporary.filePath("owned.gcase");
    QDir().mkpath(package + "/results");
    write(package + "/manifest.json",
          {{"authoring", QJsonObject{{"mode", "visual"}, {"flow", "flow.json"}}}});
    write(package + "/case.json", {});
    auto parent = flow;
    parent["steps"] = QJsonArray{QJsonObject{
        {"id", "call"}, {"type", "subflow"}, {"args", QJsonObject{{"file", "child.json"}}}}};
    write(package + "/flow.json", parent);
    GameTest::FlowEditor editor;
    QString error;
    if (!editor.openCase(package)) return 119;
    write(package + "/child.json", flow);
    editor.acceptLocalWrite(package + "/child.json");
    editor.refreshAssets();
    write(package + "/results/history.json", {{"unrelated", true}});
    app.processEvents();
    if (!editor.prepareRun(&error)) return 120;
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
    // N05：从宿主真实离线入口触发保护，录制在途不能被 startRun 清空。
    {
      GameTest::GameDevUi host;
      host.openPackage(root);
      host.show();
      auto *visual = host.findChild<GameTest::VisualWorkspace *>();
      if (!visual) return 135;
      visual->setRunner(runner);
      visual->applyDiscovery(discovery);
      auto *preview = visual->findChild<GameTest::DeviceClient *>();
      for (auto *button : visual->findChildren<QPushButton *>())
        if (button->text() == QStringLiteral("连接")) button->click();
      if (!preview || !spin([&] { return preview->connected() && !preview->busy(); })) return 136;
      for (auto *combo : visual->findChildren<QComboBox *>())
        if (combo->findText(QStringLiteral("操作设备")) >= 0) {
          combo->setCurrentIndex(1);
          QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, 1));
        }
      if (!spin([&] { return !preview->busy(); })) return 137;
      for (auto *box : visual->findChildren<QCheckBox *>())
        if (box->text().contains(QStringLiteral("录制"))) box->setChecked(true);
      if (!spin([&] { return !preview->busy(); })) return 138;
      const int before = visual->flowEditor()->document()["steps"].toArray().size();
      auto *canvas =
          static_cast<GameTest::DeviceCanvas *>(visual->findChild<QWidget *>("visualDeviceCanvas"));
      auto *offline = action(&host, QStringLiteral("离线跑"));
      if (!canvas || !offline) return 139;
      canvas->onAction("click", {{"x", 4}, {"y", 5}});
      if (visual->canInspectRunResult()) return 140;
      QTimer::singleShot(0, [] {
        if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
          dialog->reject();
      });
      offline->trigger();
      bool protectedRecording = false;
      for (auto *label : host.findChildren<QLabel *>())
        protectedRecording |= label->text().contains(QStringLiteral("录制动作完成"));
      if (!protectedRecording) return 145;
      if (visual->canInspectRunResult()) return 141;
      if (!spin([&] {
            return visual->flowEditor()->document()["steps"].toArray().size() > before;
          }) ||
          !preview->connected())
        return 142;
      QString error;
      if (!visual->flowEditor()->save(&error)) return 143;
      preview->stop();
      if (!spin([&] { return !preview->active(); })) return 144;
    }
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

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFontDatabase>
#include <QGraphicsSimpleTextItem>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QMessageBox>
#include <QPalette>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QWidget>
#include <cstdio>
#include <cstdlib>

#include "game_automation/ui/annotation_draft.h"
#include "game_automation/ui/annotation_session.h"
#include "game_automation/ui/game_dev_ui.h"
#include "game_automation/ui/image_annotator.h"
#include "game_automation/ui/visual_workspace.h"
#include "src/util/common/code_constants.h"
#include "src/util/ui/code/code_editor.h"
#include "src/util/ui/component/aui_style.h"
#include "src/util/ui/setting_store.h"

/// @brief 无输入、无游戏的界面回归：加载 UTF-8 脚本、工作区与原图标注坐标。
int main(int argc, char **argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  std::puts("ui: application");
  QApplication app(argc, argv);
  auto waitFor = [&](const std::function<bool()> &ready) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 8000) {
      app.processEvents();
      QThread::msleep(5);
    }
    return ready();
  };
  QCoreApplication::setOrganizationName("AutoCodeTests");
  QCoreApplication::setApplicationName("GameUiTests");
  if (app.arguments().contains("--write-draft-and-exit")) {
    const QString root = app.arguments().value(2);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       QDir(root).filePath("child-settings"));
    GameTest::GameDevUi fixture;
    if (!fixture.openDataset(root) || !fixture.addAnnotation(QRect(10, 20, 50, 40), "unit") ||
        !fixture.saveAnnotationDraft())
      return 20;
    const auto path = fixture.annotationDraftPath().toUtf8();
    std::fwrite(path.constData(), 1, path.size(), stdout);
    std::fflush(stdout);
    std::_Exit(0);  // 测试进程在原子草稿完成后退出，不运行宿主析构清理。
  }
  for (const auto &name : {"msyh.ttc", "segoeui.ttf", "consola.ttf"})
    QFontDatabase::addApplicationFont(
        QDir(qEnvironmentVariable("WINDIR")).filePath("Fonts/" + QString(name)));
  QApplication::setFont(QFont(QStringLiteral("Microsoft YaHei"), 10));
  SettingStore::ins().init();
  SettingStore::ins().applyGlobalStyle();
  // AnnotationSession 纯模型回归：归一化基线、脏图写回、草稿快照与回退/恢复。
  {
    GameTest::AnnotationSession session;
    session.setDataset("root", {"a.png", "b.png"}, QJsonArray{"unit"});
    if (session.currentIndex() != -1 || !session.currentImage().isEmpty()) return 42;
    const QJsonArray normalized{
        QJsonObject{{"class", "unit"}, {"cx", 0.5}, {"cy", 0.5}, {"nw", 0.25}, {"nh", 0.5}}};
    session.setAnnotations(QMap<QString, QJsonArray>{{"a.png", normalized}});
    session.openImage("a.png");
    if (session.currentIndex() != 0 || session.boxes() != normalized) return 42;
    session.setBoxes(
        QJsonArray{QJsonObject{{"class", "unit"}, {"x", 10}, {"y", 20}, {"w", 50}, {"h", 40}}});
    const QJsonArray edited = session.boxes();
    session.setCurrentHash("hash-a");
    if (!session.markChanged(QSize(640, 480)) || !session.hasUnsaved() ||
        !session.isDirty("a.png") || session.annotationsFor("a.png") != edited)
      return 42;
    QJsonObject snapshot;
    QString error;
    if (!session.draftSnapshot(&snapshot, &error) || snapshot["currentImage"].toString() != "a.png")
      return 42;
    const auto entries = snapshot["entries"].toArray();
    if (entries.size() != 1) return 42;
    const auto baseline = entries[0].toObject()["baselineBoxes"].toArray();
    if (baseline.size() != 1) return 42;
    const auto pixel = baseline[0].toObject();
    if (pixel.contains("cx") || qRound(pixel["x"].toDouble()) != 240 ||
        qRound(pixel["y"].toDouble()) != 120 || qRound(pixel["w"].toDouble()) != 160 ||
        qRound(pixel["h"].toDouble()) != 240)
      return 42;
    // 切图写回修改；回退脏图后恢复像素基线
    const QJsonArray pixelBaseline{
        QJsonObject{{"class", "unit"}, {"x", 240}, {"y", 120}, {"w", 160}, {"h", 240}}};
    session.openImage("b.png");
    if (session.currentIndex() != 1 || !session.boxes().isEmpty() ||
        session.annotationsFor("a.png") != edited)
      return 42;
    if (session.revertDirty() || session.hasUnsaved() ||
        session.annotationsFor("a.png") != pixelBaseline)
      return 42;
    // 恢复草稿：基线缺省时以现有注释表补齐
    session.applyRestored({{"a.png", edited}}, {}, {{"a.png", "hash-a"}},
                          {{"a.png", QSize(640, 480)}});
    if (!session.isDirty("a.png") || session.annotationsFor("a.png") != edited) return 42;
    if (!session.draftSnapshot(&snapshot, &error)) return 42;
    const auto restored = snapshot["entries"].toArray()[0].toObject()["baselineBoxes"].toArray();
    if (restored != pixelBaseline) return 42;
    session.dropDirty("a.png");
    if (session.hasUnsaved() || session.isDirty("a.png")) return 42;
    session.reset();
    if (!session.currentImage().isEmpty() || !session.images().isEmpty() ||
        !session.annotations().isEmpty())
      return 42;
  }
  QTemporaryDir package;
  QFile file(package.filePath("main.ac"));
  if (!file.open(QIODevice::WriteOnly)) return 1;
  file.write("// 中文脚本\ncall(\"game\",\"echo\",{value:42});\n");
  file.close();
  qputenv("GAME_AUTOMATION_DRAFT_ROOT", package.filePath("drafts").toUtf8());
  std::puts("ui: create workspace");
  QSettings::setDefaultFormat(QSettings::IniFormat);
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, package.path());
  GameTest::GameDevUi window;
  std::puts("ui: open package");
  window.openPackage(package.path());
  window.show();
  app.processEvents();
  auto *editor = window.findChild<CodeEditor *>();
  auto *tree = window.findChild<QTreeWidget *>();
  if (!editor || !editor->toPlainText().contains(QStringLiteral("中文脚本")) || !tree ||
      tree->topLevelItemCount() != 1)
    return 2;
  // 并发事件隔离：同名证据文件与相同 frameId 必须按 taskId+targetId+attemptId 分开。
  {
    const QString laneA = package.filePath("lane-a");
    const QString laneB = package.filePath("lane-b");
    QDir().mkpath(laneA + "/evidence");
    QDir().mkpath(laneB + "/evidence");
    QImage red(64, 48, QImage::Format_RGB32);
    red.fill(Qt::red);
    QImage blue(64, 48, QImage::Format_RGB32);
    blue.fill(Qt::blue);
    if (!red.save(laneA + "/evidence/1-shot.png") || !blue.save(laneB + "/evidence/1-shot.png"))
      return 46;
    const QString taskA = "demo.case|lane-a||r1";
    const QString taskB = "demo.case|lane-b||r1";
    const QString attemptA = taskA + "|a1";
    const QString attemptB = taskB + "|a1";
    const auto started = [](const QString &task, const QString &target, const QString &attempt,
                            const QString &directory) {
      return QJsonObject{{"type", "workerStarted"},     {"runId", "root"},      {"taskId", task},
                         {"targetId", target},          {"attemptId", attempt}, {"round", 1},
                         {"resultDirectory", directory}};
    };
    const auto worker = [](const QString &task, const QString &target, const QString &attempt,
                           const QJsonObject &detail) {
      return QJsonObject{{"type", "worker"},   {"runId", "root"},      {"taskId", task},
                         {"targetId", target}, {"attemptId", attempt}, {"round", 1},
                         {"event", detail}};
    };
    const auto artifact =
        QJsonObject{{"type", "artifact"}, {"path", "evidence/1-shot.png"}, {"frameId", 1}};
    const auto observation = [](const QString &label) {
      return QJsonObject{
          {"type", "observation"},
          {"function", "findTemplate"},
          {"result",
           QJsonObject{
               {"frameId", 1},
               {"name", "button"},
               {"items",
                QJsonArray{QJsonObject{
                    {"cls", label}, {"conf", 0.9}, {"x", 5}, {"y", 5}, {"w", 10}, {"h", 10}}}}}}};
    };
    window.injectRunnerEvent(started(taskA, "lane-a", attemptA, laneA));
    window.injectRunnerEvent(started(taskB, "lane-b", attemptB, laneB));
    // 尚无证据时也要显式同步两页选择，不能等第一张截图才校正投影。
    auto *visualAttempts = window.findChild<QComboBox *>("visualAttempts");
    auto *sourceAttempts = window.findChild<QComboBox *>("gameAttempts");
    if (!visualAttempts || !sourceAttempts ||
        visualAttempts->currentData().toString() != window.currentAttemptKey() ||
        sourceAttempts->currentData().toString() != window.currentAttemptKey() ||
        !window.currentAttemptKey().contains("lane-a"))
      return 65;
    window.injectRunnerEvent(worker(taskA, "lane-a", attemptA, artifact));
    // A 已有图、B 尚无图，切到 B 必须撤销 A 的运行画面，再切回 A。
    const QString firstKey = window.currentAttemptKey();
    QString emptyKey;
    for (const auto &key : window.attemptKeys())
      if (key.contains("lane-b")) emptyKey = key;
    if (emptyKey.isEmpty() || !window.selectAttempt(emptyKey) ||
        !window.attemptImage(emptyKey).isNull() ||
        visualAttempts->currentData().toString() != emptyKey || !window.selectAttempt(firstKey))
      return 66;
    window.injectRunnerEvent(worker(taskB, "lane-b", attemptB, artifact));
    window.injectRunnerEvent(worker(taskA, "lane-a", attemptA, observation("lane-a")));
    if (!waitFor([&] { return window.previewLabels().contains("lane-a 0.90"); })) return 67;
    if (!window.currentAttemptKey().contains("lane-a") ||
        !window.previewLabels().contains("lane-a 0.90"))
      return 46;
    // 非当前目标的观测只更新自己的状态，不覆盖当前预览。
    window.injectRunnerEvent(worker(taskB, "lane-b", attemptB, observation("lane-b")));
    if (!window.currentAttemptKey().contains("lane-a") ||
        window.previewLabels().contains("lane-b 0.90"))
      return 47;
    QString keyA;
    QString keyB;
    for (const auto &key : window.attemptKeys()) {
      if (key.contains("lane-a")) keyA = key;
      if (key.contains("lane-b")) keyB = key;
    }
    if (keyA.isEmpty() || keyB.isEmpty() || !window.selectAttempt(keyB) ||
        !waitFor([&] { return window.previewLabels().contains("lane-b 0.90"); }) ||
        window.previewLabels().contains("lane-a 0.90") ||
        window.attemptImage(keyB).pixelColor(1, 1) != QColor(Qt::blue))
      return 48;
    if (!window.selectAttempt(keyA) ||
        !waitFor([&] { return window.previewLabels().contains("lane-a 0.90"); }) ||
        window.attemptImage(keyA).pixelColor(1, 1) != QColor(Qt::red) ||
        window.attemptObservation(keyA)["frameId"].toInt() != 1)
      return 49;
    // N12：可视化页的人工选择与源码页采用同一固定历史规则。
    auto *visual = window.findChild<GameTest::VisualWorkspace *>();
    if (!visual) return 68;
    visualAttempts->setCurrentIndex(visualAttempts->findData(keyA));
    QMetaObject::invokeMethod(visualAttempts, "activated",
                              Q_ARG(int, visualAttempts->currentIndex()));
    if (visual->followLatestAttempts()) return 69;
    const QString nextTask = "demo.case|lane-a||r2", nextAttempt = nextTask + "|a1";
    window.injectRunnerEvent(started(nextTask, "lane-a", nextAttempt, laneA));
    if (window.currentAttemptKey() != keyA) return 70;
    visual->setFollowLatestAttempts(true);
    if (window.currentAttemptKey() == keyA || !window.currentAttemptKey().contains(nextAttempt))
      return 71;
  }
  GameTest::ImageAnnotator preview;
  QImage image(640, 480, QImage::Format_RGB32);
  image.fill(Qt::white);
  preview.resize(400, 300);
  preview.setImage(image);
  if (preview.sceneRect().size() != QSizeF(640, 480)) return 3;
  // 识别结果标签：框 + 白字名称/置信度 + 半透明底色，越界标签不跑出场景。
  preview.box(QRectF(10, 20, 50, 40), "unit 0.95", QColor("#4CAF50"));
  QString previewLabel;
  for (auto *item : preview.scene()->items())
    if (auto *text = qgraphicsitem_cast<QGraphicsSimpleTextItem *>(item))
      previewLabel = text->text();
  if (previewLabel != "unit 0.95") return 43;
  const QString output = argc > 1 ? QString::fromLocal8Bit(argv[1]) : package.filePath("ui.png");
  auto *diagnostics = window.findChild<QTreeWidget *>(CodeConstants::ObjectNames::kGameDiagnostics);
  if (!diagnostics) return 6;
  auto *failure = new QTreeWidgetItem(diagnostics, {"failure", "main.ac:2"});
  failure->setData(0, Qt::UserRole, package.filePath("main.ac"));
  failure->setData(1, Qt::UserRole, 2);
  diagnostics->itemDoubleClicked(failure, 0);
  if (editor->textCursor().blockNumber() != 1) return 7;
  const QString dataset = package.filePath("dataset");
  QDir().mkpath(dataset + "/images/test");
  QDir().mkpath(dataset + "/labels/test");
  image.save(dataset + "/images/test/sample.png");
  QFile classes(dataset + "/classes.json");
  if (!classes.open(QIODevice::WriteOnly)) return 8;
  classes.write("[\"unit\"]");
  classes.close();
  QFile label(dataset + "/labels/test/sample.txt");
  if (!label.open(QIODevice::WriteOnly)) return 8;
  label.write("0 0.5 0.5 0.25 0.25");
  label.close();
  QString reason;
  if (!window.openDataset(dataset, &reason)) return 9;
  {
    const QString suite = package.filePath("context-suite");
    const QString first = suite + "/first.gcase";
    const QString second = suite + "/second.gcase";
    QDir().mkpath(first);
    QDir().mkpath(second);
    const auto json = [](const QString &path, const QJsonObject &object) {
      QFile output(path);
      return output.open(QIODevice::WriteOnly) && output.write(QJsonDocument(object).toJson()) > 0;
    };
    const QJsonObject profile{{"w", 640}, {"h", 480}, {"dpiScale", 1}, {"uiScale", 1}};
    const QJsonObject config{
        {"source", QJsonObject{{"type", "none"}}},
        {"profile", "native"},
        {"profiles", QJsonObject{{"native", profile}, {"other", profile}}},
        {"templates", QJsonObject{{"existing", QJsonObject{{"path", "existing.png"}}}}}};
    for (const auto &path : {first, second}) {
      if (!json(path + "/manifest.json",
                {{"gameId", "demo"}, {"id", QFileInfo(path).completeBaseName()}}) ||
          !json(path + "/case.json", config))
        return 43;
    }
    window.openPackage(suite);
    if (!window.activeCase().isEmpty() || !window.setActiveCase(first, &reason)) return 43;
    if (!window.saveRegion("roi_new", QRect(10, 20, 40, 30), false, &reason) ||
        !window.saveRegion("template_new", QRect(10, 20, 40, 30), true, &reason))
      return 44;
    QFile saved(first + "/case.json");
    if (!saved.open(QIODevice::ReadOnly)) return 44;
    const auto current = QJsonDocument::fromJson(saved.readAll()).object();
    saved.close();
    const auto selected = current["profiles"].toObject()["native"].toObject();
    if (!selected["rois"].toObject().contains("roi_new") ||
        current["rois"].toObject().contains("roi_new") ||
        !selected["templates"].toObject().contains("existing") ||
        !selected["templates"].toObject().contains("template_new"))
      return 44;
    if (!window.selectProfile("other", &reason) || window.selectProfile("missing", &reason))
      return 45;
    if (!window.setActiveCase(second, &reason) ||
        !window.saveRegion("only_second", QRect(1, 2, 30, 40), false, &reason))
      return 45;
    if (window.saveRegion("../bad", QRect(1, 2, 3, 4), true, &reason)) return 45;
    window.openPackage(package.path());
  }
  if (!label.open(QIODevice::WriteOnly | QIODevice::Truncate)) return 8;
  label.write("7 0.5 0.5 0.25 0.25");
  label.close();
  if (window.openDataset(dataset, &reason) || reason.isEmpty()) return 10;
  if (!label.open(QIODevice::WriteOnly | QIODevice::Truncate)) return 8;
  label.write("0 0.5 0.5 0.25 0.25");
  label.close();
  // 界面弹窗已统一为 AuiMessageBox（QDialog 实现，objectName=AuiMessageBoxDialog）：
  // Save/Discard/Cancel 分别对应 首按钮/次按钮/取消 的 objectName
  const auto answerNextDialog = [](QMessageBox::StandardButton answer) {
    QTimer::singleShot(0, qApp, [answer] {
      const QString target = answer == QMessageBox::Save
                                 ? QString::fromUtf8(CodeConstants::ObjectNames::kMessageBoxFirst)
                             : answer == QMessageBox::Discard
                                 ? QString::fromUtf8(CodeConstants::ObjectNames::kMessageBoxSecond)
                                 : QString::fromUtf8(CodeConstants::ObjectNames::kMessageBoxCancel);
      for (auto *widget : QApplication::topLevelWidgets())
        if (widget->objectName() ==
            QString::fromUtf8(CodeConstants::ObjectNames::kMessageBoxDialog))
          if (auto *btn = widget->findChild<QPushButton *>(target)) btn->click();
    });
  };
  // 关闭窗口会串联「关闭确认 → 未保存/标注」多个消息框；用轮询定时器逐个应答。
  // 关闭确认只有 确定/取消：Save/Discard 均以"确定"继续，Cancel 点取消终止关闭。
  const auto answerCloseDialogs = [](QMessageBox::StandardButton answer) {
    auto *timer = new QTimer(qApp);
    timer->setInterval(5);
    QObject::connect(timer, &QTimer::timeout, qApp, [answer] {
      for (auto *widget : QApplication::topLevelWidgets()) {
        if (widget->objectName() !=
            QString::fromUtf8(CodeConstants::ObjectNames::kMessageBoxDialog))
          continue;
        const auto has = [widget](const char *name) {
          return widget->findChild<QPushButton *>(QString::fromUtf8(name)) != nullptr;
        };
        const char *target = nullptr;
        if (answer == QMessageBox::Cancel && has(CodeConstants::ObjectNames::kMessageBoxCancel))
          target = CodeConstants::ObjectNames::kMessageBoxCancel;
        else if (answer == QMessageBox::Discard &&
                 has(CodeConstants::ObjectNames::kMessageBoxSecond))
          target = CodeConstants::ObjectNames::kMessageBoxSecond;
        else if (has(CodeConstants::ObjectNames::kMessageBoxFirst))
          target = CodeConstants::ObjectNames::kMessageBoxFirst;
        if (!target) continue;
        widget->findChild<QPushButton *>(QString::fromUtf8(target))->click();
        return;  // 一轮只答一个，等待下一个弹窗
      }
    });
    timer->start();
    return timer;
  };
  // O03：外部修改不得被旧缓冲覆盖；未修改缓冲自动重载，冲突可保留副本。
  {
    const QString suite = package.filePath("context-suite");
    const QString first = suite + "/first.gcase";
    QString reason;
    window.openPackage(suite);
    if (!window.setActiveCase(first, &reason) || !window.openDataset(dataset, &reason)) return 50;
    if (!window.saveRegion("roi_versioned", QRect(10, 20, 30, 40), false, &reason)) return 50;
    QFile stale(first + "/case.json");
    if (!stale.open(QIODevice::ReadOnly)) return 50;
    auto config = QJsonDocument::fromJson(stale.readAll()).object();
    stale.close();
    config["externalMarker"] = true;
    QFile external(first + "/case.json");
    if (!external.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
        external.write(QJsonDocument(config).toJson()) < 0)
      return 50;
    external.close();
    if (window.saveRegion("roi_rejected", QRect(10, 20, 30, 40), false, &reason) ||
        !reason.contains(QStringLiteral("外部修改")))
      return 51;
    if (!stale.open(QIODevice::ReadOnly)) return 52;
    if (!QJsonDocument::fromJson(stale.readAll()).object()["externalMarker"].toBool()) return 52;
    stale.close();

    const QString editorPackage = package.filePath("editor-conflict");
    QDir().mkpath(editorPackage);
    const auto writeJson = [](const QString &path, const QJsonObject &object) {
      QFile output(path);
      return output.open(QIODevice::WriteOnly) && output.write(QJsonDocument(object).toJson()) > 0;
    };
    if (!writeJson(editorPackage + "/manifest.json", {{"schemaVersion", 2},
                                                      {"engineApiVersion", 1},
                                                      {"capabilityVersion", 1},
                                                      {"gameId", "demo"},
                                                      {"id", "editor"},
                                                      {"entry", "main.ac"}}) ||
        !writeJson(editorPackage + "/case.json", {{"source", QJsonObject{{"type", "none"}}}}))
      return 53;
    QFile main(editorPackage + "/main.ac");
    if (!main.open(QIODevice::WriteOnly) || main.write("disk-base") < 0) return 53;
    main.close();
    window.openPackage(editorPackage);
    app.processEvents();
    auto *conflictEditor = window.findChild<CodeEditor *>();
    if (!conflictEditor || !conflictEditor->toPlainText().contains("disk-base")) return 54;
    conflictEditor->setPlainText("buffer-change");
    conflictEditor->document()->setModified(true);
    if (!main.open(QIODevice::WriteOnly | QIODevice::Truncate) || main.write("external-change") < 0)
      return 55;
    main.close();
    app.processEvents();
    answerNextDialog(QMessageBox::Cancel);
    if (window.saveCurrentFile()) return 56;
    if (!main.open(QIODevice::ReadOnly) || main.readAll() != "external-change" ||
        conflictEditor->toPlainText() != "buffer-change")
      return 57;
    main.close();
    answerNextDialog(QMessageBox::Save);  // 保留副本并重载
    if (!window.saveCurrentFile()) return 58;
    if (conflictEditor->toPlainText() != "external-change") return 59;
    if (QDir(editorPackage).entryList({"main.ac.conflict-*"}, QDir::Files).isEmpty()) return 60;
    // 未修改缓冲遇到外部更新自动重载。
    if (!main.open(QIODevice::WriteOnly | QIODevice::Truncate) || main.write("external-two") < 0)
      return 61;
    main.close();
    QElapsedTimer reloadWait;
    reloadWait.start();
    while (conflictEditor->toPlainText() != "external-two" && reloadWait.elapsed() < 2000) {
      app.processEvents();
      QThread::msleep(10);
    }
    if (conflictEditor->toPlainText() != "external-two") return 62;
  }
  QString draftPath;
  {
    GameTest::GameDevUi edited;
    edited.show();
    if (!edited.openDataset(dataset) || !edited.addAnnotation(QRect(10, 20, 50, 40), "unit"))
      return 11;
    QElapsedTimer wait;
    wait.start();
    while (edited.annotationDraftPath().isEmpty() && wait.elapsed() < 2000) {
      app.processEvents();
      QThread::msleep(10);
    }
    draftPath = edited.annotationDraftPath();
    if (!QFileInfo::exists(draftPath) || !edited.hasUnsavedAnnotations()) return 12;
    GameTest::GameDevUi contender;
    if (contender.restoreAnnotationDraft(draftPath, &reason)) return 13;
    answerNextDialog(QMessageBox::Cancel);
    if (edited.openDataset(dataset, &reason) || !reason.isEmpty()) return 14;
    auto *cancelClose = answerCloseDialogs(QMessageBox::Cancel);
    const bool closeCancelled = edited.close();
    cancelClose->stop();
    cancelClose->deleteLater();
    if (closeCancelled || !edited.hasUnsavedAnnotations()) return 15;
    auto *saveClose = answerCloseDialogs(QMessageBox::Save);
    const bool closedSaved = edited.close();
    saveClose->stop();
    saveClose->deleteLater();
    if (!closedSaved || !QFileInfo::exists(draftPath)) return 16;
  }
  {
    GameTest::GameDevUi recovered;
    if (!recovered.restoreAnnotationDraft(draftPath, &reason) || !recovered.hasUnsavedAnnotations())
      return 17;
    QFile obstruction(package.filePath("not-a-directory"));
    if (!obstruction.open(QIODevice::WriteOnly)) return 8;
    obstruction.write("occupied");
    obstruction.close();
    if (recovered.exportAnnotations(obstruction.fileName(), "test", &reason) ||
        !recovered.hasUnsavedAnnotations() || !QFileInfo::exists(draftPath))
      return 18;
    const auto exportRoot = package.filePath("exported");
    if (!recovered.exportAnnotations(exportRoot, "test", &reason) ||
        recovered.hasUnsavedAnnotations() || QFileInfo::exists(draftPath))
      return 19;
    const auto labels = QDir(exportRoot + "/labels/test").entryList({"*.txt"}, QDir::Files);
    if (labels.size() != 1) return 21;
    QFile exported(exportRoot + "/labels/test/" + labels.first());
    if (!exported.open(QIODevice::ReadOnly) || exported.readAll().split('\n').size() != 3)
      return 22;
  }
  // 杀进程式退出留下的锁须可恢复，且恢复后原图变化不能悄悄沿用旧坐标。
  {
    QProcess child;
    child.start(QCoreApplication::applicationFilePath(), {"--write-draft-and-exit", dataset});
    if (!child.waitForFinished(5000) || child.exitCode() != 0) return 23;
    const auto candidates = GameTest::AnnotationDraft::available();
    if (candidates.size() != 1) return 24;
    GameTest::GameDevUi recovered;
    if (!recovered.restoreAnnotationDraft(candidates.first(), &reason)) return 25;
    if (!recovered.discardAnnotationDraft() || QFileInfo::exists(candidates.first())) return 26;
  }
  {
    GameTest::GameDevUi changed;
    if (!changed.openDataset(dataset) || !changed.addAnnotation(QRect(10, 20, 50, 40), "unit") ||
        !changed.saveAnnotationDraft())
      return 27;
    draftPath = changed.annotationDraftPath();
  }
  image.fill(Qt::blue);
  image.save(dataset + "/images/test/sample.png");
  {
    GameTest::GameDevUi rejected;
    if (rejected.restoreAnnotationDraft(draftPath, &reason) || reason.isEmpty() ||
        !QFileInfo::exists(draftPath))
      return 28;
    GameTest::AnnotationDraft cleanup;
    QJsonObject snapshot;
    if (!cleanup.load(draftPath, &snapshot) || !cleanup.discard()) return 29;
  }
  image.fill(Qt::white);
  image.save(dataset + "/images/test/sample.png");
  {
    GameTest::GameDevUi discarded;
    discarded.show();
    if (!discarded.openDataset(dataset) ||
        !discarded.addAnnotation(QRect(10, 20, 50, 40), "unit") || !discarded.saveAnnotationDraft())
      return 30;
    draftPath = discarded.annotationDraftPath();
    auto *discardClose = answerCloseDialogs(QMessageBox::Discard);
    const bool closed = discarded.close();
    discardClose->stop();
    discardClose->deleteLater();
    if (!closed || discarded.hasUnsavedAnnotations() || QFileInfo::exists(draftPath) ||
        discarded.currentAnnotations().size() != 1)
      return 31;
  }
  window.resize(1400, 900);
  app.processEvents();
  if (!window.grab().save(output)) return 4;
  QMainWindow host;
  auto *title = new QWidget(&host);
  auto *layout = new QHBoxLayout(title);
  auto *view = new QToolButton(title);
  view->setObjectName(CodeConstants::ObjectNames::kViewMenuButton);
  layout->addWidget(view);
  host.setCentralWidget(title);
  GameTest::installGameWorkspace(&host, {});
  if (!host.findChild<QToolButton *>(CodeConstants::ObjectNames::kGameWorkspaceButton) ||
      host.menuWidget())
    return 5;
  std::puts("game_ui_tests: script loading, coordinates and existing title menu preserved");
  editor->document()->setModified(false);
  auto *finalClose = answerCloseDialogs(QMessageBox::Save);
  window.close();
  finalClose->stop();
  finalClose->deleteLater();

  // 主题切换回归：窗口级样式表与标题栏必须随主题重建
  // （曾出现切到浅色后整个标题栏仍被旧深色样式表压住）。
  {
    GameTest::GameDevUi themed;
    themed.show();
    app.processEvents();
    auto *titleBar = themed.findChild<QWidget *>(CodeConstants::ObjectNames::kTitleBar);
    if (!titleBar) return 40;
    for (const auto theme : {SettingStore::ThemeDark, SettingStore::ThemeLight}) {
      SettingStore::ins().setTheme(theme);
      app.processEvents();
      if (titleBar->palette().color(QPalette::Window) != AuiStyle::titleBarBackground()) return 41;
    }
  }
  return 0;
}

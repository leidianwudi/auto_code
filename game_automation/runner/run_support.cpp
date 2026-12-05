#include "run_support.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QUrl>
#include <QUuid>
#include <functional>

#include "game_automation/authoring/package_inputs.h"
#include "game_automation/capability/api_contract.h"
#include "game_automation/common/json_io.h"
#include "game_automation/common/path_safety.h"
#include "game_types.h"
#include "protocol_keys.h"
#include "result_writer.h"
#include "src/engine/script/ac_builtin_loader.h"
#include "src/engine/script/ac_lexer.h"
#include "src/util/common/path_resolver.h"
#include "worker_supervisor.h"

// clang-format off
#include <windows.h>
// clang-format on

namespace GameTest {
namespace {
QString digest(const QString &path) {
  QFile file(path);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file))
    throw Error(ExitPackage, "snapshot", "Cannot hash dependency: " + path);
  return QString::fromLatin1(hash.result().toHex());
}

QMap<QString, QJsonObject> finalItems(const QJsonArray &attempts) {
  QMap<QString, QJsonObject> items;
  for (const auto &value : attempts) {
    const auto item = value.toObject();
    const QString taskId = item["taskId"].toString();
    if (taskId.isEmpty())
      throw Error(ExitInternal, "protocol", "Attempt is missing taskId; result schema is not v2");
    items[taskId] = item;
  }
  return items;
}
}  // namespace

QJsonObject describeRunOptions(const RunOptions &options) {
  return {{"runnerVersion", kRunnerVersion},
          {"engineMode", options.useVm ? "bytecode" : "interpreter"},
          {"allowInput", options.allowInput && !options.probe},
          {"repeat", options.repeat},
          {"imageOverride", !options.image.isEmpty()},
          {"parameterOverridesHash",
           QString::fromLatin1(
               QCryptographicHash::hash(
                   QJsonDocument(options.parameterOverrides).toJson(QJsonDocument::Compact),
                   QCryptographicHash::Sha256)
                   .toHex())},
          {"probe", options.probe},
          {"targetId", options.targetId},
          {"rerunPolicy", rerunPolicyName(options.rerunPolicy)}};
}

QString rerunPolicyName(RerunPolicy policy) {
  return policy == RerunPolicy::Final ? QStringLiteral("final") : QStringLiteral("strict");
}

bool parseRerunPolicy(const QString &value, RerunPolicy *policy) {
  if (value == "strict") {
    if (policy) *policy = RerunPolicy::Strict;
    return true;
  }
  if (value == "final") {
    if (policy) *policy = RerunPolicy::Final;
    return true;
  }
  return false;
}

void validateSummaryV2(const QJsonObject &summary) {
  if (summary["resultSchemaVersion"].toInt(-1) != kResultVersion)
    throw Error(ExitPackage, "package",
                "Unsupported summary schema; regenerate the baseline with this runner (v2)");
  if (!summary["tasks"].isArray() || !summary["attempts"].isArray())
    throw Error(ExitPackage, "package", "Baseline summary is missing v2 tasks or attempts");
}

QJsonObject diagnosePackages(const QString &directory, const QString &modelsRoot) {
  QStringList paths;
  try {
    paths = CasePackage::discover(directory);
  } catch (const Error &error) {
    return {{"ok", false},
            {"packages", QJsonArray()},
            {"errors", QJsonArray{QJsonObject{{"kind", error.kind}, {"message", error.message}}}}};
  }
  bool ok = true;
  QJsonArray packages;
  for (const auto &path : paths) {
    QJsonObject entry{{"path", path}};
    QJsonArray errors;
    try {
      const auto package = CasePackage::load(path);
      entry["caseId"] = package.gameId + "." + package.id;
      entry["gameId"] = package.gameId;
      entry["profile"] = package.profile;
      entry["caseType"] = package.manifest["caseType"].toString("business");
      const auto source = package.config["source"].toObject();
      entry["source"] = source["type"];
      entry["templates"] = package.config["templates"].toObject().size();
      entry["rois"] = package.config["rois"].toObject().size();
      try {
        preflightCapabilities(package, false);
      } catch (const Error &error) {
        errors.append(QJsonObject{
            {"kind", error.kind}, {"message", error.message}, {"pointer", "requiredCapabilities"}});
      }
      QJsonArray models;
      for (const auto &value : package.manifest["models"].toObject()) {
        const QString id = value.toObject()["id"].toString();
        const QString modelDirectory = QDir(modelsRoot).filePath(id);
        QJsonObject model{{"id", id}, {"directory", modelDirectory}};
        QString error;
        QJsonObject meta;
        const bool readable = readJsonObject(QDir(modelDirectory).filePath("meta.json"),
                                             4 * 1024 * 1024, &meta, &error);
        const QString file = meta["file"].toString("model.onnx");
        model["available"] = readable && QFileInfo(QDir(modelDirectory).filePath(file)).isFile();
        if (!readable)
          errors.append(QJsonObject{
              {"kind", "package"}, {"message", error}, {"pointer", "manifest.json/models/" + id}});
        else if (!model["available"].toBool())
          errors.append(QJsonObject{{"kind", "package"},
                                    {"message", "Model file not found: " + file},
                                    {"pointer", "manifest.json/models/" + id}});
        models.append(model);
      }
      entry["models"] = models;
      QJsonObject credentials;
      if (source["type"] == "vm") {
        const auto vm = source["vm"].toObject();
        if (!vm["password"].toString().isEmpty())
          errors.append(QJsonObject{{"kind", "package"},
                                    {"message", "Plaintext vm.password is forbidden"},
                                    {"pointer", "case.json/source/vm/password"}});
        const QString env = vm["passwordEnv"].toString();
        credentials["vmPasswordEnv"] = env;
        credentials["configured"] = env.isEmpty() || !qEnvironmentVariable(env.toUtf8()).isEmpty();
        const QString tool = vm["path"].toString();
        if (!tool.isEmpty() && !QFileInfo(tool).isFile())
          errors.append(QJsonObject{{"kind", "environment"},
                                    {"message", "VM tool not found: " + tool},
                                    {"pointer", "case.json/source/vm/path"}});
      } else if (source["type"] == "adb") {
        const auto adb = source["adb"].toObject();
        const QString adbPath = adb["path"].toString();
        credentials["adbSerial"] = adb["serial"];
        if (!adbPath.isEmpty() && !QFileInfo(adbPath).isFile())
          errors.append(QJsonObject{{"kind", "environment"},
                                    {"message", "adb not found: " + adbPath},
                                    {"pointer", "case.json/source/adb/path"}});
        else if (adbPath.isEmpty() && QStandardPaths::findExecutable("adb").isEmpty())
          errors.append(QJsonObject{{"kind", "environment"},
                                    {"message", "adb executable not found on PATH"},
                                    {"pointer", "case.json/source/adb/path"}});
      }
      entry["credentials"] = credentials;
      const auto guards = package.manifest["guards"].toObject();
      if (!guards.isEmpty())
        entry["guards"] =
            QJsonObject{{"w", guards["w"]}, {"h", guards["h"]}, {"dpiScale", guards["dpiScale"]}};
    } catch (const Error &error) {
      errors.append(QJsonObject{{"kind", error.kind}, {"message", error.message}});
      // 严格加载失败时补充可定位诊断；定位元数据不代替原始完整校验结论。
      if (error.kind.startsWith("flow")) {
        try {
          const auto package = CasePackage::load(path, false);
          if (!package.flowFile.isEmpty()) {
            QJsonObject document;
            QString reason;
            if (readJsonObject(package.resolve(package.flowFile), 4 * 1024 * 1024, &document,
                               &reason)) {
              const auto issues = FlowCompiler::diagnose(
                  document, package.config, gameApiDescriptors(), package.root, package.flowFile);
              for (const auto &value : issues) {
                const auto issue = value.toObject();
                if (issue["id"].toString().isEmpty()) continue;
                errors.append(QJsonObject{{"kind", issue["code"]},
                                          {"message", issue["message"]},
                                          {"details", QJsonObject{{"flow", package.flowFile},
                                                                  {"stepId", issue["id"]},
                                                                  {"field", issue["field"]}}}});
              }
            }
          }
        } catch (const Error &) {
          // 入口结构本身损坏时只能显示包错误，不虚构可跳转步骤。
        }
      }
    }
    entry["errors"] = errors;
    entry["ok"] = errors.isEmpty();
    ok = ok && errors.isEmpty();
    packages.append(entry);
  }
  return {{"ok", ok}, {"packages", packages}};
}

QJsonArray buildTaskResults(const QJsonArray &attempts) {
  struct Aggregate {
    QJsonObject task;
    QJsonArray attempts;
    int strictCode = ExitOk;
    bool passed = false;
    bool failed = false;
  };
  QVector<Aggregate> aggregates;
  QHash<QString, int> indexes;
  for (const auto &value : attempts) {
    const auto attempt = value.toObject();
    const QString taskId = attempt["taskId"].toString();
    if (taskId.isEmpty())
      throw Error(ExitInternal, "protocol", "Attempt is missing taskId; result schema is not v2");
    if (!indexes.contains(taskId)) {
      indexes.insert(taskId, aggregates.size());
      const QString caseId = attempt["caseId"].toString();
      Aggregate aggregate;
      aggregate.task =
          QJsonObject{{"taskId", taskId},
                      {"caseId", caseId},
                      {"logicalCaseId", attempt["logicalCaseId"].toString(caseId)},
                      {"gameId", attempt["gameId"]},
                      {"targetId", attempt["targetId"]},
                      {"profile", attempt["profile"]},
                      {"round", attempt["round"].toInt(1)},
                      {"packageKey", attempt["packageKey"]},
                      {"identitySource", attempt["identitySource"].toString("package")},
                      {"caseType", attempt["caseType"].toString("business")},
                      {"attempts", QJsonArray()},
                      {"attemptCount", 0},
                      {"assertions", QJsonObject{{"total", 0}, {"succeeded", 0}, {"failed", 0}}},
                      {"businessAssertions", 0},
                      {"firstFailure", QJsonValue(QJsonValue::Null)},
                      {"finalAttemptId", ""},
                      {"finalStatus", ""},
                      {"finalExitCode", 0},
                      {"finalResultDirectory", ""},
                      {"strictStatus", "passed"},
                      {"strictExitCode", 0},
                      {"flaky", false},
                      {"executed", false},
                      {"recovery", QJsonValue(QJsonValue::Null)},
                      {"crashes", QJsonArray()},
                      {"baselineRestored", false},
                      {"snapshotId", ""}};
      aggregates.append(aggregate);
    }
    auto &aggregate = aggregates[indexes.value(taskId)];
    const int exitCode = attempt["exitCode"].toInt();
    const QString status = attempt["status"].toString();
    aggregate.attempts.append(
        QJsonObject{{"attemptId", attempt["attemptId"]},
                    {"attempt", attempt["attempt"].toInt(1)},
                    {"status", status},
                    {"exitCode", exitCode},
                    {Protocol::kResultDirectory, attempt[Protocol::kResultDirectory]}});
    aggregate.strictCode = aggregateCode(aggregate.strictCode, exitCode);
    aggregate.passed |= status == "passed";
    aggregate.failed |= status == "failed" || status == "timeout" || status == "error";
    if (!aggregate.task["firstFailure"].isObject() && exitCode != ExitOk)
      aggregate.task["firstFailure"] = QJsonObject{{"attemptId", attempt["attemptId"]},
                                                   {"status", status},
                                                   {"exitCode", exitCode},
                                                   {"failure", attempt["failure"]}};
    aggregate.task["attempts"] = aggregate.attempts;
    aggregate.task["attemptCount"] = aggregate.attempts.size();
    const auto attemptAssertions = attempt["assertions"].toObject();
    auto totals = aggregate.task["assertions"].toObject();
    totals["total"] = totals["total"].toInt() + attemptAssertions["total"].toInt();
    totals["succeeded"] = totals["succeeded"].toInt() + attemptAssertions["succeeded"].toInt();
    totals["failed"] = totals["failed"].toInt() + attemptAssertions["failed"].toInt();
    aggregate.task["assertions"] = totals;
    if (status == "passed" && aggregate.task["caseType"].toString("business") == "business")
      aggregate.task["businessAssertions"] =
          aggregate.task["businessAssertions"].toInt() + attemptAssertions["succeeded"].toInt();
    aggregate.task["finalAttemptId"] = attempt["attemptId"];
    aggregate.task["finalStatus"] = status;
    aggregate.task["finalExitCode"] = exitCode;
    aggregate.task["finalResultDirectory"] = attempt[Protocol::kResultDirectory];
    if (!attempt["snapshotId"].toString().isEmpty())
      aggregate.task["snapshotId"] = attempt["snapshotId"];
    aggregate.task["executed"] =
        aggregate.task["executed"].toBool() || attempt["executed"].toBool(false);
    if (attempt.contains("recovery")) aggregate.task["recovery"] = attempt["recovery"];
    if (attempt.contains("crashes")) aggregate.task["crashes"] = attempt["crashes"];
    if (attempt.contains("crashCount")) aggregate.task["crashCount"] = attempt["crashCount"];
    if (attempt.contains("recovered")) aggregate.task["recovered"] = attempt["recovered"];
    if (attempt.contains("baselineRestored"))
      aggregate.task["baselineRestored"] = attempt["baselineRestored"];
  }
  QJsonArray tasks;
  for (auto &aggregate : aggregates) {
    aggregate.task["strictExitCode"] = aggregate.strictCode;
    aggregate.task["strictStatus"] = statusFor(aggregate.strictCode);
    aggregate.task["flaky"] = aggregate.passed && aggregate.failed;
    tasks.append(aggregate.task);
  }
  return tasks;
}

RerunSelection buildRerunSelection(const QJsonObject &baseline, RerunPolicy policy,
                                   const QString &targetScope) {
  RerunSelection selection;
  selection.enabled = true;
  selection.policy = policy;
  selection.targetScope = targetScope;
  for (const auto &value : baseline["tasks"].toArray()) {
    const auto task = value.toObject();
    const QString status = policy == RerunPolicy::Final ? task["finalStatus"].toString()
                                                        : task["strictStatus"].toString();
    // 声明跳过不算失败；取消与错误仍需重新验证。
    if (status.isEmpty() || status == "passed" || status == "skipped") continue;
    const QString target = task["targetId"].toString();
    if (targetScope.isEmpty()) {
      if (target.isEmpty())
        selection.failedTasks.append(task);
      else
        ++selection.outOfScopeFailures;
    } else if (target == targetScope) {
      selection.failedTasks.append(task);
    }
  }
  return selection;
}

QVector<QJsonObject> selectedTasksForCase(const RerunSelection &selection, const QString &caseId,
                                          const QString &targetId, const QString &profile) {
  QVector<QJsonObject> result;
  for (const auto &task : selection.failedTasks) {
    const QString taskCase = task["caseId"].toString();
    const QString logicalCase = task["logicalCaseId"].toString();
    if (taskCase != caseId && (logicalCase.isEmpty() || logicalCase != caseId)) continue;
    if (task["targetId"].toString() != targetId) continue;
    // 身份已知时 profile 是任务身份的一部分；此前无法读取 profile 的任务忽略该字段。
    if (task["identitySource"].toString("package") == "package" &&
        task["profile"].toString() != profile)
      continue;
    result.append(task);
  }
  return result;
}

QVector<QJsonObject> selectedTasksForPackageKey(const RerunSelection &selection,
                                                const QString &packageKey) {
  QVector<QJsonObject> result;
  if (packageKey.isEmpty()) return result;
  for (const auto &task : selection.failedTasks)
    if (task["packageKey"].toString() == packageKey) result.append(task);
  return result;
}

CasePackage freezePackage(const CasePackage &package, const QString &directory,
                          const QJsonObject &sourceOverride, const QString &imageOverride,
                          const std::atomic_bool *cancelled) {
  const QString root = QDir(directory).absolutePath();
  if (root.startsWith(package.root + '/', Qt::CaseInsensitive))
    throw Error(ExitPackage, "snapshot", "Output must be outside the input package");
  if (QFileInfo::exists(root))
    throw Error(ExitPackage, "snapshot", "Snapshot directory already exists: " + root);
  const auto effectiveSource =
      sourceOverride.isEmpty() ? package.config["source"].toObject() : sourceOverride;
  if (!effectiveSource["vm"].toObject()["password"].toString().isEmpty())
    throw Error(ExitPackage, "snapshot",
                "Move vm.password to vm.passwordEnv before creating a run snapshot");
  if (QFileInfo::exists(QDir(package.root).filePath(".game-inputs.json")))
    PackageInputs::verify(package.root, cancelled);
  QMap<QString, QString> originalSources;
  QString originalRoot = package.root;
  QMap<QString, QString> sourceHashes;
  QJsonObject preparedInputs;
  QString preparedError;
  if (readJsonObject(QDir(package.root).filePath(".game-inputs.json"), 16 * 1024 * 1024,
                     &preparedInputs, &preparedError)) {
    originalRoot = preparedInputs["sourceRoot"].toString(package.root);
    for (const auto &value : preparedInputs["files"].toArray()) {
      const auto item = value.toObject();
      originalSources[item["path"].toString()] = item["source"].toString();
      sourceHashes[item["path"].toString()] = item["sourceSha256"].toString();
    }
  }
  QJsonObject previous;
  QString previousError;
  if (readJsonObject(QDir(package.root).filePath("run-snapshot.json"), 4 * 1024 * 1024, &previous,
                     &previousError)) {
    originalRoot = previous["sourceRoot"].toString(originalRoot);
    for (const auto &value : previous["files"].toArray()) {
      const auto item = value.toObject();
      originalSources[item["path"].toString()] = item["source"].toString();
      sourceHashes[item["path"].toString()] = item["sourceSha256"].toString();
    }
  }

  const QString staging = root + ".staging";
  struct StagingGuard {
    QString path;
    bool committed = false;
    ~StagingGuard() {
      if (!committed) QDir(path).removeRecursively();
    }
  } stagingGuard{staging};
  if (!QDir().mkpath(staging))
    throw Error(ExitPackage, "snapshot", "Cannot create snapshot staging directory: " + staging);
  QElapsedTimer budget;
  budget.start();
  const auto checkpoint = [&] {
    if (cancelled && cancelled->load())
      throw Error(ExitCancelled, "cancelled", "Snapshot cancelled");
    if (budget.elapsed() > 120000)
      throw Error(ExitPackage, "snapshot", "Snapshot exceeded the 120 s startup budget");
  };
  QMap<QString, QPair<QDateTime, qint64>> versions;
  QMap<QString, QString> copies;
  QMap<QString, QString> origins;
  QMap<QString, QString> kinds;
  qint64 bytes = 0;
  // 默认排除凭据、VCS、输出、草稿与缓存；显式 inputs 才能收录这些文件。
  std::function<QString(const QString &, const QString &, const QString &, bool)> addSource;
  addSource = [&](const QString &source, const QString &preferredRelative, const QString &kind,
                  bool explicitInput) -> QString {
    checkpoint();
    const QFileInfo info(source);
    if (containsLinkedComponent(source))
      throw Error(ExitPackage, "snapshot", "Snapshot does not accept linked assets: " + source);
    const QString canonical = info.canonicalFilePath();
    if (!info.isFile() || canonical.isEmpty())
      throw Error(ExitPackage, "snapshot", "Missing snapshot input: " + source);
    if (copies.contains(canonical)) return copies.value(canonical);
    QString relative = QDir::fromNativeSeparators(preferredRelative);
    if (relative.isEmpty() || QDir::isAbsolutePath(relative) ||
        relative.split('/').contains("..")) {
      const bool inside = canonical.startsWith(package.root + '/', Qt::CaseInsensitive);
      const QString suffix = QFileInfo(canonical).suffix();
      relative = inside
                     ? QDir(package.root).relativeFilePath(canonical)
                     : ".dependencies/" +
                           QString::fromLatin1(QCryptographicHash::hash(canonical.toUtf8(),
                                                                        QCryptographicHash::Sha256)
                                                   .toHex()) +
                           (suffix.isEmpty() ? QString() : "." + suffix);
    }
    if (!explicitInput && PackageInputs::excluded(relative))
      throw Error(ExitPackage, "snapshot",
                  "File requires an explicit manifest.inputs entry: " + relative);
    if (origins.contains(relative) && origins.value(relative) != canonical)
      throw Error(ExitPackage, "snapshot", "Snapshot path collision: " + relative);
    if (origins.size() >= PackageInputs::MaxFiles ||
        (bytes += info.size()) > PackageInputs::MaxBytes)
      throw Error(ExitPackage, "snapshot", "Snapshot exceeds 10000 files or 512 MiB");
    const QString target = QDir(staging).filePath(relative);
    QDir().mkpath(QFileInfo(target).absolutePath());
    const QDateTime modified = info.lastModified();
    const qint64 size = info.size();
    if (!QFile::copy(canonical, target))
      throw Error(ExitPackage, "snapshot", "Cannot freeze dependency: " + canonical);
    const QFileInfo after(canonical);
    if (after.size() != size || after.lastModified() != modified)
      throw Error(ExitPackage, "snapshot", "Source changed while snapshotting: " + canonical);
    const QString copiedHash = digest(canonical);
    if (copiedHash != digest(target))
      throw Error(ExitPackage, "snapshot", "Copied bytes differ from source: " + canonical);
    versions.insert(canonical, {modified, size});
    copies.insert(canonical, relative);
    origins.insert(relative, canonical);
    kinds.insert(relative, kind);
    // 普通 CLI 没有 UI 输入元数据，也需保留改写前的源码摘要供诊断核对。
    if (!sourceHashes.contains(relative)) sourceHashes[relative] = copiedHash;
    return relative;
  };
  const auto addPackageFile = [&](const QString &relative, const QString &kind) {
    const QString normalized = QDir::fromNativeSeparators(relative);
    return addSource(package.resolve(normalized), normalized, kind, false);
  };

  addPackageFile("manifest.json", "manifest");
  addPackageFile("case.json", "case");
  for (const auto &phase : {"entry", "setup", "teardown", "recovery"})
    if (package.manifest.contains(phase) &&
        !(QString(phase) == "entry" && !package.flowFile.isEmpty()))
      addPackageFile(package.manifest[phase].toString(), phase);
  if (!package.flowFile.isEmpty()) {
    addPackageFile(package.flowFile, "flow");
    for (const auto &dependency : package.flow.dependencies) addPackageFile(dependency, "import");
    const QString entry = package.manifest["entry"].toString();
    QFile generated(QDir(staging).filePath(entry));
    if (!generated.open(QIODevice::WriteOnly) ||
        generated.write(package.flow.source.toUtf8()) != package.flow.source.toUtf8().size())
      throw Error(ExitPackage, "snapshot", "Cannot materialize visual entry");
    generated.close();
    origins[entry] = QDir(package.root).filePath(entry);
    kinds[entry] = "generated-entry";
    QJsonObject manifest;
    QString manifestError;
    if (!readJsonObject(package.resolve("manifest.json"), 4 * 1024 * 1024, &manifest,
                        &manifestError))
      throw Error(ExitPackage, "snapshot", manifestError);
    manifest["entry"] = package.manifest["entry"];
    manifest["requiredCapabilities"] = package.manifest["requiredCapabilities"];
    ResultWriter::save(QDir(staging).filePath("manifest.json"), manifest);
    ResultWriter::save(
        QDir(staging).filePath("flow-source-map.json"),
        {{"generatorVersion", 1}, {"flow", package.flowFile}, {"steps", package.flow.sourceMap}});
    origins["flow-source-map.json"] = package.resolve(package.flowFile);
    kinds["flow-source-map.json"] = "source-map";
  }
  const auto templates = package.config["templates"].toObject();
  for (auto it = templates.begin(); it != templates.end(); ++it) {
    const auto path = it.value().toObject()["path"].toString();
    if (!path.isEmpty()) addPackageFile(path, "template");
  }
  const auto sourceConfig = package.config["source"].toObject();
  if (sourceConfig["type"] == "image" && !sourceConfig["path"].toString().isEmpty())
    addPackageFile(sourceConfig["path"].toString(), "image");
  if (!imageOverride.isEmpty())
    addSource(imageOverride, ".snapshot-input.image", "image-override", true);
  const auto inputs = package.manifest["inputs"];
  if (!inputs.isUndefined()) {
    if (!inputs.isArray()) throw Error(ExitPackage, "snapshot", "manifest.inputs must be an array");
    if (inputs.toArray().size() > 1000)
      throw Error(ExitPackage, "snapshot", "manifest.inputs exceeds 1000 entries");
    for (const auto &value : inputs.toArray()) {
      if (!value.isString() || value.toString().isEmpty() || value.toString().size() > 1024)
        throw Error(ExitPackage, "snapshot", "manifest.inputs entries must be relative paths");
      const QString relative = QDir::fromNativeSeparators(value.toString());
      if (QDir::isAbsolutePath(relative) || relative.split('/').contains(".."))
        throw Error(ExitPackage, "snapshot", "manifest.inputs cannot escape the package");
      addSource(package.resolve(relative), relative, "input", true);
    }
  }
  const QString packagedBuiltin = QDir(package.root).filePath("builtin.d.ac");
  const QString builtin =
      QFileInfo(packagedBuiltin).isFile()
          ? packagedBuiltin
          : AcBuiltinLoader::findBuiltinFile(
                package.resolve(package.flowFile.isEmpty() ? package.manifest["entry"].toString()
                                                           : package.flowFile));
  if (!builtin.isEmpty()) addSource(builtin, "builtin.d.ac", "builtin", true);

  QSet<QString> visited;
  std::function<void(const QString &, int)> freezeImports = [&](const QString &relative,
                                                                int depth) {
    checkpoint();
    if (depth > 64) throw Error(ExitPackage, "snapshot", "Import depth exceeds 64");
    if (visited.contains(relative)) return;
    visited.insert(relative);
    const QString source = origins.value(relative);
    QFile file(QDir(staging).filePath(relative));
    if (!file.open(QIODevice::ReadOnly))
      throw Error(ExitPackage, "snapshot", "Cannot read frozen script");
    QString text = QString::fromUtf8(file.readAll());
    file.close();
    QString error;
    const auto tokens = AcLexer::tokenize(text, error);
    // 语法错误仍由 worker 产出正常的脚本诊断；只解析词法完整的 import 路径。
    struct Replacement {
      int start;
      int length;
      QString path;
    };
    QVector<Replacement> replacements;
    for (int index = 1; index < tokens.size(); ++index) {
      if (tokens[index - 1].type != TokenType::kFrom || tokens[index].type != TokenType::kString)
        continue;
      const auto &token = tokens[index];
      const QString original = PathResolver::resolveImportPath(token.text, source);
      if (containsLinkedComponent(original))
        throw Error(ExitPackage, "snapshot", "Linked import is not allowed: " + token.text);
      const QString dependency = QFileInfo(original).canonicalFilePath();
      if (dependency.isEmpty()) continue;
      QString targetRelative;
      if (copies.contains(dependency))
        targetRelative = copies.value(dependency);
      else {
        const bool inside = dependency.startsWith(package.root + '/', Qt::CaseInsensitive);
        const QString preferred =
            inside ? QDir(package.root).relativeFilePath(dependency)
                   : ".dependencies/" +
                         QString::fromLatin1(QCryptographicHash::hash(dependency.toUtf8(),
                                                                      QCryptographicHash::Sha256)
                                                 .toHex()) +
                         ".ac";
        targetRelative = addSource(dependency, preferred, "import", false);
      }
      freezeImports(targetRelative, depth + 1);
      int end = token.loc.offset + 1;
      while (end < text.size()) {
        if (text[end] == '\\') {
          end += 2;
          continue;
        }
        if (text[end++] == '"') break;
      }
      const QString rewritten = QDir(QFileInfo(QDir(staging).filePath(relative)).absolutePath())
                                    .relativeFilePath(QDir(staging).filePath(targetRelative));
      replacements.append({token.loc.offset, end - token.loc.offset, '"' + rewritten + '"'});
    }
    for (auto it = replacements.crbegin(); it != replacements.crend(); ++it)
      text.replace(it->start, it->length, it->path);
    if (!replacements.isEmpty()) {
      if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(text.toUtf8()) < 0)
        throw Error(ExitPackage, "snapshot", "Cannot write frozen imports");
    }
  };
  for (auto it = kinds.cbegin(); it != kinds.cend(); ++it)
    if (it.key().endsWith(".ac", Qt::CaseInsensitive)) freezeImports(it.key(), 0);

  if (!builtin.isEmpty()) {
    // 报告快照保留声明的就近位置，深层脚本不能再从安装目录选择另一版本。
    for (const auto &relative : PackageInputs::builtinLocations(origins.keys())) {
      if (origins.contains(relative)) continue;
      checkpoint();
      const qint64 size = QFileInfo(builtin).size();
      if (origins.size() >= PackageInputs::MaxFiles || (bytes += size) > PackageInputs::MaxBytes)
        throw Error(ExitPackage, "snapshot", QStringLiteral("内置声明副本超过输入预算"));
      const QString target = QDir(staging).filePath(relative);
      QDir().mkpath(QFileInfo(target).absolutePath());
      if (!QFile::copy(builtin, target))
        throw Error(ExitPackage, "snapshot",
                    QStringLiteral("无法冻结脚本目录内置声明：") + relative);
      origins[relative] = QFileInfo(builtin).canonicalFilePath();
      kinds[relative] = "builtin";
      sourceHashes[relative] = sourceHashes.value("builtin.d.ac");
      freezeImports(relative, 0);
    }
  }
  // 固化已选择的 profile 和有效配置，worker 重读快照时必须使用调度器预检的同一份参数。
  auto config = package.config;
  if (!sourceOverride.isEmpty()) config["source"] = sourceOverride;
  if (!imageOverride.isEmpty())
    config["source"] = QJsonObject{{"type", "image"}, {"path", ".snapshot-input.image"}};
  ResultWriter::save(QDir(staging).filePath("case.json"), config);
  // 所有源文件在构建结束前不得变化，避免父进程与 worker 使用不同版本。
  for (auto it = versions.cbegin(); it != versions.cend(); ++it) {
    checkpoint();
    const QFileInfo current(it.key());
    if (!current.isFile() || current.size() != it.value().second ||
        current.lastModified() != it.value().first)
      throw Error(ExitPackage, "snapshot", "Source changed while snapshotting: " + it.key());
  }
  QJsonArray inventory;
  for (auto it = origins.cbegin(); it != origins.cend(); ++it)
    inventory.append(QJsonObject{{"path", it.key()},
                                 {"sha256", digest(QDir(staging).filePath(it.key()))},
                                 {"source", originalSources.value(it.key(), it.value())},
                                 {"kind", kinds.value(it.key())},
                                 {"sourceSha256", sourceHashes.value(it.key())}});
  QJsonArray models;
  const QString modelsRoot = QString::fromUtf8(qgetenv("GAME_TEST_MODELS_ROOT"));
  const auto references = package.manifest["models"].toObject();
  for (const auto &value : references) {
    checkpoint();
    const QString id = value.toObject()["id"].toString();
    const QString modelDirectory = QFileInfo(QDir(modelsRoot).filePath(id)).canonicalFilePath();
    if (id.isEmpty() || modelDirectory.isEmpty() ||
        !modelDirectory.startsWith(QFileInfo(modelsRoot).canonicalFilePath() + '/',
                                   Qt::CaseInsensitive))
      throw Error(ExitPackage, "snapshot", "Missing or escaping model dependency");
    QJsonObject meta;
    QString error;
    if (!readJsonObject(QDir(modelDirectory).filePath("meta.json"), 4 * 1024 * 1024, &meta, &error))
      throw Error(ExitPackage, "snapshot", error);
    for (const auto &name : {QString("meta.json"), meta["file"].toString("model.onnx")}) {
      const QString path = QFileInfo(QDir(modelDirectory).filePath(name)).canonicalFilePath();
      if (!path.startsWith(modelDirectory + '/', Qt::CaseInsensitive))
        throw Error(ExitPackage, "snapshot", "Model dependency escapes root");
      models.append(QJsonObject{{"id", id}, {"file", name}, {"sha256", digest(path)}});
    }
  }
  QJsonArray contentFiles;
  for (const auto &value : inventory) {
    const auto item = value.toObject();
    contentFiles.append(QJsonObject{{"path", item["path"]}, {"sha256", item["sha256"]}});
  }
  const QJsonObject identity{{"files", contentFiles}, {"models", models}};
  const QString id = QString::fromLatin1(
      QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),
                               QCryptographicHash::Sha256)
          .toHex());
  auto snapshot = identity;
  snapshot["files"] = inventory;
  snapshot["id"] = id;
  snapshot["sourceRoot"] = originalRoot;
  ResultWriter::save(QDir(staging).filePath("run-snapshot.json"), snapshot);
  // 先在 staging 内完成全部校验，再原子发布；失败目录不会被调度使用。
  CasePackage::load(staging);
  const QFileInfo stagingInfo(staging);
  QDir parent(stagingInfo.absolutePath());
  if (!parent.rename(stagingInfo.fileName(), QFileInfo(root).fileName()))
    throw Error(ExitPackage, "snapshot", "Cannot publish snapshot directory");
  stagingGuard.committed = true;
  return CasePackage::load(root);
}

void verifySnapshot(const QString &directory) {
  const QString path = QDir(directory).filePath("run-snapshot.json");
  if (!QFileInfo::exists(path)) return;
  QJsonObject snapshot;
  QString error;
  if (!readJsonObject(path, 4 * 1024 * 1024, &snapshot, &error))
    throw Error(ExitPackage, "snapshot", error);
  if (!snapshot["files"].isArray() || !snapshot["models"].isArray())
    throw Error(ExitPackage, "snapshot", "Invalid snapshot inventory");
  QJsonArray identityFiles;
  for (const auto &value : snapshot["files"].toArray()) {
    const auto item = value.toObject();
    identityFiles.append(QJsonObject{{"path", item["path"]}, {"sha256", item["sha256"]}});
  }
  const QJsonObject identity{{"files", identityFiles}, {"models", snapshot["models"]}};
  const QString id = QString::fromLatin1(
      QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),
                               QCryptographicHash::Sha256)
          .toHex());
  if (snapshot["id"] != id)
    throw Error(ExitPackage, "snapshot", "Snapshot inventory identity changed");
  const QDir root(directory);
  for (const auto &value : snapshot["files"].toArray()) {
    const auto item = value.toObject();
    const QString file = QFileInfo(root.filePath(item["path"].toString())).canonicalFilePath();
    if (!file.startsWith(root.absolutePath() + '/', Qt::CaseInsensitive) ||
        digest(file) != item["sha256"].toString())
      throw Error(ExitPackage, "snapshot", "Frozen dependency changed: " + item["path"].toString());
  }
  for (const auto &value : snapshot["models"].toArray()) {
    const auto item = value.toObject();
    const QDir models(QString::fromUtf8(qgetenv("GAME_TEST_MODELS_ROOT")));
    const QString file =
        QFileInfo(models.filePath(item["id"].toString() + '/' + item["file"].toString()))
            .canonicalFilePath();
    if (!file.startsWith(QFileInfo(models.absolutePath()).canonicalFilePath() + '/',
                         Qt::CaseInsensitive) ||
        digest(file) != item["sha256"].toString())
      throw Error(ExitPackage, "snapshot", "External model changed; restore its original bytes");
  }
}

namespace {
QString leaseFile(const QString &identity) {
  const QString hash = QString::fromLatin1(
      QCryptographicHash::hash(identity.toUtf8(), QCryptographicHash::Sha256).toHex());
  return QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
      .filePath("game-resource-" + hash + ".lock");
}
}  // namespace
/// @brief 执行层统一设备身份；ADB 必需锁不能被 UI 或 CLI 的 resourceId 覆盖。
QStringList resourceLeasePaths(const QJsonObject &source) {
  const QString type = source["type"].toString();
  QString identity;
  if (type == "window") {
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    identity = "desktop:" + QString::number(session);
  } else if (type == "adb") {
    const auto adb = source["adb"].toObject();
    const QString socket = qEnvironmentVariable("ADB_SERVER_SOCKET").trimmed().toLower();
    const QString serverPort = qEnvironmentVariable("ANDROID_ADB_SERVER_PORT").trimmed();
    if ((!socket.isEmpty() && socket != "tcp:localhost:5037" && socket != "tcp:127.0.0.1:5037") ||
        (!serverPort.isEmpty() && serverPort != "5037"))
      throw Error(ExitPackage, "package", "Only the default local ADB server is supported");
    const QString serial = adb["serial"].toString().trimmed();
    if (serial.isEmpty()) throw Error(ExitPackage, "package", "ADB lease requires serial");
    // 当前能力后端只使用本机默认 server；拒绝未实现的显式服务配置，不能锁一处、连接另一处。
    if (adb.contains("server") || adb.contains("host") || adb.contains("port"))
      throw Error(ExitPackage, "package", "Explicit ADB server is not supported");
    identity = "adb:" + serial.toCaseFolded();
  } else if (type == "vm") {
    const auto vm = source["vm"].toObject();
    QString name = vm["name"].toString().trimmed();
    if (vm["provider"] == "vmware") name = QFileInfo(name).canonicalFilePath();
    identity = "vm:" + vm["provider"].toString().toLower() + ':' + name.toCaseFolded();
  } else
    return {};
  QStringList paths{leaseFile(identity)};
  if (type != "window" && source.contains("resourceId")) {
    const QString value = source["resourceId"].toString().trimmed();
    if (value.isEmpty()) throw Error(ExitPackage, "package", "resourceId must be nonempty");
    paths << leaseFile("resource:" + value.toCaseFolded());
  }
  paths.removeDuplicates();
  paths.sort();
  return paths;
}
QString resourceLeasePath(const QJsonObject &source) {
  resourceLeasePaths(source);  // 先校验完整来源，不能因只取主锁而漏掉非法附加身份。
  auto transport = source;
  transport.remove("resourceId");
  const auto paths = resourceLeasePaths(transport);
  return paths.isEmpty() ? QString() : paths.first();
}
ResourceLease::ResourceLease(const QJsonObject &source) {
  for (const auto &path : resourceLeasePaths(source)) {
    auto lock = std::make_unique<QLockFile>(path);
    lock->setStaleLockTime(0);
    m_locks.push_back(std::move(lock));
  }
}
void ResourceLease::setStaleLockTime(int value) {
  for (const auto &lock : m_locks) lock->setStaleLockTime(value);
}
bool ResourceLease::tryLock() {
  // 逐个尝试并在失败时回滚，不等待其他设备释放，避免多个物理别名形成互锁。

  for (const auto &lock : m_locks) {
    if (lock->isLocked() || lock->tryLock()) continue;
    for (const auto &held : m_locks)
      if (held->isLocked()) held->unlock();
    return false;
  }
  return true;
}

void pollRunControl(QByteArray &pending, std::atomic_bool &cancelled,
                    const std::function<void(const QJsonObject &)> &onMessage) {
  const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
  if (GetFileType(input) != FILE_TYPE_PIPE) return;
  DWORD available = 0;
  if (!PeekNamedPipe(input, nullptr, 0, nullptr, &available, nullptr)) {
    cancelled = true;
    return;
  }
  if (available == 0) return;
  char buffer[4096];
  DWORD received = 0;
  if (!ReadFile(input, buffer, std::min<DWORD>(available, sizeof(buffer)), &received, nullptr)) {
    cancelled = true;
    return;
  }
  pending.append(buffer, int(received));
  if (pending.size() > 65536) {
    cancelled = true;
    pending.clear();
    return;
  }
  qsizetype end;
  while ((end = pending.indexOf('\n')) >= 0) {
    const auto message = QJsonDocument::fromJson(pending.left(end)).object();
    pending.remove(0, end + 1);
    if (message["type"] == "cancel") cancelled = true;
    if (onMessage) onMessage(message);
  }
}

QJsonObject evaluateGates(const QJsonObject &policy, const QJsonArray &attempts,
                          const QStringList &plannedTasks) {
  const QSet<QString> allowedKeys{"schemaVersion", "minExecuted",     "maxSkipRatio",
                                  "requiredCases", "requiredTargets", "requiredItems",
                                  "maxFlakyItems"};
  for (auto it = policy.begin(); it != policy.end(); ++it)
    if (!allowedKeys.contains(it.key()))
      throw Error(ExitPackage, "package", "Unknown gate: /" + it.key());
  if (!policy.isEmpty() && policy["schemaVersion"].toInt(-1) != 2)
    throw Error(ExitPackage, "package", "Gates require schemaVersion=2");
  const auto minimum = policy.value("minExecuted");
  const auto maximum = policy.value("maxSkipRatio");
  const auto maxFlaky = policy.value("maxFlakyItems");
  if ((!minimum.isUndefined() &&
       (!minimum.isDouble() || minimum.toDouble() != minimum.toInt(-1) || minimum.toInt() < 0)) ||
      (!maximum.isUndefined() &&
       (!maximum.isDouble() || maximum.toDouble(-1) < 0 || maximum.toDouble() > 1)) ||
      (!maxFlaky.isUndefined() &&
       (!maxFlaky.isDouble() || maxFlaky.toDouble() != maxFlaky.toInt(-1) || maxFlaky.toInt() < 0)))
    throw Error(ExitPackage, "package", "Invalid minExecuted/maxSkipRatio/maxFlakyItems gate");

  const auto tasks = buildTaskResults(attempts);
  QHash<QString, QJsonObject> byTask;
  QSet<QString> attemptIds;
  QJsonArray duplicates;
  for (const auto &value : attempts) {
    const auto attempt = value.toObject();
    const QString attemptId = attempt["attemptId"].toString();
    if (!attemptIds.contains(attemptId))
      attemptIds.insert(attemptId);
    else
      duplicates.append(attemptId);
  }
  for (const auto &value : tasks)
    byTask.insert(value.toObject()["taskId"].toString(), value.toObject());

  QJsonArray missing;
  QJsonArray unexpected;
  QSet<QString> plannedSet;
  for (const auto &taskId : plannedTasks) {
    if (!plannedSet.contains(taskId))
      plannedSet.insert(taskId);
    else
      duplicates.append(taskId);
    if (!byTask.contains(taskId)) missing.append(taskId);
  }
  for (auto it = byTask.cbegin(); it != byTask.cend(); ++it)
    if (!plannedSet.contains(it.key())) unexpected.append(it.key());

  QSet<QString> passedCases, passedTargets;
  int executed = 0;
  int skipped = 0;
  int flaky = 0;
  int recoveryFailed = 0;
  int unexecuted = 0;
  QJsonObject assertions{{"total", 0}, {"succeeded", 0}, {"failed", 0}};
  int businessAssertions = 0;
  for (const auto &value : tasks) {
    const auto task = value.toObject();
    const QString finalStatus = task["finalStatus"].toString();
    if (finalStatus == "skipped") ++skipped;
    if (finalStatus.isEmpty()) missing.append(task["taskId"]);
    if (task["executed"].toBool())
      ++executed;
    else
      ++unexecuted;
    if (task["strictStatus"].toString() == "passed") {
      passedCases.insert(task["caseId"].toString());
      passedTargets.insert(task["targetId"].toString());
    }
    if (task["flaky"].toBool()) ++flaky;
    const auto recovery = task["recovery"].toObject();
    if (!recovery.isEmpty() && recovery["status"].toString() != "passed") ++recoveryFailed;
    const auto totals = task["assertions"].toObject();
    assertions["total"] = assertions["total"].toInt() + totals["total"].toInt();
    assertions["succeeded"] = assertions["succeeded"].toInt() + totals["succeeded"].toInt();
    assertions["failed"] = assertions["failed"].toInt() + totals["failed"].toInt();
    businessAssertions += task["businessAssertions"].toInt();
  }

  QJsonArray failures;
  if (!missing.isEmpty()) failures.append("missing_terminal_results");
  if (!unexpected.isEmpty()) failures.append("unexpected_results");
  if (!duplicates.isEmpty()) failures.append("duplicate_tasks");
  if (executed < minimum.toInt()) failures.append("minExecuted");
  const double ratio = plannedTasks.isEmpty() ? 1 : double(skipped) / plannedTasks.size();
  if (!maximum.isUndefined() && ratio > maximum.toDouble()) failures.append("maxSkipRatio");
  if (!maxFlaky.isUndefined() && flaky > maxFlaky.toInt()) failures.append("maxFlakyItems");
  for (const auto &key : {"requiredCases", "requiredTargets"}) {
    if (policy.contains(key) && !policy[key].isArray())
      throw Error(ExitPackage, "package", "Gate requires array: /" + QString(key));
    for (const auto &value : policy[key].toArray()) {
      if (!value.isString() || value.toString().isEmpty())
        throw Error(ExitPackage, "package", "Required identity must be a nonempty string");
      if (!(QString(key) == "requiredCases" ? passedCases : passedTargets)
               .contains(value.toString()))
        failures.append(QString(key) + ':' + value.toString());
    }
  }
  if (policy.contains("requiredItems") && !policy["requiredItems"].isArray())
    throw Error(ExitPackage, "package", "Gate requires array: /requiredItems");
  for (const auto &value : policy["requiredItems"].toArray()) {
    if (!value.isObject())
      throw Error(ExitPackage, "package", "requiredItems entries must be objects");
    const auto item = value.toObject();
    for (auto it = item.begin(); it != item.end(); ++it)
      if (it.key() != "caseId" && it.key() != "targetId" && it.key() != "profile" &&
          it.key() != "requiredRounds" && it.key() != "minSuccessfulBusinessAssertions")
        throw Error(ExitPackage, "package",
                    "Unknown requiredItems field: /requiredItems/" + it.key());
    const QString caseId = item["caseId"].toString();
    if (caseId.isEmpty()) throw Error(ExitPackage, "package", "requiredItems.caseId is required");
    const QString targetId = item["targetId"].toString();
    const QString profile = item["profile"].toString();
    const int requiredRounds = item.value("requiredRounds").toInt(1);
    const int minimumAssertions = item.value("minSuccessfulBusinessAssertions").toInt(0);
    if (requiredRounds < 1 || minimumAssertions < 0)
      throw Error(ExitPackage, "package", "Invalid requiredItems rounds/assertions");
    QSet<int> passedRounds;
    int matching = 0;
    int successfulAssertions = 0;
    for (const auto &taskValue : tasks) {
      const auto task = taskValue.toObject();
      if (task["caseId"].toString() != caseId) continue;
      if (item.contains("targetId") && task["targetId"].toString() != targetId) continue;
      if (item.contains("profile") && task["profile"].toString() != profile) continue;
      ++matching;
      if (task["strictStatus"].toString() == "passed") {
        passedRounds.insert(task["round"].toInt(1));
        successfulAssertions += task["businessAssertions"].toInt();
      }
    }
    const QString identity =
        caseId + "@" + targetId + (profile.isEmpty() ? QString() : "#" + profile);
    if (matching == 0) {
      failures.append("requiredItems:" + identity + ":missing");
      continue;
    }
    if (passedRounds.size() < requiredRounds)
      failures.append("requiredItems:" + identity + ":rounds");
    if (successfulAssertions < minimumAssertions)
      failures.append("requiredItems:" + identity + ":assertions");
  }
  return {{"passed", failures.isEmpty()},
          {"failures", failures},
          {"schemaVersion", 2},
          {"planned", plannedTasks.size()},
          {"terminal", byTask.size()},
          {"executed", executed},
          {"skipped", skipped},
          {"skipRatio", ratio},
          {"missing", missing},
          {"unexpected", unexpected},
          {"duplicates", duplicates},
          {"flaky", flaky},
          {"recoveryFailed", recoveryFailed},
          {"unexecuted", unexecuted},
          {"assertions", assertions},
          {"businessAssertions", businessAssertions}};
}

void writeRunHtml(const QString &path, const QJsonObject &summary) {
  const QDir base(QFileInfo(path).absolutePath());
  auto link = [&](const QString &target) {
    QUrl url;
    url.setPath(base.relativeFilePath(target));
    return url.toString(QUrl::FullyEncoded).toHtmlEscaped();
  };
  QString html =
      "<!doctype html><meta charset='utf-8'><meta name='viewport' content='width=device-width'>"
      "<title>Game Test Report</title><style>body{font:15px "
      "system-ui;margin:32px;background:#f6f8fb;color:#172033}"
      "table{border-collapse:collapse;background:white;width:100%;margin:16px 0}"
      "td,th{padding:10px;border-bottom:1px solid "
      "#ddd;text-align:left}img{max-width:320px;max-height:180px;display:block}"
      "a{color:#245ac7}.failure{color:#a31515}</style><h1>Game Test Report</h1><p>Run: " +
      summary["runId"].toString().toHtmlEscaped() +
      " · Exit code: " + QString::number(summary["exitCode"].toInt()) + "</p>";
  const auto gates = summary["gates"].toObject();
  QStringList gateFailures;
  for (const auto &value : gates["failures"].toArray()) gateFailures << value.toString();
  html += "<p>Gate: " + QString(gates["passed"].toBool() ? "passed" : "failed") +
          " · Scheduled: " + QString::number(gates["scheduled"].toInt()) +
          " · Terminal: " + QString::number(gates["terminal"].toInt()) +
          " · Executed: " + QString::number(gates["executed"].toInt()) +
          " · Skipped: " + QString::number(gates["skipped"].toInt()) + "</p>";
  if (!gateFailures.isEmpty())
    html += "<p class='failure'>" + gateFailures.join(", ").toHtmlEscaped() + "</p>";
  html +=
      "<table><tr><th>Game / case</th><th>Target / profile</th><th>Round</th>"
      "<th>Strict / final</th><th>Failure / evidence</th><th>Attempts / recovery</th></tr>";
  QHash<QString, QJsonObject> attemptDetails;
  for (const auto &value : summary["attempts"].toArray()) {
    const auto result = value.toObject();
    attemptDetails.insert(result["attemptId"].toString(), result);
  }
  for (const auto &value : summary["tasks"].toArray()) {
    const auto task = value.toObject();
    const auto firstFailure = task["firstFailure"].toObject();
    const QString failureId = firstFailure.isEmpty() ? task["finalAttemptId"].toString()
                                                     : firstFailure["attemptId"].toString();
    const auto detail = attemptDetails.value(failureId);
    const auto failure =
        firstFailure.isEmpty() ? detail["failure"].toObject() : firstFailure["failure"].toObject();
    const QDir directory(detail[Protocol::kResultDirectory].toString());
    QString proof;
    QString evidence = failure["screenshot"].toString();
    if (evidence.isEmpty() && !detail["artifacts"].toArray().isEmpty())
      evidence = detail["artifacts"].toArray().last().toObject()["path"].toString();
    if (!evidence.isEmpty() && QFileInfo(directory.filePath(evidence)).isFile()) {
      const QString url = link(directory.filePath(evidence));
      proof = "<a href='" + url + "'><img loading='lazy' src='" + url + "' alt='Evidence'></a>";
    }
    QString location;
    const QString snapshotFile = failure["snapshotFile"].toString();
    if (!snapshotFile.isEmpty() && QFileInfo(snapshotFile).isFile())
      location = "<br><a href='" + link(snapshotFile) +
                 "'>Source:" + QString::number(failure["line"].toInt()) + "</a>";
    QString attempts;
    for (const auto &entryValue : task["attempts"].toArray()) {
      const auto entry = entryValue.toObject();
      const QDir attemptDirectory(entry[Protocol::kResultDirectory].toString());
      attempts += "<a href='" + link(attemptDirectory.filePath("result.json")) + "'>a" +
                  QString::number(entry["attempt"].toInt()) + ":" +
                  entry["status"].toString().toHtmlEscaped() + "</a> ";
    }
    QString recovery;
    const auto restored = task["recovery"].toObject();
    if (!restored.isEmpty())
      recovery = "<br><a href='" +
                 link(QDir(restored["resultDirectory"].toString()).filePath("result.json")) +
                 "'>Recovery: " + restored["status"].toString().toHtmlEscaped() + "</a>";
    int crashIndex = 0;
    for (const auto &crashValue : task["crashes"].toArray()) {
      const auto crash = crashValue.toObject();
      ++crashIndex;
      recovery += "<br><a href='" +
                  link(QDir(crash["resultDirectory"].toString()).filePath("result.json")) +
                  "'>Crash " + QString::number(crashIndex) + ": " +
                  crash["failure"].toObject()["message"].toString().toHtmlEscaped() + "</a>";
    }
    html += "<tr><td>" + task["caseId"].toString().toHtmlEscaped() + "</td><td>" +
            task["targetId"].toString().toHtmlEscaped() +
            (task["profile"].toString().isEmpty()
                 ? QString()
                 : " / " + task["profile"].toString().toHtmlEscaped()) +
            "</td><td>" + QString::number(task["round"].toInt(1)) + "</td><td>" +
            task["strictStatus"].toString().toHtmlEscaped() + " / " +
            task["finalStatus"].toString().toHtmlEscaped() + "</td><td>" +
            failure["message"].toString().toHtmlEscaped() + location + proof + "</td><td>" +
            attempts + recovery + "</td></tr>";
  }
  html += "</table>";
  const auto comparison = summary["comparison"].toObject();
  if (!comparison.isEmpty()) {
    html += "<h2>Baseline: " + comparison["baselineRunId"].toString().toHtmlEscaped() +
            "</h2><table><tr><th>Item</th><th>Before</th><th>After</th><th>Same "
            "snapshot</th><th>Duration delta (ms)</th></tr>";
    for (const auto &value : comparison["changes"].toArray()) {
      const auto change = value.toObject();
      html += "<tr><td>" + change["item"].toString().toHtmlEscaped() + "</td><td>" +
              change["before"].toString().toHtmlEscaped() + "</td><td>" +
              change["after"].toString().toHtmlEscaped() + "</td><td>" +
              QString(change["sameSnapshot"].toBool() ? "yes" : "no") + "</td><td>" +
              QString::number(change["durationDeltaMs"].toDouble(), 'f', 1) + "</td></tr>";
    }
    html += "</table>";
  }
  QSaveFile file(path);
  const auto bytes = html.toUtf8();
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
    throw Error(ExitInternal, "protocol", "Cannot write HTML report");
}

QJsonObject compareRuns(const QJsonObject &baseline, const QJsonArray &attempts,
                        const QJsonObject &currentOptions) {
  const auto old = finalItems(baseline["attempts"].toArray());
  const auto current = finalItems(attempts);
  QHash<QString, int> oldCounts;
  QHash<QString, int> currentCounts;
  const auto collect = [](const QJsonArray &values, QHash<QString, int> *counts,
                          QSet<QString> *models, QSet<QString> *devices, QSet<QString> *profiles) {
    for (const auto &value : values) {
      const auto attempt = value.toObject();
      const QString taskId = attempt["taskId"].toString();
      (*counts)[taskId] = counts->value(taskId) + 1;
      const auto environment = attempt["environment"].toObject();
      const QString model = environment["modelMetadataHash"].toString();
      if (!model.isEmpty()) models->insert(model);
      const QString device = environment["device"].toString();
      if (!device.isEmpty()) devices->insert(device);
      const QString profile = attempt["profile"].toString();
      if (!profile.isEmpty()) profiles->insert(profile);
    }
  };
  QSet<QString> oldModels, oldDevices, oldProfiles, newModels, newDevices, newProfiles;
  collect(baseline["attempts"].toArray(), &oldCounts, &oldModels, &oldDevices, &oldProfiles);
  collect(attempts, &currentCounts, &newModels, &newDevices, &newProfiles);
  QJsonArray reasons;
  const auto baselineOptions = baseline["runOptions"].toObject();
  if (baselineOptions.isEmpty() || currentOptions.isEmpty())
    reasons.append("unknown_run_options");
  else {
    if (baselineOptions["engineMode"].toString() != currentOptions["engineMode"].toString())
      reasons.append("engine_mode");
    if (baselineOptions["runnerVersion"].toString() != currentOptions["runnerVersion"].toString())
      reasons.append("runner_version");
  }
  if (oldModels != newModels) reasons.append("model");
  if (oldDevices != newDevices) reasons.append("device");
  if (oldProfiles != newProfiles) reasons.append("profile");
  QJsonArray changes;
  for (auto it = current.begin(); it != current.end(); ++it) {
    const auto before = old.value(it.key());
    const bool sameSnapshot =
        !before["snapshotId"].toString().isEmpty() &&
        before["snapshotId"].toString() == it.value()["snapshotId"].toString();
    const bool performanceComparable =
        oldCounts.value(it.key()) >= 2 && currentCounts.value(it.key()) >= 2;
    QJsonObject change{
        {"item", it.key()},
        {"before", before["status"]},
        {"after", it.value()["status"]},
        {"sameSnapshot", sameSnapshot},
        {"durationDeltaMs", performanceComparable ? QJsonValue(it.value()["durationMs"].toDouble() -
                                                               before["durationMs"].toDouble())
                                                  : QJsonValue(QJsonValue::Null)},
        {"performanceComparable", performanceComparable}};
    changes.append(change);
  }
  QJsonArray missing;
  for (auto it = old.begin(); it != old.end(); ++it)
    if (!current.contains(it.key())) missing.append(it.key());
  return {{"baselineRunId", baseline["runId"]},
          {"comparable", reasons.isEmpty()},
          {"reasons", reasons},
          {"changes", changes},
          {"missingFromCurrent", missing}};
}
}  // namespace GameTest

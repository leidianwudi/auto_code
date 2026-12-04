#include "run_support.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>
#include <functional>

#include "game_automation/common/json_io.h"
#include "game_types.h"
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
    const QString key = item["caseId"].toString() + "/" + item["targetId"].toString() + "/" +
                        QString::number(item["round"].toInt(1));
    items[key] = item;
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
          {"probe", options.probe},
          {"targetId", options.targetId}};
}

CasePackage freezePackage(const CasePackage &package, const QString &directory,
                          const QJsonObject &sourceOverride, const QString &imageOverride) {
  const QString root = QDir(directory).absolutePath();
  if (root.startsWith(package.root + '/', Qt::CaseInsensitive))
    throw Error(ExitPackage, "snapshot", "Output must be outside the input package");
  QDir().mkpath(root);
  const auto effectiveSource =
      sourceOverride.isEmpty() ? package.config["source"].toObject() : sourceOverride;
  if (!effectiveSource["vm"].toObject()["password"].toString().isEmpty())
    throw Error(ExitPackage, "snapshot",
                "Move vm.password to vm.passwordEnv before creating a run snapshot");
  QMap<QString, QString> originalSources;
  QJsonObject previous;
  QString previousError;
  if (readJsonObject(QDir(package.root).filePath("run-snapshot.json"), 4 * 1024 * 1024, &previous,
                     &previousError))
    for (const auto &value : previous["files"].toArray()) {
      const auto item = value.toObject();
      originalSources[item["path"].toString()] = item["source"].toString();
    }
  QMap<QString, QString> copies;
  QMap<QString, QString> origins;
  qint64 bytes = 0;
  auto copy = [&](const QString &source, const QString &relative) {
    if (origins.size() >= 10000 || (bytes += QFileInfo(source).size()) > 512LL * 1024 * 1024)
      throw Error(ExitPackage, "snapshot", "Snapshot exceeds 10000 files or 512 MiB");
    const QString target = QDir(root).filePath(relative);
    QDir().mkpath(QFileInfo(target).absolutePath());
    if (!QFile::copy(source, target))
      throw Error(ExitPackage, "snapshot", "Cannot freeze dependency: " + source);
    const QString canonical = QFileInfo(source).canonicalFilePath();
    copies.insert(canonical, relative);
    origins.insert(relative, canonical);
  };
  // 所有包内文件保持相对布局；链接明确拒绝，避免递归逃逸或循环。
  QDirIterator files(package.root, QDir::Files | QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot,
                     QDirIterator::Subdirectories);
  while (files.hasNext()) {
    files.next();
    const auto info = files.fileInfo();
    if (info.isSymLink() || info.isJunction())
      throw Error(ExitPackage, "snapshot",
                  "Snapshot does not accept linked assets: " + info.filePath());
    if (info.isFile() && info.fileName() != "run-snapshot.json")
      copy(info.filePath(), QDir(package.root).relativeFilePath(info.filePath()));
  }
  const QString builtin =
      AcBuiltinLoader::findBuiltinFile(package.resolve(package.manifest["entry"].toString()));
  if (!builtin.isEmpty() && !QFileInfo::exists(QDir(root).filePath("builtin.d.ac")))
    copy(builtin, "builtin.d.ac");

  QSet<QString> visited;
  std::function<void(const QString &)> freezeImports = [&](const QString &source) {
    if (visited.contains(source)) return;
    visited.insert(source);
    QFile file(QDir(root).filePath(copies[source]));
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
      const QString dependency =
          QFileInfo(PathResolver::resolveImportPath(token.text, source)).canonicalFilePath();
      if (dependency.isEmpty()) continue;
      if (!copies.contains(dependency)) {
        const QString name = QString::fromLatin1(
            QCryptographicHash::hash(dependency.toUtf8(), QCryptographicHash::Sha256).toHex());
        copy(dependency, ".dependencies/" + name + ".ac");
      }
      freezeImports(dependency);
      int end = token.loc.offset + 1;
      while (end < text.size()) {
        if (text[end] == '\\') {
          end += 2;
          continue;
        }
        if (text[end++] == '"') break;
      }
      const QString relative = QDir(QFileInfo(file.fileName()).absolutePath())
                                   .relativeFilePath(QDir(root).filePath(copies[dependency]));
      replacements.append({token.loc.offset, end - token.loc.offset, '"' + relative + '"'});
    }
    for (auto it = replacements.crbegin(); it != replacements.crend(); ++it)
      text.replace(it->start, it->length, it->path);
    if (!replacements.isEmpty()) {
      if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(text.toUtf8()) < 0)
        throw Error(ExitPackage, "snapshot", "Cannot write frozen imports");
    }
  };
  const auto sources = copies.keys();
  for (const auto &source : sources)
    if (source.endsWith(".ac", Qt::CaseInsensitive)) freezeImports(source);

  if (!imageOverride.isEmpty()) copy(imageOverride, ".snapshot-input.image");
  if (!sourceOverride.isEmpty() || !imageOverride.isEmpty()) {
    QJsonObject config;
    QString error;
    if (!readJsonObject(QDir(root).filePath("case.json"), 4 * 1024 * 1024, &config, &error))
      throw Error(ExitPackage, "snapshot", error);
    config["source"] = imageOverride.isEmpty()
                           ? sourceOverride
                           : QJsonObject{{"type", "image"}, {"path", ".snapshot-input.image"}};
    ResultWriter::save(QDir(root).filePath("case.json"), config);
  }
  QJsonArray inventory;
  for (auto it = origins.cbegin(); it != origins.cend(); ++it)
    inventory.append(QJsonObject{{"path", it.key()},
                                 {"sha256", digest(QDir(root).filePath(it.key()))},
                                 {"source", originalSources.value(it.key(), it.value())}});
  QJsonArray models;
  const QString modelsRoot = QString::fromUtf8(qgetenv("GAME_TEST_MODELS_ROOT"));
  const auto references = package.manifest["models"].toObject();
  for (const auto &value : references) {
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
  snapshot["sourceRoot"] = package.root;
  ResultWriter::save(QDir(root).filePath("run-snapshot.json"), snapshot);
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

QString resourceLeasePath(const QJsonObject &source) {
  const QString type = source["type"].toString();
  QString identity;
  if (type == "window") {
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    identity = "desktop:" + QString::number(session);
  } else if (type == "adb")
    identity = "adb:" + source["adb"].toObject()["serial"].toString().trimmed();
  else if (type == "vm") {
    const auto vm = source["vm"].toObject();
    QString name = vm["name"].toString().trimmed();
    if (vm["provider"] == "vmware") name = QFileInfo(name).canonicalFilePath();
    identity = "vm:" + vm["provider"].toString().toLower() + ':' + name;
  } else
    return {};
  if (type != "window" && source.contains("resourceId")) {
    if (!source["resourceId"].isString() || source["resourceId"].toString().trimmed().isEmpty())
      throw Error(ExitPackage, "package",
                  "resourceId must be a nonempty stable physical target identity");
    identity = "resource:" + source["resourceId"].toString().trimmed();
  }
  const QString hash = QString::fromLatin1(
      QCryptographicHash::hash(identity.toCaseFolded().toUtf8(), QCryptographicHash::Sha256)
          .toHex());
  return QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
      .filePath("game-resource-" + hash + ".lock");
}

void pollRunControl(QByteArray &pending, std::atomic_bool &cancelled) {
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
  }
}

QJsonObject evaluateGates(const QJsonObject &policy, const QJsonArray &attempts, int scheduled) {
  for (auto it = policy.begin(); it != policy.end(); ++it)
    if (it.key() != "minExecuted" && it.key() != "maxSkipRatio" && it.key() != "requiredCases" &&
        it.key() != "requiredTargets")
      throw Error(ExitPackage, "package", "Unknown gate: " + it.key());
  const auto minimum = policy.value("minExecuted");
  const auto maximum = policy.value("maxSkipRatio");
  if ((!minimum.isUndefined() &&
       (!minimum.isDouble() || minimum.toDouble() != minimum.toInt(-1) || minimum.toInt() < 0)) ||
      (!maximum.isUndefined() &&
       (!maximum.isDouble() || maximum.toDouble(-1) < 0 || maximum.toDouble() > 1)))
    throw Error(ExitPackage, "package", "Invalid minExecuted/maxSkipRatio gate");
  QSet<QString> passedCases, passedTargets;
  int executed = 0, skipped = 0;
  const auto items = finalItems(attempts);
  for (const auto &item : items) {
    const QString status = item["status"].toString();
    if (status == "skipped") ++skipped;
    if (item["executed"].toBool(false)) ++executed;
    if (status == "passed") {
      passedCases.insert(item["caseId"].toString());
      passedTargets.insert(item["targetId"].toString());
    }
  }
  QJsonArray failures;
  if (items.size() != scheduled) failures.append("missing_terminal_results");
  if (executed < minimum.toInt()) failures.append("minExecuted");
  const double ratio = scheduled ? double(skipped) / scheduled : 1;
  if (!maximum.isUndefined() && ratio > maximum.toDouble()) failures.append("maxSkipRatio");
  for (const auto &key : {"requiredCases", "requiredTargets"}) {
    if (policy.contains(key) && !policy[key].isArray())
      throw Error(ExitPackage, "package", "Gate requires array: " + QString(key));
    for (const auto &value : policy[key].toArray()) {
      if (!value.isString() || value.toString().isEmpty())
        throw Error(ExitPackage, "package", "Required identity must be a nonempty string");
      if (!(QString(key) == "requiredCases" ? passedCases : passedTargets)
               .contains(value.toString()))
        failures.append(QString(key) + ':' + value.toString());
    }
  }
  return {{"passed", failures.isEmpty()},
          {"failures", failures},
          {"scheduled", scheduled},
          {"terminal", items.size()},
          {"executed", executed},
          {"skipped", skipped},
          {"skipRatio", ratio}};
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
      "<table><tr><th>Game / case</th><th>Target</th><th>Round / attempt</th><th>Status</th>"
      "<th>Failure / evidence</th><th>Result / recovery</th></tr>";
  for (const auto &value : summary["attempts"].toArray()) {
    const auto result = value.toObject();
    const QDir directory(result["resultDirectory"].toString());
    const auto failure = result["failure"].toObject();
    QString proof;
    QString evidence = failure["screenshot"].toString();
    if (evidence.isEmpty() && !result["artifacts"].toArray().isEmpty())
      evidence = result["artifacts"].toArray().last().toObject()["path"].toString();
    if (!evidence.isEmpty() && QFileInfo(directory.filePath(evidence)).isFile()) {
      const QString url = link(directory.filePath(evidence));
      proof = "<a href='" + url + "'><img loading='lazy' src='" + url + "' alt='Evidence'></a>";
    }
    QString location;
    const QString snapshotFile = failure["snapshotFile"].toString();
    if (!snapshotFile.isEmpty() && QFileInfo(snapshotFile).isFile())
      location = "<br><a href='" + link(snapshotFile) +
                 "'>Source:" + QString::number(failure["line"].toInt()) + "</a>";
    QString recovery;
    const auto restored = result["recovery"].toObject();
    if (!restored.isEmpty())
      recovery = "<br><a href='" +
                 link(QDir(restored["resultDirectory"].toString()).filePath("result.json")) +
                 "'>Recovery: " + restored["status"].toString().toHtmlEscaped() + "</a>";
    html += "<tr><td>" + result["caseId"].toString().toHtmlEscaped() + "</td><td>" +
            result["targetId"].toString().toHtmlEscaped() + "</td><td>" +
            QString::number(result["round"].toInt(1)) + " / " +
            QString::number(result["attempt"].toInt()) + "</td><td>" +
            result["status"].toString().toHtmlEscaped() + "</td><td>" +
            failure["message"].toString().toHtmlEscaped() + location + proof +
            "</td><td><a href='" + link(directory.filePath("result.json")) + "'>JSON</a>" +
            recovery + "</td></tr>";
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

QJsonObject compareRuns(const QJsonObject &baseline, const QJsonArray &attempts) {
  const auto old = finalItems(baseline["attempts"].toArray());
  const auto current = finalItems(attempts);
  QJsonArray changes;
  for (auto it = current.begin(); it != current.end(); ++it) {
    const auto before = old.value(it.key());
    changes.append(QJsonObject{{"item", it.key()},
                               {"before", before["status"]},
                               {"after", it.value()["status"]},
                               {"sameSnapshot", before["snapshotId"] == it.value()["snapshotId"]},
                               {"durationDeltaMs", it.value()["durationMs"].toDouble() -
                                                       before["durationMs"].toDouble()}});
  }
  QJsonArray missing;
  for (auto it = old.begin(); it != old.end(); ++it)
    if (!current.contains(it.key())) missing.append(it.key());
  return {
      {"baselineRunId", baseline["runId"]}, {"changes", changes}, {"missingFromCurrent", missing}};
}

bool wasFailed(const QJsonObject &baseline, const QString &caseId, const QString &targetId) {
  const auto items = finalItems(baseline["attempts"].toArray());
  for (const auto &item : items)
    if (item["caseId"] == caseId && item["targetId"].toString() == targetId &&
        item["status"] != "passed" && item["status"] != "skipped")
      return true;
  return false;
}
}  // namespace GameTest

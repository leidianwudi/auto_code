#include "case_package.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>

#include "game_automation/capability/api_contract.h"
#include "game_automation/capability/vm/vm_config.h"
#include "game_automation/common/json_io.h"
#include "game_automation/common/path_safety.h"
#include "game_automation/common/storage_identity.h"
#include "game_types.h"
#include "protocol_keys.h"
#include "run_support.h"
#include "src/engine/ac_api_version.h"
#include "target_recovery.h"

namespace GameTest {
/// @brief 严格 JSON 结构校验：未知字段直接拒绝，并用 JSON Pointer 指出位置。
static void rejectUnknown(const QJsonObject &object, const QSet<QString> &allowed,
                          const QString &pointer) {
  for (auto it = object.begin(); it != object.end(); ++it)
    if (!allowed.contains(it.key()))
      throw Error(ExitPackage, "package", pointer + '/' + it.key() + ": unknown field");
}

/// @brief 结构文件使用严格 JSON，错误携带路径与字节偏移。
static QJsonObject readObject(const QString &path) {
  QJsonObject object;
  QString error;
  if (!readJsonObject(path, 4 * 1024 * 1024, &object, &error))
    throw Error(ExitPackage, "package", error);
  return object;
}

QString CasePackage::resolve(const QString &relative) const {
  if (relative.isEmpty() || QDir::isAbsolutePath(relative))
    throw Error(ExitPackage, "package", "Expected package-relative path: " + relative);
  const QString path = QDir(root).filePath(relative);
  if (containsLinkedComponent(path))
    throw Error(ExitPackage, "package", "Linked package asset is not allowed: " + relative);
  const QFileInfo info(path);
  const QString canonical = info.canonicalFilePath();
  if (!info.isFile() || canonical.isEmpty() ||
      !canonical.startsWith(root + '/', Qt::CaseInsensitive))
    throw Error(ExitPackage, "package", "Missing or escaping package asset: " + relative);
  return canonical;
}

int CasePackage::timeout(const QString &phase, int fallback) const {
  const auto value = manifest["timeouts"].toObject().value(phase);
  if (value.isUndefined()) return fallback;
  const double number = value.toDouble(-1);
  if (!value.isDouble() || number < 1 || number > 3600000 || number != int(number))
    throw Error(ExitPackage, "package", "Invalid timeout: " + phase);
  return int(number);
}

CasePackage CasePackage::load(const QString &directory, bool compileVisual) {
  CasePackage package;
  package.root = QFileInfo(directory).canonicalFilePath();
  if (!QFileInfo(package.root).isDir())
    throw Error(ExitPackage, "package", "Case directory does not exist: " + directory);
  verifySnapshot(package.root);
  if (QFileInfo::exists(QDir(package.root).filePath("run-snapshot.json")))
    package.snapshotId =
        readObject(QDir(package.root).filePath("run-snapshot.json"))["id"].toString();
  package.manifest = readObject(package.resolve("manifest.json"));
  package.config = readObject(package.resolve("case.json"));
  rejectUnknown(package.manifest,
                {"schemaVersion",
                 "engineApiVersion",
                 "capabilityVersion",
                 "gameId",
                 "id",
                 "name",
                 "entry",
                 "setup",
                 "teardown",
                 "recovery",
                 "target",
                 "timeouts",
                 "retry",
                 "models",
                 "skip",
                 "requiredCapabilities",
                 "guards",
                 "inputs",
                 "caseType",
                 "targetHealth",
                 "authoring"},
                "manifest.json");
  rejectUnknown(
      package.config,
      {"source", "profile", "profiles", "templates", "rois", "params", "detector", "calibration"},
      "case.json");
  rejectUnknown(package.manifest.value("timeouts").toObject(),
                {"startup", "setup", "entry", "teardown", "recovery", "attempt", "cancelGrace"},
                "manifest.json/timeouts");
  rejectUnknown(package.manifest.value("retry").toObject(), {"count", "reasons"},
                "manifest.json/retry");
  rejectUnknown(package.manifest.value("target").toObject(),
                {"title", "className", "match", "activate", "processId"}, "manifest.json/target");
  const auto sourceObject = package.config.value("source").toObject();
  rejectUnknown(sourceObject, {"type", "path", "adb", "vm", "capture", "resourceId"},
                "case.json/source");
  rejectUnknown(sourceObject.value("adb").toObject(), {"path", "serial"}, "case.json/source/adb");
  rejectUnknown(sourceObject.value("vm").toObject(),
                {"provider", "path", "name", "user", "userEnv", "password", "passwordEnv",
                 "inputCommand", "timeoutMs"},
                "case.json/source/vm");
  rejectUnknown(package.config.value("detector").toObject(),
                {"model", "ep", "deviceId", "deviceName", "inputSize", "allowCpuNodes", "roi",
                 "conf", "iou", "classes", "warmupRuns", "minBoxPx"},
                "case.json/detector");
  const auto profileSections = package.config.value("profiles").toObject();
  for (auto it = profileSections.begin(); it != profileSections.end(); ++it) {
    if (!it.value().isObject())
      throw Error(ExitPackage, "package", "Invalid profile: /case.json/profiles/" + it.key());
    rejectUnknown(it.value().toObject(),
                  {"w", "h", "dpiScale", "uiScale", "rois", "templates", "detector"},
                  "case.json/profiles/" + it.key());
  }
  if (package.manifest.contains("targetHealth") && !package.manifest["targetHealth"].isObject())
    throw Error(ExitPackage, "package", "targetHealth must be an object");
  TargetRecovery::parse(package.manifest.value("targetHealth").toObject());
  const auto caseType = package.manifest.value("caseType");
  if (!caseType.isUndefined() && (!caseType.isString() || (caseType.toString() != "business" &&
                                                           caseType.toString() != "smoke" &&
                                                           caseType.toString() != "diagnostic")))
    throw Error(ExitPackage, "package",
                "manifest.json/caseType must be business, smoke or diagnostic");
  if (package.manifest[Protocol::kSchemaVersion].toInt(-1) != 2)
    throw Error(ExitPackage, "package",
                "Unsupported schemaVersion; rewrite the case manifest as v2");
  for (const auto &field : {Protocol::kEngineApiVersion, Protocol::kCapabilityVersion})
    if (package.manifest[field].toInt(-1) != 1 || package.manifest[field].toDouble() != 1.0)
      throw Error(ExitPackage, "package", "Unsupported or missing version: " + QString(field));
  static_assert(AcApi::kVersion == 1);
  package.id = package.manifest.value("id").toString();
  package.gameId = package.manifest.value("gameId").toString();
  const QRegularExpression safeId("^[A-Za-z0-9][A-Za-z0-9_.-]{0,79}$");
  if (!safeId.match(package.id).hasMatch() || !safeId.match(package.gameId).hasMatch())
    throw Error(ExitPackage, "package", "id and gameId must be safe nonempty identifiers");
  // Windows 目录名忽略大小写，并保留设备名；先拒绝不能可靠落盘的身份。
  const QString storageName = package.gameId + "." + package.id;
  if (package.gameId.endsWith('.') || package.id.endsWith('.') ||
      !validStorageComponent(storageName))
    throw Error(ExitPackage, "package", "Case identity is not a valid Windows storage name");
  const auto authoring = package.manifest.value("authoring");
  if (!authoring.isUndefined()) {
    if (!authoring.isObject()) throw Error(ExitPackage, "flow", "authoring requires object");
    rejectUnknown(authoring.toObject(), {"mode", "flow"}, "authoring");
    if (authoring.toObject()["mode"] != "visual")
      throw Error(ExitPackage, "flow", "Unknown authoring mode");
    package.flowFile = authoring.toObject()["flow"].toString();
    package.resolve(package.flowFile);
    package.manifest["entry"] = "__visual_entry.ac";
  } else
    package.resolve(package.manifest.value("entry").toString());
  for (const auto &phase : {"setup", "teardown", "recovery"})
    if (package.manifest.contains(phase)) package.resolve(package.manifest[phase].toString());
  for (const auto &phase :
       {"startup", "setup", "entry", "teardown", "recovery", "attempt", "cancelGrace"})
    package.timeout(phase, 30000);
  // profile 是显式选择的已标定配置，不从图像尺寸猜测缩放。
  const auto profiles = package.config.value("profiles").toObject();
  const QString profile = package.config.value("profile").toString();
  if (!profiles.isEmpty() || !profile.isEmpty()) {
    if (profile.isEmpty() || !profiles.value(profile).isObject())
      throw Error(ExitPackage, "package", "Select an existing case.profile");
    package.applyProfile(profile);
  }
  const auto templates = package.config.value("templates").toObject();
  for (auto it = templates.begin(); it != templates.end(); ++it) {
    if (!it.value().isObject())
      throw Error(ExitPackage, "package", "Template must be an object: " + it.key());
    rejectUnknown(it.value().toObject(), {"path", "threshold", "roi", "scale", "displayName"},
                  "case.json/templates/" + it.key());
    package.resolve(it.value().toObject()["path"].toString());
  }
  const auto source = package.config.value("source").toObject();
  const QString type = source["type"].toString();
  if (type != "none" && type != "image" && type != "window" && type != "adb" && type != "vm")
    throw Error(ExitPackage, "package", "source.type must be none, image, window, adb or vm");
  if (type == "image") package.resolve(source["path"].toString());
  if (type == "window") {
    const auto target = package.manifest.value("target").toObject();
    if (target["title"].toString().isEmpty() && target["className"].toString().isEmpty())
      throw Error(ExitPackage, "package",
                  "Window source requires target.title or target.className");
    const QString match = target["match"].toString("contains");
    if (match != "contains" && match != "exact")
      throw Error(ExitPackage, "package", "target.match must be contains or exact");
    const QString capture = source["capture"].toString("dda");
    if (source.contains("capture") && !source["capture"].isString())
      throw Error(ExitPackage, "package", "source.capture must be a string");
    if (capture != "dda" && capture != "wgc")
      throw Error(ExitPackage, "package", "source.capture must be dda or wgc");
  }
  if (type == "adb") {
    const auto adb = source["adb"].toObject();
    if (!source["adb"].isObject() || adb["serial"].toString().trimmed().isEmpty())
      throw Error(ExitPackage, "package", "ADB source requires source.adb.serial");
    if (adb.contains("path") && !adb["path"].isString())
      throw Error(ExitPackage, "package", "adb.path must be a string");
  }
  if (type == "vm") {
    if (!source["vm"].isObject())
      throw Error(ExitPackage, "package", "VM source requires source.vm object");
    VmConfig::parse(source["vm"].toObject());
  }
  for (const auto &field : {"templates", "rois", "params", "detector"})
    if (package.config.contains(field) && !package.config[field].isObject())
      throw Error(ExitPackage, "package", "Expected object: " + QString(field));
  const auto rois = package.config.value("rois").toObject();
  for (auto it = rois.begin(); it != rois.end(); ++it) {
    if (!it.value().isObject())
      throw Error(ExitPackage, "package", "ROI must be an object: " + it.key());
    rejectUnknown(it.value().toObject(), {"x", "y", "w", "h"}, "case.json/rois/" + it.key());
    const auto roi = it.value().toObject();
    for (const auto &field : {"x", "y", "w", "h"}) {
      const auto value = roi[field];
      const double number = value.toDouble(-1);
      if (!value.isDouble() ||
          number < ((QString(field) == "w" || QString(field) == "h") ? 1 : 0) || number > 32768 ||
          number != int(number))
        throw Error(ExitPackage, "package", "Invalid ROI coordinate: " + it.key() + "." + field);
    }
  }
  const auto retry = package.manifest.value("retry").toObject();
  if (retry.contains("count") &&
      (!retry["count"].isDouble() || retry["count"].toDouble() != retry["count"].toInt(-1)))
    throw Error(ExitPackage, "package", "retry.count must be an integer");
  if (retry["count"].toInt(0) < 0 || retry["count"].toInt(0) > 1)
    throw Error(ExitPackage, "package", "retry.count must be 0 or 1");
  if (retry.contains("reasons")) {
    if (!retry["reasons"].isArray())
      throw Error(ExitPackage, "package", "retry.reasons must be an array");
    for (const auto &value : retry["reasons"].toArray())
      if (!value.isString() || value.toString().isEmpty())
        throw Error(ExitPackage, "package", "retry.reasons entries must be strings");
  }
  if (package.manifest.contains("skip") && !package.manifest["skip"].isBool())
    throw Error(ExitPackage, "package", "manifest.json/skip must be boolean");
  if (package.manifest.contains("inputs") && !package.manifest["inputs"].isArray())
    throw Error(ExitPackage, "package", "manifest.json/inputs must be an array");
  if (compileVisual && !package.flowFile.isEmpty()) {
    package.flow =
        FlowCompiler::compile(readObject(package.resolve(package.flowFile)), package.config,
                              gameApiDescriptors(), package.root, package.flowFile);
    for (const auto &dependency : package.flow.dependencies) package.resolve(dependency);
    auto required = package.manifest.value("requiredCapabilities").toArray();
    for (const auto &capability : package.flow.capabilities)
      if (!required.contains(capability)) required.append(capability);
    package.manifest["requiredCapabilities"] = required;
  }
  return package;
}

void CasePackage::applyProfile(const QString &name) {
  if (name.isEmpty()) throw Error(ExitPackage, "package", "Profile name must be nonempty");
  const auto profiles = config.value("profiles").toObject();
  if (!profiles.value(name).isObject())
    throw Error(ExitPackage, "package", "Select an existing case.profile: " + name);
  const auto selected = profiles.value(name).toObject();
  auto guards = manifest.value("guards").toObject();
  for (const auto &key : {"w", "h"}) {
    const auto value = selected.value(key);
    if (!value.isDouble() || value.toInt() <= 0 || value.toDouble() != value.toInt())
      throw Error(ExitPackage, "package", "Profile requires integer w/h");
    guards[key] = value;
  }
  if (!selected.value("dpiScale").isDouble() || selected.value("dpiScale").toDouble() <= 0 ||
      !selected.value("uiScale").isDouble() || selected.value("uiScale").toDouble() <= 0)
    throw Error(ExitPackage, "package", "Profile requires positive dpiScale/uiScale");
  guards["dpiScale"] = selected.value("dpiScale");
  manifest["guards"] = guards;
  config["calibration"] = QJsonObject{{"width", guards["w"]}, {"height", guards["h"]}};
  for (const auto &key : {"rois", "templates", "detector"})
    if (selected.contains(key)) {
      if (!selected.value(key).isObject())
        throw Error(ExitPackage, "package", "Invalid profile section");
      config[key] = selected.value(key);
    }
  config["profile"] = name;
  profile = name;
  if (!flowFile.isEmpty() && !flow.source.isEmpty())
    flow = FlowCompiler::compile(readObject(resolve(flowFile)), config, gameApiDescriptors(), root,
                                 flowFile);
}

void CasePackage::applyParameters(const QJsonObject &values) {
  auto parameters = config.value("params").toObject();
  for (auto it = values.begin(); it != values.end(); ++it) parameters[it.key()] = it.value();
  auto candidate = config;
  candidate["params"] = parameters;
  if (!flowFile.isEmpty())
    flow = FlowCompiler::compile(readObject(resolve(flowFile)), candidate, gameApiDescriptors(),
                                 root, flowFile);
  config = candidate;
}

QStringList CasePackage::discover(const QString &directory) {
  if (QFileInfo(QDir(directory).filePath("manifest.json")).isFile())
    return {QFileInfo(directory).absoluteFilePath()};
  const QDir dir(directory);
  if (!dir.exists()) throw Error(ExitPackage, "package", "Suite directory does not exist");
  QStringList cases;
  for (const auto &entry : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
    if (entry.fileName().endsWith(".gcase", Qt::CaseInsensitive)) cases << entry.absoluteFilePath();
  if (cases.isEmpty()) throw Error(ExitPackage, "package", "No .gcase directories found");
  return cases;
}
}  // namespace GameTest

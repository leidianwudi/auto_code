/**
 * @file api_contract.cpp
 * @brief 生成能力描述与参数约束，供 runner 预检和可视化表单共享。
 */
#include "api_contract.h"

#include <QMap>

#include "game_api.h"
#include "game_automation/runner/game_types.h"

namespace GameTest {
/// @brief 根据来源与构建能力生成可执行动作集合，不把界面可见动作等同于设备支持。
QStringList backendCapabilities(const QJsonObject &source) {
  const QString type = source["type"].toString();
  QStringList caps;
  if (type != "none") caps << "capture";
#ifdef GAME_WITH_VISION
  caps << "template" << "detect";
#endif
  if (type == "adb")
    caps << "key.tap" << "mouse.tap" << "touch.swipe" << "touch.longPress" << "text.ascii"
         << "app.launch";
  if (type == "window")
    caps << "key.tap" << "key.hold" << "mouse.tap" << "mouse.hold" << "mouse.relative";
  if (type == "vm") {
    const auto vm = source["vm"].toObject();
    if (!vm["inputCommand"].toArray().isEmpty())
      caps << "key.tap" << "key.hold" << "mouse.tap" << "mouse.hold" << "mouse.relative";
    else if (vm["provider"] == "virtualbox")
      caps << "key.tap" << "key.hold";
  }
  return caps;
}

/// @brief 在执行前核对包声明的能力；缺失能力明确记为包错误，不进入设备输入。
void preflightCapabilities(const CasePackage &package, bool imageOverride) {
  const auto required = package.manifest["requiredCapabilities"];
  if (!required.isUndefined() && !required.isArray())
    throw Error(ExitPackage, "package", "requiredCapabilities must be an array");
  const auto caps = backendCapabilities(imageOverride ? QJsonObject{{"type", "image"}}
                                                      : package.config["source"].toObject());
  for (const auto &value : required.toArray())
    if (!value.isString() || !caps.contains(value.toString()))
      throw Error(ExitPackage, "capability",
                  "Backend lacks required capability: " + value.toString());
}

/// @brief 参数类型、范围和默认值集中定义，编译器与界面从同一契约读取。
QJsonArray gameApiDescriptors() {
  const auto parameter = [](const QString &name, const QString &type, bool required) {
    return QJsonObject{{"name", name}, {"type", type}, {"required", required}};
  };
  const auto integer = [](const QString &name, bool required, int low, int high,
                          const QJsonValue &fallback = {}) {
    QJsonObject value{
        {"name", name}, {"type", "integer"}, {"required", required}, {"min", low}, {"max", high}};
    if (!fallback.isUndefined()) value["default"] = fallback;
    return value;
  };
  const auto number = [](const QString &name, bool required, double low, double high) {
    return QJsonObject{
        {"name", name}, {"type", "number"}, {"required", required}, {"min", low}, {"max", high}};
  };
  const auto enumeration = [](const QString &name, bool required, const QStringList &values,
                              const QString &fallback = {}) {
    QJsonObject value{{"name", name},
                      {"type", "enum"},
                      {"required", required},
                      {"values", QJsonArray::fromStringList(values)}};
    if (!fallback.isEmpty()) value["default"] = fallback;
    return value;
  };
  const auto returns = [](const QString &type, const QJsonObject &fields = {}) {
    QJsonObject value{{"type", type}};
    if (!fields.isEmpty()) value["fields"] = fields;
    return value;
  };
  const QMap<QString, QJsonArray> parameters{
      {"flowStep", QJsonArray{parameter("id", "string", true), parameter("name", "string", false),
                              parameter("variables", "object", false),
                              enumeration("state", true, {"started", "finished"})}},
      {"step",
       QJsonArray{parameter("name", "string", true), enumeration("state", true, {"begin", "end"})}},
      {"echo", QJsonArray{}},
      {"findTemplate",
       QJsonArray{parameter("name", "string", true), parameter("roi", "string", false),
                  number("threshold", false, 0, 1), number("scale", false, 0.1, 4),
                  QJsonObject{{"name", "scales"}, {"type", "number[]"}, {"required", false}}}},
      {"findAll", QJsonArray{parameter("name", "string", true), parameter("roi", "string", false),
                             number("threshold", false, 0, 1), number("scale", false, 0.1, 4),
                             integer("maxCount", false, 1, 50)}},
      {"detect",
       QJsonArray{parameter("roi", "string", false),
                  QJsonObject{{"name", "classes"}, {"type", "string[]"}, {"required", false}},
                  number("conf", false, 0, 1), number("iou", false, 0, 1),
                  integer("maxCount", false, 1, 50), integer("maxAgeMs", false, 0, 3600000, 250)}},
      {"detectCached",
       QJsonArray{parameter("roi", "string", false),
                  QJsonObject{{"name", "classes"}, {"type", "string[]"}, {"required", false}},
                  number("conf", false, 0, 1), number("iou", false, 0, 1),
                  integer("maxCount", false, 1, 50), integer("maxAgeMs", false, 0, 3600000, 250)}},
      {"waitFor",
       QJsonArray{
           parameter("name", "string", true), integer("timeoutMs", true, 1, 3600000),
           parameter("roi", "string", false), number("threshold", false, 0, 1),
           number("scale", false, 0.1, 4),
           QJsonObject{{"name", "scales"}, {"type", "number[]"}, {"required", false}},
           integer("intervalMs", false, 1, 60000, 50), integer("stableFrames", false, 1, 1000, 1),
           integer("stableNewFrames", false, 0, 1000, 0), integer("stableMs", false, 0, 3600000, 0),
           QJsonObject{{"name", "requireNewFrame"},
                       {"type", "boolean"},
                       {"required", false},
                       {"default", false}},
           enumeration("state", false, {"present", "absent"}, "present")}},
      {"waitForDetection",
       QJsonArray{integer("timeoutMs", true, 1, 3600000),
                  QJsonObject{{"name", "classes"}, {"type", "string[]"}, {"required", false}},
                  parameter("roi", "string", false), number("conf", false, 0, 1),
                  number("iou", false, 0, 1), integer("maxCount", false, 1, 50),
                  integer("minCount", false, 1, 50, 1), integer("intervalMs", false, 1, 60000, 50),
                  integer("stableFrames", false, 1, 1000, 1),
                  integer("stableNewFrames", false, 0, 1000, 0),
                  integer("stableMs", false, 0, 3600000, 0),
                  QJsonObject{{"name", "requireNewFrame"},
                              {"type", "boolean"},
                              {"required", false},
                              {"default", false}},
                  enumeration("state", false, {"present", "absent", "countAtLeast", "countBelow"},
                              "present")}},
      {"key", QJsonArray{parameter("code", "string", true), integer("holdMs", false, 0, 10000)}},
      {"swipe", QJsonArray{integer("x1", true, 0, 32768), integer("y1", true, 0, 32768),
                           integer("x2", true, 0, 32768), integer("y2", true, 0, 32768),
                           integer("durationMs", false, 100, 2000, 300)}},
      {"longPress", QJsonArray{integer("x", true, 0, 32768), integer("y", true, 0, 32768),
                               integer("durationMs", false, 100, 2000, 800)}},
      {"text", QJsonArray{parameter("text", "string", true)}},
      {"launchApp", QJsonArray{parameter("package", "string", true)}},
      {"keyDown", QJsonArray{parameter("code", "string", true)}},
      {"keyUp", QJsonArray{parameter("code", "string", true)}},
      {"click", QJsonArray{integer("x", true, 0, 32768), integer("y", true, 0, 32768),
                           enumeration("button", false, {"left", "right", "middle"}, "left"),
                           integer("holdMs", false, 0, 10000)}},
      {"clickOn", QJsonArray{parameter("name", "string", true), parameter("roi", "string", false),
                             number("threshold", false, 0, 1),
                             enumeration("button", false, {"left", "right", "middle"}, "left"),
                             integer("holdMs", false, 0, 10000)}},
      {"mouseMoveRel",
       QJsonArray{integer("dx", true, -32768, 32768), integer("dy", true, -32768, 32768)}},
      {"sleep", QJsonArray{integer("ms", true, 0, 3600000)}},
      {"windowInfo", QJsonArray{}},
      {"log", QJsonArray{parameter("text", "string", true)}},
      {"saveEvidence", QJsonArray{parameter("tag", "string", false)}},
      {"assert",
       QJsonArray{QJsonObject{{"name", "condition"}, {"type", "boolean"}, {"required", true}},
                  parameter("message", "string", false)}},
      {"assertFound",
       QJsonArray{parameter("name", "string", true), parameter("roi", "string", false),
                  number("threshold", false, 0, 1), number("scale", false, 0.1, 4),
                  QJsonObject{{"name", "scales"}, {"type", "number[]"}, {"required", false}}}}};
  const QMap<QString, QJsonObject> returnValues{
      {"metrics", returns("object", {{"workingSetBytes", "number"},
                                     {"privateBytes", "number"},
                                     {"handles", "number"},
                                     {"gpus", "array"}})},
      {"echo", returns("object")},
      {"now", returns("object", {{"ms", "number"}})},
      {"params", returns("object")},
      {"flowStep", returns("object", {{"ok", "boolean"}})},
      {"step", returns("object", {{"ok", "boolean"}, {"costMs", "number"}})},
      {"capture", returns("object", {{"frameId", "number"},
                                     {"w", "number"},
                                     {"h", "number"},
                                     {"sampledAt", "number"},
                                     {"contentChangedAt", "number"},
                                     {"updated", "boolean"},
                                     {"source", "string"}})},
      {"findTemplate", returns("object", {{"found", "boolean"},
                                          {"frameId", "number"},
                                          {"conf", "number"},
                                          {"x", "number"},
                                          {"y", "number"},
                                          {"w", "number"},
                                          {"h", "number"}})},
      {"findAll",
       returns("object", {{"found", "boolean"}, {"items", "array"}, {"frameId", "number"}})},
      {"detect",
       returns("object",
               {{"items", "array"}, {"frameId", "number"}, {"modelMetadataHash", "string"}})},
      {"detectCached",
       returns("object", {{"items", "array"}, {"frameId", "number"}, {"cached", "boolean"}})},
      {"waitFor", returns("object", {{"matched", "boolean"},
                                     {"timedOut", "boolean"},
                                     {"observedCount", "number"},
                                     {"stableFrames", "number"},
                                     {"stableNewFrames", "number"},
                                     {"stableDurationMs", "number"},
                                     {"frameId", "number"},
                                     {"elapsedMs", "number"},
                                     {"termination", "string"}})},
      {"waitForDetection", returns("object", {{"matched", "boolean"},
                                              {"timedOut", "boolean"},
                                              {"observedCount", "number"},
                                              {"stableFrames", "number"},
                                              {"stableNewFrames", "number"},
                                              {"stableDurationMs", "number"},
                                              {"frameId", "number"},
                                              {"elapsedMs", "number"},
                                              {"termination", "string"},
                                              {"items", "array"}})},
      {"windowInfo", returns("object", {{"x", "number"},
                                        {"y", "number"},
                                        {"w", "number"},
                                        {"h", "number"},
                                        {"dpiScale", "number"}})},
      {"click", returns("object", {{"ok", "boolean"}})},
      {"clickOn", returns("object", {{"ok", "boolean"}, {"x", "number"}, {"y", "number"}})},
      {"key", returns("object", {{"ok", "boolean"}})},
      {"swipe", returns("object", {{"ok", "boolean"}})},
      {"longPress", returns("object", {{"ok", "boolean"}})},
      {"text", returns("object", {{"ok", "boolean"}})},
      {"launchApp", returns("object", {{"ok", "boolean"}})},
      {"keyDown", returns("object", {{"ok", "boolean"}})},
      {"keyUp", returns("object", {{"ok", "boolean"}})},
      {"mouseMoveRel", returns("object", {{"ok", "boolean"}})},
      {"sleep", returns("object", {{"ok", "boolean"}})},
      {"log", returns("object", {{"ok", "boolean"}})},
      {"saveEvidence", returns("object", {{"path", "string"}})},
      {"assert", returns("object", {{"ok", "boolean"}})},
      {"assertFound", returns("object", {{"found", "boolean"}, {"items", "array"}})}};
  const QMap<QString, QStringList> capabilities{{"swipe", {"touch.swipe"}},
                                                {"longPress", {"touch.longPress"}},
                                                {"text", {"text.ascii"}},
                                                {"launchApp", {"app.launch"}},
                                                {"capture", {"capture"}},
                                                {"findTemplate", {"template"}},
                                                {"findAll", {"template"}},
                                                {"detect", {"detect"}},
                                                {"detectCached", {"detect"}},
                                                {"waitFor", {"template"}},
                                                {"waitForDetection", {"detect"}},
                                                {"key", {"key.tap"}},
                                                {"keyDown", {"key.hold"}},
                                                {"keyUp", {"key.hold"}},
                                                {"click", {"mouse.tap"}},
                                                {"clickOn", {"mouse.tap"}},
                                                {"mouseMoveRel", {"mouse.relative"}}};
  QJsonArray result;
  for (const auto &name : gameFunctions()) {
    QJsonArray fields;
    for (const auto &value : parameters.value(name)) fields.append(value);
    result.append(QJsonObject{
        {"name", name},
        {"parameters", fields},
        {"returns", returnValues.value(name, returns("object"))},
        {"capabilities", QJsonArray::fromStringList(capabilities.value(name))},
        {"variadic", name == "echo"},
        {"completion",
         "synchronous; waits are cancellable; input completes when backend command returns"}});
  }
  return result;
}
}  // namespace GameTest

#include "flow_compiler.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <functional>

#include "game_automation/common/json_io.h"
#include "game_automation/runner/game_types.h"

namespace GameTest {
namespace {
QString literal(const QJsonValue &value) {
  const auto bytes = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
  return QString::fromUtf8(bytes.mid(1, bytes.size() - 2));
}
void fail(const QString &message, const QString &code = "flow") {
  throw Error(ExitPackage, code, message);
}
bool identifier(const QString &value) {
  return QRegularExpression("^[A-Za-z][A-Za-z0-9_]{0,63}$").match(value).hasMatch();
}
void fields(const QJsonObject &object, const QSet<QString> &allowed, const QString &location) {
  for (auto it = object.begin(); it != object.end(); ++it)
    if (!allowed.contains(it.key())) fail(location + "/" + it.key() + ": unknown field");
}
int integer(const QJsonObject &object, const QString &key, int fallback, int low, int high) {
  if (!object.contains(key)) return fallback;
  const auto value = object[key];
  if (!value.isDouble() || value.toDouble() != value.toInt(-1) || value.toInt() < low ||
      value.toInt() > high)
    fail("Invalid flow integer: " + key);
  return value.toInt();
}
void validateTree(const QJsonArray &steps, QSet<QString> &ids, int depth) {
  if (depth > 12) fail("Flow nesting exceeds 12");
  QSet<QString> types{"capture", "log"};
  for (const auto &action : FlowCompiler::actions())
    types.insert(action.toObject()["type"].toString());
  for (const auto &value : steps) {
    if (!value.isObject()) fail("Flow step requires an object");
    const auto step = value.toObject();
    fields(step,
           {"id", "type", "name", "enabled", "args", "target", "timeoutMs", "state", "children",
            "elseSteps", "condition", "count", "saveAs", "retry", "recording"},
           "step");
    const QString id = step["id"].toString(), type = step["type"].toString();
    if (!QRegularExpression("^[A-Za-z0-9_-]{1,96}$").match(id).hasMatch() || ids.contains(id))
      fail("Missing or duplicate step id: " + id);
    ids.insert(id);
    if (ids.size() > 1000 || !types.contains(type))
      fail("Unknown action or flow exceeds 1000 steps: " + type);
    if (step.contains("enabled") && !step["enabled"].isBool()) fail("Step enabled must be boolean");
    if (step.contains("args") && !step["args"].isObject()) fail("Step args must be object");
    for (const auto &key : {"children", "elseSteps"}) {
      if (!step.contains(key)) continue;
      if (!step[key].isArray()) fail("Step children require arrays");
      if ((QString(key) == "elseSteps" && type != "if") ||
          (QString(key) == "children" && type != "if" && type != "repeat" && type != "until"))
        fail("This action cannot contain child steps: " + type);
      validateTree(step[key].toArray(), ids, depth + 1);
    }
  }
}
class Builder {
public:
  QJsonObject config, variables;
  QMap<QString, QJsonObject> overrides;
  FlowCompilation output;
  QStringList lines, imports;
  QSet<QString> ids, imported;
  QMap<QString, QJsonObject> api;
  QString root, scope = "flowVars", flowFile = "flow.json";
  QSet<QString> activeFiles;
  int serial = 0;
  void line(const QString &text) { lines << text; }
  void capability(const QString &value) {
    if (!output.capabilities.contains(value)) output.capabilities << value;
  }
  QString variable(const QString &path) {
    if (path == "*") return scope;
    const auto parts = path.split('.');
    if (!variables.contains(parts.first()))
      fail("Unknown flow variable: " + path, "flow.variable_missing");
    for (const auto &part : parts)
      if (!identifier(part)) fail("Invalid variable reference: " + path);
    return scope + '.' + path;
  }
  QString value(const QJsonValue &input) {
    if (input.isObject() && input.toObject().contains("var")) {
      const auto reference = input.toObject();
      fields(reference, {"var"}, "variable");
      return variable(reference["var"].toString());
    }
    return literal(input);
  }
  QString arguments(const QJsonObject &args) {
    QStringList result;
    for (auto it = args.begin(); it != args.end(); ++it)
      result << literal(it.key()) + ":" + value(it.value());
    return "{" + result.join(',') + "}";
  }
  QString target(const QJsonObject &step) {
    const QString name = step["target"].toString();
    if (!config["templates"].toObject().contains(name))
      fail("Unknown target image: " + name, "flow.target_missing");
    capability("template");
    return name;
  }
  void call(const QString &name, const QJsonObject &args = {}, const QString &destination = {}) {
    if (!api.isEmpty()) {
      if (!api.contains(name))
        fail("Runner does not support flow action: " + name, "flow.unsupported_action");
      QSet<QString> known;
      for (const auto &entry : api[name]["parameters"].toArray()) {
        const auto parameter = entry.toObject();
        const QString key = parameter["name"].toString();
        known.insert(key);
        if (!args.contains(key)) {
          if (parameter["required"].toBool()) fail(name + ": missing parameter " + key);
          continue;
        }
        const auto value = args[key];
        if (value.isObject() && value.toObject().contains("var")) continue;
        const QString type = parameter["type"].toString();
        bool valid =
            type == "string"
                ? value.isString()
                : (type == "object"
                       ? value.isObject()
                       : (type == "boolean"
                              ? value.isBool()
                              : (type == "integer" || type == "number" ? value.isDouble() : true)));
        if (type == "integer" && value.toDouble() != value.toInt(-1)) valid = false;
        if (value.isDouble() &&
            ((parameter.contains("min") && value.toDouble() < parameter["min"].toDouble()) ||
             (parameter.contains("max") && value.toDouble() > parameter["max"].toDouble())))
          valid = false;
        if (type == "enum" && !parameter["values"].toArray().contains(value)) valid = false;
        if (type == "string[]") {
          valid = value.isArray();
          for (const auto &item : value.toArray())
            if (!item.isString()) valid = false;
        }
        if (!valid) fail(name + ": invalid parameter " + key);
      }
      for (auto it = args.begin(); it != args.end(); ++it)
        if (!known.contains(it.key())) fail(name + ": unknown parameter " + it.key());
    }
    line((destination.isEmpty() ? QString() : destination + "=") + "call(\"game\"," +
         literal(name) + "," + arguments(args) + ");");
  }
  QString condition(const QJsonObject &test) {
    fields(test, {"variable", "op", "value", "target", "state"}, "condition");
    if (test.contains("target")) {
      const QString name = target(test);
      const QString state = test.value("state").toString("present");
      if (state != "present" && state != "absent") fail("Invalid condition state");
      call("capture");
      const QString temporary = "flowCondition" + QString::number(++serial);
      line("let " + temporary + "=call(\"game\",\"findTemplate\",{name:" + literal(name) + "});");
      return (state == "absent" ? "!" : "") + temporary + ".found";
    }
    const QString left = variable(test["variable"].toString());
    const QMap<QString, QString> operators{{"eq", "=="}, {"ne", "!="}, {"gt", ">"},
                                           {"ge", ">="}, {"lt", "<"},  {"le", "<="}};
    const QString op = test.value("op").toString("eq");
    if (!operators.contains(op)) fail("Invalid flow comparison");
    if (!test.contains("value")) fail("Comparison requires value");
    return left + operators[op] + value(test["value"]);
  }
  void steps(const QJsonArray &array, int depth, const QString &namespaceKey = {}) {
    if (depth > 12) fail("Flow nesting exceeds 12");
    for (const auto &item : array) {
      if (!item.isObject()) fail("Flow step requires an object");
      const auto step = item.toObject();
      fields(step,
             {"id", "type", "name", "enabled", "args", "target", "timeoutMs", "state", "children",
              "elseSteps", "condition", "count", "saveAs", "retry", "recording"},
             "step");
      const QString originalId = step["id"].toString(), type = step["type"].toString();
      const QString id =
          namespaceKey.isEmpty()
              ? originalId
              : "sf_" + QString::fromLatin1(
                            QCryptographicHash::hash((namespaceKey + ':' + originalId).toUtf8(),
                                                     QCryptographicHash::Sha256)
                                .toHex()
                                .left(24));
      if (!QRegularExpression("^[A-Za-z0-9_-]{1,96}$").match(id).hasMatch() || ids.contains(id))
        fail("Missing or duplicate step id: " + id);
      ids.insert(id);
      if (ids.size() > 1000) fail("Flow exceeds 1000 steps");
      if (step.contains("enabled") && !step["enabled"].isBool())
        fail("Step enabled must be boolean");
      if (step.contains("args") && !step["args"].isObject()) fail("Step args must be object");
      for (const auto &key : {"children", "elseSteps"})
        if (step.contains(key) && !step[key].isArray()) fail("Step children require arrays");
      const int start = lines.size() + 1;
      const bool enabled = step.value("enabled").toBool(true);
      if (!enabled) {
        line("// disabled: " + id);
        continue;
      }
      if (step.contains("recording")) {
        if (!step["recording"].isObject()) fail("Recording metadata requires object");
        const auto recording = step["recording"].toObject();
        fields(recording, {"image", "recordedAt", "delayMs"}, "recording");
        const QString relative = recording["image"].toString();
        const QString file = QFileInfo(QDir(root).filePath(relative)).canonicalFilePath();
        if (relative.isEmpty() || QDir::isAbsolutePath(relative) ||
            relative.split('/').contains("..") ||
            !file.startsWith(QFileInfo(root).canonicalFilePath() + '/', Qt::CaseInsensitive))
          fail("Recording image must be inside package");
        if (!output.dependencies.contains(relative)) output.dependencies << relative;
      }
      call("flowStep", {{"id", id},
                        {"name", step.value("name").toString(type)},
                        {"state", "started"},
                        {"variables", QJsonObject{{"var", "*"}}}});
      const QString destination = step["saveAs"].toString();
      if (!destination.isEmpty() && (!identifier(destination) || !variables.contains(destination)))
        fail("Declare output variable first: " + destination);
      const auto args = step["args"].toObject();
      const QString outputVar = destination.isEmpty() ? QString() : variable(destination);
      const int retries = integer(step, "retry", 0, 0, 1);
      if (retries && !FlowCompiler::canRetry(type))
        fail("This action cannot be retried safely: " + type);
      if (type == "if") {
        line("if(" + condition(step["condition"].toObject()) + "){");
        steps(step["children"].toArray(), depth + 1, namespaceKey);
        line("}else{");
        steps(step["elseSteps"].toArray(), depth + 1, namespaceKey);
        line("}");
      } else if (type == "repeat" || type == "until") {
        const int count = integer(step, "count", 1, 1, 1000);
        const QString index = "flowIndex" + QString::number(++serial);
        const QString done = "flowDone" + QString::number(serial);
        if (type == "until") line("let " + done + "=false;");
        line("for(let " + index + "=0;" + index + "<" + QString::number(count) + ";" + index +
             "++){");
        if (type == "until")
          line("if(" + condition(step["condition"].toObject()) + "){" + done + "=true;break;}");
        steps(step["children"].toArray(), depth + 1, namespaceKey);
        if (type == "until")
          line("if(" + condition(step["condition"].toObject()) + "){" + done + "=true;break;}");
        line("}");
        if (type == "until")
          line("call(\"game\",\"assert\",{condition:" + done + ",message:\"循环达到次数上限\"});");
      } else if (type == "setVariable") {
        const QString name = args["name"].toString();
        if (!identifier(name) || !variables.contains(name) || !args.contains("value"))
          fail("Invalid setVariable");
        line(variable(name) + "=" + value(args["value"]) + ";");
      } else if (type == "assertVariable") {
        line("call(\"game\",\"assert\",{condition:" + condition(step["condition"].toObject()) +
             ",message:" + literal(step.value("name").toString("变量断言失败")) + "});");
      } else if (type == "waitTemplate" || type == "assertTemplate") {
        const QString name = target(step);
        const QString state = step.value("state").toString("present");
        if (state != "present" && state != "absent") fail("Wait state must be present or absent");
        const QString temporary = "flowWait" + QString::number(++serial);
        line("let " + temporary + "=call(\"game\",\"waitFor\",{name:" + literal(name) +
             ",state:" + literal(state) +
             ",timeoutMs:" + QString::number(integer(step, "timeoutMs", 5000, 1, 60000)) + "});");
        line("call(\"game\",\"assert\",{condition:" + temporary +
             ".matched,message:" + literal("等待/验证失败：" + name) + "});");
        if (!outputVar.isEmpty()) line(outputVar + "=" + temporary + ";");
      } else if (type == "tapTarget") {
        const QString name = target(step);
        capability("mouse.tap");
        call("capture");
        call("clickOn", {{"name", name}}, outputVar);
      } else if (type == "subflow") {
        fields(args, {"file", "inputs"}, "subflow args");
        if (args.contains("inputs") && !args["inputs"].isObject())
          fail("Subflow inputs must be an object");
        const QString relative = args["file"].toString();
        const QString canonicalRoot = QFileInfo(root).canonicalFilePath();
        const QString file = QFileInfo(QDir(root).filePath(relative)).canonicalFilePath();
        if (canonicalRoot.isEmpty() || relative.isEmpty() || QDir::isAbsolutePath(relative) ||
            relative.split('/').contains("..") ||
            !file.startsWith(canonicalRoot + '/', Qt::CaseInsensitive))
          fail("Subflow requires a file inside the game package");
        if (activeFiles.contains(file)) fail("Recursive subflow: " + relative, "flow.recursive");
        QJsonObject child;
        QString error;
        if (overrides.contains(file))
          child = overrides.value(file);
        else if (!readJsonObject(file, 4 * 1024 * 1024, &child, &error))
          fail(error);
        fields(child, {"schemaVersion", "id", "variables", "steps"}, "subflow");
        if (!child["schemaVersion"].isDouble() || child["schemaVersion"].toDouble() != 1 ||
            !identifier(child["id"].toString()) || !child["steps"].isArray() ||
            (child.contains("variables") && !child["variables"].isObject()))
          fail("Invalid subflow document");
        QSet<QString> childIds;
        validateTree(child["steps"].toArray(), childIds, depth + 1);
        const auto childVariables = child["variables"].toObject();
        for (auto it = childVariables.begin(); it != childVariables.end(); ++it)
          if (!identifier(it.key())) fail("Invalid subflow variable: " + it.key());
        const QString childScope = "flowScope" + QString::number(++serial);
        line("let " + childScope + "=" + literal(childVariables) + ";");
        const auto inputs = args["inputs"].toObject();
        for (auto it = inputs.begin(); it != inputs.end(); ++it) {
          if (!childVariables.contains(it.key())) fail("Unknown subflow input: " + it.key());
          if (!it.value().isObject() && it.value().type() != childVariables[it.key()].type())
            fail("Subflow input type mismatch: " + it.key());
          line(childScope + '.' + it.key() + "=" + value(it.value()) + ";");
        }
        const QString parentScope = scope, parentFile = flowFile;
        const auto parentVariables = variables;
        scope = childScope;
        variables = childVariables;
        flowFile = relative;
        activeFiles.insert(file);
        if (!output.dependencies.contains(relative)) output.dependencies << relative;
        steps(child["steps"].toArray(), depth + 1, id);
        activeFiles.remove(file);
        scope = parentScope;
        variables = parentVariables;
        flowFile = parentFile;
        if (!outputVar.isEmpty()) line(outputVar + "=" + childScope + ";");
      } else if (type == "script") {
        const QString file = args["file"].toString(), function = args["function"].toString();
        if (!identifier(function) || file.isEmpty() || file.startsWith('/') || file.contains(':') ||
            file.split('/').contains("..") || !file.endsWith(".ac"))
          fail("Script requires package-relative .ac file and exported function");
        const QString import = "import {" + function + "} from " + literal("./" + file) + ";";
        if (!imports.contains(import)) {
          if (imported.contains(function)) fail("Imported function names conflict: " + function);
          imported.insert(function);
          imports << import;
          output.dependencies << file;
        }
        line((outputVar.isEmpty() ? QString() : outputVar + "=") + function + '(' + scope + ");");
      } else {
        const QMap<QString, QString> capabilities{
            {"click", "mouse.tap"},           {"key", "key.tap"},     {"swipe", "touch.swipe"},
            {"longPress", "touch.longPress"}, {"text", "text.ascii"}, {"launchApp", "app.launch"},
            {"waitForDetection", "detect"}};
        const QSet<QString> direct{
            "capture",   "click", "key", "swipe",        "longPress",       "text",
            "launchApp", "sleep", "log", "saveEvidence", "waitForDetection"};
        if (!direct.contains(type)) fail("Unknown flow action: " + type);
        if (capabilities.contains(type)) capability(capabilities[type]);
        if (type == "click" || type == "key" || type == "swipe" || type == "longPress" ||
            type == "text")
          call("capture");
        if (type == "waitForDetection") {
          const QString temporary = "flowDetection" + QString::number(++serial);
          line("let " + temporary + "=null;");
          call(type, args, temporary);
          line("call(\"game\",\"assert\",{condition:" + temporary +
               ".matched,message:\"检测等待超时\"});");
          if (!outputVar.isEmpty()) line(outputVar + "=" + temporary + ";");
        } else
          call(type, args, outputVar);
      }
      call("flowStep", {{"id", id}, {"state", "finished"}});
      output.sourceMap.append(QJsonObject{{"stepId", id},
                                          {"sourceStepId", originalId},
                                          {"flow", flowFile},
                                          {"startLine", start},
                                          {"endLine", lines.size()}});
    }
  }
};
}  // namespace
void FlowCompiler::validateEditable(const QJsonObject &document) {
  fields(document, {"schemaVersion", "id", "steps", "variables"}, "flow");
  if (document["schemaVersion"].toInt() != 1 || document["schemaVersion"].toDouble() != 1 ||
      !identifier(document["id"].toString()) || !document["steps"].isArray())
    fail("Flow requires schemaVersion=1, id and steps");
  if (document.contains("variables") && !document["variables"].isObject())
    fail("Flow variables must be object");
  QSet<QString> ids;
  validateTree(document["steps"].toArray(), ids, 0);
}

bool FlowCompiler::canRetry(const QString &) { return false; }

FlowCompilation FlowCompiler::compile(const QJsonObject &document, const QJsonObject &config,
                                      const QJsonArray &api, const QString &packageRoot,
                                      const QString &entryFlow,
                                      const QMap<QString, QJsonObject> &overrides) {
  validateEditable(document);
  Builder builder;
  builder.config = config;
  builder.overrides = overrides;
  builder.root = packageRoot;
  builder.flowFile = entryFlow;
  if (!packageRoot.isEmpty())
    builder.activeFiles.insert(
        QFileInfo(QDir(packageRoot).filePath(entryFlow)).canonicalFilePath());
  for (const auto &entry : api) builder.api[entry.toObject()["name"].toString()] = entry.toObject();
  builder.variables = document["variables"].toObject();
  const auto parameters = config["params"].toObject();
  for (auto it = builder.variables.begin(); it != builder.variables.end(); ++it) {
    if (!parameters.contains(it.key())) continue;
    const auto value = parameters[it.key()];
    if (!it.value().isNull() && it.value().type() != value.type())
      fail("Run parameter type mismatch: " + it.key(), "flow.parameter_type");
    it.value() = value;
  }
  for (auto it = builder.variables.begin(); it != builder.variables.end(); ++it)
    if (!identifier(it.key())) fail("Invalid variable name: " + it.key());
  builder.line("let flowVars=" + literal(builder.variables) + ";");
  builder.steps(document["steps"].toArray(), 0);
  const int offset = builder.imports.size();
  for (int index = 0; index < builder.output.sourceMap.size(); ++index) {
    auto map = builder.output.sourceMap[index].toObject();
    map["startLine"] = map["startLine"].toInt() + offset;
    map["endLine"] = map["endLine"].toInt() + offset;
    builder.output.sourceMap[index] = map;
  }
  builder.output.source = (builder.imports + builder.lines).join('\n') + '\n';
  return builder.output;
}
QString FlowCompiler::diagnosticMessage(const QString &code, const QString &raw) {
  const QMap<QString, QString> labels{
      {"flow.target_missing", QStringLiteral("目标图片不存在")},
      {"flow.variable_missing", QStringLiteral("流程变量尚未声明")},
      {"flow.parameter_type", QStringLiteral("运行参数类型与变量定义不一致")},
      {"flow.recursive", QStringLiteral("子流程存在循环引用")},
      {"flow.unsupported_action", QStringLiteral("当前 runner 不支持此动作")}};
  if (labels.contains(code))
    return labels.value(code) + QStringLiteral("：") + raw.section(':', 1).trimmed();
  return QStringLiteral("流程需要完善：") + raw;
}
QJsonArray FlowCompiler::diagnose(const QJsonObject &document, const QJsonObject &config,
                                  const QJsonArray &api, const QString &root,
                                  const QString &entryFlow) {
  QString completeError, completeCode;
  try {
    compile(document, config, api, root, entryFlow);
    return {};
  } catch (const Error &error) {
    completeError = error.message;
    completeCode = error.kind;
  }
  QJsonArray result;
  QElapsedTimer budget;
  budget.start();
  std::function<void(const QJsonArray &)> walk = [&](const QJsonArray &steps) {
    for (const auto &value : steps) {
      const auto step = value.toObject();
      if (!step.value("enabled").toBool(true)) continue;
      if (result.size() >= 100 || budget.elapsed() > 250) return;
      auto isolated = step;
      isolated.remove("children");
      isolated.remove("elseSteps");
      auto single = document;
      single["steps"] = QJsonArray{isolated};
      try {
        compile(single, config, api, root, entryFlow);
      } catch (const Error &error) {
        QString field = "args";
        if (error.message.contains("variable", Qt::CaseInsensitive))
          field = "variables";
        else if (error.message.contains("target", Qt::CaseInsensitive) ||
                 error.message.contains("image", Qt::CaseInsensitive))
          field = "target";
        else if (error.message.contains("retry", Qt::CaseInsensitive))
          field = "retry";
        result.append(QJsonObject{{"id", step["id"]},
                                  {"name", step.value("name").toString(step["type"].toString())},
                                  {"field", field},
                                  {"code", error.kind},
                                  {"rawMessage", error.message},
                                  {"message", diagnosticMessage(error.kind, error.message)}});
      }
      walk(step["children"].toArray());
      walk(step["elseSteps"].toArray());
    }
  };
  walk(document["steps"].toArray());
  if (result.size() >= 100 || budget.elapsed() > 250)
    result.append(QJsonObject{
        {"severity", QStringLiteral("提示")},
        {"field", "flow"},
        {"message", QStringLiteral("诊断列表达到预算上限，当前为部分结果；运行前仍会完整校验")}});
  // 单步骤合法但组合关系冲突（如重复 ID/导入名）仍保留完整校验结论。
  if (result.isEmpty())
    result.append(QJsonObject{{"code", completeCode},
                              {"rawMessage", completeError},
                              {"message", diagnosticMessage(completeCode, completeError)},
                              {"field", "flow"}});
  return result;
}
QJsonArray FlowCompiler::actions() {
  return QJsonArray{
      QJsonObject{{"type", "subflow"},
                  {"name", "调用可视化子流程"},
                  {"args", QJsonObject{{"file", "common.flow.json"}}}},
      QJsonObject{{"type", "launchApp"},
                  {"name", "启动游戏"},
                  {"args", QJsonObject{{"package", "com.example.game"}}}},
      QJsonObject{
          {"type", "waitTemplate"}, {"name", "等待图片出现"}, {"target", ""}, {"timeoutMs", 5000}},
      QJsonObject{{"type", "tapTarget"}, {"name", "点击目标图片"}, {"target", ""}},
      QJsonObject{{"type", "assertTemplate"},
                  {"name", "验证图片出现"},
                  {"target", ""},
                  {"timeoutMs", 5000}},
      QJsonObject{
          {"type", "click"}, {"name", "点击位置"}, {"args", QJsonObject{{"x", 0}, {"y", 0}}}},
      QJsonObject{
          {"type", "swipe"},
          {"name", "滑动"},
          {"args", QJsonObject{{"x1", 0}, {"y1", 0}, {"x2", 0}, {"y2", 0}, {"durationMs", 300}}}},
      QJsonObject{{"type", "longPress"},
                  {"name", "触屏长按"},
                  {"args", QJsonObject{{"x", 0}, {"y", 0}, {"durationMs", 800}}}},
      QJsonObject{
          {"type", "key"}, {"name", "Android 按键"}, {"args", QJsonObject{{"code", "BACK"}}}},
      QJsonObject{
          {"type", "text"}, {"name", "输入英文数字"}, {"args", QJsonObject{{"text", "hello"}}}},
      QJsonObject{{"type", "sleep"}, {"name", "固定等待"}, {"args", QJsonObject{{"ms", 500}}}},
      QJsonObject{{"type", "saveEvidence"},
                  {"name", "保存截图"},
                  {"args", QJsonObject{{"tag", "evidence"}}}},
      QJsonObject{{"type", "if"},
                  {"name", "如果 / 否则"},
                  {"condition", QJsonObject{{"variable", "count"}, {"op", "eq"}, {"value", 0}}},
                  {"children", QJsonArray{}},
                  {"elseSteps", QJsonArray{}}},
      QJsonObject{
          {"type", "repeat"}, {"name", "重复步骤"}, {"count", 2}, {"children", QJsonArray{}}},
      QJsonObject{{"type", "until"},
                  {"name", "直到条件成立"},
                  {"count", 10},
                  {"condition", QJsonObject{{"variable", "count"}, {"op", "ge"}, {"value", 1}}},
                  {"children", QJsonArray{}}},
      QJsonObject{{"type", "setVariable"},
                  {"name", "设置变量"},
                  {"args", QJsonObject{{"name", "count"}, {"value", 1}}}},
      QJsonObject{{"type", "assertVariable"},
                  {"name", "验证变量"},
                  {"condition", QJsonObject{{"variable", "count"}, {"op", "eq"}, {"value", 1}}}},
      QJsonObject{{"type", "waitForDetection"},
                  {"name", "等待检测目标"},
                  {"saveAs", "detection"},
                  {"args", QJsonObject{{"timeoutMs", 5000}}}},
      QJsonObject{{"type", "script"},
                  {"name", "调用高级脚本"},
                  {"args", QJsonObject{{"file", "helpers.ac"}, {"function", "runTask"}}}}};
}
}  // namespace GameTest

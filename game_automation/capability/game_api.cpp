#include "game_api.h"

#include <QHash>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <cmath>
#include <mutex>

#include "api_contract.h"
#include "game_automation/runner/flow_debugger.h"
#include "game_automation/runner/game_types.h"
#include "game_automation/runner/protocol_keys.h"
#include "game_context.h"
#include "src/engine/function/fun_args.h"
#include "src/engine/function/fun_mgr.h"
#include "util/command_runner.h"
#include "util/process_metrics.h"
#include "wait_predicate.h"

namespace GameTest {
using Value = accore::AcJsonValue;

namespace {
/// @brief 每个脚本线程绑定自己的 GameContext，注册表只保留无状态入口，嵌入式调用不串状态。
thread_local GameContext *g_context = nullptr;
}  // namespace

QStringList gameFunctions() {
  return {"metrics",      "echo",         "now",       "params",           "step",
          "capture",      "findTemplate", "findAll",   "detect",           "detectCached",
          "click",        "clickOn",      "key",       "keyDown",          "keyUp",
          "mouseMoveRel", "sleep",        "waitFor",   "waitForDetection", "windowInfo",
          "log",          "saveEvidence", "assert",    "assertFound",      "swipe",
          "longPress",    "text",         "launchApp", "flowStep"};
}

/// @brief 验证需要精确整数的输入，避免缺参被默认转换成屏幕原点。
static int integer(const QJsonObject &args, const QString &name, int low, int high, int fallback,
                   bool required = false) {
  if (!args.contains(name) && !required) return fallback;
  const auto value = args[name];
  const double number = value.toDouble(double(high) + 1);
  if (!value.isDouble() || !std::isfinite(number) || number < low || number > high ||
      number != std::floor(number))
    throw Error(ExitScript, "script", "Invalid integer argument: " + name);
  return int(number);
}

/// @brief 保存断言的粘性终态，脚本捕获异常后也不能擦掉失败记录。
static void assertCondition(GameContext &context, bool condition, const QString &message) {
  ++context.assertionTotal;
  if (condition) {
    ++context.assertionSucceeded;
    return;
  }
  ++context.assertionCount;
  ++context.assertionFailed;
  const auto site = FunMgr::callSite();
  context.latestAssertion = {
      {"kind", "assertion"},
      {"flowStepId", context.activeFlowStep},
      {"message", message},
      {"frameId", context.frame.id},
      {"file", site.file.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(site.file)},
      {"line", site.line > 0 ? QJsonValue(site.line) : QJsonValue(QJsonValue::Null)},
      {"phase", context.activePhase},
      {"steps", QJsonArray::fromStringList(context.steps.keys())},
      {"observation", context.latestObservation}};
  if (context.failure.isEmpty()) {
    context.failure = context.latestAssertion;
    if (!context.frame.bgra.isEmpty())
      context.failure["screenshot"] = context.evidence("assertion");
  }
  throw Error(ExitAssertion, "assertion", message);
}

/// @brief 分派一个已校验对象参数的调用，返回小型 JSON 观测结果。
QJsonObject executeGameAction(GameContext &context, const QString &name, QJsonObject args) {
  context.checkpoint();
  // 补全描述与运行时允许字段共用同一张表；拼写错误在触碰设备前失败。
  static const QHash<QString, QSet<QString>> allowed = [] {
    QHash<QString, QSet<QString>> map;
    for (const auto &value : gameApiDescriptors()) {
      const auto item = value.toObject();
      if (item["variadic"].toBool()) continue;
      QSet<QString> names;
      for (const auto &parameter : item["parameters"].toArray())
        names.insert(parameter.toObject()["name"].toString());
      map.insert(item["name"].toString(), names);
    }
    return map;
  }();
  const auto known = allowed.constFind(name);
  if (known != allowed.constEnd())
    for (auto it = args.begin(); it != args.end(); ++it)
      if (!known->contains(it.key()))
        throw Error(ExitScript, "script", name + ": unknown parameter " + it.key());
  if (name == "flowStep") {
    const QString id = args["id"].toString(), state = args["state"].toString();
    if (id.isEmpty() || id.size() > 96 || (state != "started" && state != "finished"))
      throw Error(ExitScript, "flow", "Invalid flow step event");
    const int position = context.flowStack.indexOf(id);
    if (state == "started") {
      if (position >= 0) context.flowStack = context.flowStack.mid(0, position);
      context.flowStack << id;
      context.activeFlowStep = id;
    }
    if (state == "started" && context.flowDebugger)
      context.flowDebugger->beforeStep(id, args["variables"].toObject());
    context.writer.event("flowStep", {{"stepId", id},
                                      {"state", state},
                                      {"name", args["name"]},
                                      {"invocation", ++context.flowSequence},
                                      {"path", QJsonArray::fromStringList(context.flowStack)}});
    if (state == "finished") {
      if (position >= 0) context.flowStack = context.flowStack.mid(0, position);
      context.activeFlowStep = context.flowStack.isEmpty() ? QString() : context.flowStack.last();
    }
    return {{"ok", true}};
  }
  if (name == "step") {
    const QString label = args["name"].toString();
    if (label.isEmpty() || label.size() > 128)
      throw Error(ExitScript, "script", "step.name must be 1..128 characters");
    if (args["state"] == "begin") {
      if ((!context.stepNames.contains(label) && context.stepNames.size() >= 32) ||
          context.steps.contains(label))
        throw Error(ExitScript, "script", "Step already running or step quota exceeded");
      context.stepNames.insert(label);
      context.steps[label] = context.timer.nsecsElapsed();
      return {{"ok", true}};
    }
    if (args["state"] != "end" || !context.steps.contains(label))
      throw Error(ExitScript, "script", "step.end has no matching begin");
    const double duration = (context.timer.nsecsElapsed() - context.steps.take(label)) / 1e6;
    context.recordTiming("step:" + label, duration);
    context.writer.event("step", {{"name", label}, {"costMs", duration}});
    return {{"costMs", duration}};
  }
  if (name == "metrics") return processMetrics();
  if (name == "echo") return args;
  if (name == "now") return {{"ms", context.timer.elapsed()}};
  if (name == "params") return context.package.config["params"].toObject();
  if (name == "capture") return context.capture();
  if (name == "findTemplate" || name == "findAll")
    return context.findTemplate(args, name == "findAll");
  if (name == "detect" || name == "detectCached")
    return context.detect(args, name == "detectCached");
  if (name == "sleep") {
    context.pause(integer(args, "ms", 0, 3600000, 0, true));
    return {{"ok", true}};
  }
  if (name == "log") {
    if (++context.logCount <= 2000)
      context.writer.event(Protocol::kLog, {{"text", args["text"].toString().left(4096)}});
    return {{"ok", true}};
  }
  if (name == "windowInfo")
    return context.live
               ? context.screen->windowInfo()
               : QJsonObject{
                     {"source", "image"}, {"w", context.frame.width}, {"h", context.frame.height}};
  if (name == "saveEvidence") return {{"path", context.evidence(args["tag"].toString("frame"))}};
  if (name == "assert") {
    if (!args["condition"].isBool())
      throw Error(ExitScript, "script", "assert.condition must be boolean");
    assertCondition(context, args["condition"].toBool(),
                    args["message"].toString("Assertion failed"));
    return {{"ok", true}};
  }
  if (name == "assertFound") {
    const auto result = context.findTemplate(args);
    assertCondition(context, result["found"].toBool(),
                    "Template not found: " + args["name"].toString());
    return result;
  }
  if (name == "waitFor" || name == "waitForDetection") {
    const qint64 begin = context.timer.elapsed();
    const int timeout = integer(args, "timeoutMs", 1, 3600000, 0, true);
    const int interval = integer(args, "intervalMs", 1, 60000, 50);
    const int stable = integer(args, "stableFrames", 1, 1000, 1);
    const int stableNewFrames = integer(args, "stableNewFrames", 0, 1000, 0);
    const int stableMs = integer(args, "stableMs", 0, 3600000, 0);
    const int minimum = integer(args, "minCount", 1, 50, 1);
    if (args.contains("requireNewFrame") && !args["requireNewFrame"].isBool())
      throw Error(ExitScript, "script", "requireNewFrame must be boolean");
    const bool requireNewFrame = args["requireNewFrame"].toBool(false);
    WaitCondition condition;
    QString conditionError;
    if (!parseWaitCondition(args["state"].toString(), name == "waitForDetection",
                            args.contains("minCount"), minimum, &condition, &conditionError))
      throw Error(ExitScript, "script", conditionError);
    int streak = 0;
    int newFrameStreak = 0;
    qint64 matchingSince = -1;
    // 操作后等待可要求至少看到一帧操作完成后的新内容，避免直接复用操作前缓存。
    bool sawNewFrame = !requireNewFrame;
    do {
      context.capture();
      if (context.frame.updated) sawNewFrame = true;
      auto result = name == "waitFor" ? context.findTemplate(args) : context.detect(args, false);
      const int count =
          name == "waitFor" ? (result["found"].toBool() ? 1 : 0) : result["items"].toArray().size();
      const bool satisfied = sawNewFrame && waitConditionMatches(condition, count);
      streak = satisfied ? streak + 1 : 0;
      newFrameStreak = satisfied && context.frame.updated ? newFrameStreak + 1 : 0;
      const qint64 now = context.timer.elapsed();
      if (!satisfied)
        matchingSince = -1;
      else if (matchingSince < 0)
        matchingSince = now;
      const qint64 held = matchingSince >= 0 ? now - matchingSince : 0;
      const qint64 elapsed = now - begin;
      const bool matched = streak >= stable &&
                           (stableNewFrames == 0 || newFrameStreak >= stableNewFrames) &&
                           (stableMs == 0 || held >= stableMs) && elapsed <= timeout;
      result["elapsedMs"] = elapsed;
      result["stableFrames"] = streak;
      result["stableNewFrames"] = newFrameStreak;
      result["stableDurationMs"] = held;
      result["matched"] = matched;
      result["timedOut"] = !matched && elapsed >= timeout;
      result["observedCount"] = count;
      result["expected"] = QJsonObject{{"predicate", waitPredicateName(condition.predicate)},
                                       {"minCount", condition.minCount}};
      result["frameId"] = context.frame.id;
      result["frameSampledAt"] = context.frame.sampledAt;
      result["frameUpdated"] = context.frame.updated;
      result["frameSource"] = context.live ? "live" : "image";
      result["requireNewFrame"] = requireNewFrame;
      result["sawNewFrame"] = sawNewFrame;
      if (matched || elapsed >= timeout) {
        result["termination"] = matched ? "matched" : "timeout";
        context.latestObservation["wait"] =
            QJsonObject{{"expected", result["expected"]},
                        {"observedCount", count},
                        {"matched", matched},
                        {"timedOut", !matched},
                        {"stableFrames", streak},
                        {"requiredStableFrames", stable},
                        {"stableNewFrames", newFrameStreak},
                        {"requiredStableNewFrames", stableNewFrames},
                        {"stableDurationMs", held},
                        {"requiredStableMs", stableMs},
                        {"frameId", context.frame.id},
                        {"requireNewFrame", requireNewFrame},
                        {"sawNewFrame", sawNewFrame},
                        {"elapsedMs", elapsed},
                        {"termination", result["termination"]}};
        return result;
      }
      context.pause(int(std::min<qint64>(interval, timeout - elapsed)));
    } while (true);
  }
  const auto capabilities = backendCapabilities(context.package.config["source"].toObject());
  auto require = [&](const QString &capability) {
    if (!context.live || !capabilities.contains(capability))
      throw Error(ExitScript, "capability", "Backend does not support " + capability);
  };
  if (name == "swipe" || name == "longPress") {
    require(name == "swipe" ? "touch.swipe" : "touch.longPress");
    const auto info = context.screen->windowInfo();
    const int width = info["w"].toInt(), height = info["h"].toInt();
    QJsonObject command{
        {"device", "gesture"},
        {"x1", integer(args, name == "swipe" ? "x1" : "x", 0, width - 1, 0, true)},
        {"y1", integer(args, name == "swipe" ? "y1" : "y", 0, height - 1, 0, true)},
        {"durationMs", integer(args, "durationMs", 100, 2000, name == "swipe" ? 300 : 800)}};
    command["x2"] =
        name == "swipe" ? integer(args, "x2", 0, width - 1, 0, true) : command["x1"].toInt();
    command["y2"] =
        name == "swipe" ? integer(args, "y2", 0, height - 1, 0, true) : command["y1"].toInt();
    context.input(command);
    return {{"ok", true}};
  }
  if (name == "text") {
    require("text.ascii");
    context.input({{"device", "text"}, {"text", args["text"]}});
    return {{"ok", true}};
  }
  if (name == "launchApp") {
    require("app.launch");
    const QString package = args["package"].toString();
    if (!QRegularExpression("^[A-Za-z][A-Za-z0-9_]*([.][A-Za-z0-9_]+)+$").match(package).hasMatch())
      throw Error(ExitScript, "script", "Invalid Android package name");
    if (!context.allowInput)
      throw Error(ExitEnvironment, "input_disabled", "App launch requires --allow-input");
    const auto adb = context.package.config["source"].toObject()["adb"].toObject();
    runCommand(adb["path"].toString("adb"),
               {"-s", adb["serial"].toString(), "shell", "monkey", "-p", package, "-c",
                "android.intent.category.LAUNCHER", "1"},
               10000, "launch application");
    return {{"ok", true}};
  }
  if (name == "key" || name == "keyDown" || name == "keyUp") {
    if (args["code"].toString().isEmpty())
      throw Error(ExitScript, "script", "key.code is required");
    require(name == "key" ? "key.tap" : "key.hold");
    const bool held = capabilities.contains("key.hold");
    const int hold = integer(args, "holdMs", 0, 10000, held ? 40 : 0);
    if (!held && hold > 0) throw Error(ExitScript, "capability", "ADB keyevent cannot hold a key");
    QJsonObject command{{"device", "key"}, {"code", args["code"]}, {"down", name != "keyUp"}};
    context.input(command);
    if (name == "key") {
      context.pause(hold);
      command["down"] = false;
      context.input(command);
    }
    return {{"ok", true}};
  }
  if (name == "mouseMoveRel") {
    require("mouse.relative");
    context.input({{"device", "relative"},
                   {"dx", integer(args, "dx", -10000, 10000, 0, true)},
                   {"dy", integer(args, "dy", -10000, 10000, 0, true)}});
    return {{"ok", true}};
  }
  if (name == "click" || name == "clickOn") {
    require("mouse.tap");
    if (name == "clickOn") {
      const auto result = context.findTemplate(args);
      if (!result["found"].toBool()) return {{"ok", false}, {"found", false}};
      if (result["ageMs"].toDouble() > 250)
        throw Error(ExitScript, "script", "Template result is stale; capture before clickOn");
      args["x"] = result["x"].toInt() + result["w"].toInt() / 2;
      args["y"] = result["y"].toInt() + result["h"].toInt() / 2;
    }
    const auto window = context.screen->windowInfo(true);
    const int x = integer(args, "x", 0, window["w"].toInt() - 1, 0, true);
    const int y = integer(args, "y", 0, window["h"].toInt() - 1, 0, true);
    const bool held = capabilities.contains("mouse.hold");
    const int hold = integer(args, "holdMs", 0, 10000, held ? 40 : 0);
    if (!held && hold > 0) throw Error(ExitScript, "capability", "ADB tap cannot hold a button");
    context.input(
        {{"device", "absolute"}, {"x", window["x"].toInt() + x}, {"y", window["y"].toInt() + y}});
    QJsonObject command{
        {"device", "button"}, {"button", args["button"].toString("left")}, {"down", true}};
    context.input(command);
    context.pause(hold);
    command["down"] = false;
    context.input(command);
    return {{"ok", true}, {"x", x}, {"y", y}};
  }
  throw Error(ExitScript, "script", "Unknown game function: " + name);
}

void registerGameApi(GameContext &context) {
  g_context = &context;
  std::map<QString, FunMgr::FunPtr> functions;
  for (const auto &name : gameFunctions()) {
    functions[name] = [name](const Value &values) -> Value {
      GameContext *context = g_context;
      if (!context) {
        FunMgr::setError("Game API is not bound to a context on this thread");
        return {};
      }
      // 旧语句式 call 直接传第三参数；表达式式 call 才包装为实参数组。
      // 在能力边界兼容两条既有路径，不改变旧脚本的语言语义。
      const Value parameter = values.isObject() ? values : values.at(0);
      if (!parameter.isObject() || (!values.isObject() && values.size() != 1)) {
        FunMgr::setError(name + " expects exactly one object argument");
        return {};
      }
      try {
        const auto result = executeGameAction(*context, name, parameter.toQJsonValue().toObject());
        if (name == "findTemplate" || name == "findAll" || name == "detect" ||
            name == "detectCached" || name == "waitFor" || name == "waitForDetection")
          context->writer.event(Protocol::kObservation, {{"function", name}, {"result", result}});
        return Value::fromQJsonValue(result);
      } catch (const Error &error) {
        if (error.code == ExitEnvironment || error.code == ExitInternal ||
            error.code == ExitPackage) {
          ++context->fatalCount;
          context->fatalCode = error.code;
          context->fatalFailure = {{"kind", error.kind}, {"message", error.message}};
        }
        FunMgr::setError(error.message);
      } catch (const std::exception &error) {
        ++context->fatalCount;
        context->fatalCode = ExitInternal;
        context->fatalFailure = {{"kind", "capability"},
                                 {"message", QString::fromUtf8(error.what())}};
        FunMgr::setError(QString::fromUtf8(error.what()));
      }
      return {};
    };
  }
  FunMgr::ins().registerFuncs("game", functions);
}
}  // namespace GameTest

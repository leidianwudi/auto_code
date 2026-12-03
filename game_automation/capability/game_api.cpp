#include "game_api.h"

#include <QJsonDocument>
#include <cmath>
#include <mutex>

#include "game_automation/runner/game_types.h"
#include "game_automation/runner/protocol_keys.h"
#include "game_context.h"
#include "src/engine/function/fun_args.h"
#include "src/engine/function/fun_mgr.h"
#include "util/process_metrics.h"

namespace GameTest {
using Value = accore::AcJsonValue;

namespace {
/// @brief 多 lane 并行执行时，每个脚本线程绑定自己的 GameContext，注册表只保留无状态入口。
thread_local GameContext *g_context = nullptr;
}  // namespace

QStringList gameFunctions() {
  return {"metrics",      "echo",    "now",          "params",       "step",       "capture",
          "findTemplate", "findAll", "detect",       "detectCached", "click",      "clickOn",
          "key",          "keyDown", "keyUp",        "mouseMoveRel", "sleep",      "waitFor",
          "windowInfo",   "log",     "saveEvidence", "assert",       "assertFound"};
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
  if (condition) return;
  ++context.assertionCount;
  context.latestAssertion = {{"kind", "assertion"},
                             {"message", message},
                             {"frameId", context.frame.id},
                             {"file", QJsonValue(QJsonValue::Null)},
                             {"line", QJsonValue(QJsonValue::Null)}};
  if (context.failure.isEmpty()) {
    context.failure = context.latestAssertion;
    if (!context.frame.bgra.isEmpty())
      context.failure["screenshot"] = context.evidence("assertion");
  }
  throw Error(ExitAssertion, "assertion",message);
}

/// @brief 分派一个已校验对象参数的调用，返回小型 JSON 观测结果。
static QJsonObject dispatch(GameContext &context, const QString &name, QJsonObject args) {
  context.checkpoint();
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
    if (!args["condition"].isBool()) throw Error(ExitScript, "script", "assert.condition must be boolean");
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
  if (name == "waitFor") {
    const qint64 begin = context.timer.elapsed();
    const int timeout = integer(args, "timeoutMs", 1, 3600000, 0, true);
    const int interval = integer(args, "intervalMs", 1, 60000, 50);
    do {
      context.capture();
      auto result = context.findTemplate(args);
      result["elapsedMs"] = context.timer.elapsed() - begin;
      if (result["found"].toBool() || context.timer.elapsed() - begin >= timeout) return result;
      context.pause(int(std::min<qint64>(interval, timeout - (context.timer.elapsed() - begin))));
    } while (true);
  }
  if (name == "key" || name == "keyDown" || name == "keyUp") {
    if (args["code"].toString().isEmpty()) throw Error(ExitScript, "script", "key.code is required");
    const int hold = integer(args, "holdMs", 0, 10000, 40);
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
    context.input({{"device", "relative"},
                   {"dx", integer(args, "dx", -10000, 10000, 0, true)},
                   {"dy", integer(args, "dy", -10000, 10000, 0, true)}});
    return {{"ok", true}};
  }
  if (name == "click" || name == "clickOn") {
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
    const int hold = integer(args, "holdMs", 0, 10000, 40);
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
        const auto result = dispatch(*context, name, parameter.toQJsonValue().toObject());
        if (name == "findTemplate" || name == "findAll" || name == "detect" ||
            name == "detectCached")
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

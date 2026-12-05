#include "device_session.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QLockFile>
#include <QMap>
#include <cstdio>

#include "game_automation/capability/game_api.h"
#include "game_automation/capability/game_context.h"
#include "game_automation/capability/screen/image_codec.h"
#include "game_automation/capability/util/command_runner.h"
#include "game_automation/common/device_session_policy.h"
#include "game_automation/common/json_io.h"
#include "game_types.h"
#include "run_support.h"

namespace GameTest {
int runDeviceSession(const QString &configuration, const QString &output, bool allowInput) {
  QJsonObject config;
  QString error;
  if (!readJsonObject(configuration, 65536, &config, &error))
    throw Error(ExitPackage, "package", error);
  const auto source = config.value("source").toObject();
  if (source["type"] != "adb")
    throw Error(ExitPackage, "package", "Device session requires ADB source");
  ResultWriter writer(config.value("sessionId").toString(), {});
  QFile input;
  if (!input.open(stdin, QIODevice::ReadOnly))
    throw Error(ExitInternal, "protocol", "Missing device stdin");
  QDir().mkpath(output);
  std::unique_ptr<QLockFile> lease;
  std::unique_ptr<GameContext> context;
  qint64 frameNumber = 0;
  QJsonObject published;
  QMap<QString, QJsonObject> frames;
  writer.event("deviceReady",
               {{"deviceSessionVersion", 1},
                {"features", QJsonArray{"framePinnedMatch.v1", "actionOutcome.v1"}}});
  while (!input.atEnd()) {
    const auto line = input.readLine(65538);
    if (line.isEmpty()) break;
    if (line.size() > 65536 || !line.endsWith('\n'))
      throw Error(ExitPackage, "protocol", "Invalid device request length");
    const auto document = QJsonDocument::fromJson(line);
    const auto request = document.object();
    const auto requestId = request.value("requestId");
    const QString action = request.value("action").toString();
    if (action == "shutdown") break;
    QJsonObject result;
    QString actionState = "notApplied";
    try {
      if (!document.isObject() || !requestId.isString() || requestId.toString().size() > 128)
        throw Error(ExitPackage, "protocol", "Device request requires string requestId");
      if (action == "connect") {
        if (!context) {
          lease = std::make_unique<QLockFile>(resourceLeasePath(source));
          lease->setStaleLockTime(0);
          if (!lease->tryLock())
            throw Error(ExitEnvironment, "device_busy", "Another run owns this device");
          CasePackage package;
          package.root = QDir(output).absolutePath();
          package.config = {{"source", source}};
          context = std::make_unique<GameContext>(package, output, writer);
          context->allowInput = allowInput;
          context->autoAcknowledgeInput = true;
          context->initialize();
        }
        result = context->screen->windowInfo();
      } else {
        if (!context)
          throw Error(ExitEnvironment, "device_disconnected", "Connect the selected device first");
        const auto args = request.value("args").toObject();
        if (action == "capture") {
          context->capture();
        } else if (action == "match") {
          const QString requestedFrame = request["frameId"].toString();
          if (!frames.contains(requestedFrame))
            throw Error(ExitEnvironment, "stale_frame",
                        "The selected picture has expired; refresh and retry");
          const auto matchingFrame = frames[requestedFrame];
          const QString directory = args["caseDirectory"].toString();
          auto package = CasePackage::load(directory, false);
          // 单次识别不执行脚本；流程的输入能力要求不应阻止离线图像试匹配。
          package.manifest.remove("requiredCapabilities");
          GameContext observation(package, output, writer);
          observation.initialize(matchingFrame["image"].toString());
          result["frameId"] = requestedFrame;
          result["observation"] = observation.findTemplate({{"name", args["name"]}}, true);
        } else if (action == "apps") {
          const auto adb = source["adb"].toObject();
          const QString text = QString::fromUtf8(
              runCommand(adb["path"].toString("adb"),
                         {"-s", adb["serial"].toString(), "shell", "pm", "list", "packages", "-3"},
                         5000, "list applications"));
          QJsonArray apps;
          for (const auto &appLine : text.split('\n'))
            if (appLine.trimmed().startsWith("package:")) apps.append(appLine.trimmed().mid(8));
          result["apps"] = apps;
        } else {
          const QSet<QString> actions{"click", "key", "swipe", "longPress", "text", "launchApp"};
          if (!actions.contains(action))
            throw Error(ExitPackage, "protocol", "Unknown device action");
          if (!allowInput)
            throw Error(ExitEnvironment, "input_disabled",
                        "Enable device operation before sending input");
          if (request.value("frameId") != published.value("frameId") ||
              QDateTime::currentMSecsSinceEpoch() - published["sampledAt"].toInteger() > 2500)
            throw Error(ExitEnvironment, "stale_frame",
                        "Refresh the device picture before operating");
          const int width = context->frame.width, height = context->frame.height;
          context->capture();
          if (width != context->frame.width || height != context->frame.height)
            throw Error(ExitEnvironment, "geometry_changed",
                        "Device orientation changed; refresh picture");
          actionState = "unknown";
          result = executeGameAction(*context, action, args);
          actionState = "applied";
          context->capture();
        }
      }
      if (context && action != "apps" && action != "match") {
        if (context->frame.bgra.isEmpty()) context->capture();
        const QString path =
            QDir(output).absoluteFilePath(QString("preview-%1.png").arg(++frameNumber % 3));
        encodeImagePng(context->frame, path);
        published = {{"image", path},
                     {"w", context->frame.width},
                     {"h", context->frame.height},
                     {"frameId", QString::number(frameNumber)},
                     {"sampledAt", QDateTime::currentMSecsSinceEpoch()}};
        // 环形文件即将复用时同步移除旧帧身份，绝不把新像素冒充成旧帧。
        for (auto it = frames.begin(); it != frames.end();) {
          if (it.value()["image"] == path)
            it = frames.erase(it);
          else
            ++it;
        }
        frames.insert(published["frameId"].toString(), published);
        result["frame"] = published;
      }
      result["actionState"] = actionState;
      writer.event(
          "deviceResult",
          {{"requestId", requestId}, {"action", action}, {"exitCode", 0}, {"result", result}});
    } catch (const Error &failure) {
      if (actionState == "applied") {
        result["actionState"] = actionState;
        result["previewError"] = failure.message;
        published = {};
        writer.event(
            "deviceResult",
            {{"requestId", requestId}, {"action", action}, {"exitCode", 0}, {"result", result}});
        continue;
      }
      if (action == "connect") {
        context.reset();
        lease.reset();
      }
      writer.event(
          "deviceResult",
          {{"requestId", requestId},
           {"action", action},
           {"exitCode", failure.code},
           {"actionState", actionState},
           {"kind", failure.kind},
           {"errorCategory", DeviceSessionPolicy::errorCategory(failure.kind, failure.message)},
           {"message", failure.message}});
    } catch (const std::exception &failure) {
      if (actionState == "applied") {
        result["actionState"] = actionState;
        result["previewError"] = QString::fromUtf8(failure.what());
        published = {};
        writer.event(
            "deviceResult",
            {{"requestId", requestId}, {"action", action}, {"exitCode", 0}, {"result", result}});
        continue;
      }
      writer.event("deviceResult", {{"requestId", requestId},
                                    {"action", action},
                                    {"exitCode", 6},
                                    {"actionState", actionState},
                                    {"message", QString::fromUtf8(failure.what())}});
      return ExitInternal;
    }
  }
  return 0;
}
}  // namespace GameTest

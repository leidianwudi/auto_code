#include "probe_session.h"

#include <QFile>
#include <QJsonDocument>
#include <cstdio>
#include <memory>

#include "case_package.h"
#include "game_automation/capability/game_context.h"
#include "game_types.h"
#include "protocol_keys.h"
#include "result_writer.h"

namespace GameTest {
int runProbeSession(const QString &directory) {
  ResultWriter writer({}, {});
  QFile input;
  if (!input.open(stdin, QIODevice::ReadOnly))
    throw Error(ExitInternal, "protocol", "Cannot open stdin");
  std::unique_ptr<GameContext> context;
  writer.event(Protocol::kProbeReady, {{"offlineOnly", true}});
  while (!input.atEnd()) {
    // 单行限制独立于总会话长度；EOF 或 shutdown 会释放 GPU 会话。
    const QByteArray line = input.readLine(64 * 1024 + 2);
    if (line.isEmpty()) break;
    if (line.size() > 64 * 1024 || !line.endsWith('\n'))
      throw Error(ExitInternal, "protocol", "Probe request exceeds line limit or is incomplete");
    const auto document = QJsonDocument::fromJson(line);
    const auto request = document.object();
    const auto requestId = request.value(Protocol::kRequestId);
    if (request.value("type") == Protocol::kShutdown) break;
    try {
      if (!document.isObject() || request.value("type") != Protocol::kProbe ||
          !requestId.isString() || requestId.toString().size() > 128)
        throw Error(ExitPackage, "package", "Expected probe request with string requestId");
      auto package = CasePackage::load(directory, false);
      // probe 只运行图像能力，不能执行输入节点，不要求整条流程的输入能力。
      package.manifest.remove("requiredCapabilities");
      if (!context) context = std::make_unique<GameContext>(package, QString(), writer);
      const QString image = request.value("image").toString();
      if (image.isEmpty()) throw Error(ExitPackage, "package", "Probe requires image");
      const bool reused = context->reloadOffline(package, image);
      const auto args = request.value("args").toObject();
      const QString action = request.value("action").toString();
      QJsonObject result;
      if (action == "detect")
        result = context->detect(args, false);
      else if (action == "template")
        result = context->findTemplate(args, true);
      else
        throw Error(ExitPackage, "package", "Probe action must be detect or template");
      writer.event(Protocol::kProbeResult, {{Protocol::kRequestId, requestId},
                                            {"exitCode", 0},
                                            {"sessionReused", reused},
                                            {"result", result}});
    } catch (const Error &error) {
      writer.event(Protocol::kProbeResult, {{Protocol::kRequestId, requestId},
                                            {"exitCode", error.code},
                                            {"kind", error.kind},
                                            {"message", error.message}});
    } catch (const std::exception &error) {
      writer.event(Protocol::kProbeResult, {{Protocol::kRequestId, requestId},
                                            {"exitCode", 6},
                                            {"message", QString::fromUtf8(error.what())}});
      // 非预期库异常后不继续复用可能失效的会话。
      context.reset();
    }
  }
  return 0;
}
}  // namespace GameTest

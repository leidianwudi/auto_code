#include "case_executor.h"

#include <QDir>
#include <QJsonDocument>
#include <QThread>
#include <atomic>
#include <thread>

#include "case_package.h"
#include "game_automation/capability/game_api.h"
#include "game_automation/capability/game_context.h"
#include "game_types.h"
#include "protocol_keys.h"
#include "result_writer.h"
#include "src/engine/function/fun_mgr.h"
#include "src/engine/script/ac_engine.h"

// Win32 的 TokenType 枚举值会遮蔽脚本类型名，平台头放在引擎头之后。
// clang-format off
#include <windows.h>
#include <psapi.h>
// clang-format on

#include <QSysInfo>

namespace GameTest {
/// @brief 把引擎结构化诊断写入结果，保留导入文件位置而非猜测文本。
static QJsonObject scriptFailure(const AcEngine &engine, const QString &fallback,
                                 const QString &phase) {
  QJsonObject result{{"kind", "script"},
                     {"message", fallback},
                     {"phase", phase},
                     {"file", QJsonValue(QJsonValue::Null)},
                     {"line", QJsonValue(QJsonValue::Null)}};
  const auto diagnostics = engine.diagnostics().errors();
  if (!diagnostics.isEmpty()) {
    const auto &diag = diagnostics.first();
    result["message"] = diag.message;
    if (!diag.filePath.isEmpty()) result["file"] = diag.filePath;
    result["line"] = diag.loc.line > 0 ? QJsonValue(diag.loc.line) : QJsonValue(QJsonValue::Null);
    result["column"] = diag.loc.col;
    result["diagnosticCode"] = diag.code;
  }
  return result;
}

int executeWorker(const WorkerOptions &options) {
  ResultWriter writer(options.runId, options.attemptId);
  QElapsedTimer total;
  total.start();
  QString caseId;
  try {
    auto package = CasePackage::load(options.directory);
    caseId = package.gameId + "." + package.id;
    GameContext context(package, options.output, writer);
    context.allowInput = options.allowInput;
    registerGameApi(context);
    AcEngine engine;
    engine.setBytecodeCacheEnabled(false);
    engine.setRootDir(package.root);
    if (options.useVm) engine.setExecMode(AcExecMode::kBytecode);
    engine.setLogCallback([&](const QString &text, bool error) {
      if (++context.logCount <= 2000)
        writer.event(Protocol::kLog, {{"text", text.left(4096)}, {"error", error}});
    });

    // 工作线程阻塞执行脚本时，控制线程仍能处理取消和输入账本回执。
    std::atomic_bool stopping{false};
    std::atomic_bool started{false};
    std::thread control([&] {
      QByteArray pending;
      char buffer[4096];
      while (!stopping) {
        DWORD received = 0;
        DWORD available = 0;
        if (!PeekNamedPipe(GetStdHandle(STD_INPUT_HANDLE), nullptr, 0, nullptr, &available,
                           nullptr)) {
          if (!stopping) {
            context.cancelled = true;
            engine.requestCancel();
          }
          break;
        }
        if (available == 0) {
          QThread::msleep(5);
          continue;
        }
        if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), buffer,
                      std::min<DWORD>(sizeof(buffer), available), &received, nullptr) ||
            received == 0) {
          if (!stopping) {
            context.cancelled = true;
            engine.requestCancel();
          }
          break;
        }
        pending.append(buffer, int(received));
        if (pending.size() > 65536) {
          context.cancelled = true;
          engine.requestCancel();
          break;
        }
        qsizetype newline = 0;
        while ((newline = pending.indexOf('\n')) >= 0) {
          const auto message = QJsonDocument::fromJson(pending.left(newline)).object();
          pending.remove(0, newline + 1);
          if (message["type"] == "start")
            started = true;
          else if (message["type"] == "inputAck")
            context.acknowledge(qint64(message["ticket"].toDouble()));
          else if (message["type"] == Protocol::kCancel) {
            context.cancelled = true;
            engine.requestCancel();
          }
        }
      }
    });
    std::thread watchdog([&] {
      while (!stopping) {
        if (context.cancelled) engine.requestCancel();
        const qint64 deadline = context.phaseDeadline.load();
        if (deadline > 0 && context.timer.elapsed() >= deadline) {
          context.timedOut = true;
          engine.requestCancel();
        }
        QThread::msleep(5);
      }
    });
    // 即使初始化或证据写入抛出异常，也先结束后台线程再释放上下文。
    struct Threads {
      std::atomic_bool &stopping;
      std::thread &control;
      std::thread &watchdog;
      ~Threads() {
        stopping = true;
        control.join();
        watchdog.join();
      }
    } threads{stopping, control, watchdog};
    writer.event("ready", {{"gameId", package.gameId}});
    while (!started) {
      if (total.elapsed() > package.timeout("startup", 10000))
        throw Error(ExitTimeout, "timeout", "Parent startup handshake timed out");
      context.pause(5);
    }
    context.phaseDeadline = context.timer.elapsed() + package.timeout("startup", 10000);
    writer.event("phase", {{"name", "startup"}, {"state", "started"}});
    context.initialize(options.image);
    writer.event("phase", {{"name", "startup"}, {"state", "finished"}, {"exitCode", 0}});
    int code = 0;
    QJsonObject failure;
    QJsonObject cleanup;
    bool baselineRestored = false;
    QStringList phases;
    if (options.recoveryOnly) {
      if (!package.manifest.contains("recovery"))
        throw Error(ExitInternal, "recovery", "No recovery entry configured for this game case");
      phases << "recovery";
    } else {
      if (package.manifest.contains("setup")) phases << "setup";
      phases << "entry";
      if (package.manifest.contains("teardown")) phases << "teardown";
    }
    for (const auto &phase : phases) {
      if (code != 0 && phase != "teardown") continue;
      if (context.cancelled || context.timedOut) break;
      const int budget = package.timeout(phase, phase == "entry" ? 30000 : 10000);
      context.phaseDeadline = context.timer.elapsed() + budget;
      writer.event("phase", {{"name", phase}, {"state", "started"}});
      const quint64 assertionBefore = context.assertionCount;
      const quint64 fatalBefore = context.fatalCount;
      QElapsedTimer clock;
      clock.start();
      const QString error = engine.execute(package.resolve(package.manifest[phase].toString()));
      int phaseCode = error.isEmpty() ? 0 : 2;
      QJsonObject phaseFailure =
          error.isEmpty() ? QJsonObject() : scriptFailure(engine, error, phase);
      if (context.assertionCount > assertionBefore) {
        phaseCode = 1;
        // 保留首次断言与它的证据；后续 catch/错误不能重写为最后一次诊断的位置。
        phaseFailure = assertionBefore == 0 ? context.failure : context.latestAssertion;
        phaseFailure["phase"] = phase;
      }
      if (context.fatalCount > fatalBefore) {
        phaseCode = context.fatalCode;
        phaseFailure = context.fatalFailure;
        phaseFailure["phase"] = phase;
      }
      if (context.cancelled && phaseCode == 2) {
        phaseCode = 7;
        phaseFailure["kind"] = "cancelled";
      }
      if (phase == "teardown") {
        baselineRestored = phaseCode == 0;
        if (phaseCode != 0) cleanup = phaseFailure;
      }
      if (phaseCode != 0 && failure.isEmpty()) failure = phaseFailure;
      code = aggregateCode(code, phaseCode);
      context.recordTiming("phase:" + phase, clock.nsecsElapsed() / 1e6);
      writer.event("phase", {{"name", phase},
                             {"state", "finished"},
                             {"exitCode", phaseCode},
                             {"failure", phaseFailure}});
    }
    if (context.timedOut) {
      code = aggregateCode(code, 3);
      failure = {{"kind", "timeout"}, {"message", "Phase deadline reached"}};
    } else if (context.cancelled) {
      code = aggregateCode(code, 7);
      if (failure.isEmpty()) failure = {{"kind", "cancelled"}, {"message", "Execution cancelled"}};
    }
    try {
      context.releaseInputs();
    } catch (const Error &error) {
      code = aggregateCode(code, 6);
      cleanup = {{"kind", error.kind}, {"message", error.message}};
    }
    auto result = writer.result(caseId, options.attempt, code, failure, total.elapsed());
    result["gameId"] = package.gameId;
    result["baselineRestored"] = baselineRestored;
    result["timings"] = context.timingSummary();
    PROCESS_MEMORY_COUNTERS_EX memory{};
    if (GetProcessMemoryInfo(GetCurrentProcess(),
                             reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&memory), sizeof(memory)))
      result["memory"] = QJsonObject{{"workingSetBytes", double(memory.WorkingSetSize)},
                                     {"peakWorkingSetBytes", double(memory.PeakWorkingSetSize)},
                                     {"privateBytes", double(memory.PrivateUsage)}};
    context.environment["os"] = QSysInfo::prettyProductName();
    context.environment["architecture"] = QSysInfo::currentCpuArchitecture();
    context.environment["gameId"] = package.gameId;
    context.environment["frameWidth"] = context.frame.width;
    context.environment["frameHeight"] = context.frame.height;
    result["environment"] = context.environment;
    result["artifacts"] = context.artifacts;
    if (!cleanup.isEmpty()) result["cleanupFailure"] = cleanup;
    ResultWriter::save(QDir(options.output).filePath("result.json"), result);
    writer.event("result", result);
    FunMgr::cleanup();
    return code;
  } catch (const Error &error) {
    auto result =
        writer.result(caseId, options.attempt, error.code,
                      {{"kind", error.kind}, {"message", error.message}}, total.elapsed());
    ResultWriter::save(QDir(options.output).filePath("result.json"), result);
    writer.event("result", result);
    return error.code;
  } catch (const std::exception &error) {
    auto result = writer.result(
        caseId, options.attempt, 6,
        {{"kind", "capability"}, {"message", QString::fromUtf8(error.what())}}, total.elapsed());
    ResultWriter::save(QDir(options.output).filePath("result.json"), result);
    writer.event("result", result);
    return 6;
  }
}
}  // namespace GameTest

#include <windows.h>

#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QSet>
#include <atomic>
#include <cstdio>

#include "case_executor.h"
#include "console_output.h"
#include "device_session.h"
#include "game_automation/authoring/package_inputs.h"
#include "game_automation/capability/api_contract.h"
#include "game_automation/capability/game_api.h"
#include "game_automation/capability/screen/dxgi_capture.h"
#include "game_automation/common/json_io.h"
#include "game_automation/devices/ldplayer_provider.h"
#include "game_types.h"
#include "group_supervisor.h"
#include "multi_runner.h"
#include "probe_session.h"
#include "protocol_keys.h"
#include "result_writer.h"
#include "run_support.h"
#include "src/engine/ac_api_version.h"
#include "worker_supervisor.h"

namespace {
std::atomic_bool g_cancelled{false};

/// @brief Ctrl+C 只置原子标志，父进程保留清理和补写结果机会。
BOOL WINAPI consoleControl(DWORD signal) {
  if (signal == CTRL_C_EVENT || signal == CTRL_BREAK_EVENT || signal == CTRL_CLOSE_EVENT) {
    g_cancelled = true;
    return TRUE;
  }
  return FALSE;
}
}  // namespace

/// @brief console 入口与内部 worker 共用二进制，但不创建 Qt GUI 对象。
int main(int argc, char **argv) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  QCoreApplication app(argc, argv);
  QCoreApplication::setApplicationName("game_runner");
  SetConsoleCtrlHandler(consoleControl, TRUE);
  const QStringList args = app.arguments().mid(1);
  GameTest::ResultWriter writer({}, {});
  struct OutputScope {
    ~OutputScope() { GameTest::finishConsoleOutput(); }
  } outputScope;
  try {
    QMap<QString, QString> values;
    QSet<QString> flags;
    const QSet<QString> valueOptions{
        "--run",          "--worker",         "--probe",           "--output",
        "--models-root",  "--image",          "--run-id",          "--attempt-id",
        "--task-id",      "--attempt",        "--repeat",          "--probe-session",
        "--targets",      "--gates",          "--baseline",        "--rerun-failed",
        "--rerun-policy", "--check-package",  "--group-root",      "--group-generation",
        "--group-denied", "--devices",        "--inspect-targets", "--device-session",
        "--debug-until",  "--start-instance", "--instance",        "--params",
        "--source",       "--profile"};
    const QSet<QString> flagOptions{"--list-adapters",
                                    "--version",
                                    "--list-capabilities",
                                    "--json",
                                    "--vm",
                                    "--allow-input",
                                    "--recovery-only",
                                    "--help",
                                    "--multi",
                                    "--control-stdin",
                                    "--lane-group-worker",
                                    "--debug-flow"};
    for (int index = 0; index < args.size(); ++index) {
      const QString arg = args[index];
      if (valueOptions.contains(arg)) {
        if (values.contains(arg) || index + 1 >= args.size() || args[index + 1].startsWith("--"))
          throw GameTest::Error(GameTest::ExitPackage, "package",
                                "Missing or duplicate CLI option: " + arg);
        values[arg] = args[++index];
      } else if (flagOptions.contains(arg))
        flags.insert(arg);
      else
        throw GameTest::Error(GameTest::ExitPackage, "package", "Unknown CLI argument: " + arg);
    }
    if (flags.contains("--debug-flow") && !flags.contains("--control-stdin"))
      throw GameTest::Error(4, "package", "Step debugging requires explicit stdin control");
    if (flags.contains("--debug-flow") && flags.contains("--multi"))
      throw GameTest::Error(4, "package", "Step debugging requires a single current device");
    if (values.contains("--debug-until") && !flags.contains("--debug-flow"))
      throw GameTest::Error(4, "package", "--debug-until requires --debug-flow");
    if (values.contains("--start-instance")) {
      bool valid = false;
      const int index = values["--instance"].toInt(&valid);
      if (!valid) throw GameTest::Error(4, "package", "Choose an instance index");
      GameTest::LdPlayerProvider::launch(values["--start-instance"], index);
      writer.event("instanceStarted", {{"index", index}});
      return 0;
    }
    if (values.contains("--inspect-targets")) {
      QJsonObject request;
      QString error;
      if (!GameTest::readJsonObject(values["--inspect-targets"], 1024 * 1024, &request, &error))
        throw GameTest::Error(GameTest::ExitPackage, "target.inspect", error);
      writer.event("targetInspection",
                   {{"result", GameTest::LdPlayerProvider::inspectTargets(request)}});
      return 0;
    }
    if (values.contains("--devices")) {
      QJsonObject result;
      if (values["--devices"] == "auto")
        result["installations"] =
            QJsonArray::fromStringList(GameTest::LdPlayerProvider::installations());
      else
        result = GameTest::LdPlayerProvider::inspect(values["--devices"]);
      writer.event("devices", {{"result", result}});
      return 0;
    }
    if (values.contains("--device-session")) {
      if (!flags.contains("--control-stdin") || !values.contains("--output"))
        throw GameTest::Error(4, "package",
                              "Device session requires output and explicit stdin control");
      return GameTest::runDeviceSession(values["--device-session"], values["--output"],
                                        flags.contains("--allow-input"));
    }
    if (flags.contains("--list-adapters")) {
      const QByteArray bytes =
          QJsonDocument(QJsonObject{{"adapters", GameTest::DesktopCapture::adapters()}})
              .toJson(QJsonDocument::Compact) +
          '\n';
      std::fwrite(bytes.constData(), 1, bytes.size(), stdout);
      return 0;
    }
    if (flags.contains("--version") || flags.contains("--list-capabilities")) {
      QJsonObject info{
          {"name", "game_runner"},
          {"version", GameTest::kRunnerVersion},
          {"features",
           QJsonArray{"deviceSession.v1", "ldplayerDiscovery.v1", "flow.v1", "flowDebug.v1",
                      "framePinnedMatch.v1", "actionOutcome.v1", "safeAdbLease.v1",
                      "packageInputs.v1", "targetOverrides.v1", "targetInspect.v1"}},
          {GameTest::Protocol::kEngineApiVersion, AcApi::kVersion},
          {GameTest::Protocol::kCapabilityVersion, GameTest::kCapabilityVersion},
          {"protocolVersion", GameTest::kProtocolVersion},
          {"resultSchemaVersion", GameTest::kResultVersion},
          {"functions", QJsonArray::fromStringList(GameTest::gameFunctions())},
          {"api", GameTest::gameApiDescriptors()},
          {"backends",
           QJsonObject{{"window", QJsonArray::fromStringList(
                                      GameTest::backendCapabilities({{"type", "window"}}))},
                       {"adb", QJsonArray::fromStringList(
                                   GameTest::backendCapabilities({{"type", "adb"}}))},
                       {"virtualbox",
                        QJsonArray::fromStringList(GameTest::backendCapabilities(
                            {{"type", "vm"}, {"vm", QJsonObject{{"provider", "virtualbox"}}}}))}}},
#ifdef GAME_WITH_VISION
          {"vision", true}
#else
          {"vision", false}
#endif
      };
      const QByteArray bytes = QJsonDocument(info).toJson(QJsonDocument::Compact) + '\n';
      std::fwrite(bytes.constData(), 1, bytes.size(), stdout);
      return 0;
    }
    if (args.isEmpty() || flags.contains("--help")) {
      std::puts(
          "game_runner --run <case-or-suite> --output <dir> [--repeat N] [--vm]\n"
          "            [--gates <json>] [--baseline <summary> | --rerun-failed <summary>\n"
          "            [--rerun-policy strict|final]] [--control-stdin]\n"
          "            [--models-root <dir>] [--image <file>] [--allow-input]\n"
          "game_runner --run <case> --multi --targets <targets.json> --output <dir>\n"
          "            [--repeat N] [--allow-input]\n"
          "game_runner --probe <case> --image <file> --output <dir>\n"
          "game_runner --probe-session <case> [--models-root <dir>]\n"
          "game_runner --check-package <case-or-suite> [--models-root <dir>]\n"
          "            [--gates <json>]\n"
          "game_runner --devices auto|<LDPlayer-root>\n"
          "game_runner --start-instance <LDPlayer-root> --instance N\n"
          "game_runner --device-session <config.json> --output <dir> --control-stdin "
          "[--allow-input]\n"
          "game_runner --run <case> --debug-flow [--debug-until <stepId>] --control-stdin\n"
          "            [--params <json>] [--source <json>] [--profile <name>] [--allow-input]\n"
          "game_runner --version --json | --list-capabilities --json");
      return 0;
    }
    if (flags.contains("--multi") && !values.contains("--run"))
      throw GameTest::Error(GameTest::ExitPackage, "package",
                            "--multi requires --run and --targets");
    if (values.contains("--check-package")) {
      const int modes = int(values.contains("--run")) + int(values.contains("--worker")) +
                        int(values.contains("--probe")) + int(values.contains("--probe-session"));
      if (modes != 0)
        throw GameTest::Error(GameTest::ExitPackage, "package",
                              "--check-package cannot be combined with a run mode");
      QJsonObject report =
          GameTest::diagnosePackages(values["--check-package"], values["--models-root"]);
      if (values.contains("--gates")) {
        QJsonObject gates;
        QString gateError;
        QJsonObject gateReport;
        if (!GameTest::readJsonObject(values["--gates"], 1024 * 1024, &gates, &gateError)) {
          gateReport = QJsonObject{{"ok", false}, {"message", gateError}};
        } else {
          try {
            GameTest::evaluateGates(gates, {}, {});
            gateReport = QJsonObject{{"ok", true}};
          } catch (const GameTest::Error &error) {
            gateReport =
                QJsonObject{{"ok", false}, {"kind", error.kind}, {"message", error.message}};
          }
        }
        report["gates"] = gateReport;
        if (!gateReport["ok"].toBool()) report["ok"] = false;
      }
      const QByteArray bytes = QJsonDocument(report).toJson(QJsonDocument::Compact) + '\n';
      std::fwrite(bytes.constData(), 1, bytes.size(), stdout);
      return report["ok"].toBool() ? 0 : GameTest::ExitPackage;
    }
    const int modes = int(values.contains("--run")) + int(values.contains("--worker")) +
                      int(values.contains("--probe")) + int(values.contains("--probe-session"));
    if (modes != 1)
      throw GameTest::Error(GameTest::ExitPackage, "package", "Choose exactly one run mode");
    if (values.contains("--models-root"))
      qputenv("GAME_TEST_MODELS_ROOT", QDir(values["--models-root"]).absolutePath().toUtf8());
    if (values.contains("--probe-session"))
      return GameTest::runProbeSession(values["--probe-session"]);
    if (values.contains("--worker")) {
      if (!values.contains("--output") || !values.contains("--run-id") ||
          !values.contains("--attempt-id"))
        throw GameTest::Error(GameTest::ExitPackage, "package",
                              "Worker requires parent identifiers and output");
      GameTest::WorkerOptions worker;
      worker.directory = values["--worker"];
      worker.output = values["--output"];
      worker.runId = values["--run-id"];
      worker.attemptId = values["--attempt-id"];
      worker.taskId = values["--task-id"];
      worker.attempt = values.value("--attempt", "1").toInt();
      worker.image = values["--image"];
      worker.allowInput = flags.contains("--allow-input");
      worker.useVm = flags.contains("--vm");
      worker.recoveryOnly = flags.contains("--recovery-only");
      worker.controlStdin = flags.contains("--control-stdin");
      worker.debugFlow = flags.contains("--debug-flow");
      worker.debugUntil = values["--debug-until"];
      return GameTest::executeWorker(worker);
    }
    const bool groupWorker = flags.contains("--lane-group-worker");
    if (groupWorker) {
      if (!flags.contains("--control-stdin") || !values.contains("--run-id") ||
          !values.contains("--group-root") || !flags.contains("--multi"))
        throw GameTest::Error(GameTest::ExitPackage, "package",
                              "Lane group requires parent identifiers and control channel");
      GameTest::waitForGroupStart();
    } else if (values.contains("--group-root") || values.contains("--group-generation") ||
               values.contains("--group-denied"))
      throw GameTest::Error(GameTest::ExitPackage, "package", "Group options are internal");
    // 内部组通道由父进程持续排空，生命周期和输入账本不能经过可丢弃的输出队列。
    if (!groupWorker) GameTest::startConsoleOutput();
    GameTest::RunOptions options;
    options.debugFlow = flags.contains("--debug-flow");
    options.debugUntil = values["--debug-until"];
    options.probe = values.contains("--probe");
    options.directory = values.value(options.probe ? "--probe" : "--run");
    options.output = values.value("--output", QDir::current().filePath("game-results"));
    options.modelsRoot = values["--models-root"];
    options.image = values["--image"];
    options.allowInput = flags.contains("--allow-input");
    options.useVm = flags.contains("--vm");
    options.multi = flags.contains("--multi");
    options.targets = values["--targets"];
    options.readControl = flags.contains("--control-stdin");
    options.groupWorker = groupWorker;
    options.groupRoot = values["--group-root"];
    options.groupRunId = values["--run-id"];
    options.groupGeneration = values.value("--group-generation", "0").toInt();
    for (const auto &id : values["--group-denied"].split(',', Qt::SkipEmptyParts))
      options.groupDeniedTargets.insert(id);
    QString readError;
    if (values.contains("--baseline") && values.contains("--rerun-failed"))
      throw GameTest::Error(GameTest::ExitPackage, "package",
                            "Choose --baseline or --rerun-failed");
    if (values.contains("--gates") &&
        !GameTest::readJsonObject(values["--gates"], 1024 * 1024, &options.gates, &readError))
      throw GameTest::Error(GameTest::ExitPackage, "package", readError);
    if (values.contains("--params") &&
        !GameTest::readJsonObject(values["--params"], 1024 * 1024, &options.parameterOverrides,
                                  &readError))
      throw GameTest::Error(GameTest::ExitPackage, "package", readError);
    options.profileOverride = values.value("--profile");
    if (values.contains("--source") &&
        !GameTest::readJsonObject(values["--source"], 1024 * 1024, &options.sourceOverride,
                                  &readError))
      throw GameTest::Error(GameTest::ExitPackage, "package", readError);
    const QString baselinePath = values.value("--rerun-failed", values.value("--baseline"));
    if (!baselinePath.isEmpty()) {
      if (!GameTest::readJsonObject(baselinePath, 16 * 1024 * 1024, &options.baseline, &readError))
        throw GameTest::Error(GameTest::ExitPackage, "package",
                              "Invalid baseline summary: " + readError);
      GameTest::validateSummaryV2(options.baseline);
      options.rerunFailed = values.contains("--rerun-failed");
    }
    if (values.contains("--rerun-policy")) {
      if (!options.rerunFailed)
        throw GameTest::Error(GameTest::ExitPackage, "package",
                              "--rerun-policy requires --rerun-failed");
      if (!GameTest::parseRerunPolicy(values["--rerun-policy"], &options.rerunPolicy))
        throw GameTest::Error(GameTest::ExitPackage, "package",
                              "--rerun-policy must be strict or final");
    }
    if (options.multi && values.contains("--profile"))
      throw GameTest::Error(GameTest::ExitPackage, "package",
                            "Use per-target profile for multi runs");
    if (options.multi && values.contains("--source"))
      throw GameTest::Error(GameTest::ExitPackage, "package",
                            "Use targets for multi source overrides");
    if (options.multi) {
      if (options.targets.isEmpty())
        throw GameTest::Error(GameTest::ExitPackage, "package", "--multi requires --targets");
      if (!options.image.isEmpty())
        throw GameTest::Error(GameTest::ExitPackage, "package", "--multi does not support --image");
      bool validMulti = false;
      options.repeat = values.value("--repeat", "1").toInt(&validMulti);
      if (!validMulti || options.repeat < 1 || options.repeat > 1000)
        throw GameTest::Error(GameTest::ExitPackage, "package", "--repeat must be 1..1000");
      return GameTest::runMulti(options, g_cancelled);
    }
    if (!options.targets.isEmpty())
      throw GameTest::Error(GameTest::ExitPackage, "package", "--targets requires --multi");
    bool valid = false;
    options.repeat = values.value("--repeat", "1").toInt(&valid);
    if (!valid || options.repeat < 1 || options.repeat > 1000)
      throw GameTest::Error(GameTest::ExitPackage, "package", "--repeat must be 1..1000");
    if (options.probe && options.image.isEmpty())
      throw GameTest::Error(GameTest::ExitPackage, "package",
                            "--probe requires --image and cannot send real input");
    return GameTest::runSuite(options, g_cancelled);
  } catch (const GameTest::Error &error) {
    QJsonObject diagnostic{
        {"exitCode", error.code}, {"kind", error.kind}, {"message", error.message}};
    if (const auto *input = dynamic_cast<const GameTest::PackageInputError *>(&error))
      diagnostic["details"] = input->details;
    writer.event(GameTest::Protocol::kError, diagnostic);
    return error.code;
  } catch (const std::exception &error) {
    writer.event(GameTest::Protocol::kError,
                 {{"exitCode", 6}, {"kind", "capability"}, {"message", error.what()}});
    return 6;
  }
}

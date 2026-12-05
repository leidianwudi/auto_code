#include "target_recovery.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QThread>
#include <thread>

#include "game_automation/capability/util/command_runner.h"
#include "game_types.h"

namespace GameTest {
namespace {
bool probe(const QStringList &command, int timeout, const std::atomic_bool &cancelled,
           QString *error, const std::atomic_bool *secondary = nullptr) {
  if (command.isEmpty()) return true;
  const auto previous = commandCancellation();
  const auto previousSecondary = commandCancellationSecondary();
  setCommandCancellation(&cancelled, secondary);
  struct Scope {
    const std::atomic_bool *previous;
    const std::atomic_bool *secondary;
    ~Scope() { setCommandCancellation(previous, secondary); }
  } scope{previous, previousSecondary};
  try {
    runCommand(command.first(), command.mid(1), timeout, "target lifecycle", 1024 * 1024, 4096);
    return true;
  } catch (const Error &failure) {
    if (error) *error = failure.message;
    return false;
  }
}
}  // namespace
TargetRecovery TargetRecovery::parse(const QJsonObject &config) {
  TargetRecovery result;
  for (auto it = config.begin(); it != config.end(); ++it)
    if (it.key() != "healthCommand" && it.key() != "restartCommand" &&
        it.key() != "restartAttempts" && it.key() != "healthTimeoutMs" &&
        it.key() != "healthIntervalMs")
      throw Error(ExitPackage, "package", "Unknown targetHealth field: " + it.key());
  auto command = [&](const QString &name) {
    QStringList parts;
    if (config.contains(name) && !config[name].isArray())
      throw Error(ExitPackage, "package", name + " must be an array");
    for (const auto &value : config[name].toArray()) {
      if (!value.isString() || value.toString().isEmpty())
        throw Error(ExitPackage, "package", name + " requires nonempty strings");
      parts << value.toString();
    }
    return parts;
  };
  result.health = command("healthCommand");
  result.restart = command("restartCommand");
  auto integer = [&](const QString &key, int fallback, int low, int high) {
    if (!config.contains(key)) return fallback;
    const auto value = config[key];
    if (!value.isDouble() || value.toDouble() != value.toInt(-1) || value.toInt() < low ||
        value.toInt() > high)
      throw Error(ExitPackage, "package", "Invalid targetHealth/" + key);
    return value.toInt();
  };
  result.attempts = integer("restartAttempts", result.restart.isEmpty() ? 0 : 1, 0, 5);
  result.timeoutMs = integer("healthTimeoutMs", 5000, 100, 60000);
  result.intervalMs = integer("healthIntervalMs", 1000, 100, 60000);
  if (!result.restart.isEmpty() && result.health.isEmpty())
    throw Error(ExitPackage, "package",
                "restartCommand requires healthCommand to verify readiness");
  return result;
}

QJsonObject runWithTargetRecovery(const TargetRecovery &policy, const QString &directory,
                                  const QString &attemptId, std::atomic_bool &cancelled,
                                  const TargetAttempt &execute) {
  QJsonArray crashes;
  int restarts = 0;
  QString output = directory;
  QString physicalAttempt = attemptId;
  QJsonObject result;
  for (;;) {
    std::atomic_bool stop{false}, activeCancelled{cancelled.load()}, lost{false};
    QString healthError;
    std::thread monitor;
    if (!policy.health.isEmpty())
      monitor = std::thread([&] {
        QElapsedTimer clock;
        clock.start();
        qint64 next = 0;
        while (!stop) {
          if (cancelled) activeCancelled = true;
          if (!activeCancelled && !lost && clock.elapsed() >= next) {
            if (!probe(policy.health, policy.timeoutMs, stop, &healthError, &cancelled) && !stop &&
                !cancelled) {
              lost = true;
              activeCancelled = true;
            }
            next = clock.elapsed() + policy.intervalMs;
          }
          QThread::msleep(5);
        }
      });
    struct MonitorScope {
      std::atomic_bool &stop;
      std::thread &thread;
      ~MonitorScope() {
        stop = true;
        if (thread.joinable()) thread.join();
      }
    } monitorScope{stop, monitor};
    try {
      result =
          execute(output, physicalAttempt, policy.health.isEmpty() ? cancelled : activeCancelled);
    } catch (...) {
      stop = true;
      throw;
    }
    stop = true;
    if (monitor.joinable()) monitor.join();
    // 成功返回也必须检查目标存活，避免将游戏已退出的最后一帧当作通过。
    const bool crashed = !cancelled && !policy.health.isEmpty() &&
                         (lost || !probe(policy.health, policy.timeoutMs, cancelled, &healthError));
    if (!crashed) break;
    crashes.append(QJsonObject{{"attemptId", physicalAttempt},
                               {"resultDirectory", output},
                               {"failure", result["failure"]},
                               {"health", healthError}});
    if (restarts >= policy.attempts || policy.restart.isEmpty()) {
      result["failure"] = QJsonObject{{"kind", "recovery_exhausted"}, {"message", healthError}};
      result["exitCode"] = ExitEnvironment;
      result["status"] = statusFor(ExitEnvironment);
      break;
    }
    QElapsedTimer ready;
    ready.start();
    QString error;
    ++restarts;
    bool healthy = probe(policy.restart, policy.timeoutMs, cancelled, &error);
    while (healthy && !cancelled && ready.elapsed() < policy.timeoutMs) {
      const int remaining = int(policy.timeoutMs - ready.elapsed());
      if (probe(policy.health, remaining, cancelled, &error)) break;
      if (ready.elapsed() >= policy.timeoutMs) {
        healthy = false;
        break;
      }
      for (int wait = 0; wait < 100 && !cancelled; wait += 5) QThread::msleep(5);
    }
    if (ready.elapsed() >= policy.timeoutMs) healthy = false;
    if (cancelled) {
      const int code = aggregateCode(result["exitCode"].toInt(), ExitCancelled);
      result["exitCode"] = code;
      result["status"] = statusFor(code);
      if (result["failure"].toObject().isEmpty())
        result["failure"] =
            QJsonObject{{"kind", "cancelled"}, {"message", "Target recovery cancelled"}};
      break;
    }
    if (!healthy) {
      result["failure"] =
          QJsonObject{{"kind", "recovery_exhausted"},
                      {"message", error.isEmpty() ? "Target readiness deadline exceeded" : error}};
      result["exitCode"] = ExitEnvironment;
      result["status"] = statusFor(ExitEnvironment);
      break;
    }
    physicalAttempt = attemptId + "|restart-" + QString::number(restarts);
    output = directory + "/restart-" + QString::number(restarts);
  }
  result["crashCount"] = crashes.size();
  result["recoveryAttempt"] = restarts;
  result["recovered"] = !crashes.isEmpty() && result["exitCode"].toInt() == 0;
  if (!crashes.isEmpty()) {
    result["crashes"] = crashes;
    result["lastCrashSignature"] = crashes.last().toObject()["health"];
    if (result["failure"].toObject()["kind"] == "recovery_exhausted")
      result["baselineRestored"] = false;
  }
  return result;
}
}  // namespace GameTest

#include "command_runner.h"

#include <windows.h>

#include <QElapsedTimer>
#include <QProcess>
#include <algorithm>

#include "game_automation/runner/game_types.h"

namespace GameTest {
namespace {
thread_local const std::atomic_bool *g_cancelled = nullptr;
thread_local const std::atomic_bool *g_secondary = nullptr;

/// @brief 在生成诊断文本前替换命令行中的已知敏感值（-gp/-gu）。
QString redact(const QString &text, const QStringList &arguments) {
  QString result = text;
  for (int index = 1; index < arguments.size(); ++index)
    if ((arguments[index - 1] == "-gp" || arguments[index - 1] == "-gu") &&
        !arguments[index].isEmpty())
      result.replace(arguments[index], "[redacted]");
  return result;
}

[[noreturn]] void stopProcess(QProcess &process, int code, const QString &kind,
                              const QString &message) {
  if (process.state() != QProcess::NotRunning) {
    process.kill();
    process.waitForFinished(1000);
  }
  throw Error(code, kind, message);
}
}  // namespace

void setCommandCancellation(const std::atomic_bool *cancelled, const std::atomic_bool *secondary) {
  g_cancelled = cancelled;
  g_secondary = secondary;
}
const std::atomic_bool *commandCancellationSecondary() { return g_secondary; }

const std::atomic_bool *commandCancellation() { return g_cancelled; }

QByteArray runCommand(const QString &program, const QStringList &arguments, int timeoutMs,
                      const QString &stage, qint64 stdoutLimit, qint64 stderrTailLimit) {
  QProcess process;
  process.setProgram(program);
  process.setArguments(arguments);
  process.setProcessChannelMode(QProcess::SeparateChannels);
  // adb 是控制台程序，后台运行时不应闪出控制台窗口。
  process.setCreateProcessArgumentsModifier(
      [](QProcess::CreateProcessArguments *args) { args->flags |= CREATE_NO_WINDOW; });
  QElapsedTimer clock;
  clock.start();
  process.start();
  if (!process.waitForStarted(std::min(5000, timeoutMs)))
    throw Error(ExitEnvironment, "command_start", stage + ": cannot start " + program);

  QByteArray output;
  QByteArray diagnostics;
  bool diagnosticsTruncated = false;
  const auto cancellation = commandCancellation();
  while (process.state() != QProcess::NotRunning) {
    if ((cancellation && cancellation->load()) || (g_secondary && g_secondary->load()))
      stopProcess(process, ExitEnvironment, "command_cancelled", stage + ": cancelled");
    const qint64 remaining = timeoutMs - clock.elapsed();
    if (remaining <= 0)
      stopProcess(process, ExitEnvironment, "command_timeout",
                  stage + ": timed out after " + QString::number(timeoutMs) + " ms");
    process.waitForReadyRead(int(std::min<qint64>(remaining, 50)));
    const QByteArray chunk = process.readAllStandardOutput();
    if (!chunk.isEmpty()) {
      if (output.size() + chunk.size() > stdoutLimit)
        stopProcess(process, ExitEnvironment, "command_output",
                    stage + ": output exceeds " + QString::number(stdoutLimit) + " bytes");
      output += chunk;
    }
    const QByteArray errors = process.readAllStandardError();
    if (!errors.isEmpty()) {
      diagnostics += errors;
      if (diagnostics.size() > stderrTailLimit) {
        diagnosticsTruncated = true;
        diagnostics = diagnostics.right(int(std::max<qint64>(0, stderrTailLimit)));
      }
    }
  }
  const QByteArray finalOutput = process.readAllStandardOutput();
  if (output.size() + finalOutput.size() > stdoutLimit)
    throw Error(ExitEnvironment, "command_output",
                stage + ": output exceeds " + QString::number(stdoutLimit) + " bytes");
  output += finalOutput;
  const QByteArray finalErrors = process.readAllStandardError();
  if (!finalErrors.isEmpty()) {
    diagnostics += finalErrors;
    if (diagnostics.size() > stderrTailLimit) {
      diagnosticsTruncated = true;
      diagnostics = diagnostics.right(int(std::max<qint64>(0, stderrTailLimit)));
    }
  }
  if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
    QString detail = QString::fromUtf8(diagnostics).trimmed();
    if (detail.isEmpty()) detail = QString::fromUtf8(output).trimmed();
    detail = redact(detail, arguments);
    if (diagnosticsTruncated) detail.prepend("[stderr truncated] ");
    if (detail.isEmpty()) detail = "command failed";
    throw Error(ExitEnvironment, "command_failed", stage + ": " + detail.left(512));
  }
  return output;
}
}  // namespace GameTest

#include "command_runner.h"

#include <windows.h>

#include <QProcess>

#include "game_automation/runner/game_types.h"

namespace GameTest {
QByteArray runCommand(const QString &program, const QStringList &arguments, int timeoutMs,
                      const QString &stage) {
  QProcess process;
  process.setProgram(program);
  process.setArguments(arguments);
  process.setProcessChannelMode(QProcess::SeparateChannels);
  // adb 是控制台程序，后台运行时不应闪出控制台窗口。
  process.setCreateProcessArgumentsModifier(
      [](QProcess::CreateProcessArguments *args) { args->flags |= CREATE_NO_WINDOW; });
  process.start();
  if (!process.waitForStarted(5000))
    throw Error(ExitEnvironment, "environment", stage + ": cannot start " + program);
  if (!process.waitForFinished(timeoutMs)) {
    process.kill();
    process.waitForFinished(1000);
    throw Error(ExitEnvironment, "environment",
                stage + ": timed out after " + QString::number(timeoutMs) + " ms");
  }
  const QByteArray output = process.readAllStandardOutput();
  if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
    QString detail = QString::fromUtf8(process.readAllStandardError()).trimmed();
    if (detail.isEmpty()) detail = QString::fromUtf8(output).trimmed();
    for (int index = 1; index < arguments.size(); ++index)
      if ((arguments[index - 1] == "-gp" || arguments[index - 1] == "-gu") &&
          !arguments[index].isEmpty())
        detail.replace(arguments[index], "[redacted]");
    throw Error(ExitEnvironment, "environment", stage + ": " + detail.left(512));
  }
  if (output.size() > 64 * 1024 * 1024)
    throw Error(ExitEnvironment, "environment", stage + ": output exceeds 64 MiB");
  return output;
}
}  // namespace GameTest

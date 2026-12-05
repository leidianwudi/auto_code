#pragma once
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <atomic>

#include "game_automation/runner/game_types.h"

namespace GameTest {
/// @brief 后台只读 runner 查询，持续排空输出并限时取消，不创建或交接设备控制会话。
inline QJsonObject runnerQuery(const QString &runner, const QStringList &arguments, int timeoutMs,
                               const std::atomic_bool *cancelled = nullptr,
                               bool allowReportFailure = false) {
  QProcess process;
  process.start(runner, arguments);
  QElapsedTimer clock;
  clock.start();
  QByteArray output, errors;
  while (process.state() != QProcess::NotRunning) {
    process.waitForFinished(50);
    output += process.readAllStandardOutput();
    errors += process.readAllStandardError();
    if ((cancelled && cancelled->load()) || clock.elapsed() > timeoutMs ||
        output.size() > 4 * 1024 * 1024 || errors.size() > 128 * 1024) {
      process.kill();
      process.waitForFinished(1000);
      const bool stopped = cancelled && cancelled->load();
      const bool limited = output.size() > 4 * 1024 * 1024 || errors.size() > 128 * 1024;
      throw Error(stopped ? ExitCancelled : (limited ? ExitEnvironment : ExitTimeout),
                  stopped ? "query.cancelled" : (limited ? "query.limit" : "query.timeout"),
                  stopped ? QStringLiteral("查询已取消")
                          : (limited ? QStringLiteral("查询输出超过容量限制")
                                     : QStringLiteral("查询超过预算，请检查 runner 与设备状态")));
    }
  }
  output += process.readAllStandardOutput();
  QJsonObject result;
  for (const auto &line : output.split('\n')) {
    const auto value = QJsonDocument::fromJson(line).object();
    if (!value.isEmpty()) result = value;
  }
  if (process.exitStatus() != QProcess::NormalExit ||
      (process.exitCode() != 0 && !allowReportFailure) || result.isEmpty())
    throw Error(ExitEnvironment, "query.failed",
                QStringLiteral("只读查询失败：") +
                    result.value("message").toString(process.errorString() + " " +
                                                     QString::fromUtf8(errors.right(2048))));
  return result;
}
}  // namespace GameTest

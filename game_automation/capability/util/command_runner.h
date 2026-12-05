#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <atomic>

namespace GameTest {
/// @brief 外部命令的线程级取消标志；worker 绑定游戏上下文后可协作停止。
void setCommandCancellation(const std::atomic_bool *cancelled,
                            const std::atomic_bool *secondary = nullptr);
const std::atomic_bool *commandCancellationSecondary();
const std::atomic_bool *commandCancellation();

/// @brief 同步运行外部命令并按块执行配额；超时、取消和输出超限分别归类。
/// @param stdoutLimit 允许接收的 stdout 上限；截图等二进制结果必须完整。
/// @param stderrTailLimit 仅保留 stderr 尾部用于诊断，超出部分丢弃并标记截断。
QByteArray runCommand(const QString &program, const QStringList &arguments, int timeoutMs,
                      const QString &stage, qint64 stdoutLimit = 64LL * 1024 * 1024,
                      qint64 stderrTailLimit = 64LL * 1024);
}  // namespace GameTest

#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

namespace GameTest {
/// @brief 同步运行外部命令并收集 stdout；超时、启动失败或非零退出转为环境错误。
QByteArray runCommand(const QString &program, const QStringList &arguments, int timeoutMs,
                      const QString &stage);
}  // namespace GameTest

#pragma once

#include <QJsonObject>

namespace GameTest {
/// @brief 当前进程的 CPU 内存、句柄及各 DXGI 适配器显存预算；不读取游戏进程。
QJsonObject processMetrics();
}  // namespace GameTest

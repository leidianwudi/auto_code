#pragma once
#include <QString>

namespace GameTest {
/// @brief 显式交互会话；首条 connect 后持有设备租约，退出时释放。
int runDeviceSession(const QString &configuration, const QString &output, bool allowInput);
}  // namespace GameTest

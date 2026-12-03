#pragma once

#include <QStringList>

namespace GameTest {
class GameContext;
/// @brief 将通用能力绑定到当前尝试，游戏业务保留在脚本包。
void registerGameApi(GameContext &context);
/// @brief 返回当前构建实际具备的函数名，供 IDE 和预检发现。
QStringList gameFunctions();
}  // namespace GameTest

#pragma once

#include <QString>

namespace GameTest {
/// @brief 独立离线调参进程：JSONL 请求复用模型会话，不运行脚本或真实输入。
int runProbeSession(const QString &directory);
}  // namespace GameTest

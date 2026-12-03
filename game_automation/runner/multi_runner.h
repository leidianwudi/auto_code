#pragma once

#include <atomic>

#include "worker_supervisor.h"

namespace GameTest {
/// @brief --multi：同一用例在多个 ADB/VM 目标上并发执行，单进程共享运行时。
int runMulti(const RunOptions &options, std::atomic_bool &cancelled);
}  // namespace GameTest

#pragma once
#include <QJsonArray>
#include <atomic>

#include "worker_supervisor.h"

namespace GameTest {
/// @brief 多路共享一个子进程，父进程看护原生阻塞、输入释放、缺失终态和一次组恢复。
int superviseLaneGroup(const RunOptions &options, const QString &root, const QString &runId,
                       const QJsonArray &plan, std::atomic_bool &cancelled);
/// @brief 子进程在加入 Job 前只接受 start 握手，不能开始设备操作。
void waitForGroupStart();
}  // namespace GameTest

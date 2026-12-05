#pragma once

#include <QString>
#include <atomic>
#include <memory>

#include "case_package.h"

namespace GameTest {
class DetectorPool;
/// @brief 内部 worker 参数，由父进程创建且独立于用户的批量 CLI。
struct WorkerOptions {
  bool debugFlow = false;
  QString debugUntil;
  QString directory;
  QString output;
  QString runId;
  QString attemptId;
  QString taskId;
  QString targetId;
  QString image;
  int attempt = 1;
  bool allowInput = false;
  bool useVm = false;
  bool recoveryOnly = false;
  /// @brief 由 supervisor 显式开启父控制握手；不按 stdin 文件类型推断。
  bool controlStdin = false;
  /// @brief 进程内 lane：跳过父进程握手，输入账本本地确认。
  bool inProcess = false;
  bool groupManaged = false;
  std::shared_ptr<DetectorPool> detectorPool;
  std::atomic_bool *cancelled = nullptr;
  int attemptTimeoutMs = 0;
  bool cleanupFunctions = true;
};
/// @brief 当前进程执行单次尝试，异常也尽量持久化结果。
int executeWorker(const WorkerOptions &options);
}  // namespace GameTest

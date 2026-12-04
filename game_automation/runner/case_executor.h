#pragma once

#include <QString>

#include "case_package.h"

namespace GameTest {
/// @brief 内部 worker 参数，由父进程创建且独立于用户的批量 CLI。
struct WorkerOptions {
  QString directory;
  QString output;
  QString runId;
  QString attemptId;
  QString image;
  int attempt = 1;
  bool allowInput = false;
  bool useVm = false;
  bool recoveryOnly = false;
};
/// @brief 当前进程执行单次尝试，异常也尽量持久化结果。
int executeWorker(const WorkerOptions &options);
}  // namespace GameTest

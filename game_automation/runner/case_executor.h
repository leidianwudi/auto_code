#pragma once

#include <QString>

#include <atomic>
#include <functional>

#include "case_package.h"

namespace GameTest {
class GameContext;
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
/// @brief 单进程多 lane 的一次执行参数；package 已按目标覆盖 source。
struct LaneOptions {
  CasePackage package;
  QString output;
  QString runId;
  QString attemptId;
  QString image;
  int attempt = 1;
  bool allowInput = false;
  bool useVm = false;
  bool recoveryOnly = false;
  /// @brief 在脚本开始前注入共享资源（如多 lane 共享检测器）。
  std::function<void(GameContext &)> configure;
};
/// @brief 当前进程执行单次尝试，异常也尽量持久化结果。
int executeWorker(const WorkerOptions &options);
/// @brief 当前进程执行一个 lane；不读写父进程 stdin，输入账本由本进程确认。
QJsonObject executeLane(const LaneOptions &options, std::atomic_bool &cancelled);
}  // namespace GameTest

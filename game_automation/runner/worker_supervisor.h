#pragma once

#include <QJsonObject>
#include <QString>
#include <atomic>

#include "run_support.h"

namespace GameTest {
/// @brief 用户运行参数；多游戏差异仍由各自 package 声明。
struct RunOptions {
  QString directory;
  QString output;
  QString modelsRoot;
  QString image;
  QString targets;
  QJsonObject sourceOverride;
  QString profileOverride;
  QJsonObject gates;
  QJsonObject baseline;
  QString targetId;
  RerunPolicy rerunPolicy = RerunPolicy::Strict;
  bool rerunFailed = false;
  /// @brief 只有显式 --control-stdin 才读取 stdin；普通批处理 stdin 一律忽略。
  bool readControl = false;
  bool emitSummary = true;
  int repeat = 1;
  bool allowInput = false;
  bool useVm = false;
  bool probe = false;
  bool multi = false;
};
/// @brief 串行执行整个 suite，按尝试看护并生成 JSON/HTML 汇总。
int runSuite(const RunOptions &options, std::atomic_bool &cancelled,
             QJsonObject *summaryOut = nullptr);
}  // namespace GameTest

#pragma once

#include <QJsonObject>
#include <QString>
#include <atomic>

namespace GameTest {
/// @brief 用户运行参数；多游戏差异仍由各自 package 声明。
struct RunOptions {
  QString directory;
  QString output;
  QString modelsRoot;
  QString image;
  QString targets;
  QJsonObject sourceOverride;
  QJsonObject gates;
  QJsonObject baseline;
  QString targetId;
  bool rerunFailed = false;
  bool readControl = true;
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

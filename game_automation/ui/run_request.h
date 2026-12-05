#pragma once
#include <QStringList>

namespace GameTest {
/// @brief 一次运行的值对象；临时覆盖只属于该请求，不写回源码页的手工配置。
struct RunRequest {
  enum class SourceKind { PackageDefault, SourceOverride, TargetsFile };
  QString caseDirectory, launchDirectory, runner, targetPath, parameterPath, until, profile;
  SourceKind sourceKind = SourceKind::PackageDefault;
  int repeat = 1;
  bool debug = false, allowInput = false;

  /// @brief 设备覆盖类型显式决定 CLI 参数，调试开关不承担文件类型判断。
  QStringList arguments() const {
    QStringList result;
    if (sourceKind == SourceKind::SourceOverride)
      result << "--source" << targetPath;
    else if (sourceKind == SourceKind::TargetsFile)
      result << "--multi" << "--targets" << targetPath;
    if (!profile.isEmpty()) result << "--profile" << profile;
    if (debug) {
      result << "--debug-flow";
      if (!until.isEmpty()) result << "--debug-until" << until;
    }
    if (!parameterPath.isEmpty()) result << "--params" << parameterPath;
    if (repeat > 1) result << "--repeat" << QString::number(repeat);
    if (allowInput) result << "--allow-input";
    return result;
  }
};
}  // namespace GameTest

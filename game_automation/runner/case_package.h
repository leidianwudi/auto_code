#pragma once

#include <QJsonObject>
#include <QStringList>

namespace GameTest {
/// @brief 已校验的游戏无关用例包；配置和脚本均保持为只读输入。
class CasePackage {
public:
  /// @brief 加载 manifest/case，校验版本、入口、资产及 profile。
  static CasePackage load(const QString &directory);
  /// @brief 应用显式 profile（目标可覆盖用例默认），拒绝缺失标定。
  void applyProfile(const QString &name);
  /// @brief 将包内相对路径规范化，拒绝逃逸、符号链接逃逸和缺失资产。
  QString resolve(const QString &relative) const;
  /// @brief 枚举单包或 suite 的直接子包，顺序稳定且不隐式递归目录。
  static QStringList discover(const QString &directory);
  /// @brief 返回经过范围检查的阶段预算。
  int timeout(const QString &phase, int fallback) const;

  QString snapshotId;
  QString root;
  QString id;
  QString gameId;
  QString profile;
  QJsonObject manifest;
  QJsonObject config;
};
}  // namespace GameTest

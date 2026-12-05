#pragma once
#include <QJsonObject>

namespace GameTest {
/// @brief 当前 profile 的资产视图，字段更新沿用不可变图片路径和稳定引用 ID。
class VisualAssets {
public:
  static QJsonObject effective(const QJsonObject &config);
  /// @brief 显示名变更不改引用 ID；删除前检查流程文件和当前缓冲中的实际引用。
  static bool edit(QJsonObject &config, const QString &root, const QString &action,
                   const QString &id, const QJsonObject &changes, const QJsonObject &draft,
                   QString *error);
};
}  // namespace GameTest

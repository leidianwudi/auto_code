#pragma once
#include <QJsonObject>
#include <QStringList>

namespace GameTest {
/// @brief 通过公开命令枚举雷电实例，设备串号必须来自实际 ADB 查询。
class LdPlayerProvider {
public:
  /// @brief 只读查找常见目录和卸载登记，不启动实例或修改系统设置。
  static QStringList installations();
  /// @brief 返回安装、实例和在线设备；关联不明确时保留为空，由用户选择。
  static QJsonObject inspect(const QString &directory);
  /// @brief 仅响应用户选择的实例启动，不修改实例配置或关闭其他实例。
  /// @brief 一次读取设备状态，并按目标只读枚举应用；不获取输入控制权。
  static QJsonObject inspectTargets(const QJsonObject &request);
  static void launch(const QString &directory, int index);
  /// @brief 解析 list2，保留中文名称和未启动实例，拒绝畸形记录。
  static QJsonArray parseInstances(const QString &output);
};
}  // namespace GameTest

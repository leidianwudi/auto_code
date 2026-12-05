#pragma once
#include <QJsonObject>
#include <QString>
namespace GameTest {
/// @brief 本机设备选择与用例资产分离；安装/实例提供稳定身份，用例路径隔离运行参数。
class DeviceWorkspaceSettings {
public:
  /// @brief 安装目录和实例编号只决定本机设置键，不代表物理设备或执行租约身份。
  static QString identity(const QString &installation, int index);
  /// @brief 同一设备在不同用例中的参数和分辨率方案分别恢复。
  static QJsonObject load(const QString &identity, const QString &casePath);
  /// @brief 只写本机设置，不向项目配置写入路径和串号。
  static void save(const QString &identity, const QString &casePath, const QJsonObject &state);
};
}  // namespace GameTest

/**
 * @file device_workspace_settings.cpp
 * @brief 保存本机设备显示映射和用例覆盖，设置键不能代替执行层物理互斥身份。
 */
#include "device_workspace_settings.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QJsonDocument>
#include <QSettings>
namespace GameTest {
namespace {
QString digest(const QString &value) {
  return QString::fromLatin1(
      QCryptographicHash::hash(value.toUtf8(), QCryptographicHash::Sha256).toHex());
}
/// @brief 同一设备在不同用例使用独立设置，避免参数和方案跨游戏串用。
QString key(const QString &id, const QString &path) {
  return "gamedev/devices/" + id + '/' + digest(QDir::cleanPath(path).toLower());
}
}  // namespace
QString DeviceWorkspaceSettings::identity(const QString &installation, int index) {
  return digest(QDir::cleanPath(installation).toLower() + ':' + QString::number(index));
}
/// @brief 缺失或损坏设置按空配置恢复，由界面继续做范围及类型校验。
QJsonObject DeviceWorkspaceSettings::load(const QString &id, const QString &casePath) {
  QSettings settings(QCoreApplication::organizationName().isEmpty()
                         ? QStringLiteral("AutoCode")
                         : QCoreApplication::organizationName(),
                     QStringLiteral("GameTest"));
  return QJsonDocument::fromJson(settings.value(key(id, casePath)).toByteArray()).object();
}
void DeviceWorkspaceSettings::save(const QString &id, const QString &casePath,
                                   const QJsonObject &state) {
  QSettings settings(QCoreApplication::organizationName().isEmpty()
                         ? QStringLiteral("AutoCode")
                         : QCoreApplication::organizationName(),
                     QStringLiteral("GameTest"));
  settings.setValue(key(id, casePath), QJsonDocument(state).toJson(QJsonDocument::Compact));
}
}  // namespace GameTest

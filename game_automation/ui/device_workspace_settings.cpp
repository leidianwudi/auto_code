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
QString key(const QString &id, const QString &path) {
  return "gamedev/devices/" + id + '/' + digest(QDir::cleanPath(path).toLower());
}
}  // namespace
QString DeviceWorkspaceSettings::identity(const QString &installation, int index) {
  return digest(QDir::cleanPath(installation).toLower() + ':' + QString::number(index));
}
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

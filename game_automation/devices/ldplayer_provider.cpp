#include "ldplayer_provider.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QStringDecoder>

#include "game_automation/capability/util/command_runner.h"
#include "game_automation/runner/game_types.h"

namespace GameTest {
namespace {
QString consolePath(const QString &root) {
  for (const auto &name : {"ldconsole.exe", "dnconsole.exe"}) {
    const auto path = QDir(root).filePath(name);
    if (QFileInfo::exists(path)) return path;
  }
  return {};
}

/// @brief 从卸载注册表的 DisplayIcon / UninstallString 提取安装目录。
/// 雷电等安装器经常不写 InstallLocation，只把 exe 路径写在 DisplayIcon 里。
QString registryDirectory(QString value) {
  value = value.trimmed();
  if (value.size() >= 2 && value.startsWith('"') && value.endsWith('"'))
    value = value.mid(1, value.size() - 2);
  // DisplayIcon 可能带 ",0" 图标索引；仅当逗号后是数字时截断，避免误伤路径中的逗号。
  const int comma = value.lastIndexOf(',');
  if (comma > 0) {
    bool numeric = false;
    value.mid(comma + 1).trimmed().toInt(&numeric);
    if (numeric) value = value.left(comma);
  }
  const QFileInfo info(value);
  return info.isFile() || value.endsWith(".exe", Qt::CaseInsensitive) ? info.absolutePath()
                                                                      : value;
}
}  // namespace
QStringList LdPlayerProvider::installations() {
  QStringList candidates;
  for (const auto &root : {"C:/", "D:/", "E:/"})
    for (const auto &name : {"LDPlayer/LDPlayer9", "LDPlayer/LDPlayer14", "leidian/LDPlayer9",
                             "leidian/LDPlayer14", "common/leidian/LDPlayer9",
                             "common/leidian/LDPlayer14", "LDPlayer"})
      candidates << QDir(root).filePath(name);
  for (const auto &key :
       {"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall",
        "HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall",
        "HKEY_CURRENT_USER\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall",
        "HKEY_CURRENT_USER\\SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall"}) {
    QSettings registry(QString::fromLatin1(key), QSettings::NativeFormat);
    for (const auto &group : registry.childGroups()) {
      registry.beginGroup(group);
      const QString name = registry.value("DisplayName").toString();
      if (name.contains("LDPlayer", Qt::CaseInsensitive) || name.contains(QStringLiteral("雷电"))) {
        candidates << registry.value("InstallLocation").toString();
        candidates << registryDirectory(registry.value("DisplayIcon").toString());
        candidates << registryDirectory(registry.value("UninstallString").toString());
      }
      registry.endGroup();
    }
  }
  QStringList result;
  for (const auto &candidate : candidates) {
    const QString path = QFileInfo(candidate).canonicalFilePath();
    if (!path.isEmpty() && !consolePath(path).isEmpty() &&
        !result.contains(path, Qt::CaseInsensitive))
      result << path;
  }
  return result;
}
QJsonArray LdPlayerProvider::parseInstances(const QString &output) {
  QJsonArray result;
  QSet<int> seen;
  for (const auto &line : output.split('\n', Qt::SkipEmptyParts)) {
    const auto fields = line.trimmed().split(',');
    // 雷电 9 的 list2 为 index,title,topWindow,bindWindow,androidStarted,pid,
    // vboxPid,width,height,dpi；旧版/测试夹具少 width/height/dpi 三个数值。
    // 名称本身可能含逗号，因此按尾部固定字段数反推名称长度。
    const int trailing = fields.size() >= 10 ? 8 : 5;
    const int nameCount = fields.size() - 1 - trailing;
    if (fields.size() < 7 || nameCount < 1)
      throw Error(ExitEnvironment, "device_discovery", "Invalid list2 record");
    bool valid = false;
    const int index = fields.first().toInt(&valid);
    if (!valid || index < 0 || seen.contains(index))
      throw Error(ExitEnvironment, "device_discovery", "Invalid or duplicate instance index");
    seen.insert(index);
    result.append(QJsonObject{
        {"index", index},
        {"name", fields.mid(1, nameCount).join(',')},
        {"running", fields[fields.size() - trailing + 2].trimmed() == "1"},
        {"pid", fields[fields.size() - trailing + 3].toLongLong()},
        {"serial", ""}});
    if (result.size() > 256) throw Error(ExitEnvironment, "device_discovery", "Too many instances");
  }
  return result;
}
void LdPlayerProvider::launch(const QString &directory, int index) {
  if (index < 0 || index > 10000 || consolePath(directory).isEmpty())
    throw Error(ExitPackage, "device_discovery", "Invalid LDPlayer installation or instance index");
  runCommand(consolePath(directory), {"launch", "--index", QString::number(index)}, 10000,
             "launch LDPlayer instance");
}
QJsonObject LdPlayerProvider::inspect(const QString &directory) {
  const QString root = QFileInfo(directory).canonicalFilePath();
  const QString console = consolePath(root);
  const QString adb = QDir(root).filePath("adb.exe");
  if (root.isEmpty() || console.isEmpty() || !QFileInfo::exists(adb))
    throw Error(ExitEnvironment, "device_discovery",
                "Choose an LDPlayer directory containing console and adb.exe");
  const auto list = runCommand(console, {"list2"}, 5000, "LDPlayer list2");
  QStringDecoder utf8(QStringDecoder::Utf8);
  const QString decoded = utf8.decode(list);
  auto instances = parseInstances(utf8.hasError() ? QString::fromLocal8Bit(list) : decoded);
  const QString output = QString::fromUtf8(runCommand(adb, {"devices", "-l"}, 5000, "adb devices"));
  QJsonArray devices;
  for (const auto &line : output.split('\n')) {
    const auto fields = line.trimmed().split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
    if (fields.size() < 2 || fields.first() == "List" || fields.first().startsWith('*')) continue;
    devices.append(QJsonObject{{"serial", fields[0]}, {"state", fields[1]}});
  }
  QElapsedTimer budget;
  budget.start();
  bool serialQuery = true;
  for (int index = 0; index < instances.size(); ++index) {
    auto item = instances[index].toObject();
    if (item["running"].toBool() && serialQuery && budget.elapsed() < 8000) {
      try {
        const QString serial =
            QString::fromUtf8(runCommand(console,
                                         {"adb", "--index", QString::number(item["index"].toInt()),
                                          "--command", "get-serialno"},
                                         1000, "LDPlayer serial"))
                .trimmed();
        for (const auto &device : devices)
          if (device.toObject()["serial"] == serial && device.toObject()["state"] == "device")
            item["serial"] = serial;
      } catch (const Error &) {
        serialQuery = false;
        // 旧版本未实现串号查询时不猜端口，让界面用设备截图协助绑定。
      }
    }
    instances[index] = item;
  }
  return {{"installation", root},
          {"console", console},
          {"adb", adb},
          {"instances", instances},
          {"devices", devices}};
}
}  // namespace GameTest

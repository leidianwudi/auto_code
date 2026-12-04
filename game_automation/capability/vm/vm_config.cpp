#include "vm_config.h"

#include <QJsonArray>

#include "game_automation/runner/game_types.h"

namespace GameTest {
namespace {
QString placeholder(const QJsonObject &command, const QString &name) {
  if (name == "device") return command["device"].toString();
  if (name == "code") return command["code"].toString();
  if (name == "down") return command["down"].toBool() ? "true" : "false";
  if (name == "x") return QString::number(command["x"].toInt());
  if (name == "y") return QString::number(command["y"].toInt());
  if (name == "dx") return QString::number(command["dx"].toInt());
  if (name == "dy") return QString::number(command["dy"].toInt());
  if (name == "button") return command["button"].toString("left");
  return "{" + name + "}";
}
}  // namespace

VmConfig VmConfig::parse(const QJsonObject &config) {
  VmConfig vm;
  vm.provider = config["provider"].toString().trimmed().toLower();
  if (vm.provider != "vmware" && vm.provider != "virtualbox")
    throw Error(ExitPackage, "package", "vm.provider must be vmware or virtualbox");
  vm.tool = config["path"].toString().trimmed();
  if (vm.tool.isEmpty())
    vm.tool = vm.provider == "vmware" ? QStringLiteral("vmrun") : QStringLiteral("VBoxManage");
  vm.name = config["name"].toString().trimmed();
  if (vm.name.isEmpty())
    throw Error(ExitPackage, "package", "vm.name is required (vmx path or VirtualBox VM name)");
  vm.user = config["user"].toString();
  vm.password = config["password"].toString();
  if (config.contains("userEnv"))
    vm.user = qEnvironmentVariable(config["userEnv"].toString().toUtf8().constData());
  if (config.contains("passwordEnv"))
    vm.password = qEnvironmentVariable(config["passwordEnv"].toString().toUtf8().constData());
  if (vm.provider == "vmware" && (vm.user.isEmpty() || vm.password.isEmpty()))
    throw Error(ExitPackage, "package",
                "vmware capture requires user/userEnv and password/passwordEnv");
  const auto input = config["inputCommand"];
  if (!input.isUndefined()) {
    if (!input.isArray())
      throw Error(ExitPackage, "package", "vm.inputCommand must be an array of strings");
    for (const auto &value : input.toArray()) {
      if (!value.isString() || value.toString().isEmpty())
        throw Error(ExitPackage, "package", "vm.inputCommand must contain nonempty strings");
      vm.inputCommand.append(value.toString());
    }
  }
  const auto timeout = config["timeoutMs"];
  if (!timeout.isUndefined()) {
    if (!timeout.isDouble() || timeout.toInt() < 1000 || timeout.toInt() > 120000 ||
        timeout.toDouble() != timeout.toInt())
      throw Error(ExitPackage, "package", "vm.timeoutMs must be an integer 1000..120000");
    vm.timeoutMs = timeout.toInt();
  }
  return vm;
}

QStringList VmConfig::captureArguments(const QString &outputPath) const {
  if (provider == "virtualbox") return {"controlvm", name, "screenshotpng", outputPath};
  return {"-T", "ws", "-gu", user, "-gp", password, "captureScreen", name, outputPath};
}

QStringList VmConfig::expandInput(const QJsonObject &command) const {
  QStringList result;
  for (const auto &value : inputCommand) {
    QString text = value;
    for (const auto &key : {"device", "code", "down", "x", "y", "dx", "dy", "button"})
      text.replace("{" + QString(key) + "}", placeholder(command, key));
    result.append(text);
  }
  return result;
}
}  // namespace GameTest

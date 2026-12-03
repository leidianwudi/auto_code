#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace GameTest {
/// @brief VM 提供方与命令配置；抓帧走 vmrun/VBoxManage，输入可走原生键盘或外部代理命令。
struct VmConfig {
  QString provider;  ///< vmware / virtualbox
  QString tool;      ///< vmrun 或 VBoxManage 可执行文件
  QString name;      ///< VMware 的 .vmx 路径，VirtualBox 的 VM 名称或 UUID
  QString user;      ///< VMware Tools 访客用户名
  QString password;  ///< VMware Tools 访客密码
  QStringList inputCommand;  ///< 可选外部输入命令模板，[0] 为程序，其余为参数
  int timeoutMs = 15000;

  /// @brief 解析并校验 vm 配置，错误按包错误返回。
  static VmConfig parse(const QJsonObject &config);
  /// @brief 生成截图命令参数，输出文件由调用方创建临时目录。
  QStringList captureArguments(const QString &outputPath) const;
  /// @brief 是否存在外部输入代理命令。
  bool hasInputCommand() const { return !inputCommand.isEmpty(); }
  /// @brief 展开输入命令模板；返回列表首项为程序路径。
  QStringList expandInput(const QJsonObject &command) const;
};
}  // namespace GameTest

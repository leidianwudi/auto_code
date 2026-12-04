#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

#include "game_automation/runner/case_package.h"

namespace GameTest {
/// @brief 后端按真实语义声明输入能力，tap 不被伪装成持续按住。
QStringList backendCapabilities(const QJsonObject &source);
/// @brief 在设备绑定及输入之前检查用例声明的 requiredCapabilities。
void preflightCapabilities(const CasePackage &package, bool imageOverride = false);
/// @brief 供 CLI、编辑器和文档生成器共用的参数与返回值契约。
QJsonArray gameApiDescriptors();
}  // namespace GameTest

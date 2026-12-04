#pragma once

#include <QString>

namespace GameTest {
/// @brief 稳定任务身份：逻辑用例、目标、profile 与轮次；尝试号在任务内单独附加。
QString taskIdentity(const QString &caseId, const QString &targetId, const QString &profile,
                     int round);
/// @brief 任务内一次尝试的稳定身份，不用于结果目录命名。
QString attemptIdentity(const QString &taskId, int attempt);
/// @brief 结果目录使用独立的短名称，避免把逻辑身份直接当作路径。
QString attemptDirectoryName(int round, int attempt);
/// @brief 包在本次显式工作区内的相对选择键，跨运行稳定且不指向工作区外。
QString packageSelectionKey(const QString &workspaceRoot, const QString &packagePath);
/// @brief 无法读取身份时使用的保留内部用例名；仍保留包选择键供修复后重映射。
QString invalidCaseId(const QString &packageKey);
}  // namespace GameTest

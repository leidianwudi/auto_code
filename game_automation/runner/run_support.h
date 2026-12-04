#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <atomic>

#include "case_package.h"

namespace GameTest {
struct RunOptions;
/// @brief 记录复现所需的引擎模式和权限等选项，不将设备凭据写入汇总。
QJsonObject describeRunOptions(const RunOptions &options);
/// @brief 固化包内资产、静态 import 闭包和模型指纹，重试仅使用此副本。
CasePackage freezePackage(const CasePackage &package, const QString &directory,
                          const QJsonObject &sourceOverride = {},
                          const QString &imageOverride = {});
/// @brief 加载已固化包时校验文件及外部模型，避免把修改后的内容当作原运行复现。
void verifySnapshot(const QString &directory);
/// @brief 根据真实设备身份生成跨 runner 租约路径；离线源返回空。
QString resourceLeasePath(const QJsonObject &source);
/// @brief 消费父控制管道；管道断开即取消，普通终端或空设备不受影响。
void pollRunControl(QByteArray &pending, std::atomic_bool &cancelled);
/// @brief 校验门槛配置并以最终计划项统计覆盖率；重试不重复计数。
QJsonObject evaluateGates(const QJsonObject &policy, const QJsonArray &attempts, int scheduled);
/// @brief 串行和并发共用 HTML 汇总，链接到每个目标的结果、快照证据和恢复记录。
void writeRunHtml(const QString &path, const QJsonObject &summary);
/// @brief 对同一 case/target/round 的最终终态进行历史比较。
QJsonObject compareRuns(const QJsonObject &baseline, const QJsonArray &attempts);
/// @brief 失败选择集同时保留目标维度，供 --rerun-failed 使用。
bool wasFailed(const QJsonObject &baseline, const QString &caseId, const QString &targetId);
}  // namespace GameTest

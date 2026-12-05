#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QLockFile>
#include <QString>
#include <QVector>
#include <atomic>
#include <functional>
#include <memory>
#include <vector>

#include "case_package.h"

namespace GameTest {
struct RunOptions;
/// @brief 失败重跑策略：严格结论包含所有尝试，最终结论只看最后一次尝试。
enum class RerunPolicy { Strict, Final };

/// @brief 机器可读策略名，写入 summary.selection。
QString rerunPolicyName(RerunPolicy policy);
/// @brief 解析 CLI 值；未知值返回 false，不隐式回退。
bool parseRerunPolicy(const QString &value, RerunPolicy *policy);

/// @brief 从 v2 summary 中提取本次目标范围内符合策略的失败任务。
struct RerunSelection {
  bool enabled = false;
  RerunPolicy policy = RerunPolicy::Strict;
  QString targetScope;
  QVector<QJsonObject> failedTasks;
  int outOfScopeFailures = 0;
};

/// @brief 记录复现所需的引擎模式和权限等选项，不将设备凭据写入汇总。
QJsonObject describeRunOptions(const RunOptions &options);
/// @brief 固化显式输入清单、静态 import 闭包和模型指纹；staging 完成后原子发布。
CasePackage freezePackage(const CasePackage &package, const QString &directory,
                          const QJsonObject &sourceOverride = {}, const QString &imageOverride = {},
                          const std::atomic_bool *cancelled = nullptr);
/// @brief 加载已固化包时校验文件及外部模型，避免把修改后的内容当作原运行复现。
void verifySnapshot(const QString &directory);
/// @brief 根据真实设备身份生成跨 runner 租约路径；离线源返回空。
QString resourceLeasePath(const QJsonObject &source);
/// @brief 必需传输锁加可选物理身份锁；全部稳定排序获取，任意失败回滚。
QStringList resourceLeasePaths(const QJsonObject &source);
/// @brief 一组设备锁的生命周期；传输身份必需，自定义身份只增加互斥范围。
class ResourceLease {
public:
  /// @brief 根据规范来源生成稳定锁顺序，不使用显示实例名替代实际设备。
  explicit ResourceLease(const QJsonObject &source);
  void setStaleLockTime(int value);
  /// @brief 非阻塞获取所有锁，任意失败释放本次已获取锁，避免部分占用。
  bool tryLock();

private:
  std::vector<std::unique_ptr<QLockFile>> m_locks;
};
/// @brief 仅在显式 --control-stdin 时消费父控制管道；管道断开即取消。
void pollRunControl(QByteArray &pending, std::atomic_bool &cancelled,
                    const std::function<void(const QJsonObject &)> &onMessage = {});
/// @brief 只接受 v2 summary；旧文件直接拒绝并提示重新生成。
void validateSummaryV2(const QJsonObject &summary);
/// @brief 无副作用包检查：资产、模型、profile、后端命令与凭据存在性，不启动设备。
QJsonObject diagnosePackages(const QString &directory, const QString &modelsRoot);
/// @brief 按 taskId 聚合尝试，保留首次失败、严格/最终状态与恢复结论。
QJsonArray buildTaskResults(const QJsonArray &attempts);
/// @brief 根据策略和目标范围构建失败选择集。
RerunSelection buildRerunSelection(const QJsonObject &baseline, RerunPolicy policy,
                                   const QString &targetScope);
/// @brief 当前已加载包匹配的失败任务；身份未知的历史任务忽略 profile。
QVector<QJsonObject> selectedTasksForCase(const RerunSelection &selection, const QString &caseId,
                                          const QString &targetId, const QString &profile);
/// @brief 当前工作区包选择键匹配的失败任务，用于坏包修复后重映射。
QVector<QJsonObject> selectedTasksForPackageKey(const RerunSelection &selection,
                                                const QString &packageKey);
/// @brief 校验 v2 门槛并按计划任务逐项统计覆盖、波动、恢复和断言。
QJsonObject evaluateGates(const QJsonObject &policy, const QJsonArray &attempts,
                          const QStringList &plannedTasks);
/// @brief 串行和并发共用 HTML 汇总，链接到每个任务的结果、尝试链和恢复记录。
void writeRunHtml(const QString &path, const QJsonObject &summary);
/// @brief 对同一 taskId 的最终终态和历史可比性进行比较。
QJsonObject compareRuns(const QJsonObject &baseline, const QJsonArray &attempts,
                        const QJsonObject &currentOptions = {});
}  // namespace GameTest

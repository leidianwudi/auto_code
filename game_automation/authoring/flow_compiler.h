#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QStringList>

namespace GameTest {
/// @brief 编译结果随快照固化，映射供运行错误定位回可视化步骤。
struct FlowCompilation {
  QString source;
  QJsonArray sourceMap;
  QStringList dependencies;
  QStringList capabilities;
};
/// @brief 只编译经过结构和类型检查的流程，绝不通过 eval 解释表单表达式。
class FlowCompiler {
public:
  /// @brief 编辑阶段只校验文档结构，允许尚未选目标或声明变量的步骤。
  static void validateEditable(const QJsonObject &document);
  /// @brief 任意步骤重试会破坏首次失败语义，当前统一关闭；恢复由能力/任务层负责。
  static bool canRetry(const QString &type);
  /// @brief 编辑诊断按步骤汇总业务问题；运行仍走完整流程的严格编译。
  static QJsonArray diagnose(const QJsonObject &document, const QJsonObject &config,
                             const QJsonArray &api, const QString &root, const QString &entryFlow);
  /// @brief 生成确定性的 AC 入口；非法节点、循环、变量和资产引用返回包错误。
  static FlowCompilation compile(const QJsonObject &document, const QJsonObject &config,
                                 const QJsonArray &api = {}, const QString &packageRoot = {},
                                 const QString &entryFlow = "flow.json",
                                 const QMap<QString, QJsonObject> &overrides = {});
  /// @brief 诊断代码用于本地化，原始消息仍保留在问题详情。
  static QString diagnosticMessage(const QString &code, const QString &raw);
  /// @brief 界面和编译器共用动作名称及默认参数。
  static QJsonArray actions();
};
}  // namespace GameTest

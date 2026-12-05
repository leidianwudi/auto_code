#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QStringList>
#include <atomic>
#include <functional>

#include "game_automation/runner/game_types.h"

namespace GameTest {
/// @brief 输入失败保留稳定错误代码及文件/步骤定位，界面文案不承担机器分类。
class PackageInputError : public Error {
public:
  PackageInputError(const QString &kind, const QString &message)
      : Error(ExitPackage, kind, message) {}
  QJsonObject details;  ///< path 为包内相对位置，stepId/flow 在流程引用处补充。
};
/**
 * @brief 一次运行的输入清单，供工作区冻结与 runner 独立校验共用。
 *
 * 包内输入复制到相对位置；外部模型只记录授权路径和摘要。
 * 原始字节与冻结字节分别保留摘要，以支持未保存流程和导入路径改写。
 */
struct PackageInputs {
  static constexpr int MaxFiles = 10000;
  static constexpr qint64 MaxBytes = 512LL * 1024 * 1024;
  QString root;                              ///< 原始用例规范根目录，供报告来源定位使用。
  QMap<QString, QString> files;              ///< 冻结相对路径 → 原始绝对路径。
  QMap<QString, QByteArray> hashes;          ///< 原始文件摘要，用于识别源版本。
  QMap<QString, QByteArray> frozenHashes;    ///< 预期执行字节摘要，包含编辑缓冲与导入改写。
  QMap<QString, QByteArray> replacements;    ///< 需要替换写入的文本，未出现的文件直接分块复制。
  QMap<QString, QString> external;           ///< 模型逻辑文件名 → 授权根目录内的绝对路径。
  QMap<QString, QByteArray> externalHashes;  ///< 外部模型摘要，复制结束及执行前均复核。
  QJsonObject preparationStats;              ///< 编译/摘要测量，不参与确认指纹。
  qint64 collectMs = 0;                      ///< 输入收集耗时，只用于性能记录，不参与确认身份。
  qint64 bytes = 0;                          ///< 包内依赖总大小，不包含原位使用的外部模型。
  using Progress = std::function<void(int, qint64)>;
  /// @brief 默认排除输出、缓存和凭据；显式 manifest.inputs 由调用处单独批准。
  static bool excluded(const QString &relative);
  /// @brief 每个脚本目录就近放置同版本声明，避免深层入口回退到安装目录。
  static QStringList builtinLocations(const QStringList &scripts);
  /**
   * @brief 从入口、流程、静态导入、方案资产和模型构建依赖闭包。
   * @param profiles 本次目标使用的方案集合，另保留包默认方案所需资产。
   * @param overrides 当前编辑缓冲，路径使用规范绝对路径；不修改原文件。
   * @param modelsRoot 允许访问的模型根目录，模型必须位于该目录内。
   * @param cancelled 后台任务取消标记，在读取分块之间检查。
   * @return 带源摘要、冻结摘要和来源映射的输入清单；失败抛出包错误。
   */
  static PackageInputs collect(const QString &root, const QStringList &profiles,
                               const QMap<QString, QJsonObject> &overrides,
                               const QString &modelsRoot,
                               const std::atomic_bool *cancelled = nullptr,
                               const Progress &progress = {},
                               const QStringList &compiledDependencies = {});
  /// @brief 分块复制清单输入，校验冻结字节后原子提交，并发布来源元数据。
  void copyTo(const QString &destination, const std::atomic_bool *cancelled = nullptr,
              const Progress &progress = {}) const;
  /// @brief 输出可持久化的输入身份，供确认指纹及报告原始源码定位使用。
  QJsonObject description() const;
  /// @brief 执行前重新校验包文件和外部模型，不接纳确认之后的新版本。
  static void verify(const QString &directory, const std::atomic_bool *cancelled = nullptr);
};
}  // namespace GameTest

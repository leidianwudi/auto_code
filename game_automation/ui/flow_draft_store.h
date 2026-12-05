#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <memory>
class QLockFile;
namespace GameTest {
/// @brief 每个编辑会话独占恢复文件，草稿只要求结构完整，不要求业务参数已填写。
class FlowDraftStore {
public:
  FlowDraftStore();
  ~FlowDraftStore();
  /// @brief 原子写入独立草稿并持锁；业务参数未完善不会阻止落盘。
  bool save(const QString &source, const QByteArray &digest, const QJsonObject &flow,
            QString *error, const QJsonObject &pendingInputs = {});
  /// @brief 源摘要一致时认领可编辑草稿；外部更新或活跃窗口的草稿不会被覆盖。
  bool restore(const QString &source, const QByteArray &digest, QJsonObject *flow, QString *error,
               const QString &selected = {}, QJsonObject *pendingInputs = nullptr);
  /// @brief 枚举当前源文件的所有草稿，分别报告匹配状态与锁占用状态。
  QJsonArray candidates(const QString &source, const QByteArray &digest) const;
  bool read(const QString &path, QJsonObject *flow, QString *error) const;
  bool remove(const QString &path, QString *error);
  /// @brief 只清理当前会话对应的草稿；外部窗口的恢复文件不受影响。
  void saved(const QString &source);
  /// @brief 重载时留下旧草稿，后续编辑分配新恢复文件。
  void detach();

private:
  QString m_path, m_source;
  std::unique_ptr<QLockFile> m_lock;
};
}  // namespace GameTest

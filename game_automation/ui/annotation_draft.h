#pragma once

#include <QJsonObject>
#include <QStringList>
#include <memory>

class QLockFile;

namespace GameTest {
/// @brief 每个工作区独占一份恢复草稿，原子落盘；崩溃后释放的草稿可由新窗口认领。
class AnnotationDraft {
public:
  AnnotationDraft();
  ~AnnotationDraft();
  /// @brief 写入当前草稿；未分配路径时创建独立文件，避免多个窗口互相覆盖。
  bool save(QJsonObject snapshot, QString *error = nullptr);
  /// @brief 认领并读取恢复文件，不修改原数据集；活跃窗口持有的文件不能重复认领。
  bool load(const QString &path, QJsonObject *snapshot, QString *error = nullptr);
  /// @brief 仅移除本实例已认领的文件，供用户明确放弃或全部导出后调用。
  bool discard();
  QString path() const { return m_path; }
  /// @brief 草稿目录与未被其他活跃窗口认领的候选项。
  static QString directory();
  static QStringList available();

private:
  QString m_path;
  std::unique_ptr<QLockFile> m_lock;
};
}  // namespace GameTest

#pragma once
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QVector>
#include <algorithm>
#include <atomic>

#include "game_automation/authoring/package_inputs.h"
#include "game_automation/common/path_safety.h"

namespace GameTest {
/// @brief 单层树节点的值拷贝，后台枚举不持有或修改界面条目。
struct WorkspaceEntry {
  QString path, name;
  bool folder = false;
};
/// @brief 有界扫描结果；扫描数包含被过滤文件，截断必须在界面明确显示。
struct WorkspaceDirectory {
  QVector<WorkspaceEntry> entries;
  bool truncated = false;
  int scanned = 0;
};
/// @brief 流式读取单层目录；显示数量和扫描数量分别限额，取消在每项读取前检查。
inline WorkspaceDirectory scanWorkspaceDirectory(const QString &directory, const QString &root,
                                                 const std::atomic_bool *cancelled,
                                                 int visibleLimit = 10000, int scanLimit = 20000) {
  WorkspaceDirectory result;
  QDirIterator iterator(directory, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
  while (!(cancelled && cancelled->load()) && iterator.hasNext()) {
    if (result.scanned >= scanLimit || result.entries.size() >= visibleLimit) {
      result.truncated = true;
      break;
    }
    iterator.next();
    ++result.scanned;
    const auto file = iterator.fileInfo();
    const QString relative = QDir(root).relativeFilePath(file.absoluteFilePath());
    if (containsLinkedComponent(file.absoluteFilePath()) || PackageInputs::excluded(relative))
      continue;
    if (file.isDir() || QStringList{"json", "ac"}.contains(file.suffix().toLower()))
      result.entries.append({file.absoluteFilePath(), file.fileName(), file.isDir()});
  }
  // 仅对预算内的条目排序，不再为整个超大目录分配和排序完整列表。
  std::sort(result.entries.begin(), result.entries.end(), [](const auto &left, const auto &right) {
    return left.folder != right.folder ? left.folder : left.name < right.name;
  });
  return result;
}
}  // namespace GameTest

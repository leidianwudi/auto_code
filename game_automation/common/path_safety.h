#pragma once

#include <QDir>
#include <QFileInfo>

namespace GameTest {
/// @brief 在规范化前检查原始路径及其父目录，防止链接/联接被 canonicalFilePath 隐去。
inline bool containsLinkedComponent(const QString &path) {
  if (path.isEmpty()) return false;
  QString current = QFileInfo(path).absoluteFilePath();
  while (!current.isEmpty()) {
    const QFileInfo info(current);
    if (info.isSymLink() || info.isJunction()) return true;
    const QString parent = info.absolutePath();
    if (parent == current) break;
    current = parent;
  }
  return false;
}
}  // namespace GameTest

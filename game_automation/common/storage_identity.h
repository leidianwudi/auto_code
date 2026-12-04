#pragma once

#include <QRegularExpression>
#include <QString>

namespace GameTest {
/// @brief 身份落盘前统一排除 Windows 设备名和尾部点，避免不同身份指向同一目录。
inline bool validStorageComponent(const QString &name) {
  static const QRegularExpression safe("^[A-Za-z0-9][A-Za-z0-9_.-]*$");
  static const QRegularExpression device("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])$");
  return safe.match(name).hasMatch() && !name.endsWith('.') &&
         !device.match(name.section('.', 0, 0).toUpper()).hasMatch();
}
}  // namespace GameTest

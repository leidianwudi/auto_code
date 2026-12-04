#include "task_identity.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>

namespace GameTest {
namespace {
/// @brief 只转义身份分隔符和转义符，保持 taskId 可读且拼接无歧义。
QString encodeComponent(const QString &value) {
  QString result;
  result.reserve(value.size());
  for (const QChar character : value) {
    if (character == '%' || character == '|') {
      result += '%';
      result += QString::number(character.unicode(), 16).rightJustified(2, '0').toUpper();
    } else {
      result += character;
    }
  }
  return result;
}
}  // namespace

QString taskIdentity(const QString &caseId, const QString &targetId, const QString &profile,
                     int round) {
  return encodeComponent(caseId) + '|' + encodeComponent(targetId) + '|' +
         encodeComponent(profile) + "|r" + QString::number(round);
}

QString attemptIdentity(const QString &taskId, int attempt) {
  return taskId + "|a" + QString::number(attempt);
}

QString attemptDirectoryName(int round, int attempt) {
  return QString("r%1-a%2").arg(round).arg(attempt);
}

QString packageSelectionKey(const QString &workspaceRoot, const QString &packagePath) {
  const QString root = QFileInfo(workspaceRoot).canonicalFilePath();
  const QString path = QFileInfo(packagePath).canonicalFilePath();
  if (root.isEmpty() || path.isEmpty()) return {};
  const QString relative = QDir(root).relativeFilePath(path);
  if (relative == ".." || relative.startsWith("../") || relative.startsWith("..\\"))
    return {};
  return QDir::fromNativeSeparators(relative.isEmpty() ? QStringLiteral(".") : relative);
}

QString invalidCaseId(const QString &packageKey) {
  const QString hash = QString::fromLatin1(
      QCryptographicHash::hash(packageKey.toUtf8(), QCryptographicHash::Sha256).toHex());
  return QStringLiteral("invalid.") + hash.left(12);
}
}  // namespace GameTest

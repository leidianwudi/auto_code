/**
 * @file annotation_draft.cpp
 * @brief 持久化未导出的图像标注草稿，按文件锁保护多个工作区的恢复状态。
 */
#include "annotation_draft.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

#include "game_automation/common/json_io.h"
#include "game_automation/runner/protocol_keys.h"
#include "game_settings_keys.h"

namespace GameTest {
namespace {
constexpr qint64 kDraftLimit = 32 * 1024 * 1024;
bool fail(QString *error, const QString &message) {
  if (error) *error = message;
  return false;
}
}  // namespace

AnnotationDraft::AnnotationDraft() = default;
AnnotationDraft::~AnnotationDraft() = default;

QString AnnotationDraft::directory() {
  const QString override = qEnvironmentVariable("GAME_AUTOMATION_DRAFT_ROOT");
  return override.isEmpty()
             ? QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
                   .filePath(SettingsKeys::kAnnotationDraftsDir)
             : QDir(override).absolutePath();
}

/// @brief 独立草稿持锁后原子提交；容量限制防止异常标注无限占用磁盘。
bool AnnotationDraft::save(QJsonObject snapshot, QString *error) {
  if (!QDir().mkpath(directory())) return fail(error, "Cannot create annotation draft directory");
  if (m_path.isEmpty()) {
    m_path = QDir(directory()).filePath(QUuid::createUuid().toString(QUuid::Id128) + ".json");
    m_lock = std::make_unique<QLockFile>(m_path + ".lock");
    m_lock->setStaleLockTime(0);
    if (!m_lock->tryLock()) {
      m_lock.reset();
      m_path.clear();
      return fail(error, "Cannot lock annotation draft");
    }
  }
  snapshot[Protocol::kSchemaVersion] = 1;
  snapshot["savedAt"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
  const auto bytes = QJsonDocument(snapshot).toJson(QJsonDocument::Compact);
  if (bytes.size() > kDraftLimit) return fail(error, "Annotation draft exceeds 32 MiB");
  QSaveFile file(m_path);
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
    return fail(error, "Cannot commit annotation recovery draft");
  return true;
}

/// @brief 只恢复草稿目录内的正常文件，并在接管前确认没有其他窗口持锁。
bool AnnotationDraft::load(const QString &path, QJsonObject *snapshot, QString *error) {
  const QString resolved = QFileInfo(path).canonicalFilePath();
  const QString root = QFileInfo(directory()).canonicalFilePath();
  if (root.isEmpty() || resolved.isEmpty() || QFileInfo(resolved).absolutePath() != root ||
      QFileInfo(path).isSymLink())
    return fail(error, "Draft must be a file in the recovery directory");
  auto lock = std::make_unique<QLockFile>(resolved + ".lock");
  lock->setStaleLockTime(0);
  if (!lock->tryLock()) return fail(error, "Draft is already open in another workspace");
  QJsonObject object;
  QString parseError;
  if (!readJsonObject(resolved, kDraftLimit, &object, &parseError))
    return fail(error, QStringLiteral("Cannot read draft: ") + parseError);
  if (object.value(Protocol::kSchemaVersion).toInt() != 1)
    return fail(error, "Invalid annotation draft schema");
  *snapshot = object;
  m_lock = std::move(lock);
  m_path = resolved;
  return true;
}

bool AnnotationDraft::discard() {
  if (m_path.isEmpty()) return true;
  if (QFileInfo::exists(m_path) && !QFile::remove(m_path)) return false;
  m_lock.reset();
  m_path.clear();
  return true;
}

QStringList AnnotationDraft::available() {
  QStringList result;
  for (const auto &file : QDir(directory()).entryInfoList({"*.json"}, QDir::Files, QDir::Time)) {
    AnnotationDraft candidate;
    QJsonObject snapshot;
    if (candidate.load(file.absoluteFilePath(), &snapshot) &&
        !snapshot.value("entries").toArray().isEmpty())
      result.append(file.absoluteFilePath());
  }
  return result;
}
}  // namespace GameTest

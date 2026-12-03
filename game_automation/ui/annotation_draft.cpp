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

bool AnnotationDraft::load(const QString &path, QJsonObject *snapshot, QString *error) {
  const QString resolved = QFileInfo(path).canonicalFilePath();
  const QString root = QFileInfo(directory()).canonicalFilePath();
  if (root.isEmpty() || resolved.isEmpty() || QFileInfo(resolved).absolutePath() != root ||
      QFileInfo(path).isSymLink())
    return fail(error, "Draft must be a file in the recovery directory");
  auto lock = std::make_unique<QLockFile>(resolved + ".lock");
  lock->setStaleLockTime(0);
  if (!lock->tryLock()) return fail(error, "Draft is already open in another workspace");
  QFile file(resolved);
  if (!file.open(QIODevice::ReadOnly) || file.size() > kDraftLimit)
    return fail(error, "Cannot read draft");
  const auto document = QJsonDocument::fromJson(file.readAll());
  if (!document.isObject() || document.object().value(Protocol::kSchemaVersion).toInt() != 1)
    return fail(error, "Invalid annotation draft schema");
  *snapshot = document.object();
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

/**
 * @file flow_draft_store.cpp
 * @brief 为每个流程编辑会话保存独立草稿，并基于源摘要决定能否安全恢复。
 */
#include "flow_draft_store.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLockFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

#include "game_automation/authoring/flow_compiler.h"
#include "game_automation/common/json_io.h"
#include "game_automation/runner/game_types.h"
namespace GameTest {
namespace {
QString directory() {
  return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) +
         "/gamedev/flow-drafts";
}
QString prefix(const QString &source) {
  return QString::fromLatin1(
      QCryptographicHash::hash(source.toUtf8(), QCryptographicHash::Sha256).toHex());
}
bool fail(QString *error, const QString &message) {
  if (error) *error = message;
  return false;
}
}  // namespace
FlowDraftStore::FlowDraftStore() = default;
FlowDraftStore::~FlowDraftStore() = default;
/// @brief 首次保存分配独立草稿并持锁，后续只覆盖本会话拥有的文件。
bool FlowDraftStore::save(const QString &source, const QByteArray &digest, const QJsonObject &flow,
                          QString *error, const QJsonObject &pendingInputs) {
  if (!QDir().mkpath(directory())) return fail(error, QStringLiteral("无法创建草稿目录"));
  if (m_source != source || m_path.isEmpty()) {
    m_lock.reset();
    m_source = source;
    m_path =
        QDir(directory())
            .filePath(prefix(source) + '.' + QUuid::createUuid().toString(QUuid::Id128) + ".json");
    m_lock = std::make_unique<QLockFile>(m_path + ".lock");
    m_lock->setStaleLockTime(0);
    if (!m_lock->tryLock()) {
      m_path.clear();
      return fail(error, QStringLiteral("无法锁定流程草稿"));
    }
  }
  const auto data = QJsonDocument(QJsonObject{{"path", source},
                                              {"diskDigest", QString::fromLatin1(digest.toHex())},
                                              {"flow", flow},
                                              {"pendingInputs", pendingInputs}})
                        .toJson();
  QSaveFile file(m_path);
  if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
    return fail(error, QStringLiteral("流程草稿保存失败"));
  return true;
}
/// @brief 先锁定候选，再核对源版本和结构；成功后才接管候选及编辑上下文。
bool FlowDraftStore::restore(const QString &source, const QByteArray &digest, QJsonObject *flow,
                             QString *error, const QString &selected, QJsonObject *pendingInputs) {
  QString candidate;
  std::unique_ptr<QLockFile> candidateLock;
  for (const auto &item : candidates(source, digest)) {
    const auto info = item.toObject();
    if (!info["matches"].toBool() || !info["available"].toBool() ||
        (!selected.isEmpty() && info["path"] != selected))
      continue;
    const QFileInfo file(info["path"].toString());
    if (file.absoluteFilePath() == m_path) {
      candidate = m_path;
      break;
    }
    auto lock = std::make_unique<QLockFile>(file.absoluteFilePath() + ".lock");
    lock->setStaleLockTime(0);
    if (lock->tryLock()) {
      candidate = file.absoluteFilePath();
      candidateLock = std::move(lock);
      break;
    }
  }
  QJsonObject draft;
  if (candidate.isEmpty() || !readJsonObject(candidate, 8 * 1024 * 1024, &draft, error))
    return fail(error, QStringLiteral("当前流程没有可恢复草稿"));
  if (draft["path"] != source || draft["diskDigest"].toString().toLatin1() != digest.toHex())
    return fail(error, QStringLiteral("源流程已被外部修改，旧草稿保留但未套用"));
  if (!draft["flow"].isObject()) return fail(error, QStringLiteral("草稿内容不完整"));
  try {
    FlowCompiler::validateEditable(draft["flow"].toObject());
  } catch (const Error &failure) {
    return fail(error, failure.message);
  }
  if (candidateLock) {
    m_lock = std::move(candidateLock);
    m_path = candidate;
    m_source = source;
  }
  *flow = draft["flow"].toObject();
  if (pendingInputs) *pendingInputs = draft["pendingInputs"].toObject();
  return true;
}
QJsonArray FlowDraftStore::candidates(const QString &source, const QByteArray &digest) const {
  QJsonArray result;
  for (const auto &file : QDir(directory())
                              .entryInfoList({prefix(source) + "*.json"},
                                             QDir::Files | QDir::NoSymLinks, QDir::Time)) {
    QJsonObject document;
    QString error;
    const bool readable =
        readJsonObject(file.absoluteFilePath(), 8 * 1024 * 1024, &document, &error) &&
        document["flow"].isObject();
    bool editable = false;
    if (readable) try {
        FlowCompiler::validateEditable(document["flow"].toObject());
        editable = true;
      } catch (const Error &failure) {
        error = failure.message;
      }
    QLockFile lock(file.absoluteFilePath() + ".lock");
    lock.setStaleLockTime(0);
    const bool available = file.absoluteFilePath() == m_path || lock.tryLock();
    result.append(
        QJsonObject{{"path", file.absoluteFilePath()},
                    {"savedAt", file.lastModified().toString(Qt::ISODate)},
                    {"matches", editable && document["path"] == source &&
                                    document["diskDigest"].toString().toLatin1() == digest.toHex()},
                    {"available", available},
                    {"readable", readable},
                    {"error", error}});
  }
  return result;
}
bool FlowDraftStore::read(const QString &path, QJsonObject *flow, QString *error) const {
  const QFileInfo file(path), root(directory());
  if (file.isSymLink() || file.canonicalPath() != root.canonicalFilePath())
    return fail(error, QStringLiteral("草稿路径不在恢复目录"));
  QJsonObject document;
  if (!readJsonObject(path, 8 * 1024 * 1024, &document, error) || !document["flow"].isObject())
    return false;
  *flow = document["flow"].toObject();
  return true;
}
bool FlowDraftStore::remove(const QString &path, QString *error) {
  const QFileInfo file(path), root(directory());
  if (file.isSymLink() || file.canonicalPath() != root.canonicalFilePath())
    return fail(error, QStringLiteral("草稿路径不在恢复目录"));
  std::unique_ptr<QLockFile> lock;
  if (path != m_path) {
    lock = std::make_unique<QLockFile>(path + ".lock");
    lock->setStaleLockTime(0);
    if (!lock->tryLock()) return fail(error, QStringLiteral("该草稿正在其他窗口使用"));
  }
  if (!QFile::remove(path)) return fail(error, QStringLiteral("无法删除草稿"));
  if (path == m_path) detach();
  return true;
}
void FlowDraftStore::detach() {
  m_lock.reset();
  m_path.clear();
  m_source.clear();
}
void FlowDraftStore::saved(const QString &source) {
  if (m_source != source) return;
  if (!m_path.isEmpty()) QFile::remove(m_path);
  m_lock.reset();
  m_path.clear();
  m_source.clear();
}
}  // namespace GameTest

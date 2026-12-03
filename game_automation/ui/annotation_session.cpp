#include "annotation_session.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QJsonDocument>
#include <QCryptographicHash>
#include <cmath>

#include "annotation_draft.h"
#include "game_automation/common/json_io.h"

namespace GameTest {

void AnnotationSession::setDataset(QString root, QStringList images, QJsonArray classes) {
  m_datasetRoot = std::move(root);
  m_datasetImages = std::move(images);
  m_datasetClasses = std::move(classes);
}

void AnnotationSession::clearDataset() {
  m_datasetRoot.clear();
  m_datasetImages.clear();
  m_datasetClasses = {};
}

void AnnotationSession::openImage(const QString &path) {
  if (!m_imagePath.isEmpty()) m_annotations[m_imagePath] = m_boxes;
  m_sampleIndex = m_datasetImages.indexOf(path);
  m_imagePath = path;
  m_boxes = m_annotations.value(path);
}

void AnnotationSession::clearCurrent() {
  m_imagePath.clear();
  m_sampleIndex = -1;
  m_boxes = {};
}

QString AnnotationSession::sampleAt(int index) const {
  return index >= 0 && index < m_datasetImages.size() ? m_datasetImages[index] : QString();
}

void AnnotationSession::appendBox(const QRect &rectangle, const QString &category) {
  m_boxes.append(QJsonObject{{"class", category},
                             {"x", rectangle.x()},
                             {"y", rectangle.y()},
                             {"w", rectangle.width()},
                             {"h", rectangle.height()}});
}

void AnnotationSession::removeLastBox() {
  if (!m_boxes.isEmpty()) m_boxes.removeLast();
}

bool AnnotationSession::markChanged(const QSize &imageSize) {
  if (m_imagePath.isEmpty()) return false;
  if (!m_dirtyImages.contains(m_imagePath)) {
    QJsonArray baseline;
    for (const auto &value : m_annotations.value(m_imagePath)) {
      QJsonObject box = value.toObject();
      toPixelBox(&box, imageSize);
      baseline.append(box);
    }
    m_annotationBaselines[m_imagePath] = baseline;
  }
  m_annotations[m_imagePath] = m_boxes;
  m_dirtyImages.insert(m_imagePath);
  m_annotationSizes[m_imagePath] = imageSize;
  return true;
}

bool AnnotationSession::hasCurrentHash() const {
  return m_annotationHashes.contains(m_imagePath);
}

QString AnnotationSession::currentHash() const {
  return m_annotationHashes.value(m_imagePath);
}

void AnnotationSession::setCurrentHash(const QString &hash) {
  if (!m_imagePath.isEmpty()) m_annotationHashes[m_imagePath] = hash;
}

void AnnotationSession::flushCurrent() {
  if (m_dirtyImages.contains(m_imagePath)) m_annotations[m_imagePath] = m_boxes;
}

bool AnnotationSession::draftSnapshot(QJsonObject *snapshot, QString *error) const {
  auto paths = m_dirtyImages.values();
  paths.sort();
  QJsonArray entries;
  QJsonArray classes = m_datasetClasses;
  for (const auto &path : paths) {
    const QString hash = m_annotationHashes.value(path);
    if (hash.isEmpty()) {
      if (error) *error = QStringLiteral("Cannot hash original annotation image");
      return false;
    }
    const auto size = m_annotationSizes.value(path);
    const auto boxes = m_annotations.value(path);
    for (const auto &value : boxes) {
      const auto name = value.toObject().value("class");
      if (!classes.contains(name)) classes.append(name);
    }
    entries.append(QJsonObject{{"path", path},
                               {"imageHash", hash},
                               {"width", size.width()},
                               {"height", size.height()},
                               {"boxes", boxes},
                               {"baselineBoxes", m_annotationBaselines.value(path)}});
  }
  if (!snapshot) return false;
  *snapshot =
      QJsonObject{{"datasetRoot", m_datasetRoot},
                  {"classes", classes},
                  {"currentImage", m_dirtyImages.contains(m_imagePath) ? m_imagePath
                                                                      : paths.value(0)},
                  {"entries", entries}};
  return true;
}

bool AnnotationSession::revertDirty() {
  const bool restoreCurrent = m_dirtyImages.contains(m_imagePath);
  for (const auto &image : m_dirtyImages) m_annotations[image] = m_annotationBaselines.value(image);
  m_dirtyImages.clear();
  m_annotationHashes.clear();
  m_annotationSizes.clear();
  m_annotationBaselines.clear();
  return restoreCurrent;
}

void AnnotationSession::dropDirty(const QString &path) {
  m_dirtyImages.remove(path);
  m_annotationHashes.remove(path);
  m_annotationSizes.remove(path);
  m_annotationBaselines.remove(path);
}

void AnnotationSession::clearDirty() {
  m_dirtyImages.clear();
  m_annotationHashes.clear();
  m_annotationSizes.clear();
  m_annotationBaselines.clear();
}

void AnnotationSession::applyRestored(QMap<QString, QJsonArray> annotations,
                                      QMap<QString, QJsonArray> baselines,
                                      QMap<QString, QString> hashes,
                                      QMap<QString, QSize> sizes) {
  for (auto it = annotations.begin(); it != annotations.end(); ++it) {
    if (!baselines.contains(it.key())) baselines[it.key()] = m_annotations.value(it.key());
    m_annotations[it.key()] = it.value();
  }
  m_annotationBaselines = std::move(baselines);
  m_dirtyImages = QSet<QString>(hashes.keyBegin(), hashes.keyEnd());
  m_annotationHashes = std::move(hashes);
  m_annotationSizes = std::move(sizes);
}

void AnnotationSession::reset() {
  clearCurrent();
  clearDataset();
  clearDirty();
  m_annotations.clear();
}

void AnnotationSession::toPixelBox(QJsonObject *box, const QSize &imageSize) {
  if (!box || !box->contains("cx")) return;
  const double cx = box->value("cx").toDouble();
  const double cy = box->value("cy").toDouble();
  const double nw = box->value("nw").toDouble();
  const double nh = box->value("nh").toDouble();
  (*box)["x"] = (cx - nw / 2) * imageSize.width();
  (*box)["y"] = (cy - nh / 2) * imageSize.height();
  (*box)["w"] = nw * imageSize.width();
  (*box)["h"] = nh * imageSize.height();
  for (const auto &key : {"cx", "cy", "nw", "nh"}) box->remove(key);
}

QString fileContentHash(const QString &path) {
  QFile file(path);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file)) return {};
  return QString::fromLatin1(hash.result().toHex());
}

bool scanDataset(const QString &root, DatasetSnapshot *snapshot, QString *error) {
  const auto fail = [error](const QString &message) {
    if (error) *error = message;
    return false;
  };
  if (!snapshot) return fail(QStringLiteral("Missing dataset output"));
  QJsonDocument document;
  QString readError;
  if (!readJsonDocument(QDir(root).filePath("classes.json"), 1024 * 1024, &document, &readError))
    return fail(readError);
  if (!document.isArray() || document.array().isEmpty()) return fail("Expected nonempty classes");
  if (document.array().size() > 1000) return fail("Too many classes");
  QSet<QString> classes;
  for (const auto &name : document.array()) {
    if (!name.isString() || name.toString().isEmpty() || classes.contains(name.toString()))
      return fail("Classes must have unique nonempty names");
    classes.insert(name.toString());
  }
  // 导入先整体校验，全部成立后再切换当前样本，避免部分导入破坏编辑状态。
  QStringList images;
  qint64 labelBytes = 0;
  int boxCount = 0;
  QMap<QString, QString> contentSplit;
  QMap<QString, QJsonArray> annotations;
  for (const auto &split : {"train", "val", "test"}) {
    const QDir directory(QDir(root).filePath("images/" + QString(split)));
    for (const auto &file : directory.entryInfoList(QDir::Files, QDir::Name)) {
      if (!QStringList{"png", "jpg", "jpeg", "bmp"}.contains(file.suffix().toLower())) continue;
      if (images.size() >= 10000) return fail("Dataset exceeds 10000-image UI limit");
      const QString digest = fileContentHash(file.absoluteFilePath());
      if (digest.isEmpty()) return fail("Cannot hash image");
      if (contentSplit.contains(digest) && contentSplit[digest] != split)
        return fail("Image occurs in multiple splits: " + file.fileName());
      contentSplit[digest] = split;
      QFile labels(
          QDir(root).filePath("labels/" + QString(split) + "/" + file.completeBaseName() + ".txt"));
      if (!labels.open(QIODevice::ReadOnly) || labels.size() > 1024 * 1024)
        return fail("Missing or oversized label: " + file.fileName());
      labelBytes += labels.size();
      if (labelBytes > 16 * 1024 * 1024) return fail("Labels exceed 16 MiB UI limit");
      QJsonArray boxes;
      const auto lines = QString::fromUtf8(labels.readAll()).split('\n', Qt::SkipEmptyParts);
      for (const auto &line : lines) {
        const auto fields = line.simplified().split(' ');
        if (fields.size() != 5) return fail("Expected class cx cy w h: " + file.fileName());
        bool valid = false;
        const int category = fields[0].toInt(&valid);
        if (!valid || category < 0 || category >= document.array().size())
          return fail("Invalid class id");
        double values[4]{};
        for (int index = 0; index < 4; ++index) {
          values[index] = fields[index + 1].toDouble(&valid);
          if (!valid || !std::isfinite(values[index])) return fail("Invalid box number");
        }
        const double cx = values[0], cy = values[1], w = values[2], h = values[3];
        if (w <= 0 || h <= 0 || cx - w / 2 < -1e-6 || cy - h / 2 < -1e-6 || cx + w / 2 > 1 + 1e-6 ||
            cy + h / 2 > 1 + 1e-6)
          return fail("Box outside normalized image");
        if (++boxCount > 100000) return fail("Labels exceed 100000-box UI limit");
        boxes.append(QJsonObject{
            {"class", document.array()[category]}, {"cx", cx}, {"cy", cy}, {"nw", w}, {"nh", h}});
      }
      images.append(file.absoluteFilePath());
      annotations[file.absoluteFilePath()] = boxes;
    }
  }
  if (images.isEmpty()) return fail("No dataset images");
  snapshot->root = QDir(root).absolutePath();
  snapshot->images = std::move(images);
  snapshot->classes = document.array();
  snapshot->annotations = std::move(annotations);
  return true;
}

bool validateDraftSnapshot(const QString &path, DraftSnapshotData *out, QString *error) {
  const auto fail = [error](const QString &message) {
    if (error) *error = message;
    return false;
  };
  if (!out) return fail(QStringLiteral("Missing draft output"));
  auto candidate = std::make_shared<AnnotationDraft>();
  QJsonObject snapshot;
  if (!candidate->load(path, &snapshot, error)) return false;
  const auto entries = snapshot.value("entries").toArray();
  if (entries.isEmpty() || entries.size() > 10000) return fail("Invalid draft entry count");
  QMap<QString, QJsonArray> annotations;
  QMap<QString, QString> hashes;
  QMap<QString, QSize> sizes;
  QMap<QString, QJsonArray> baselines;
  int count = 0;
  // 全部原图及坐标验证成立后才替换当前上下文，失败不会删除恢复文件。
  for (const auto &value : entries) {
    const auto entry = value.toObject();
    const QString image = entry.value("path").toString();
    const QString hash = entry.value("imageHash").toString();
    const QSize size(entry.value("width").toInt(), entry.value("height").toInt());
    if (image.isEmpty() || hash.isEmpty() || hashes.contains(image) || !size.isValid() ||
        fileContentHash(image) != hash || QImageReader(image).size() != size)
      return fail("Original image is missing or changed: " + image);
    if (!entry.value("boxes").isArray()) return fail("Invalid annotation boxes");
    const auto boxes = entry.value("boxes").toArray();
    if (entry.contains("baselineBoxes") && !entry.value("baselineBoxes").isArray())
      return fail("Invalid baseline annotation boxes");
    QJsonArray checkedBoxes = boxes;
    for (const auto &baseline : entry.value("baselineBoxes").toArray())
      checkedBoxes.append(baseline);
    for (const auto &boxValue : checkedBoxes) {
      const auto box = boxValue.toObject();
      const double x = box.value("x").toDouble(-1), y = box.value("y").toDouble(-1);
      const double w = box.value("w").toDouble(-1), h = box.value("h").toDouble(-1);
      if (++count > 200000 || box.value("class").toString().isEmpty() ||
          !std::isfinite(x + y + w + h) || x < 0 || y < 0 || w <= 0 || h <= 0 ||
          x + w > size.width() || y + h > size.height())
        return fail("Draft box outside original image");
    }
    annotations[image] = boxes;
    if (entry.value("baselineBoxes").isArray())
      baselines[image] = entry.value("baselineBoxes").toArray();
    hashes[image] = hash;
    sizes[image] = size;
  }
  QString current = snapshot.value("currentImage").toString();
  if (!annotations.contains(current)) current = annotations.firstKey();
  if (QImage(current).isNull()) return fail("Cannot decode recovery image");
  DatasetSnapshot dataset;
  const QString root = snapshot.value("datasetRoot").toString();
  if (!root.isEmpty() && !scanDataset(root, &dataset, error)) return false;
  out->draft = std::move(candidate);
  out->snapshot = snapshot;
  out->current = current;
  out->dataset = std::move(dataset);
  out->annotations = std::move(annotations);
  out->baselines = std::move(baselines);
  out->hashes = std::move(hashes);
  out->sizes = std::move(sizes);
  return true;
}

}  // namespace GameTest

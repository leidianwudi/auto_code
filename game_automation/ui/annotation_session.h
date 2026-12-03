/**
 * @file annotation_session.h
 * @brief 标注会话纯模型与数据集/草稿校验入口
 *
 * GameDevUi 原先直接持有十多个标注容器（按图标注、脏图、哈希、尺寸、基线、
 * 数据集样本与类别），状态转移散落在界面函数里难以回归。抽取为无控件依赖的
 * AnnotationSession 后，界面只负责图像解码与预览交互；scanDataset/
 * validateDraftSnapshot 均不触碰界面，可在后台线程执行，避免导入大数据集或
 * 恢复草稿时阻塞 UI。
 */

#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QRect>
#include <QSet>
#include <QSize>
#include <QStringList>
#include <memory>

namespace GameTest {

class AnnotationDraft;

/// @brief 数据集扫描产物（纯数据，可跨线程传递）。
struct DatasetSnapshot {
  QString root;
  QStringList images;
  QJsonArray classes;
  QMap<QString, QJsonArray> annotations;
};

/// @brief 恢复草稿校验产物；draft 为已认领的草稿文件句柄。
struct DraftSnapshotData {
  std::shared_ptr<AnnotationDraft> draft;
  QJsonObject snapshot;
  QString current;
  DatasetSnapshot dataset;
  QMap<QString, QJsonArray> annotations;
  QMap<QString, QJsonArray> baselines;
  QMap<QString, QString> hashes;
  QMap<QString, QSize> sizes;
};

/// @brief 标注状态模型：数据集、按图标注、脏图与恢复基线，不依赖控件与图像解码。
class AnnotationSession {
public:
  // ── 数据集 ──
  void setDataset(QString root, QStringList images, QJsonArray classes);
  void clearDataset();
  const QString &datasetRoot() const { return m_datasetRoot; }
  const QStringList &images() const { return m_datasetImages; }
  const QJsonArray &classes() const { return m_datasetClasses; }
  void setClasses(const QJsonArray &classes) { m_datasetClasses = classes; }

  // ── 当前样本 ──
  /// @brief 切换当前图（不读取像素）；旧图尚未落盘的标注先写回注释表。
  void openImage(const QString &path);
  void clearCurrent();
  const QString &currentImage() const { return m_imagePath; }
  int currentIndex() const { return m_sampleIndex; }
  QString sampleAt(int index) const;

  // ── 标注框 ──
  const QJsonArray &boxes() const { return m_boxes; }
  void setBoxes(QJsonArray boxes) { m_boxes = std::move(boxes); }
  void appendBox(const QRect &rectangle, const QString &category);
  void removeLastBox();
  /// @brief 当前图首次改动时保存可回退基线，并标记为待导出。
  /// @param imageSize 当前图尺寸（把归一化标签还原为像素坐标）
  /// @return 当前图存在时为 true
  bool markChanged(const QSize &imageSize);
  bool isDirty(const QString &path) const { return m_dirtyImages.contains(path); }
  bool hasUnsaved() const { return !m_dirtyImages.isEmpty(); }
  const QSet<QString> &dirtyImages() const { return m_dirtyImages; }

  // ── 原图哈希（文件 IO 由调用方完成）──
  bool hasCurrentHash() const;
  QString currentHash() const;
  void setCurrentHash(const QString &hash);

  // ── 注释表与草稿 ──
  const QMap<QString, QJsonArray> &annotations() const { return m_annotations; }
  QJsonArray annotationsFor(const QString &path) const { return m_annotations.value(path); }
  void setAnnotations(QMap<QString, QJsonArray> annotations) {
    m_annotations = std::move(annotations);
  }
  /// @brief 当前编辑框写回注释表（切换样本/保存草稿前调用）。
  void flushCurrent();
  /// @brief 组装恢复草稿 JSON；任一脏图缺少原图哈希时返回 false。
  bool draftSnapshot(QJsonObject *snapshot, QString *error) const;
  /// @brief 放弃全部脏图并恢复基线；返回当前图是否被回退（调用方需重载当前图）。
  bool revertDirty();
  /// @brief 导出成功后移除单张图的脏状态。
  void dropDirty(const QString &path);
  /// @brief 清空脏图与基线（切换上下文/导入数据集前）。
  void clearDirty();
  /// @brief 应用已校验的恢复草稿；基线缺省时用现有注释表补齐。
  void applyRestored(QMap<QString, QJsonArray> annotations, QMap<QString, QJsonArray> baselines,
                     QMap<QString, QString> hashes, QMap<QString, QSize> sizes);
  /// @brief 完整复位（数据集、注释表、当前图、脏状态）。
  void reset();

  /// @brief 归一化 cx/cy/nw/nh 原地转像素坐标并移除归一化键。
  static void toPixelBox(QJsonObject *box, const QSize &imageSize);

private:
  QString m_datasetRoot;
  QStringList m_datasetImages;
  QJsonArray m_datasetClasses;
  QString m_imagePath;
  int m_sampleIndex = -1;
  QJsonArray m_boxes;
  QMap<QString, QJsonArray> m_annotations;
  QSet<QString> m_dirtyImages;
  QMap<QString, QString> m_annotationHashes;
  QMap<QString, QSize> m_annotationSizes;
  QMap<QString, QJsonArray> m_annotationBaselines;
};

/// @brief 计算文件 SHA-256（十六进制）；读取失败返回空。
QString fileContentHash(const QString &path);

/// @brief 校验 YOLO 目录（classes.json/标签/跨划分重复）并汇总为可切换数据集。
/// @note 不触碰界面，可在后台线程调用；失败返回 false 且不修改现有工作区。
bool scanDataset(const QString &root, DatasetSnapshot *snapshot, QString *error = nullptr);

/// @brief 读取恢复草稿并校验原图哈希/尺寸/坐标，必要时扫描其数据集。
/// @note 不触碰界面，可在后台线程调用；成功后 out->draft 已认领草稿文件。
bool validateDraftSnapshot(const QString &path, DraftSnapshotData *out, QString *error = nullptr);

}  // namespace GameTest

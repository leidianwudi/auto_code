#pragma once
#include <QCache>
#include <QDateTime>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QImage>
#include <QImageReader>
#include <QObject>
#include <QtConcurrent/QtConcurrentRun>
#include <exception>
#include <functional>
#include <optional>

namespace GameTest {
/// @brief 证据加载身份包含尝试、帧与磁盘版本，不能仅凭文件名复用图片。
struct EvidenceRequest {
  QString identity, path;
  qint64 size = 0, modified = 0;
};
/// @brief 解码结果区分文件变化与不可读，宿主据此重新加载或显示失败说明。
struct EvidenceResult {
  QImage image;
  QString error;
  bool changed = false;
};

/// @brief 单个在途解码加最新待加载请求；旧结果可缓存，但不能改变当前选择。
class EvidenceLoader : public QObject {
public:
  using Decode = std::function<EvidenceResult(const EvidenceRequest &)>;
  /// @brief 解码器只接收值并在后台执行；回调在宿主线程交付，便于隔离设备与测试夹具。
  explicit EvidenceLoader(QObject *parent = nullptr, Decode decode = readImage)
      : QObject(parent), m_decode(std::move(decode)) {}
  std::function<void(const EvidenceRequest &, const EvidenceResult &)>
      completed;  ///< 仅交付当前选择。

  /// @brief 每次选择都更新期望身份；命中缓存也不会遗留上一任务的加载标记。
  void select(const EvidenceRequest &request) {
    m_selected = request.identity;
    m_pending = request;
    if (auto *image = m_cache.object(request.identity)) {
      const QImage cached = *image;
      m_pending.reset();
      if (completed) completed(request, {cached, {}, false});
    } else {
      pump();
    }
  }
  /// @brief 撤销显示资格及等待请求；已在解码的任务持有值，结束后自行释放。
  void clear(bool clearCache = false) {
    ++m_epoch;
    m_selected.clear();
    m_pending.reset();
    if (clearCache) m_cache.clear();
  }
  int activeCount() const { return m_active ? 1 : 0; }
  int pendingCount() const { return m_pending ? 1 : 0; }

  /// @brief 解码前检查像素预算，避免超大证据绕过缓存预算消耗大量临时内存。
  static EvidenceResult readImage(const EvidenceRequest &request) {
    QImageReader reader(request.path);
    const QSize dimensions = reader.size();
    if (!dimensions.isValid() ||
        qint64(dimensions.width()) * dimensions.height() > 32LL * 1000 * 1000)
      return {{}, QStringLiteral("证据尺寸无效或超过 3200 万像素，请查看原始报告文件"), false};
    QImage image = reader.read();
    const QFileInfo current(request.path);
    if (current.size() != request.size ||
        current.lastModified().toMSecsSinceEpoch() != request.modified)
      return {{}, {}, true};
    return {image, image.isNull() ? QStringLiteral("证据图片无法读取，请查看报告文件") : QString(),
            false};
  }

private:
  /// @brief 只在上一任务收尾后提交最新请求，连续切图不会堆积解码任务。
  void pump() {
    if (m_active || !m_pending) return;
    const auto request = *m_pending;
    m_pending.reset();
    if (auto *image = m_cache.object(request.identity)) {
      const QImage cached = *image;
      if (completed && m_selected == request.identity) completed(request, {cached, {}, false});
      return;
    }
    m_active = true;
    const auto epoch = m_epoch;
    auto *watcher = new QFutureWatcher<EvidenceResult>(this);
    connect(watcher, &QFutureWatcher<EvidenceResult>::finished, this,
            [this, watcher, request, epoch] {
              const auto result = watcher->result();
              watcher->deleteLater();
              m_active = false;
              if (epoch != m_epoch) {
                pump();
                return;
              }
              // 迟到图片不阻塞后续请求；错误也必须完成收尾，允许再次选择重试。
              if (!result.changed && !result.image.isNull()) {
                const qint64 cost = (result.image.sizeInBytes() + 1023) / 1024;
                if (cost <= m_cache.maxCost())
                  m_cache.insert(request.identity, new QImage(result.image), int(cost));
              }
              if (m_pending && m_pending->identity == request.identity) m_pending.reset();
              if (completed && m_selected == request.identity) completed(request, result);
              pump();
            });
    const auto decode = m_decode;
    watcher->setFuture(QtConcurrent::run([request, decode] {
      try {
        return decode(request);
      } catch (const std::exception &error) {
        return EvidenceResult{
            {}, QStringLiteral("证据解码失败：") + QString::fromUtf8(error.what()), false};
      } catch (...) {
        return EvidenceResult{{}, QStringLiteral("证据解码失败，请查看报告文件"), false};
      }
    }));
  }
  Decode m_decode;
  QCache<QString, QImage> m_cache{64 * 1024};  ///< KiB；当前显示图与单个解码结果另计。
  QString m_selected;
  std::optional<EvidenceRequest> m_pending;
  bool m_active = false;
  quint64 m_epoch = 0;
};
}  // namespace GameTest

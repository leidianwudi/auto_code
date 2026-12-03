#pragma once

#include <QCache>
#include <QString>

#include "game_automation/capability/screen/dxgi_capture.h"

namespace GameTest {
/// @brief 每个尝试的只读模板缓存，16 MiB 上限避免大量资产常驻撑大 worker。
class AssetStore {
public:
  /// @brief 缓存按像素字节计费；超大单图仍可使用，但不进入常驻缓存。
  AssetStore() : m_images(16 * 1024 * 1024) {}

  /// @brief 调用方先校验包内路径；返回值拥有数据，不借用缓存节点生命周期。
  Frame image(const QString &canonicalPath) {
    if (const Frame *cached = m_images.object(canonicalPath)) return *cached;
    Frame decoded = DesktopCapture::readImage(canonicalPath);
    if (decoded.bgra.size() <= m_images.maxCost())
      m_images.insert(canonicalPath, new Frame(decoded), int(decoded.bgra.size()));
    return decoded;
  }

  /// @brief 离线调参重载包时废弃旧模板像素。
  void clear() { m_images.clear(); }

private:
  QCache<QString, Frame> m_images;
};
}  // namespace GameTest

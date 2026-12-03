#pragma once

#include <QJsonObject>
#include <QString>
#include <memory>

#include "frame.h"

namespace GameTest {
/// @brief 可替换的抓帧通道；窗口语义由各实现自行校验，统一返回客户区像素。
class CaptureBackend {
public:
  virtual ~CaptureBackend() = default;
  /// @brief 绑定目标并返回客户区信息；window 源传 manifest.target，ADB 源传 adb 配置。
  virtual QJsonObject bind(const QJsonObject &target) = 0;
  /// @brief 抓取一帧客户区 BGRA；静态画面可复用旧帧并置 updated=false。
  virtual Frame capture() = 0;
  /// @brief 校验目标仍有效并返回客户区信息；requireForeground 只对真实前台输入生效。
  virtual QJsonObject windowInfo(bool requireForeground = false) const = 0;
  /// @brief 稳定后端标识，写入结果环境信息。
  virtual QString name() const = 0;
};

/// @brief 按 source.type/source.capture 创建未绑定的采集后端。
std::unique_ptr<CaptureBackend> createCaptureBackend(const QJsonObject &source);
}  // namespace GameTest

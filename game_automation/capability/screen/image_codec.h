#pragma once

#include <QByteArray>
#include <QString>

#include "frame.h"

namespace GameTest {
/// @brief 从文件解码为 BGRA 帧；图片资产错误按包错误处理。
Frame decodeImageFile(const QString &path);

/// @brief 从内存解码 PNG/JPEG 等；采集通道返回的非法图像按环境错误处理。
Frame decodeImageBytes(const QByteArray &bytes, const QString &stage);

/// @brief 将 BGRA 帧编码为 PNG 证据文件；失败按内部能力错误处理。
void encodeImagePng(const Frame &frame, const QString &path);
}  // namespace GameTest

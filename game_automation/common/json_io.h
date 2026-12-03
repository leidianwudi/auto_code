/**
 * @file json_io.h
 * @brief 严格 JSON 文件读取（统一大小上限、打开失败与解析错误）
 *
 * 原先 runner / 能力层 / 工作区 UI 各自复制一份"读文件 → 限大小 → 解析"逻辑，
 * 且 UI 侧多处直接 `.object()` 忽略解析错误——损坏的 case.json 会被静默当成空
 * 对象再写回，造成配置丢失。这里提供唯一实现（header-only，避免 runner 与
 * 工作区两个独立可执行目标各链一份实现）。
 */

#pragma once

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QString>

namespace GameTest {
namespace JsonIoDetail {
inline bool fail(QString *error, const QString &message) {
  if (error) *error = message;
  return false;
}
}  // namespace JsonIoDetail

/// @brief 严格读取 JSON 文档。
/// @param path     文件路径
/// @param maxBytes 允许的最大字节数（超过视为配置错误）
/// @param out      解析结果（失败时不修改）
/// @param error    失败原因（含路径与字节偏移），可为空
/// @return 是否成功
inline bool readJsonDocument(const QString &path, qint64 maxBytes, QJsonDocument *out,
                             QString *error = nullptr) {
  if (!out) return JsonIoDetail::fail(error, QStringLiteral("输出参数为空"));
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    return JsonIoDetail::fail(error, QStringLiteral("无法读取文件: ") + path);
  if (file.size() > maxBytes)
    return JsonIoDetail::fail(error, QStringLiteral("文件超过大小上限: ") + path);
  const QByteArray bytes = file.readAll();
  if (bytes.size() > maxBytes)
    return JsonIoDetail::fail(error, QStringLiteral("文件超过大小上限: ") + path);
  QJsonParseError parse;
  const auto document = QJsonDocument::fromJson(bytes, &parse);
  if (parse.error != QJsonParseError::NoError)
    return JsonIoDetail::fail(error, QStringLiteral("%1: %2（字节 %3）")
                                         .arg(path, parse.errorString())
                                         .arg(parse.offset));
  *out = document;
  return true;
}

/// @brief 严格读取 JSON 对象；顶层不是对象视为错误。
inline bool readJsonObject(const QString &path, qint64 maxBytes, QJsonObject *out,
                           QString *error = nullptr) {
  if (!out) return JsonIoDetail::fail(error, QStringLiteral("输出参数为空"));
  QJsonDocument document;
  if (!readJsonDocument(path, maxBytes, &document, error)) return false;
  if (!document.isObject())
    return JsonIoDetail::fail(error, QStringLiteral("JSON 顶层不是对象: ") + path);
  *out = document.object();
  return true;
}

}  // namespace GameTest

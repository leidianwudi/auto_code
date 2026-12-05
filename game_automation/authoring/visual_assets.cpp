/**
 * @file visual_assets.cpp
 * @brief 按当前分辨率方案编辑图片资产，并检查流程引用，避免移除仍在使用的目标。
 */
#include "visual_assets.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonArray>

#include "game_automation/common/json_io.h"

namespace GameTest {
namespace {
bool references(const QJsonValue &value, const QString &id) {
  if (value.isObject()) {
    const auto object = value.toObject();
    if (object.value("target").toString() == id) return true;
    for (auto it = object.begin(); it != object.end(); ++it)
      if (references(it.value(), id)) return true;
  } else if (value.isArray()) {
    for (const auto &child : value.toArray())
      if (references(child, id)) return true;
  }
  return false;
}
}  // namespace
QJsonObject VisualAssets::effective(const QJsonObject &config) {
  auto result = config;
  const auto profile = config["profiles"].toObject()[config["profile"].toString()].toObject();
  for (const auto &key : {"templates", "rois", "detector"})
    if (profile.contains(key)) result[key] = profile[key];
  return result;
}
/// @brief 在配置副本上完成资产修改；调用方确认后再统一提交磁盘。
bool VisualAssets::edit(QJsonObject &config, const QString &root, const QString &action,
                        const QString &id, const QJsonObject &changes, const QJsonObject &draft,
                        QString *error) {
  const auto fail = [&](const QString &message) {
    if (error) *error = message;
    return false;
  };
  auto selected = effective(config);
  auto templates = selected["templates"].toObject();
  if (!templates.contains(id)) return fail(QStringLiteral("目标图片已被移除，请刷新列表"));
  // 删除需要检查当前编辑缓冲和包内其他流程，避免仅检查磁盘入口而漏掉引用。
  if (action == "remove") {
    if (references(draft, id))
      return fail(QStringLiteral("当前流程仍引用该图片，请先移除对应步骤"));
    QDirIterator files(root, {"*.json"}, QDir::Files | QDir::NoSymLinks,
                       QDirIterator::Subdirectories);
    qint64 bytes = 0;
    int count = 0;
    while (files.hasNext()) {
      const QString path = files.next();
      if (++count > 1024 || (bytes += QFileInfo(path).size()) > 32 * 1024 * 1024)
        return fail(QStringLiteral("资产引用扫描超过容量，请缩小用例目录后重试"));
      QJsonDocument document;
      QString problem;
      if (!readJsonDocument(path, 4 * 1024 * 1024, &document, &problem)) return fail(problem);
      const auto object = document.object();
      if (object.contains("steps") && references(object, id))
        return fail(QStringLiteral("流程仍引用该图片：") + QDir(root).relativeFilePath(path));
    }
    templates.remove(id);
  } else if (action == "update") {
    auto item = templates[id].toObject();
    if (changes.contains("displayName")) {
      const QString name = changes["displayName"].toString().trimmed();
      if (name.isEmpty() || name.size() > 128)
        return fail(QStringLiteral("目标名称应为 1–128 个字符"));
      item["displayName"] = name;
    }
    if (changes.contains("threshold")) {
      const auto value = changes["threshold"];
      if (!value.isDouble() || value.toDouble() < 0 || value.toDouble() > 1)
        return fail(QStringLiteral("匹配阈值应在 0 到 1 之间"));
      item["threshold"] = value;
    }
    if (changes.contains("roi")) {
      const QString roi = changes["roi"].toString();
      if (!roi.isEmpty() && !selected["rois"].toObject().contains(roi))
        return fail(QStringLiteral("查找范围不存在"));
      if (roi.isEmpty())
        item.remove("roi");
      else
        item["roi"] = roi;
    }
    templates[id] = item;
  } else
    return fail(QStringLiteral("未知资产操作"));
  // 只写当前方案的覆盖节；没有方案时才修改用例全局资产表。
  const QString profile = config["profile"].toString();
  if (profile.isEmpty())
    config["templates"] = templates;
  else {
    auto profiles = config["profiles"].toObject();
    auto value = profiles[profile].toObject();
    value["templates"] = templates;
    profiles[profile] = value;
    config["profiles"] = profiles;
  }
  return true;
}
}  // namespace GameTest

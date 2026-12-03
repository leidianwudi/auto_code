/**
 * @file game_settings_keys.h
 * @brief 游戏工作区的 QSettings 键与本地目录名
 *
 * 工作区状态、标注草稿目录在读写两端共用同一组键；集中定义避免拼写漂移
 * 造成"设置读不到/写不进"这类只在小写错误时才暴露的问题。
 */

#pragma once

namespace GameTest {
namespace SettingsKeys {

constexpr const char *kGeometry = "gamedev/geometry";  ///< 窗口几何
constexpr const char *kSplitter = "gamedev/splitter";  ///< 分割比例
constexpr const char *kRecent = "gamedev/recent";      ///< 最近打开的包
constexpr const char *kRunner = "gamedev/runner";      ///< 选定的 runner 路径
constexpr const char *kModels = "gamedev/models";      ///< 模型根目录
/// 标注恢复草稿子目录（相对 AppLocalDataLocation）
constexpr const char *kAnnotationDraftsDir = "gamedev/annotation-drafts";

}  // namespace SettingsKeys
}  // namespace GameTest

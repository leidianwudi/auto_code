/**
 * @file code_constants.h
 * @brief 全局常量定义（消除魔法数字）
 *
 * 统一管理编辑器、验证器、UI 等模块的配置参数，
 * 避免硬编码，便于维护和调整。
 */

#pragma once

#include <QString>

namespace CodeConstants {

// ──────────────────────────────────────────────────────────────
//  编辑器配置
// ──────────────────────────────────────────────────────────────

namespace Editor {
constexpr int kDefaultFontSize = 10;  ///< 默认字体大小（pt）
/// 编辑器默认等宽字体族（Consolas：Windows 自带、VSCode 常用）。
/// 供 SettingStore 注册默认值与 AuiStyle 运行时回退共用，
/// 避免两层模块相互依赖。
constexpr const char *kDefaultEditorFontFamily = "Consolas";
constexpr int kTabWidthSpaces = 2;  ///< Tab 键对应的空格数
constexpr int kIndentSpaces = 2;    ///< 自动缩进的空格数
///< 统一行高的额外间距（像素），叠加在自然行高上，避免行过于拥挤
constexpr int kLineHeightExtraSpacing = 2;
constexpr int kEditorTabHeight = 30;  ///< 代码编辑框 tab 头高度（px），可自行调整
}  // namespace Editor

// ──────────────────────────────────────────────────────────────
//  性能优化参数
// ──────────────────────────────────────────────────────────────

namespace Performance {
constexpr int kValidationDebounceMs =
    0;  ///< 验证防抖时间（毫秒）；0 = 输入后立即验证（验证耗时 <1ms，即时反馈）
constexpr int kHoverDebounceMs = 500;  ///< 悬停提示防抖时间（毫秒）
constexpr int kMaxLogLines = 5000;     ///< 日志最大行数（防止内存溢出）
}  // namespace Performance

// ──────────────────────────────────────────────────────────────
//  UI 显示参数
// ──────────────────────────────────────────────────────────────

namespace UI {
constexpr int kStatusDisplayDuration = 3000;  ///< 状态栏消息显示时长（毫秒）
constexpr int kTooltipDelayMs = 300;          ///< 工具提示延迟时间（毫秒）
constexpr int kAnimationDurationMs = 200;     ///< 动画过渡时长（毫秒）
}  // namespace UI

// ──────────────────────────────────────────────────────────────
//  文件路径常量
// ──────────────────────────────────────────────────────────────

namespace Paths {
constexpr const char *kProjectSourceDir = PROJECT_SOURCE_DIR;
constexpr const char *kAppDataDirName = "/.auto_code";  ///< 无 AppData 时的回退数据目录
constexpr const char *kFileDirName = "/file";           ///< 项目源码下的 file 资源目录
/// kFileDirName 的 QString 形式（内联函数避免静态初始化顺序问题，调用点免 fromUtf8 包装）
inline QString fileDir() { return QString::fromUtf8(kFileDirName); }
constexpr const char *kTreeConfigFile = "/tree.config";             ///< 目录树勾选状态配置文件
constexpr const char *kBreakpointsStoreFile = "/breakpoints.json";  ///< 断点持久化文件
constexpr const char *kBreakpointsJsonKey = "breakpoints";          ///< 断点存储 JSON 键名
}  // namespace Paths

// ──────────────────────────────────────────────────────────────
//  MIME 类型（拖拽等内部协议）
// ──────────────────────────────────────────────────────────────

namespace Mime {
constexpr const char *kAutoCodeTab = "application/x-auto-code-tab";  ///< 编辑器标签拖拽协议
}  // namespace Mime

// ──────────────────────────────────────────────────────────────
//  通用 UI 文案（跨文件重复、语义一致）
// ──────────────────────────────────────────────────────────────

namespace UiText {
constexpr const char *kConfirm = "确定";                    ///< 确认按钮
constexpr const char *kCancel = "取消";                     ///< 取消按钮
constexpr const char *kDelete = "删除";                     ///< 删除按钮
constexpr const char *kConfig = "配置";                     ///< 配置列/按钮
constexpr const char *kRequired = "必填";                   ///< 必填标记
constexpr const char *kConfirmDelete = "确认删除";          ///< 删除确认对话框标题
constexpr const char *kNameCannotBeEmpty = "名称不能为空";  ///< 名称校验提示
constexpr const char *kFile = "文件";                       ///< 文件列标题
constexpr const char *kNew = "新建";                        ///< 新建按钮
constexpr const char *kColor = "颜色";                      ///< 颜色标签
constexpr const char *kLight = "浅色";                      ///< 浅色主题名
constexpr const char *kDatetimeFull = "年月日时分秒";       ///< 日期格式：年月日时分秒
constexpr const char *kYearMonth = "年月";                  ///< 日期格式：年月
constexpr const char *kDateRange = "日期范围";              ///< 查询类型：日期范围
constexpr const char *kEnableBreakpoint = "启用断点";       ///< 断点右键菜单
constexpr const char *kDisableBreakpoint = "禁用断点";      ///< 断点右键菜单
constexpr const char *kRemoveBreakpoint = "移除断点";       ///< 断点右键菜单
constexpr const char *kJsonParseError =
    "JSON 解析错误: %1";  ///< JSON 解析错误消息（%1 为解析错误说明）
constexpr const char *kJsonParseErrorTitle = "JSON 解析错误";  ///< JSON 解析错误提示框标题

// ── 跨文件高频通用文案（同一语义出现在多个模块的按钮/列头/提示）──
constexpr const char *kTip = "提示";                              ///< 通用提示对话框标题
constexpr const char *kMoveUp = "↑ 上移";                         ///< 行上移按钮
constexpr const char *kMoveDown = "↓ 下移";                       ///< 行下移按钮
constexpr const char *kUnnamed = "(未命名)";                      ///< 未命名占位
constexpr const char *kDescription = "说明";                      ///< 说明列/标签
constexpr const char *kDescriptionColon = "说明:";                ///< 说明标签（带冒号）
constexpr const char *kNumber = "数字";                           ///< 字段类型：数字
constexpr const char *kString = "字符串";                         ///< 字段类型：字符串
constexpr const char *kType = "类型";                             ///< 类型列/标签
constexpr const char *kNormal = "普通";                           ///< 查询关系：普通（非范围）
constexpr const char *kRange = "范围";                            ///< 查询关系：范围
constexpr const char *kPosition = "位置";                         ///< 位置列/标签
constexpr const char *kTitle = "标题";                            ///< 标题列/标签
constexpr const char *kName = "名称";                             ///< 名称列/标签
constexpr const char *kDefault = "默认";                          ///< 默认值标签
constexpr const char *kClose = "关闭";                            ///< 关闭按钮
constexpr const char *kOutput = "输出";                           ///< 输出面板/列
constexpr const char *kVariable = "变量";                         ///< 变量标签
constexpr const char *kValueType = "值类型";                      ///< 值类型列
constexpr const char *kActualValue = "实际值";                    ///< 实际值列
constexpr const char *kDisplayText = "显示文本";                  ///< 显示文本列
constexpr const char *kDataSourceScope = "数据源作用域";          ///< 数据源作用域标签
constexpr const char *kNoDataSource = "（未选择数据源）";         ///< 未选择数据源占位
constexpr const char *kSelectAll = "全选";                        ///< 全选命令
constexpr const char *kSave = "保存";                             ///< 保存按钮/命令
constexpr const char *kSaveFailed = "保存失败";                   ///< 保存失败标题
constexpr const char *kOpenFileFailed = "无法打开文件: %1";       ///< 打开文件失败（%1 为路径）
constexpr const char *kExecutionCancelled = "执行已取消";         ///< 脚本/调试取消提示
constexpr const char *kYearMonthDay = "年月日";                   ///< 日期格式：年月日
}  // namespace UiText

// ──────────────────────────────────────────────────────────────
//  控件对象名（objectName 与 QSS 选择器必须一致，集中定义防漂移）
// ──────────────────────────────────────────────────────────────

namespace ObjectNames {
constexpr const char *kTitleBar = "AuiTitleBar";                  ///< 自定义标题栏容器
constexpr const char *kTitleLabel = "AuiTitleLabel";              ///< 标题栏标题文字
constexpr const char *kAppIcon = "AuiAppIcon";                    ///< AC 程序图标
constexpr const char *kWindowFrame = "WindowFrame";               ///< 窗口外层 1px 边框
constexpr const char *kFileMenuButton = "AuiFileMenuButton";      ///< 标题栏「文件」菜单按钮
constexpr const char *kViewMenuButton = "AuiViewMenuButton";      ///< 标题栏「视图」菜单按钮
constexpr const char *kHelpMenuButton = "AuiHelpMenuButton";      ///< 标题栏「帮助」菜单按钮
constexpr const char *kGameWorkspaceButton = "AuiGameWorkspaceButton";  ///< 「工作区」菜单按钮
constexpr const char *kMessageBoxDialog = "AuiMessageBoxDialog";  ///< 统一消息对话框（测试定位用）
constexpr const char *kMessageBoxFirst = "AuiMsgFirst";           ///< 消息框首按钮
constexpr const char *kMessageBoxSecond = "AuiMsgSecond";         ///< 消息框次按钮
constexpr const char *kMessageBoxCancel = "AuiMsgCancel";         ///< 消息框取消按钮
constexpr const char *kGameDiagnostics = "gameDiagnostics";       ///< 游戏工作区问题列表（测试定位用）
}  // namespace ObjectNames

// ──────────────────────────────────────────────────────────────
//  快捷键定义
// ──────────────────────────────────────────────────────────────

namespace Shortcuts {
constexpr const char *kGoToDefinition = "F12";
constexpr const char *kJumpToBracket = "Ctrl+M";
constexpr const char *kSelectBetweenBrackets = "Ctrl+Shift+M";
constexpr const char *kFormatCode = "Ctrl+I";
}  // namespace Shortcuts

}  // namespace CodeConstants
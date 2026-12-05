/**
 * @file aui_style.h
 * @brief UI 公共样式工具类
 *
 * 集中管理全局颜色、样式表、风格适配等，供所有界面组件共用。
 */

#pragma once

#include <QColor>
#include <QFont>
#include <QFontMetrics>
#include <QMargins>
#include <QPointF>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QTextBlockFormat>
#include <functional>

#include "src/util/common/code_constants.h"
#include "src/util/ui/setting_store.h"

class QLabel;
class QKeySequenceEdit;
class QObject;
class QPainter;
class QStyle;
class QTabBar;
class QToolButton;
class QMenu;

class AuiStyle {
public:
  // ════════════════════════════════════════════════════════════
  //  基础颜色常量（从 SettingStore 读取，支持主题与自定义）
  // ════════════════════════════════════════════════════════════

  /// 配对括号匹配高亮背景的透明度（0-255）。集中在此便于统一微调深浅/明暗模式的醒目程度。
  // 若还想要更显眼，可继续上调（如 0x88）；想更淡就往下调。
  static constexpr int kBracketMatchBgAlpha = 0x80;

  /// 窗口背景色（状态栏、边框、对话框等）
  static QColor background() { return SettingStore::ins().color(QStringLiteral("ui.background")); }

  /// 自定义标题栏背景色（比 background 深，形成层次感）
  static QColor titleBarBackground() {
    return SettingStore::ins().color(QStringLiteral("ui.titleBarBackground"));
  }

  /// 标题文本 / 图标画笔颜色
  static QColor textColor() { return SettingStore::ins().color(QStringLiteral("ui.textColor")); }

  /// 活动 tab 文字色：深色主题下提亮为接近白色，确保与 tab 背景有足够对比度
  static QColor activeTabTextColor() {
    QColor c = textColor();
    return (c.lightness() > 128) ? c.lighter(118) : c;
  }

  /// AC 程序图标颜色（蓝色）
  static QColor appIconColor() { return SettingStore::ins().color(QStringLiteral("ui.textColor")); }

  /// 应用程序简称（图标文字）
  static QString appName() { return QStringLiteral("AC"); }

  /// 按钮 / 控件 hover 背景色
  static QColor hoverBackground() {
    return SettingStore::ins().color(QStringLiteral("ui.hoverBackground"));
  }

  /// 相对面板背景的轻微 hover 色：浅色下略深一点、深色下略亮一点，
  /// 保证任意背景上都是"轻微、协调"的悬停效果。
  /// （避免固定色（如 tabHoverBackground）在白色面板上显得过深——
  ///   tab 栏底色是 #e8e8e8 才显浅。）
  static QColor subtleHoverColor() {
    const QColor panel = panelBackground();
    return panel.lightness() > 128 ? panel.darker(106) : panel.lighter(120);
  }

  /// 次要文字（分组/分区标题等，比正文弱一档）
  static QColor secondaryTextColor() {
    return SettingStore::ins().color(QStringLiteral("ui.secondaryTextColor"));
  }

  /// 弱化文字（占位符、清空按钮等，最弱一档）
  static QColor mutedTextColor() {
    return SettingStore::ins().color(QStringLiteral("ui.mutedTextColor"));
  }

  /// 成功文字（状态提示用绿色）
  static QColor successTextColor() {
    return SettingStore::ins().color(QStringLiteral("ui.successTextColor"));
  }

  /// 非活跃面板的标签页文字颜色（灰色）
  static QColor inactiveTabColor() {
    return SettingStore::ins().color(QStringLiteral("ui.inactiveTabColor"));
  }

  /// 修改实心圆点颜色（标签栏 / 目录树共用）：
  /// 深色主题下用白色保证可见性，浅色 / 自定义主题沿用未选中灰
  static QColor modifiedDotColor() {
    const bool dark = (SettingStore::ins().theme() == SettingStore::ThemeDark);
    return dark ? QColor(Qt::white) : inactiveTabColor();
  }

  /// 编译按钮颜色，绿色
  static QColor compileButtonColor() {
    return SettingStore::ins().color(QStringLiteral("ui.compileButtonColor"));
  }

  /// 文件修改标记颜色，红色
  static QColor modifiedColor() {
    return SettingStore::ins().color(QStringLiteral("ui.modifiedColor"));
  }

  /// 修改文件名颜色（醒目的琥珀金，色相偏黄与错误红区分）
  static QColor modifiedTextColor() {
    const bool dark = (SettingStore::ins().theme() == SettingStore::ThemeDark);
    return dark ? QColor(0xff, 0xc4, 0x00) : QColor(0xb3, 0x77, 0x00);
  }

  /// 错误文本颜色（输出面板用），红色
  static QColor errorTextColor() {
    return SettingStore::ins().color(QStringLiteral("ui.errorTextColor"));
  }

  /// 通用边框颜色（浅灰），对应 #c8c8c8
  static QColor borderColor() {
    return SettingStore::ins().color(QStringLiteral("ui.borderColor"));
  }

  /// 深边框颜色（中灰），对应 #999 / #999999
  static QColor borderDarkColor() {
    return SettingStore::ins().color(QStringLiteral("ui.borderDarkColor"));
  }

  /// 面板背景色（白色），对应 #ffffff
  static QColor panelBackground() {
    return SettingStore::ins().color(QStringLiteral("ui.panelBackground"));
  }

  /// 编辑器背景色（与代码编辑框内容区一致），对应 #ffffff / #1e1e1e
  static QColor editorBackground() {
    return SettingStore::ins().color(QStringLiteral("editor.background"));
  }

  /// 列表交替行背景色（浅灰）
  static QColor listAlternateBackground() {
    return SettingStore::ins().color(QStringLiteral("ui.listAlternateBackground"));
  }

  /// 列表项悬停背景色（浅蓝）
  static QColor listHoverBackground() {
    return SettingStore::ins().color(QStringLiteral("ui.listHoverBackground"));
  }

  /// 列表项选中背景色（浅蓝）
  static QColor listSelectionBackground() {
    return SettingStore::ins().color(QStringLiteral("ui.listSelectionBackground"));
  }

  /// 目录树拖拽可放置目标的高亮背景色（绿色，与选中蓝色区分，适配浅/深主题）
  static QColor dropTargetBackground() {
    const bool dark = (SettingStore::ins().theme() == SettingStore::ThemeDark);
    return dark ? QColor(0x2e, 0x5c, 0x2e) : QColor(0xd9, 0xf2, 0xcf);
  }

  /// Tab 未选中背景色，对应 #e8e8e8
  static QColor tabUnselectedBackground() {
    return SettingStore::ins().color(QStringLiteral("ui.tabUnselectedBackground"));
  }

  /// Tab hover 背景色，对应 #dcdcdc
  static QColor tabHoverBackground() {
    return SettingStore::ins().color(QStringLiteral("ui.tabHoverBackground"));
  }

  /// 错误提示弹窗背景色（淡黄），对应 #ffffcc
  static QColor errorToolTipBackground() {
    return SettingStore::ins().color(QStringLiteral("ui.errorToolTipBackground"));
  }

  /// 保存全部按钮背景层颜色（灰色），与 inactiveTabColor 值相同
  static QColor saveAllButtonBgColor() { return inactiveTabColor(); }

  /// 模态对话框遮罩颜色（半透明黑色，覆盖父窗口形成"变暗"效果）
  static QColor modalOverlayColor() { return QColor(0, 0, 0, 80); }

  /// 图标按钮 pressed 半透明背景色（主题无关，保持半透明）
  static QColor iconButtonPressedBg() { return QColor(128, 128, 128, 80); }

  // ════════════════════════════════════════════════════════════
  //  编辑器 / 输出面板字体
  // ════════════════════════════════════════════════════════════

  /// 编辑器默认字体 family 常量（等宽编程字体），统一定义在 CodeConstants
  static QString defaultEditorFontFamily() {
    return QString::fromLatin1(CodeConstants::Editor::kDefaultEditorFontFamily);
  }

  /// 编辑器当前字体 family：跟随「代码字体」设置（未设置时用默认）。
  /// 注意：不得在 SettingStore 构造函数内调用（会重入 SettingStore::ins() 导致卡死），
  /// 构造函数中注册默认字体族时请改用 CodeConstants::Editor::kDefaultEditorFontFamily。
  static QString editorFontFamily() {
    const QString fam = SettingStore::ins().fontFamily(QStringLiteral("font.code"));
    return fam.isEmpty() ? defaultEditorFontFamily() : fam;
  }

  /// 设置界面「字体风格」下拉框候选字体：VSCode 常用的等宽编程字体（仅保留本机已安装）
  static QStringList monoFontCandidates();
  /// 编辑器默认字体大小（磅值）
  static int editorFontSize() { return 11; }
  /// 创建编辑器默认字体对象
  static QFont createEditorFont() {
    QFont font;
    font.setFamily(editorFontFamily());
    font.setFixedPitch(true);
    font.setPointSize(editorFontSize());
    return font;
  }
  /// 创建日志面板字体对象 — 字号与编辑器相同，字间距归零
  static QFont createLogFont() {
    QFont font = createEditorFont();
    font.setLetterSpacing(QFont::AbsoluteSpacing, 0.0);  // 列间距归零
    font.setPointSize(editorFontSize());
    return font;
  }

  /// 创建日志面板行块格式 — 行间隔为 0（只使用字体本身高度，无额外间距）
  static QTextBlockFormat createLogBlockFormat(const QFont &font) {
    QFontMetrics fm(font);
    QTextBlockFormat fmt;
    // 使用字体本身高度（ascent + descent），不加任何额外间距
    fmt.setLineHeight(fm.height(), QTextBlockFormat::FixedHeight);
    return fmt;
  }

  /// 日志面板完整样式表（背景色、文字色、边框色，统一由 AuiStyle 管理）
  static QString logPanelStyleSheet() {
    return QStringLiteral(
               "QPlainTextEdit { background: %1; color: %2; "
               "border: 1px solid %3; padding: 0px; }")
        .arg(panelBackground().name(), textColor().name(), borderColor().name());
  }

  // ════════════════════════════════════════════════════════════
  //  编辑器颜色
  // ════════════════════════════════════════════════════════════

  /// 行号区域背景色（浅灰）
  static QColor lineNumberBackground() {
    return SettingStore::ins().color(QStringLiteral("editor.lineNumberBackground"));
  }

  /// 行号文字颜色
  static QColor lineNumberTextColor() {
    return SettingStore::ins().color(QStringLiteral("editor.lineNumberText"));
  }

  /// 当前行高亮背景色（浅蓝，类似 VS Code 浅色主题）
  static QColor currentLineBackground() {
    return SettingStore::ins().color(QStringLiteral("editor.currentLineBackground"));
  }

  /// 括号匹配默认背景色（青色）
  static QColor bracketMatchColor() {
    return SettingStore::ins().color(QStringLiteral("editor.bracketMatch"));
  }

  /// 调试「断点命中」当前行高亮背景色。
  /// 用半透明淡色调（仅叠加底色、不改文字前景色），保证调试暂停行的代码在深浅主题下
  /// 都可读；用温暖的琥珀/黄区分于当前行的中性淡蓝，一眼看出执行到哪一行。
  /// 深色主题底色偏黑，用稍低透明度避免把浅色代码洗淡；浅色主题用更明显的柔和黄。
  static QColor debugLineBackground() {
    const bool dark = (SettingStore::ins().theme() == SettingStore::ThemeDark);
    return dark ? QColor(0x7a, 0x66, 0x1a, 0x4d) : QColor(0xff, 0xe9, 0xa8, 0x60);
  }

  /// 模板控制标签（${each}/${/each}、${if}/${/if}）成对高亮色（仅背景，不改文字前景色）。
  /// 用「半透明淡色调」降低存在感：只在编辑区底色上叠加一层淡淡的蓝洗，既提示开闭
  /// 又不抢眼；文字仍用 keyword() 原色（深色=浅紫、浅色=深紫），对比交给底色而非色块。
  static QColor templateTagColor() {
    const bool dark = (SettingStore::ins().theme() == SettingStore::ThemeDark);
    // 透明度较低（~33%）：够明显又柔和，深色略深、浅色略亮
    return dark ? QColor(0x5a, 0x70, 0xb0, 0x55) : QColor(0xa6, 0xbb, 0xec, 0x60);
  }

  /// 彩虹括号配色：按嵌套深度取色，相邻深度错开、深浅主题均可见。
  /// 返回 null 颜色表示深度超出配色范围（用默认括号色兜底）。
  static QColor rainbowBracketColor(int depth) {
    static const QColor light[6] = {QColor(0xc8, 0x4b, 0x4b), QColor(0xc0, 0x8a, 0x2e),
                                    QColor(0x6c, 0x9c, 0x35), QColor(0x2f, 0x8f, 0x8f),
                                    QColor(0x4a, 0x6d, 0xc8), QColor(0x8b, 0x5c, 0xb0)};
    static const QColor dark[6] = {QColor(0xf0, 0x8a, 0x8a), QColor(0xf0, 0xc6, 0x6e),
                                   QColor(0xa8, 0xd4, 0x6a), QColor(0x6f, 0xd9, 0xd9),
                                   QColor(0x8a, 0xab, 0xf2), QColor(0xc0, 0x9a, 0xe8)};
    if (depth <= 0 || depth > 6) return QColor();  // 无效/超界返回空色
    const bool isDark = (SettingStore::ins().theme() == SettingStore::ThemeDark);
    return isDark ? dark[depth - 1] : light[depth - 1];
  }

  /// 圆括号 () 匹配高亮色（珊瑚红）
  static QColor bracketParenColor() {
    return SettingStore::ins().color(QStringLiteral("editor.bracketParen"));
  }

  /// 方括号 [] 匹配高亮色（海绿色）
  static QColor bracketSquareColor() {
    return SettingStore::ins().color(QStringLiteral("editor.bracketSquare"));
  }

  /// 花括号 {} 匹配高亮色（皇家蓝）
  static QColor bracketBraceColor() {
    return SettingStore::ins().color(QStringLiteral("editor.bracketBrace"));
  }

  /// 括号不匹配警告色（红色）
  static QColor bracketMismatchColor() {
    return SettingStore::ins().color(QStringLiteral("editor.bracketMismatch"));
  }

  /// 错误波浪线颜色（红色）
  static QColor errorUnderlineColor() {
    return SettingStore::ins().color(QStringLiteral("editor.errorUnderline"));
  }

  /// @brief 绘制 VSCode 风格的错误波浪线（编辑器与标签栏共用，样式/粗细统一）。
  /// 沿 x1..x2 在基线 y 上绘制上下交替的半椭圆弧，细线(1.2px) + 平头端点，
  /// 波纹半宽 4px、振幅 2px；颜色由调用方传入。
  static void drawErrorUnderline(QPainter &p, int x1, int x2, int y, const QColor &color);

  /// @brief 绘制代码折叠箭头（v 形），用于行号区折叠标记。
  /// @param p    画笔
  /// @param centerOrTip 箭头顶点（向右时为开口左侧的折点；向下时为顶部折点）
  /// @param downward false=向右「>」（顶点朝左、开口朝右），true=向下「v」
  /// @param color 箭头颜色
  /// @param length 单臂长度（px）
  /// @param openAngleDeg 开口张角（两臂夹角，右上箭头与向下箭头一致，可调大）
  /// 自绘而非用文字「>/v」，以保证两个方向的开口角度完全一致且可调。
  static void drawFoldArrow(QPainter &p, const QPointF &centerOrTip, bool downward,
                            const QColor &color, qreal length = 5.0, qreal openAngleDeg = 100.0);

  /// 绘制实心向下三角箭头（下拉框/下拉按钮的下拉指示箭头共用，避免重复绘制代码）。
  /// @param center 箭头中心点
  /// @param color 箭头颜色
  /// @param width 箭头宽（px）
  /// @param height 箭头高（px）
  static void drawDownArrow(QPainter &p, const QPointF &center, const QColor &color,
                            qreal width = 8.0, qreal height = 4.5);

  /// 错误行背景色（浅红，类似 VS Code 的 #f2dede）
  static QColor errorLineBackground() {
    return SettingStore::ins().color(QStringLiteral("editor.errorLineBackground"));
  }

  /// 代码警告文字色（浅色橙黄 / 深色黄）
  static QColor warningColor() {
    return SettingStore::ins().color(QStringLiteral("editor.warning"));
  }

  /// 缩进参考线颜色（浅灰，类似 VS Code 的 indent guide）
  static QColor indentGuideColor() {
    return SettingStore::ins().color(QStringLiteral("editor.indentGuide"));
  }

  /// 缩进参考线高亮颜色（当前行所在层级，类似 VS Code 的 active indent guide）
  static QColor indentGuideActiveColor() {
    return SettingStore::ins().color(QStringLiteral("editor.indentGuideActive"));
  }

  /// 查找匹配高亮背景色（所有匹配项，浅红系）
  static QColor findMatchBackground() {
    return SettingStore::ins().color(QStringLiteral("editor.findMatchBackground"));
  }

  /// 查找当前匹配高亮背景色（当前选中项，更深一档浅红）
  static QColor findCurrentMatchBackground() {
    return SettingStore::ins().color(QStringLiteral("editor.findCurrentMatchBackground"));
  }

  /// 引用高亮背景色（「查找所有引用」后编辑器引用变色，浅红系；查找面板搜索同款）
  static QColor referenceHighlightBackground() {
    return SettingStore::ins().color(QStringLiteral("editor.referenceHighlight"));
  }

  /// 根据括号字符返回对应的高亮颜色
  static QColor bracketColorForChar(QChar ch) {
    switch (ch.toLatin1()) {
      case '(':
      case ')':
        return bracketParenColor();
      case '[':
      case ']':
        return bracketSquareColor();
      case '{':
      case '}':
        return bracketBraceColor();
      default:
        return bracketMatchColor();
    }
  }

  // ════════════════════════════════════════════════════════════
  //  布局尺寸常量
  // ════════════════════════════════════════════════════════════

  /// 标题栏按钮固定尺寸
  static QSize titleBarButtonSize() { return QSize(36, 26); }

  /// 标题栏布局边距（左右6px内间距，上下各2px增加高度）
  static QMargins titleBarMargins() { return QMargins(6, 2, 6, 2); }

  /// 标题栏布局间距
  static int titleBarSpacing() { return 4; }

  /// 窗口/界面字体大小（磅值）— 全局唯一来源，跟随设置（未自定义时默认 10）
  static int windowFontSize() { return SettingStore::ins().fontSize(QStringLiteral("font.ui")); }

  /// 对话框字体大小（px）：按窗口字号换算（pt→px ≈ ×4/3，+1，默认 10pt→14px）
  static int dialogFontSize() { return qMax(9, qRound(windowFontSize() * 4.0 / 3.0) + 1); }

  /// 标题栏标题字体大小（px）：按窗口字号换算（pt→px ≈ ×4/3，默认 10pt→13px）
  static int titleFontSize() { return qMax(9, qRound(windowFontSize() * 4.0 / 3.0)); }

  /// QSizeGrip 固定尺寸
  static QSize sizeGripSize() { return QSize(16, 16); }

  // ════════════════════════════════════════════════════════════
  //  全局样式表
  // ════════════════════════════════════════════════════════════
  /// @brief 主窗口全局样式表
  static QString mainStyleSheet();

  /// @brief 对话框专用样式表（QDialog + QLabel + QLineEdit + QPushButton）
  static QString dialogStyleSheet();

  /// @brief 面板输入框（文件过滤 / 查找搜索框）统一样式表，浅/深色主题自适应。
  /// @param selector QLineEdit 选择器，如 "#filePanelHeader QLineEdit"（文件面板）
  ///                 或 "QLineEdit"（查找面板，样式表设在面板上时自动作用于子控件）
  /// 背景=编辑器背景、文字=正文色、边框=通用边框、聚焦边框=选中背景
  static QString inputBoxStyleSheet(const QString &selector);

  /// 表格只读文本单元格（AuiCellReadBox）共用样式表
  /// @param selector 样式作用选择器，如 "QLineEdit"
  /// 无边框透明贴合（行背景/选中高亮透出，与下拉框列「整格蓝」一致），聚焦时
  /// 背景变选中强调色——只读文本的选中反馈与可编辑输入框一致
  static QString readBoxStyleSheet(const QString &selector);

  /// @brief 将 QKeySequenceEdit 作为表格 cellWidget 时调用的样式。
  /// 去掉内部 QLineEdit 继承的全局边框和背景，避免与表格网格线叠加成双层灰框；
  /// 独立对话框中的快捷键输入框不要调用，保留正常输入框边框。
  static void applyTableKeySequenceStyle(QKeySequenceEdit *edit);

  /// @brief 标题栏菜单按钮（QToolButton）专用样式表，直接设到按钮上
  static QString menuButtonStyleSheet();

  /// @brief 分段按钮容器样式：透明无边框，仅悬停时高亮。
  /// 容器设置动态属性 auiSegmentGroup=true 后整体应用本样式。
  static QString segmentButtonStyleSheet();

  /// @brief 分段按钮图标边长（标题栏页面切换等紧凑入口）
  static constexpr int kSegmentButtonIconSize = 14;

  /// @brief 弹出菜单（QMenu）专用样式表，直接设到菜单上
  static QString menuStyleSheet();

  /// @brief 应用「窗口字体」到 qApp 及所有已创建顶层窗口 — 窗口字体修改的统一切口。
  /// 递归对每个顶层窗口「未显式设置字体」的控件重设字体并重绘，使修改立即生效；
  /// 代码编辑器/目录树/表格等有意自定义字体的控件（WA_SetFont）不受影响。
  static void applyAppFont();

  /// 应用「标题栏菜单按钮」的样式表 + 调色板（双保险，Fusion 风格文字走 ButtonText 角色）
  static void applyMenuButtonStyle(QToolButton *btn);

  /// @brief 把"按当前主题重建样式"的动作绑定到主题/自定义颜色变化信号。
  /// 组件在构造期固化 QSS（如 setStyleSheet 拼入具体颜色）时必须通过它注册刷新，
  /// 否则切换主题后残留旧色（紧凑按钮白底、游戏工作区标题栏都曾因此出问题）。
  /// 内部会立即执行一次 apply，等价于"创建时应用 + 变化时重建"。
  /// @param owner 生命周期主体（控件/窗口），销毁时自动断开连接
  /// @param apply 重建动作（通常与创建时使用的是同一个 lambda）
  static void bindThemeRefresh(QObject *owner, std::function<void()> apply);

  /// 应用「弹出菜单」的样式表 + 调色板（Fusion 风格菜单文字走 Text/WindowText 角色）
  static void applyMenuStyle(QMenu *menu);

  // ════════════════════════════════════════════════════════════
  //  风格适配（跨平台兼容）
  // ════════════════════════════════════════════════════════════
  /// 确保 QTabBar 使用 Fusion 风格（Windows 原生风格忽略 setTabTextColor）
  static void ensureFusionTabBar(QTabBar *bar);

  /// 设置 tab 头上下左右空白（像素）：用代理样式覆盖 PM_TabBarTabHSpace/VSpace
  /// 注：HSpace 取 left+right、VSpace 取 top+bottom（Qt 按每边 HSpace/2 计算）
  static void applyTabBarPadding(QTabBar *bar, int left, int top, int right, int bottom);

  /// 设置标签栏聚焦状态并刷新：active=true 时当前标签用文字色、其余灰；
  /// active=false 时整体压暗为灰色（用于拆分面板区分聚焦/非聚焦）
  static void setTabFocusState(QTabBar *bar, bool active);

  /// 补全弹出列表样式表
  static QString popupListStyleSheet();

  /// 错误提示弹窗样式表
  static QString errorToolTipStyleSheet();

  /// 设置标题栏标签的样式（文字颜色、字号、透明背景）
  static void applyTitleLabelStyle(QLabel *label);

  /// 设置标题栏容器的样式（背景色、负外边距覆盖窗口边框）
  static void applyTitleBarStyle(QWidget *titleBar);

  /// 创建应用全局风格（Fusion 基础风格 + 程序化复选框/单选框指示器代理）。
  /// 指示器用 QPainter 直接绘制，绕开 Qt QSS 的 image 属性对图片支持不稳定的问题。
  static QStyle *createAppStyle();

private:
  AuiStyle() = delete;
};
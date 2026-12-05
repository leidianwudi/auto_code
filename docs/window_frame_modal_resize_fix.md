# 提示对话框关闭后窗口边缘无法缩放

日期：2026-12-05。范围为公共 `AuiWindow`，主界面、游戏工作区及统一无边框对话框共用修复。

## 现象与代码证据

用户反馈：打开提示对话框（例如退出确认）后，窗口四边无法拖动缩放，右下角三角仍可用。

右下角由 `QSizeGrip` 管理，边缘由公共层的 Win32 命中测试处理，因此一条路径失效不代表布局或业务 UI 全部损坏。无需推倒业务页面，但窗口交互和模态遮罩的生命周期需要集中管理。

静态确认的问题：

1. `WM_NCHITTEST` 屏幕物理坐标直接传入 Qt 逻辑坐标转换，非 100% DPI、多屏环境会算错边缘位置。
2. 缩放样式只在初始化时附加；窗口句柄、激活、模态解除与外部样式重写后没有统一恢复入口。
3. 遮罩是独立顶层窗口。旧注释称其随对话框隐藏，但代码只是延迟删除不可见句柄，未立即隐藏真正遮罩。
4. 遮罩登记直到延迟析构才释放，快速打开下一弹窗存在旧登记残留；标题栏拖动过滤器默认无父对象，缺少随窗口回收的归属。

这些是确认的实现缺口，尚未在用户机器执行原生交互测试，不能把“Qt 每次弹窗必然移除 WS_THICKFRAME”当作已证实根因。修复覆盖边框状态、坐标与遮罩路径，待原机器回归确认最终症状。

## 修复

- 全应用一个原生交互过滤器，按消息 HWND 查找当前受管窗口，不为每个临时对话框重复增删全局过滤器。
- 显示、激活、句柄变化、模态解除、DPI/样式变化后，合并检查缩放能力；首次命中也可补回缺失的 WS_THICKFRAME。仅缺失时更新，保留已有样式，不主动移动或激活窗口。
- 命中测试统一使用原生窗口矩形与物理坐标，边缘宽度随 DPR 缩放。Qt 客户区边缘按下可复用系统缩放；固定宽高、最大化、最小化和全屏有明确限制。
- 模态 Hide/析构立即隐藏遮罩并释放登记，对象仍延迟删除，保护当前调用栈的顶层窗口快照。重复释放幂等，旧对象析构不会误删新遮罩登记；嵌套弹窗只释放自己持有的遮罩。
- 标题栏拖动过滤器归窗口所有。沿用统一标题栏、边框、按钮和 QSizeGrip 外观。

API 依据：[Microsoft WM_NCHITTEST 坐标约定](https://learn.microsoft.com/en-us/windows/win32/inputdev/wm-nchittest)、[Qt QWindow 系统缩放](https://doc.qt.io/qt-6/qwindow.html#startSystemResize)。

## 回归与验证

新增 `auto_code_window_tests`，默认 offscreen；`--native` 使用 Windows 平台和真实 HWND 消息分发。覆盖逻辑边缘、固定宽度、最大化、提示接受/取消、嵌套弹窗、可见对话框直接销毁、样式丢失恢复、窗口标志/句柄变化、八方向命中及过滤器单实例。

构建入口和 CI 已接入离屏回归。AI 按仓库规则仅编译与静态检查，没有运行项目/测试 EXE、CTest 或真实桌面拖动；CI 配置修改未触发远端执行。离屏检查不能替代原生消息和实际鼠标拖动验收。

本轮第一次构建遇到 MSVC C1090（ac_ui.pdb 调试信息错误），见 `build/window-frame-build.log`，不计通过。仅清理 ac_ui 生成的对象与 PDB 后串行重建，结果见 `build/window-frame-rebuild.log`；UTF-8、文档链接和格式检查见 `build/window-frame-static.log`。

重建结果：auto_code、auto_code_window_tests、auto_code_ui_tests、game_visual_ui_tests、game_ui_tests 均编译通过。静态检查和构建脚本 AST 解析通过；未执行上述测试程序。重建中保留了未修改的 format_code.cpp 的 C4010 注释警告，不作为本轮源码错误处理。

开发者验收命令（本轮未执行）：

```powershell
cmake --build build --config RelWithDebInfo --target auto_code_window_tests --parallel 1
ctest --test-dir build -C RelWithDebInfo -R '^auto_code_window_tests$' --output-on-failure
& ./build/RelWithDebInfo/auto_code_window_tests.exe --native
```

在用户原机器运行当前构建的 auto_code，取消退出确认后逐一拖动四边和四角；再验证接受普通提示、嵌套对话框、多次连续开关、最大化还原，以及 100%/150%/200% 缩放和跨显示器移动。检查主界面和游戏工作区；记录是否仍出现“仅三角可缩放”。历史发布 ZIP 未更新。

# 验证记录

> 真机验收操作步骤、检查表和记录模板见 [ACCEPTANCE_TESTING.md](ACCEPTANCE_TESTING.md)；本文件只记录已执行结果，不替代真机验收。

## 0.5.7 本轮 1–8 项改进（2026-12-05）

实施与待运行场景见 [0.5.7 记录](../docs/game_visual_workspace_review_057.md)。本轮补准备任务代次、后台令牌值持有、映射确认、证据单任务加载、用例模式往返、自检定位和流式目录预算；沿用 Aui 风格，结果 schema 保持 v2。

| 检查 | 结果与证据 |
|---|---|
| UI、game_visual_ui_tests、game_ui_tests | 首轮编译通过：build/game-057-ui-build.log；补充修正后最终日志 build/game-057-ui-final-build.log |
| 核心 game_runner、game_framework_tests | 编译通过：build/game-057-game-core-build.log |
| 视觉 game_runner、game_framework_tests | 编译通过：build/game-057-game-vision-build.log |
| UTF-8、Python AST、本地文档链接、补丁空白及格式 | 使用静态检查，不导入或执行项目测试；记录 build/game-057-static.log |
| 新回归源 | O01–O08 对应 test_visual_ui.cpp 与 test_visual_runner.py；只编译/静态检查，未运行 |
| CI | 既有离屏入口包含新回归，新增 JUnit 与 CTest 日志上传；配置已修改，未触发远端执行 |

项目规则要求 AI 不运行项目 EXE。本轮未执行测试 EXE、CTest 或会启动 runner 的 Python 测试，也未连接真实游戏/雷电。O01–O08、既有 N01–N22 仍待开发者/CI 执行；历史通过记录不能作为本轮功能结果。发布 ZIP 未更新。

构建命令（仅构建，不执行目标）：

```powershell
cmake --build build --config RelWithDebInfo --target game_visual_ui_tests game_ui_tests --parallel 2
cmake --build build/game-core --config RelWithDebInfo --target game_runner game_framework_tests --parallel 2
cmake --build build/game-vision --config Release --target game_runner game_framework_tests --parallel 2
```

## 0.5.6 F01–F12 实施与编译（2026-12-05）

本轮代码行为见 [实施记录](../docs/game_visual_workspace_review_056.md)。下方版本记录保留为历史证据，不沿用为新路径已测试。

| 检查 | 结果 | 证据 |
|---|---|---|
| UI / RelWithDebInfo | game_visual_ui_tests、game_ui_tests 编译通过，依赖 auto_code/game_runner 亦完成构建 | build/game-056-ui-build.log |
| 核心 runner / RelWithDebInfo | game_runner、game_framework_tests 编译通过 | build/game-056-game-core-build.log |
| 视觉 runner / Release | game_runner、game_framework_tests 编译通过 | build/game-056-game-vision-build.log |
| 静态检查 | UTF-8、无替换字符、空白、Python AST、本地文档链接通过 | build/review056_static.py、git diff --check |
| N01–N22、旧 T01–T24、离屏/集成/真机 | 本轮未运行，不计为通过 | 遵守仅编译、不启动项目/测试 EXE 的仓库规则 |
| 发布 ZIP / 新机器部署 | 未更新 / 未验证 | 旧 ZIP 不包含本轮变更 |

复现命令（仅构建）：

```powershell
$cmake = 'D:/tool/Qt/Tools/CMake_64/bin/cmake.exe'
& $cmake --build build --config RelWithDebInfo --target game_visual_ui_tests game_ui_tests --parallel 2
& $cmake --build build/game-core --config RelWithDebInfo --target game_runner game_framework_tests --parallel 2
& $cmake --build build/game-vision --config Release --target game_runner game_framework_tests --parallel 2
git -c core.autocrlf=false -c core.whitespace=cr-at-eol diff --check
```

新增测试源包含只读设备/应用查询无输入、录制图冻结后再次编译、manifest 失败重载硬拦、宿主离线入口在途录制保护、非法文本跨步骤保留、可视化固定历史、异步证据等待、深层 builtin 快照、统一输入框取消语义。Python 测试只做 AST 检查，未运行 pytest/unittest；C++ 测试只编译，未启动测试程序。性能字段已经落盘实现，性能收益及真实负载未测量。

## 0.5.5 可视化身份、输入冻结与注释（2026-12-05）

本节为 0.5.5 历史验证。实现详见 [改造记录](../docs/game_visual_workspace_review_055.md)。

| 检查 | 结果 | 证据 |
|---|---|---|
| UI / RelWithDebInfo | game_visual_ui_tests、game_ui_tests 编译通过 | build/game-055-ui-build.log |
| 核心 runner / RelWithDebInfo | game_runner、game_framework_tests 编译通过 | build/game-055-game-core-build.log |
| 视觉 runner / Release | game_runner、game_framework_tests 编译通过 | build/game-055-game-vision-build.log |
| 静态检查 | UTF-8、无替换字符、补丁空白、Python AST、文档本地链接检查通过 | build/review055_static.py、git diff --check |
| 自动/离屏回归、T01–T24、真机 | 本轮未执行 | 按项目规则只编译，不启动项目或测试 EXE |
| 发布 ZIP | 未更新 | 旧 ZIP 不包含 0.5.5 能力契约 |

复现构建命令（只构建，不运行生成程序）：

```powershell
$cmake = 'D:/tool/Qt/Tools/CMake_64/bin/cmake.exe'
& $cmake --build build --config RelWithDebInfo --target game_visual_ui_tests game_ui_tests --parallel 2
& $cmake --build build/game-core --config RelWithDebInfo --target game_runner game_framework_tests --parallel 2
& $cmake --build build/game-vision --config Release --target game_runner game_framework_tests --parallel 2
git -c core.autocrlf=false -c core.whitespace=cr-at-eol diff --check
```

部署步骤可能提示 VCINSTALLDIR/VC 运行库探测警告，构建退出码为 0；这不等于干净机器部署已验证。自动回归须由开发者或 CI 执行，真实雷电、并发输入互斥、游戏恢复与性能须手动验收。

## 0.4.0 执行模式一致性与共享模型复测（2026-12-04）

本节为 0.4.0 历史记录；下方 0.3.0、0.2.x 同为历史记录。构建来自当前本地工作区，正式结果继续使用 v2，不兼容旧 v1。

| 检查 | 本轮结果 | 本地证据 |
|---|---|---|
| Release 视觉版 | 62 项集成测试全部通过 | build/game-040-vision-tests.log |
| 核心版 | 62 项中 56 项通过、6 项视觉测试明确跳过 | build/game-040-core-tests.log |
| 独立 ZIP 解压版 | 最小 PATH 下 62 项视觉集成测试全部通过 | build/game-040-package-tests.log |
| A750 / DirectML | 两种 ONNX 解码及 16 路共享会话、不同 profile 阈值通过 | build/game-040-gpu-tests.log |
| 框架纯函数 / 资源锁 / 外部命令 | 视觉版和核心版均通过 | build/game-040-framework.log、game-040-core-framework.log |
| 游戏工作区与原编辑器 | offscreen 回归通过；原编辑器 293 checks、0 failed | build/game-040-ui-tests.log、game-040-editor-tests.log |
| 既有引擎 | 顶层 242 checks、0 failed，子套件均无失败 | build/game-040-engine-tests.log |
| 工具 | 4 项通过 | build/game-040-tools.log |
| 编码 / 补丁 | 改动文件严格 UTF-8 解码、无替换字符；git diff --check 通过 | 本轮本地检查 |

新增和扩展的回归覆盖：两种模式一致的 executed/阶段事件/JSONL 和 gates；准备、执行、排队轮次与目标恢复期间取消；显式 restartAttempts=0；重启/就绪共用绝对超时；成功返回后的目标存活检查；manifest.targetHealth 与间隔类型校验；组崩溃保留终态并有界重启；冻结组内全部线程模拟原生卡死并验证父进程限时终止；父进程在组死亡后先补发松键再启动下一组；空失败选择和无法映射选择的退出码；profile 生效配置写入快照。

16 个无设备 lane 对同一模型交替使用 regular/strict profile，核对实际生效阈值、每路结果和证据目录，summary.detectorPool.sessionsCreated=1，排队峰值不超过容量 16。共享统计 scope=completedGroup，仅描述已完成的一组；组重启会重新创建会话，不将最后一组的数量当作整个运行累计值。GPU 查询确认本轮 Intel Arc A750 为 deviceId=1、LUID=00000000:0000ec71，索引与历史记录可能不同。

当前分发包：build/game-runner-0.4.0-reviewed.zip，22,090,413 字节，SHA-256：
83D388BE70FE7AA2DAF0B3B08C9F5CAACCE76E982DA3A69D1324A13AB436B9B6。

从 ZIP 解压至 build/game-runner-0.4.0-reviewed-check，PATH 仅保留 Windows/System32 与 Windows 后复测。分发内容包含运行时、CRT、许可、builtin 声明、示例、公共脚本及工具。先前本轮的临时 final 包已被 reviewed 包替代，不作为交付依据。

这些测试使用合成模型、无设备目标和模拟 ADB/VBox 命令，不连接真实游戏或设备。组模式可协作的错误按 lane 结束，原生卡死或进程崩溃需要终止整组，最多重启未完成且非超时责任方的任务一次；原始组失败仍保留为严格非零。真实魔兽世界、实际 VM/Android、WGC、新机器/远端 CI、真实 16 路负载和长稳仍需分别验收，不能用本轮合成回归替代。

## 0.3.0 七项补强最终验收（2026-12-04）

本节为 0.3.0 历史验收记录，不替代上方 0.4.0 结果。

| 检查 | 最终结果 | 本地证据 |
|---|---|---|
| 完整视觉分发包 | 41 项集成测试全部通过 | build/game-seven-package-tests.log |
| 核心版 | 41 项中 35 项通过，6 项视觉测试明确跳过 | build/game-seven-core-tests.log |
| 框架纯函数 / 资源锁 | 视觉版和核心版均通过 | game_framework_tests |
| 游戏工作区 | offscreen UI 回归通过，包含当前用例/profile、ROI/模板写入、草稿恢复 | build/game-seven-ui-tests.log |
| 既有引擎 | 测试进程成功；顶层 242 checks，VM 42、缓存 55 等子套件均无失败 | build/game-seven-engine-tests.log |
| 工具 | 4 项通过 | game_automation/tests/test_tools.py |
| 编码 / 补丁 | 改动文件严格 UTF-8 解码、无替换字符；git diff --check 通过 | 本轮本地检查 |

覆盖新增场景：独立 worker 并发超时、取消后未启动目标/轮次补齐、恢复 worker、跨 runner 设备互斥、控制管道失联、ADB 不支持的持续按键/hold 拒绝、VM worker 崩溃后父进程补发 key-up、目标 Windows 保留名拒绝、外部 import 快照复现及修改拒绝、模型/metadata 指纹变化拒绝、状态稳定等待/消失等待/检测等待、共享状态函数、即时断言文件/行号、失败重跑/历史比较、执行覆盖门槛与跨目标 HTML 报告链接。

ADB/VBox 命令由 game_backend_fixture 模拟，不连接真实设备，不等于实际 Android/虚拟机输入已验收。GPU 模型回归使用 Intel Arc A750，deviceId=0、LUID=00000000:0000ec71；使用两种输出格式的确定性合成模型，不能代表真实魔兽世界识别精度或负载性能。

最终包：build/game-runner-0.3.0-final.zip，21,931,074 字节，SHA-256：
FDF7871F74CC64041A42411F5FCEE6C4B106E2805C47B608A0FEC20666F1CC25。

从 ZIP 解压到 build/game-runner-0.3.0-final-check，PATH 仅保留 Windows/System32 与 Windows，完整视觉 41 项回归通过。运行时、CRT、许可、builtin 声明、示例、公共状态库和门槛示例均随包交付。仍未宣称全新机器、远端 CI、真实游戏/设备、WGC 或新多目标模型负载已验收。


## 0.2.1 五项修复复测（2026-12-03）

- 完整视觉版：30 项集成测试通过；核心版 30 项中 5 项视觉测试明确跳过，其余通过。
- 4 项工具测试通过，覆盖有效配置 hash 校验、调参基线许可、缺少旧配置拒绝和保留策略。
- stdout 不消费的情况下，取消和截止时间均能结束父进程，队列峰值不超过 1 MiB；完整汇总保留在磁盘。正常消费的多轮回归继续通过。
- 大小写身份冲突、Windows 设备名和非法包占位身份冲突均有回归，不再覆盖前一结果。
- 两种 ONNX 输出验证包默认类别、显式覆盖、空列表取消过滤、未知类别报错；报告保存生效配置、前后基线快照、配置差异和元数据 hash。A750 DirectML 回归通过。
- 界面回归验证 500ms 自动草稿、切换/关闭取消、保留草稿、导出失败不清除状态、成功导出清理草稿、原图变更拒绝、跨窗口互斥、进程退出后恢复和放弃时还原标注。原始数据集不被草稿写入。
- 既有引擎回归通过，含 VM 42 checks、缓存 55 checks 等子套件；本轮未修改通用引擎语义。
- 分发包 build/game-runner-0.2.1.zip：21,816,777 字节，SHA-256 BC9C0E5AC2F4819DBBC0122C1F743D544715F52A50CDB6DABF28A828E9093578。同机独立解压、仅 Windows PATH 下 30 项视觉集成测试通过；新机器验收边界不变。
- 日志：build/game-fixes-runner-tests.log、game-fixes-core-tests.log、game-fixes-ui-tests.log、game-fixes-gpu-tests.log、game-fixes-engine-tests.log。

本轮仅验证上述通用工程修复，未重新执行真实窗口输入或游戏验收，也未把历史 30 分钟样本当作最终构建的真实游戏长稳证据。

以下保留 0.2.0 的历史基线与外部验收边界。

日期：2026-12-03。正式模块已更名为 game_automation。本记录区分通用工程、合成数据、受控窗口和真实游戏。

## 环境与身份

- Windows 11 24H2、MSVC 2022、Qt 6.12.0。
- OpenCV 4.12.0、ONNX Runtime DirectML 1.24.4、DirectML 1.15.4。
- 有 Intel Arc A750、AMD Radeon 和软件渲染器；当前会话还枚举到同名 A750 项。DXGI 序号在任务期间发生变化，不能沿用旧 deviceId 判断实际显卡。
- 最终 A750 解码/精度回归明确记录 deviceId=0、名称 Intel(R) Arc(TM) A750 Graphics、LUID=00000000:0000ec71。名称/LUID 属于当次环境，不作为其他机器的固定配置。
- --list-adapters、detector.deviceName、environment.device 提供查询、校验和实际使用记录。

## 已通过的工程验证

| 范围 | 结果与证据 |
|---|---|
| 完整视觉 runner | 26 项集成测试全部通过，build/game-final-tests.log |
| 核心 runner | 视觉相关测试明确跳过，其余契约通过；完整构建记录位于 build/game-core-final-tests.log |
| 批量规模 | 20 用例×10 轮、两个 gameId，无漏跑 |
| 故障路径 | setup/teardown 失败、死循环、真实 worker 外部终止、取消保留原失败、严格重试、坏包隔离 |
| 协议/证据 | 大量日志、大汇总、Unicode 路径、PNG 和 HTML 证据链接 |
| 引擎 | 原 auto_code_tests 全部通过，含原始源文件诊断、VM 磁盘缓存往返；runner VM 关闭包内缓存写入 |
| 原界面 | auto_code_ui_tests：293 checks，0 failed |
| 开发工作区 | UTF-8 编辑、原图坐标、Aui 菜单保持、诊断跳转、YOLO 导入/错误拒绝、渲染 |
| 模型 | CPU 与明确记录身份的 A750：两种输出、类别过滤、NMS、letterbox、常驻会话、实际评估链路、显卡名称守卫 |
| 模型边界 | 外置 ONNX initializer 拒绝；离线 --image 覆盖 window 配置时允许显式 CPU 基准 |
| 评估/保留工具 | 3 项算法/门槛/目录保护测试通过 |
| 部署边界 | 解压目录、仅 Windows PATH 下离线示例通过；PE 无 QtGui/Widgets、MySQL、ORT 静态依赖 |
| 编码 | 修改文本严格 UTF-8 解码，Python 语法检查和 git diff --check 通过 |

合成 ONNX 的 mAP50=1 仅证明评估计算链路正确，不代表真实游戏精度。普通/交互 CI 已提供，但尚未在远端执行。

## 受控窗口与当前环境问题

build/game-desktop-validation-2/report.json 记录完整成功：DXGI 客户区抓帧、实际 click、F24 down/up 消息、第二 runner 桌面互斥、强杀 worker 后父进程 key-up、新恢复 worker 通过。

build/game-desktop-validation/results 下的结果及 build/game-desktop-final/report.json 记录环境阻断：DuplicateOutput 返回 HRESULT=0x80070005（E_ACCESSDENIED）。最终复测在输入前停止，并明确标记 blockedByEnvironment。不能把一次成功解释为该桌面长期稳定，也不能把环境拒绝伪装为游戏业务失败。

当前实际游戏、窗口模式、DPI 和无人争抢的专用交互桌面仍须用户验证。

## 资源长稳

build/game-soak-30min/report.json：同一个真实 worker 持续 1800.31 秒，暖机 120 秒后：

| 指标 | 首样本 | 尾样本 | 变化 |
|---|---:|---:|---:|
| worker 工作集 | 93,057,024 B | 93,720,576 B | +0.71% |
| worker 私有提交量 | 59,240,448 B | 59,756,544 B | +0.87% |
| worker 句柄 | 279 | 276 | 无增长 |
| parent 工作集 | 12,537,856 B | 12,656,640 B | +0.95% |
| parent 私有提交量 | 2,519,040 B | 2,588,672 B | +2.76% |
| parent 句柄 | 164 | 164 | 无增长 |

GPU 本地使用量采样中 AMD 项稳定为 7,835,648 B，其他项为 0。该次使用当时的 --gpu 1，不能把它标为 A750 的 30 分钟稳定性证明。长稳使用启动时的工程构建，测试期间继续补齐了其他功能。

随后 build/game-soak-final-60s/report.json 记录 60.27 秒补测，环境明确为 A750 DirectML，暖机 10 秒后工作集 +0.015%、私有提交量 -0.042%、句柄 277→277。此后增加的包内缓存禁写开关不改变该默认解释器资源循环。

以上使用输入相关的 32px 合成模型和 64×48 图片，不包含游戏进程，不证明 1080p/640 模型的 33ms/12ms、350MB、游戏负载或长期泄漏目标。所有原始采样保留在 build 下。

## 分发

最终包：build/game-runner-0.2.0-final.zip，21,805,681 字节；SHA-256：2B990581C60457B79F142074A9A19B8748BFE5104803366866F95EE88B97C960。包包含运行时 DLL/CRT、许可证、builtin.d.ac、示例、离线评估/保留工具、文件清单和快速开始。同机独立目录通过，未宣称已在全新机器或其他驱动组合验收。

## 需要用户完成的外部验收

1. 魔兽世界版本、窗口/显示配置、真实抓帧、输入接收、失焦与恢复。
2. 三个已知初态的业务用例、真实模板/训练权重和独立留出集。
3. 1080p/2K、多 DPI、游戏 UI 缩放与第二游戏支持矩阵。
4. 真实负载下闭环、推理、内存/显存和至少 30 分钟稳定性。
5. 专用交互 CI 节点、全新机器部署、新手配置和标注效率。

ui_state 和 input_roundtrip 默认 skip=true，window_smoke 仅做观测；均未被记为真实游戏业务回归通过。OpenVINO、OCR、跨平台、多机调度与并行帧管线保持计划范围外。

## 0.5.0 可视化工作区验证（2026-12-04）

本轮验证使用模拟 console/ADB、合成图像/模型和 offscreen 窗口，没有向真实模拟器或游戏发送操作。

| 项目 | 结果 | 证据（仓库 build 目录） |
|---|---|---|
| 核心 runner 原有回归 | 62 项，56 通过、6 项视觉测试按预期跳过 | game-visual-core-regression.log |
| 完整视觉 runner 原有回归 | 62 项全部通过 | game-visual-vision-regression.log；最终解压包再次通过，见 game-visual-package-regression.log |
| 新可视化 runner 契约 | 核心版/视觉版/最终解压包各 10 项通过 | game-visual-new-tests.log、game-visual-new-vision-tests.log、game-visual-package-new-tests.log |
| 可视化 UI | 编辑提交归属、启禁/撤销、独立草稿、冲突拒绝、原图坐标、录制截图、正常交接、失败启动状态通过 | game-visual-ui-new-tests.log；解压包见 game-visual-package-ui-tests.log |
| 既有游戏 UI | 通过 | game-visual-ui-regression.log |
| 原编辑器 / 引擎 | 293 / 242 checks，0 failed | game-visual-editor-regression.log、game-visual-engine-regression.log |
| 框架核心 / 视觉、工具 | 两个框架测试退出 0，4 项工具测试通过 | game-visual-framework-core.log、game-visual-framework-vision.log、game-visual-tools-tests.log |
| A750 DirectML | xyxy_score_class / yolo_v8 两种合成输出通过，实际设备 0，LUID 00000000:0000ec71 | game-visual-a750-tests.log |
| 独立部署 | ZIP 解压后最小 PATH，完整 runner 62+10 项、可视化 UI、auto_code headless 启动通过 | game-visual-package-*.log |

新增契约覆盖流程变量/条件/循环与 VM、生成快照和步骤失败映射、脚本依赖/篡改拒绝、子流程独立作用域与重复调用身份、参数覆盖和两种执行模式、禁用步骤/参数校验/无效断点、调试暂停/下一步/取消、中文及逗号实例名和实际串号关联、只读设备会话、触屏/文本/应用动作、旧帧拒绝及设备租约互斥。

最终分发包：build/game-workspace-0.5.0.zip，42,219,443 字节。
SHA256：307AEFFA7BAC370CBB9795B196F4D369715C70A01810E42B4BC65BD83E94C1EA。
包内同时包含 auto_code.exe、完整视觉 game_runner.exe、Qt/CRT、IDE 数据库 DLL 及推理 DLL。测试专用 UI/后端夹具和 offscreen 插件只复制到解压检查目录，没有混入最终 ZIP。

界面截图已检查：build/game-visual-workspace.png。使用步骤见 VISUAL_GUIDE.md。界面自动验证不等于真实雷电版本兼容认证；真实游戏资产、输入响应、旋转/DPI、断连恢复、两实例及 16 路负载仍待用户验收。后台缩略图、单目标取消、视频流、多指、中文输入和自由连线图未实现。

## 0.5.1 审查修正的验证状态（2026-12-04）

本轮修改对应审查建议 1–8：结构校验与运行编译分离、草稿恢复与独立存储、指定帧匹配、按设备/尝试隔离结果、子流程定义作用域、本机设备设置与显式保存默认设备、禁用通用步骤重试、文档/历史/运行状态拆分及 250ms 合并预览。

新增或扩展的测试源覆盖未完成流程恢复、子流程同名参数、设备刷新保留选择、不同设备及迟到终态隔离、指定帧与环形帧过期、设备覆盖不改写用例、拒绝业务输入/断言/子流程重试。CTest 已注册可视化 UI 和 runner 测试；CI 增加独立 UI job，并部署 offscreen 插件。

本轮按 .trae/rules/project_rules.md 的“AI 仅在代码层面支持：编译验证（build），但不运行程序验证”执行。没有运行项目测试程序、没有操作模拟器或游戏，旧版本通过记录不能视为 0.5.1 功能测试结果。开发者可执行 CTest 和 CI 新增入口验收。

编译日志：build/game-visual-review-build.log（工作区与两项 UI 测试目标）、build/game-visual-review-core-build.log（核心 runner/框架）、build/game-visual-review-vision-build.log（视觉 runner/框架）。发布 ZIP 未重打包；之前 0.5.0 ZIP 不包含本次修正。

## 0.5.2 新一轮 1–8 项改进（2026-12-05）

本轮先修复准备阶段请求冻结、动作/截图分离回执、试匹配旧框清理和精确数值输入，再增加正常结束恢复预览、离线批量预检、多版本草稿选择、问题定位、首次使用引导及运行确认摘要。通用数值控件位于 src/util/ui/component/aui_number_edit.h，业务界面继续复用现有 Aui 封装。

新增回归源覆盖：输入已执行但抓帧失败仍回执 applied、旧画面再次输入被拒绝；大数/高精度数值往返、非法和非整数值拒绝；识别框清理保持缩放和人工选择；自动草稿跳过不匹配版本；多项诊断；准备阶段锁定以及正常结束后恢复只读预览。新增 actionOutcome.v1 能力标记要求界面与 runner 配套更新。

本轮遵守 .trae/rules/project_rules.md 的“AI 仅在代码层面支持：编译验证（build），但不运行程序验证”。项目程序和测试程序未执行，真实雷电与操作体验待开发者或 CI 验收；旧版本的通过记录不代表本轮验证通过。

编译检查日志：build/game-052-build.log（工作区、两项 UI 测试目标），build/game-052-core-build.log（核心 runner/框架），build/game-052-vision-build.log（视觉 runner/框架）。一次并行构建遇到 MSVC PDB API 错误，后续降低并行度完成构建；该次失败不计为通过。Python 测试源仅做语法检查。旧分发 ZIP 未重打包。

## 0.5.3 全部审查项修正（2026-12-05）

本轮处理运行请求隔离、离线/恢复预约、帧归属、只读接口、运行状态与按钮、设备中文状态、尝试选择、相同配置免确认、同级复制、请求/停止预算、结构化设备错误、临时目录、确认后保存、增量渲染、问题本地化、统一对话框/有界数值控件和操作手册。逐项代码交付见 ../docs/game_visual_workspace_review_053.md。

| 验证项 | 本轮结果 |
|---|---|
| 工作区、game_visual_ui_tests、game_ui_tests | 编译通过；日志 build/game-053-ui-build.log |
| 核心 game_runner、game_framework_tests | 编译通过；日志 build/game-053-core-build.log |
| 完整视觉 game_runner、game_framework_tests | 编译通过；日志 build/game-053-vision-build.log |
| 测试源 | 新增确认取消/配置变化、外部修改拦截、运行临时文件回收、只读/复制/状态/帧归属等回归；只编译，未执行 |
| UTF-8、Python AST、文档链接、空白检查 | 本轮执行静态检查，不调用项目二进制 |

项目规则要求 AI 仅编译、不运行项目程序，因此未执行 CTest、测试 EXE、会启动 runner 的 Python 集成测试，未连接真实模拟器或游戏。上方历史版本的通过数字不能当作 0.5.3 功能测试结果。Qt 部署步骤仍有 VCINSTALLDIR 未设置警告，构建退出码为 0；这不代表新机器部署已经验收。

当前代码及构建版本为 0.5.3。旧 game-workspace-0.5.0.zip 未更新；请使用当前构建目录核验，完整视觉 runner 位于 build/game-vision/Release/game_runner.exe。手动回归先执行 VISUAL_GUIDE.md 第 10 章 L1–L12，再做真实输入、恢复、多实例和负载验收。

## 0.5.4 遗留边界和运行准备一致性（2026-12-05）

交付清单见 ../docs/game_visual_workspace_review_054.md，手工回归见 VISUAL_GUIDE.md 第 10 章 M1–M13。

- 工作区、game_visual_ui_tests、game_ui_tests：编译验证日志 build/game-054-ui-build.log。
- 核心 runner/框架：编译通过，build/game-054-game-core-build.log。
- 视觉 runner/框架：编译通过，build/game-054-game-vision-build.log。
- 新增测试源覆盖提交校验保留窗口、取消资产不提交、无会话交接、取消后持续刷新、切例关闭录制、旧运行列清理、子流程缓冲映射、外部配置提示及冻结副本/篡改拦截。
- UTF-8、格式、空白、Python AST 和文档链接做静态检查。

按项目规则，未运行项目/测试 EXE、CTest 或会调用 runner 的 Python 集成测试，未连接模拟器/游戏。旧版本功能通过记录不代表 0.5.4 已通过。Qt 部署的 VCINSTALLDIR 警告仍需与新机器部署验收区分。旧 ZIP 未更新。

# 验证记录

## 0.3.0 七项补强最终验收（2026-12-04）

本节为当前版本记录；下方 0.2.x 记录保留为历史，不替代本轮结果。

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

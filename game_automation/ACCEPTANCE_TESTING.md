# 游戏自动化真机验收测试指南

日期：2026-12-05

适用版本：当前 0.5.7 工作区（结果契约 v2、targetInspect.v1、gates schemaVersion=2）

本指南面向准备在真实游戏、真实 ADB 模拟器或真实虚拟机上做验收的开发者。自动化合成回归只能证明框架链路，不能替代真实游戏识别、输入接收、负载和长稳结果。

相关文档：

- 使用与配置说明：[README.md](README.md)
- 已执行记录：[VALIDATION.md](VALIDATION.md)
- 兼容矩阵与边界：[COMPATIBILITY.md](COMPATIBILITY.md)
- 优化方案：[../docs/game_automation_optimization_plan.md](../docs/game_automation_optimization_plan.md)

雷电可视化操作与身份、输入、证据、生命周期回归，先按 [VISUAL_GUIDE.md](VISUAL_GUIDE.md) 的 P、O、N、L/M 组执行；本文第 3.J 节给出可逐项打勾的手动验收顺序，A–I 继续覆盖桌面/ADB/VM 执行底座。

0.5.7 当前源码已完成 P 组生命周期/证据/自检以及 O01–O08、N01–N22 的回归源，但项目规则下本轮只编译和静态检查，未运行测试 EXE、CTest、Python 集成测试或真机。历史实测结果不代表这些路径通过；手动验收必须清场旧 GUI/runner/设备会话，使用同轮构建，并记录未执行项。

0.5.7 优先顺序：O01–O04（准备任务归属、映射确认、证据加载、解码预算）→ O05–O08（用例模式往返、错误定位、自检范围、目录预算）→ N01–N06（录制冻结、重载硬拦、离线生命周期）→ N07–N17（目标预检、应用归属、尝试、输入、监听、准备阶段）→ N18–N22（图片缓存、文件树预算、自检本地化、builtin/预算文档）。

## 0. 最小验收路径

时间有限时，至少按下面顺序跑完一条真实游戏闭环：

1. `--check-package` 确认包、模型、profile、后端和凭据；
2. `window_smoke` 不传 `--allow-input`，确认客户区抓帧和证据；
3. 一个已知初态的真实输入用例，传 `--allow-input`，确认点击/按键和恢复；
4. 2 路 ADB/VM `--multi`，确认结果目录和证据不串；
5. 16 路 `in_process_lanes` 暖机 + 30 分钟采样，记录内存/显存/吞吐；
6. 外部强杀游戏，确认自动重启并从入口重跑；
7. 用 `--gates` 和 `--rerun-failed` 检查发布门槛与失败重跑。

可视化工作区的真机最小闭环（与上面 CLI 路径并行，不可互相替代）：

1. 同轮构建 + 运行前检查；
2. 刷新雷电、选择安装/实例/实际串号、核对映射、连接并确认实时画面；
3. 新建/打开用例、新建方案、存目标/ROI、录制一个点击并升级为目标点击；
4. 当前设备运行 + 调试到选中，确认确认摘要、冻结和复制进度；
5. 勾选 2 台真实设备批量运行，检查预检、应用归属、尝试/证据和停止；
6. 取消后立即重跑，切源码/可视化往返，关闭设备确认离线与恢复；
7. 离线试跑不破坏画面/录制，查看报告和临时目录回收。

详细操作与 J0–J8 预期见第 3.J 节。任何一步出现无法解释的 skip、证据缺失或环境错误，都不能用后续“看起来跑通”覆盖。

## 1. 验收原则

1. **合成通过不算真机通过**：模拟 ADB、VirtualBox 命令、合成 ONNX、离线图片只能证明协议和计算链路。
2. **环境失败与业务失败分开记录**：抓帧被占用、桌面锁定、模拟器未启动、模型文件缺失属于环境/包错误，不能计入游戏业务通过率。
3. **脚本必须幂等**：被测游戏崩溃后不保存断点，runner 重启目标并从用例入口整段重跑；入口必须先恢复基线。
4. **严格结论优先**：重试通过不会清除首次失败；`--rerun-failed` 默认按严格结论选择，`--rerun-policy final` 才只看最终状态。
5. **每个结果可追溯**：记录 runId、summary.json、run-plan.json、report.html、每次尝试的 result.json/evidence，以及游戏版本、机器、GPU、DPI、profile 和模型 hash。
6. **不把 skip 算通过**：业务用例必须实际执行并满足断言；发布 gates 应拒绝 skip、缺失终态和未执行项。

## 2. 验收前准备

### 2.1 机器与环境

- Windows x64，MSVC 2022 运行库；建议使用完整视觉 runner，而非 `-CoreOnly` 构建。
- 专用交互测试机：游戏窗口位于未旋转、未锁屏、无人争抢的交互桌面；不要使用 Windows 服务会话。
- 记录并固定：
  - Windows 版本、显卡型号/驱动、GPU `deviceId` 与 LUID；
  - 显示器分辨率、DPI、游戏 UI 缩放；
  - 游戏版本、窗口模式（推荐无边框窗口化）、客户区物理尺寸；
  - profile 名称、模型 hash、模板/ROI 来源；
  - 模拟器多开实例、ADB serial、VM provider/名称。
- 同一设备有多个访问别名时，必须使用相同的 `source.resourceId` 或 targets `resourceId`；ADB 目标建议共用一个 `adb.exe`，避免多个 adb server 争抢 5037 端口。

### 2.2 构建与 runner

按 README 的构建章节执行，完整视觉 runner 通常位于：

```powershell
$runner = './build/game-vision/Release/game_runner.exe'
& $runner --version --json
```

要求：

- `protocolVersion`、`capabilityVersion`、`engineApiVersion` 与当前工作区一致；
- `vision=true` 才能执行模板/模型能力；核心版只能做无视觉的约定验证；
- 不要用 GUI 或交互脚本运行 `.exe` 做自动点击测试，真机输入由开发者手动确认。

### 2.3 包、模型与目标清单

- 用例包至少包含 `manifest.json`、`case.json`、入口 `.ac`；`schemaVersion` 必须为 2。
- `case.json` 的 `source.type` 为 `window`、`image`、`adb`、`vm` 或 `none`。
- `profile` 必须显式存在，包含 `w/h/dpiScale/uiScale`；目标可以在 `targets.json` 中用 `profile` 覆盖。
- 模型根目录每个模型 ID 一个目录，包含 `model.onnx` 和 `meta.json`；manifest 中声明模型 hash 与 contractVersion。
- ADB/VM 凭据通过环境变量引用，不要把密码写入包、脚本或 targets。
- 输出目录必须是新目录或可安全清理的目录；不要指向包内。

### 2.4 无副作用预检

在触碰设备前先执行：

```powershell
& $runner --list-adapters --json
& $runner --list-capabilities --json

$case = './game_automation/script/examples/world_of_warcraft/window_smoke.gcase'
$models = 'D:/game-models'
& $runner --check-package $case --models-root $models --json
```

通过标准：

- 退出码 0；
- `--check-package` 返回 `ok=true`；
- 每个包 `errors` 为空；
- 模型目录、meta、模板、profile、后端命令和凭据存在性检查通过；
- 不启动游戏、不启动 worker、不发送输入。

如果 `--check-package` 失败，先修复再继续，不要用运行失败来定位拼写错误。

### 2.5 开发工作区手动验收入口（0.5.7 必做）

除 CLI 外，必须在同一套 runner 上用开发工作区走一遍人工路径：

```powershell
./build/RelWithDebInfo/auto_code.exe --game-dev
```

前置：结束旧的 GUI、runner、预览会话和设备 worker；确认 GUI 与 runner 为同一轮构建；准备至少 2 台真实雷电实例、一个已安装游戏、模型根目录和一个包含真实目标/录制的可视化用例。

1. 在工作区菜单选择完整视觉 runner、模型根目录和当前用例包；执行“工作区 → 运行前检查”，确认只读、无输入、错误可定位（第 3.J 节 J0/J7）。
2. 刷新设备，选择安装/实例/实际串号；确认重复串号被阻止、手工映射需核对、实例重启后核对失效；连接并确认实时画面（J1）。
3. 走完查看、操作、取点、取图、缩放/平移、存目标/ROI、试匹配和录制（J2/J3）。
4. 新建/打开用例并切换方案；检查变量、子流程、脚本、条件、问题面板、草稿、外部修改和源码↔可视化往返（J3/J5）。
5. 分别执行当前设备、调试、2 台/4 台批量、自动重启、离线试跑；检查运行范围、参数覆盖、确认摘要、冻结包、复制进度、取消/停止和立即重跑（J4/J5/J6）。
6. 在多轮/多设备结果中切换尝试，确认证据、步骤投影、跟随行为、坏图/无图和缓存预算（J5）。
7. 检查报告、证据、临时目录回收、设置恢复、设备掉线/关闭后的收尾（J1/J8）。

完整的逐项操作、预期结果和 J1–J10 检查表见 **第 3.J 节**。GUI 验收不能替代 CLI 的 A–I 项、16 路长稳、崩溃重启和 gates 检查。

## 3. 验收级别与执行顺序

建议按 A → J 顺序执行，任一级失败先修复再进入下一级。A–I 是 CLI/执行底座，J 是 0.5.7 可视化工作区真机手动验收，两者不能用其中一方替代另一方。

### A. 工程回归（无游戏）

目标：确认当前构建自身可运行。

```powershell
python ./game_automation/tests/test_runner.py --runner '<视觉 runner>'
python ./game_automation/tests/test_runner.py --runner '<视觉 runner>' --vision
python ./game_automation/tests/test_tools.py

& '<cmake.exe>' --build build --target game_framework_tests game_ui_tests --config Debug -- /m
ctest --test-dir build -C Debug --output-on-failure
```

通过标准：

- 集成测试全部通过；视觉测试不得因为缺少 onnx/numpy 被误记为通过，构建能力不足时应明确 skip；
- `game_framework_tests`、`game_ui_tests`、`game_runner_protocol` 全部通过；
- 没有未解释的失败或超时。

### B. 离线示例与结果契约

```powershell
$out = './build/accept-offline'
& $runner --run './game_automation/script/examples/offline' --output $out
& $runner --run './game_automation/script/examples/offline' --output $out --repeat 10
```

通过标准：

- 退出码 0；
- `summary.json` 中 `resultSchemaVersion=2`，存在 `tasks`、`attempts`、`plan`、`selection`；
- `report.html` 可打开，证据链接可访问；
- 每个 `attempts[].resultDirectory` 下有 `result.json`、`events.jsonl`、`stderr.log` 和证据目录；
- `tasks[]` 的 `firstFailure`、`strictStatus`、`finalStatus`、`flaky` 符合脚本预期。

### C. 单目标窗口冒烟（不发送输入）

```powershell
$out = './build/accept-window-noinput'
& $runner --run './game_automation/script/examples/world_of_warcraft/window_smoke.gcase' `
  --output $out --models-root '<模型根>'
```

要求：

- 游戏已启动并位于前台、无边框窗口化、客户区完整；
- 不传 `--allow-input`；
- 先确认 `source.capture`：DDA 要求窗口未被遮挡；WGC 允许遮挡但不能最小化；
- 检查失败时 `failure.file` 指向原始源码，`failure.snapshotFile` 指向实际执行副本（默认查看副本）。

通过标准：

- 抓帧尺寸与 profile `w/h` 一致；
- 证据图是游戏客户区，不是桌面或黑屏；
- 无模板/模型命中时脚本按预期返回未匹配，而不是断言为通过；
- 不产生任何真实输入。

### D. 单目标真实输入

只在专用测试机、已知初态、可恢复环境执行。

```powershell
$out = './build/accept-input'
& $runner --run './game_automation/script/examples/world_of_warcraft/input_roundtrip.gcase' `
  --output $out --models-root '<模型根>' --allow-input
```

前置条件：

- 补齐真实模板/ROI、键位、已知初始状态、清理与 recovery；
- 游戏窗口必须保持前台；失焦或最小化应中止真实输入；
- ADB 不支持 `holdMs` 长按和相对鼠标移动；WGC 仍使用 SendInput，不能后台注入；
- VirtualBox 原生只有键盘，鼠标/VMware 输入需要配置 `vm.inputCommand` 访客代理。

通过标准：

- 实际点击/按键被游戏接收，截图或业务状态有可验证变化；
- 输入账本在失败、取消、强杀后能补发松键；
- `inputState`、恢复结论和 `baselineRestored` 与真实现象一致；
- 任何未确认恢复的失败，后续真实输入必须停止并标记原因。

### E. 多目标独立 worker（4 路、8 路）

准备 `targets.json`（示例为 2 路，实际按需增加）：

```json
{
  "concurrency": 4,
  "executionMode": "isolated_workers",
  "targets": [
    {"id": "ld-0", "type": "adb", "profile": "1080p",
     "androidPackage": "com.game.demo", "restartAttempts": 2,
     "adb": {"path": "D:/LDPlayer/adb.exe", "serial": "127.0.0.1:5555"}},
    {"id": "ld-1", "type": "adb",
     "adb": {"path": "D:/LDPlayer/adb.exe", "serial": "127.0.0.1:5557"}}
  ]
}
```

```powershell
$out = './build/accept-multi-4'
& $runner --run '<单个 .gcase>' --multi --targets './targets.json' `
  --output $out --repeat 3 --allow-input --models-root '<模型根>'
```

通过标准：

- 每个目标的 `attempts[]`、`tasks[]`、`resultDirectory` 完整且互不覆盖；
- 结果中的 `targetId`、`profile`、`round`、`snapshotId` 与 plan 一致；
- 同一设备被两个 runner 争用时，第二个 runner 明确返回设备租约错误，而不是静默执行；
- 取消后未开始的目标/轮次也有终态（cancelled/skipped），不会漏项；
- `summary.gates` 的 `planned/terminal` 一致。

### F. 16 路进程内 lane（重点）

目标：验证 `in_process_lanes` 在 16 个真实模拟器/VM 下的内存、显存、推理复用和隔离。

```json
{
  "concurrency": 16,
  "executionMode": "in_process_lanes",
  "targets": [
    {"id": "ld-00", "type": "adb", "profile": "1080p",
     "androidPackage": "com.game.demo", "restartAttempts": 2,
     "adb": {"path": "D:/LDPlayer/adb.exe", "serial": "127.0.0.1:5555"}}
  ]
}
```

实际目标请复制到 16 项，serial 按 `5555 + index*2` 或 `adb devices` 结果填写。所有 ADB 目标共用一个 adb.exe。

```powershell
$out = './build/accept-multi-16'
& $runner --run '<单个 .gcase>' --multi --targets './targets-16.json' `
  --output $out --repeat 3 --allow-input --models-root '<模型根>'
```

验收记录至少包括：

- 16 路启动后暖机 5–10 分钟的 `game_runner.exe` 工作集/私有提交量、句柄、GPU 专用显存；
- 运行 30 分钟后的同一组指标，判断是否有持续增长；
- `summary.detectorPool`（若当前构建输出）：会话创建数、队列容量、等待/丢弃统计；
- 每路抓帧耗时、推理等待、业务步骤耗时；
- 取消、单个游戏崩溃、单个目标失联时其他 lane 是否继续。

通过标准：

- 16 路全部产生终态，没有证据串图、目标串用或结果目录覆盖；
- 同一模型/执行设备只创建一个会话（或与 `detectorPool` 记录一致）；
- 推理排队有界，等待期间可取消，不把旧帧当作新观测；
- 内存/显存无不可控增长（具体阈值由项目在首轮基线后冻结）；
- 单个 lane 失败不会静默丢失其他 lane 结果；
- 与 `isolated_workers` 使用同一 targets/repeat 做对照，分别记录内存和吞吐；不能用历史单进程长稳数据代替 16 路负载。

注意：进程内 lane 的原生调用无法隔离到 lane，卡死时父进程到预算后终止整组并按规则重启；组模式可协作的脚本错误/超时才按 lane 结束。

### G. 游戏崩溃自动重启与入口重跑

为 ADB 目标配置：

```json
{
  "id": "ld-0",
  "type": "adb",
  "androidPackage": "com.game.demo",
  "androidActivity": "com.game.demo.MainActivity",
  "restartAttempts": 2,
  "healthTimeoutMs": 10000,
  "adb": {"serial": "127.0.0.1:5555"}
}
```

也可用通用命令：

```json
{
  "healthCommand": ["python", "D:/health/check_game.py", "{serial}"],
  "restartCommand": ["python", "D:/health/restart_game.py", "{serial}"],
  "restartAttempts": 2,
  "healthTimeoutMs": 10000
}
```

执行：

1. 正常启动用例，确认 `baselineRestored` 和入口完成；
2. 在外部强杀游戏进程（任务管理器或 `adb shell am force-stop`）；
3. 观察 runner 是否检测到目标不健康、执行 restart、等待健康，再从用例入口重跑；
4. 检查 `summary.tasks[].crashes`、`crashCount`、`recovered`、`lastCrashSignature`；
5. 失败超过 `restartAttempts` 时应记录 `recovery_exhausted`，不伪造通过。

通过标准：

- 游戏崩溃不被误报为 runner 崩溃；
- 重启后从入口整段重跑，不依赖断点、共享内存或旧进度；
- 每个崩溃保留证据目录和结果；
- 恢复成功不掩盖首次业务断言失败（严格结论仍按规则处理）；
- 重启命令必须配健康检查；健康检查失败不能计入业务通过。

### H. 失败重跑、门槛与发布

1) 失败重跑：

```powershell
# 第一次运行，记录 summary
& $runner --run '<case>' --output './build/accept-first'

# 修复脚本/配置后，只重跑失败任务（默认 strict，包含先失败后通过）
& $runner --run '<case>' --output './build/accept-rerun' `
  --rerun-failed './build/accept-first/<runId>/summary.json'

# 只重跑最终失败
& $runner --run '<case>' --output './build/accept-rerun-final' `
  --rerun-failed './build/accept-first/<runId>/summary.json' --rerun-policy final
```

检查 `selection.selected`、`selection.empty`、`selection.unmapped`、`selection.reason`；失败身份无法映射到当前工作区时应退出 4，不能静默成功。

2) 发布门槛（gates 必须 `schemaVersion=2`）：

```json
{
  "schemaVersion": 2,
  "minExecuted": 16,
  "maxSkipRatio": 0,
  "maxFlakyItems": 0,
  "requiredTargets": ["ld-0"],
  "requiredItems": [
    {
      "caseId": "my_game.menu_smoke",
      "targetId": "ld-0",
      "profile": "1080p",
      "requiredRounds": 3,
      "minSuccessfulBusinessAssertions": 1
    }
  ]
}
```

```powershell
& $runner --run '<case或suite>' --output './build/accept-gates' `
  --gates './gates.json' --models-root '<模型根>'
```

通过标准：

- `summary.gates.passed=true`；
- `missing`、`unexpected`、`duplicates` 为空；
- `flaky`、`recoveryFailed`、`unexecuted` 符合发布策略；
- 业务用例有至少一个成功业务断言，skip 不计入执行；
- gates 失败返回 1；包/版本错误返回 4；更严重错误保留。

3) 基线比较：

```powershell
& $runner --run '<case或suite>' --output './build/accept-compare' `
  --baseline './build/accept-gates/<runId>/summary.json'
```

检查 `summary.comparison.comparable` 和 `reasons`：runner 版本、引擎模式、模型、profile、设备变化时不能声称同条件性能提升；耗时差值只在双方都有足够重复样本时使用。

### I. 长稳与分发

长稳：

```powershell
python ./game_automation/tools/soak.py --runner '<视觉 runner>' `
  --output './build/accept-soak' --seconds 1800 --warmup 120 --gpu 0
```

记录首尾工作集、私有提交量、句柄、GPU 显存，并注明是否包含真实游戏进程。游戏崩溃、设备失联、取消后重启的次数单独统计。

分发：

```powershell
./game_automation/tools/package.ps1 -Runner '<视觉 game_runner.exe>' `
  -QtBin '<Qt/bin>' -Destination '<新目录>'
```

在仅保留 Windows/System32 的 PATH 下解压并运行离线示例；确认运行时 DLL、CRT、builtin 声明、示例、公共脚本和工具齐全。新机器验收仍需单独记录。

### J. 可视化工作区手动验收（0.5.7，真机）

本节面向开发者本人操作 GUI，不使用脚本代替鼠标点击。每次只改变一个条件，出现异常先停止，不要用后续“看起来正常”覆盖首个失败。

前置：

- 使用同一轮构建的 GUI、完整视觉 runner、模型根目录和 runner 支持的 `targetInspect.v1`；
- 结束旧 GUI、runner、预览会话、离线试跑和常驻探针；确认没有旧设备租约/worker；
- 至少 2 台真实雷电实例、一个已安装游戏、一个包含真实目标/ROI/录制步骤的可视化用例；
- 记录安装路径、实例 index、ADB serial、PID、分辨率方案、模型 hash、游戏版本和初始状态；
- 真实输入只在专用测试机、已授权 `--allow-input` 的场景执行。

#### J0 版本、清场与只读预检

1. 执行 `--version --json`、`--list-adapters --json`、`--check-package`；确认协议/能力/引擎 API 与 GUI 同轮，视觉能力为 true。
2. 工作区菜单选择同一 runner/模型根/用例，执行“工作区 → 运行前检查”。
3. 检查未保存修改提示：自检只覆盖磁盘已保存版本和默认配置，不含未保存流程、本次参数和设备覆盖。
4. 选第二条带位置的错误，点“定位”，确认关闭检查并跳到第二步；无位置错误时定位按钮禁用。

预期：自检只读、不启动游戏、不发送输入；错误有路径/步骤/字段；取消不改变文件。

#### J1 设备发现、映射、连接与掉线

1. 刷新设备；启动一个未运行实例；选择安装/实例/实际串号；核对设备详情中的方案、参数、映射状态。
2. 人为把两个实例绑成同一串号，确认连接/批量被阻止；修改手工串号和实例 PID 后，原“核对”标记失效。
3. 连接后确认实时画面、串号和状态行一致；双击设备行切换当前实例；运行中双击只切换证据，不切设备。
4. 关闭模拟器，确认状态显示离线、停止抓帧、不自动重连；刷新后旧串号必须仍在线才可恢复；5 FPS 在查看模式恢复为 5 FPS。
5. 连接状态下切换用例，确认旧图/旧框清空；源码 ↔ 可视化往返两轮，不重开工作区，方案与目录正确。

关联：O02、O05、N07、N08。验收记录必须包含安装路径、实例、PID、串号和“已核对/未核对”。

#### J2 画面模式、取点/取图、目标与录制

1. 查看模式选 5 FPS；操作模式做点击、滑动、长按；取点模式确认画面冻结；取图/ROI 模式框选；检查缩放、平移、适应画面和四边越界。
2. 冻结时确认帧龄显示“已冻结”而不是持续变红；刷新截图回到实时；试匹配零命中时旧框清空，人工框选保留。
3. 保存目标/ROI、管理目标（暂存、删除、取消）、使用证据取图；断连后只读画面不能取点/存目标；证据图未确认“使用证据取图”前不能当目标来源。
4. 开启录制，点击/滑动各一次，确认生成步骤且 `recording.image` 文件存在；把一个录制点击升级为目标点击，再保存。
5. 将录制步骤放入子流程并加入禁用步骤；冻结后实际运行，确认冻结包再次编译成功、录制图仍在、禁用步骤不误收集。
6. 在录制动作尚未完成时点整用例“离线试跑”，确认被拒绝或明确等待；动作完成后录制步骤仍完整。源码/套件运行前也应检查在途录制。

关联：N01、N02、N05、O03、O04。

#### J3 用例、方案、步骤编辑与冲突

1. 新建可视化用例，确认自动创建分辨率方案；打开已有用例，切换 profile，确认可视化页和源码页方案同步。
2. 覆盖全部步骤类型，至少验证点击目标、等待模板、条件判断、循环、变量、子流程、高级脚本、断言、录制和保存证据。
3. 在多个步骤中制造非法数字/条件原文，切到其他步骤再点保存/运行，确认错误仍保留并阻止保存/准备；问题面板点第二条错误应定位第二条。
4. 保存、恢复草稿、放弃修改、另存普通副本/草稿副本；包内和包外各保存一次，确认自己的写入不误报“磁盘变化”，真正外部修改仍保留冲突。
5. 源码页把 manifest 入口从 A 改成 B：先取消重载，确认所有运行入口被硬拦；再把 B 做成非法/缺失，确认仍不能按旧 A 启动；成功重载后确认方案、诊断、入口一致。
6. 源码 ↔ 可视化连续往返两轮，确认源码用例目录保留、未保存输入不会静默丢失。

关联：O05、O06、O07、N03、N04、N13、N14。

#### J4 运行范围、参数、确认、冻结与取消

1. 分别验证“运行当前设备”和“运行勾选设备”：当前设备行方案 B、设备参数 7、运行参数 3，确认单设备/调试/批量都使用 B 和 7；未勾选的行不参与。
2. 调试只操作当前设备；批量至少 2 台真实设备，确认勾选设备、当前设备、双击切换尝试三者的关系。
3. 打开“运行参数/设备参数”，输入合法与非法值；确认确认框列出实际串号、最终方案、应用、逐设备生效参数和运行参数。
4. 手工映射未核对时，确认框显式列出；勾选“相同配置不再提示”应不可用。完成核对后相同配置可免确认；实例 PID/串号/绑定变化后再次要求确认。
5. 观察准备阶段：输入摘要、确认后复核、复制、释放预览分别有状态；复制阶段文件数/字节数持续更新，不停在“发现并校验输入”。
6. 分别在编译、摘要、复制阶段点停止；确认不启动 runner、临时目录回收、旧任务不能取消新任务；停止 A 后立即准备 B 仍可正常开始。
7. 取消确认，确认流程内容/修改时间不变；恢复预览保持原模式/频率；新手动连接不带上一轮准备错误前缀；首次失败消息仍可在历史中查到。

关联：O01、N09、N15、N16、N17。

#### J5 调试、批量、尝试与证据

1. 在执行真实输入步骤前下断点，继续/单步/停止各一次；停止后重跑，确认旧暂停状态不影响新任务。
2. 批量 2 台/4 台执行：先制造一台离线/未授权，确认预检定位设备行；再恢复在线执行；检查自动重启包名和逐目标安装状态。
3. 在一台设备上切换“批量默认应用/设备应用”，断开后确认应用下拉只读；连接另一台设备时不继承上一台应用；包不存在时不自动选第一项。
4. 制造 A 有图/B 无图、A 好图/B 坏图、快速切换 A/B/C，确认只显示最新请求对应证据；无图/坏图清空旧图，不把旧图投影到新尝试。
5. 检查 64MiB 解码缓存和 3200 万像素拒绝提示；工作区只保留一个在途解码，连续选择只执行最新一张。
6. 两页分别手动选择历史尝试，确认都会关闭“跟随最新尝试”；重新勾选后只跟随当前目标最新尝试，步骤投影与证据一致。

关联：O03、O04、N10、N11、N12、N18。

#### J6 离线试跑与探针

1. 录制动作在途时点整用例离线试跑，确认拒绝/等待原因明确，动作完成后仍有录制步骤。
2. 离线试跑启动、停止、失败各一次；确认设备实时画面、设备租约、恢复预约和录制上下文不被清空；离线运行中设备执行提示等待。
3. 确认“停止离线试跑”和“停止设备运行”作用范围不同；离线结束后不出现“预览已断开”的错误恢复。
4. 常驻模板/检测探针只操作固定样本；切图/切例后的迟到回执不得覆盖新样本或设备画布。

关联：N05、N06、O01、O03。

#### J7 自检、文件树、应用与预算

1. “运行前检查”故意缺模板/模型、输入超预算、未知依赖，确认中文原因可读、可定位；无步骤信息时不提供无效定位。
2. 展开大工作区，确认目录后台加载、过滤 results/evidence/cache/VCS、显式 inputs 单独可见；链接被拒绝。
3. 目录达到 20000 扫描/10000 显示/1000 显式检查时出现“未完整显示”；点“停止后台查询与目录加载”可取消，重新展开可重试。
4. 未连接也可设置批量默认包名/设备应用并从所选设备只读枚举应用；取消输入保留旧值，明确确定留空才清除覆盖。
5. 检查 GUI/runner 安装目录 builtin 不一致时的行为；冻结身份、实际执行声明和报告可追溯。

关联：O06、O07、O08、N19、N20、N21、N22。

#### J8 结果、报告与收尾

1. 每个尝试检查 `result.json/events.jsonl/evidence` 和报告链接；临时运行包退出后回收，录制证据和报告保留。
2. 切换历史尝试查看失败步骤、原文/执行副本和证据；源码移动/修改后提示，不套用旧行号。
3. 关闭窗口、断开设备、重新打开工作区；确认运行配置/设备覆盖/应用按范围恢复，输入授权不持久化，旧错误不污染新连接。
4. 记录未执行项、环境阻断和业务失败，不以跳过项计通过。

#### J 组检查表

| 编号 | 场景 | 关键预期 | 结果 |
|---|---|---|---|
| J0 | 版本/自检/清场 | 同轮构建；自检只读；错误可定位 |  |
| J1 | 发现/映射/连接/掉线 | 重复串号阻止；核对失效正确；不自动重连 |  |
| J2 | 画面/目标/录制 | 冻结正确；录制图存在；录制运行冻结包可编译 |  |
| J3 | 用例/编辑/冲突 | 跨步骤错误保留；重载失败硬拦；往返不丢输入 |  |
| J4 | 范围/确认/冻结/取消 | 覆盖正确；复制进度；停止不等旧任务；取消不改文件 |  |
| J5 | 调试/批量/尝试/证据 | 预检定位；应用不串设备；证据只投最新请求 |  |
| J6 | 离线试跑/探针 | 在途录制拒绝；画面/租约不被破坏；迟到回执丢弃 |  |
| J7 | 自检/文件树/应用/预算 | 中文提示；目录预算与取消；应用只读枚举 |  |
| J8 | 结果/恢复/收尾 | 报告/证据完整；设置按范围恢复；无旧错误残留 |  |

## 4. 检查表

可视化工作区手动验收使用第 3.J 节的 J0–J8 检查表；下表 A–I 继续覆盖 CLI/执行底座，两者都必须执行。

| 编号 | 检查项 | 命令/证据 | 通过标准 | 结果 |
|---|---|---|---|---|
| A1 | runner 版本/协议 | `--version --json` | 版本一致 |  |
| A2 | 包检查 | `--check-package` | `ok=true`，无 errors |  |
| A3 | 工程回归 | test_runner/ctest | 全部通过，skip 有原因 |  |
| B1 | 离线示例 | `--run offline` | 退出 0，summary v2 |  |
| B2 | 结果/证据 | summary/report | 链接可访问，目录完整 |  |
| C1 | 窗口抓帧 | window_smoke 无输入 | 客户区证据正确，无输入 |  |
| D1 | 真实输入 | `--allow-input` | 游戏接收，恢复/松键正确 |  |
| E1 | 4/8 路隔离 | `--multi` | 结果不串，取消有终态 |  |
| F1 | 16 路进程内 | `in_process_lanes` | 全终态，会话复用，无串图 |  |
| F2 | 16 路资源 | 30 分钟采样 | 无不可控增长 |  |
| G1 | 崩溃重启 | 外部强杀 | 重启后入口重跑，证据保留 |  |
| H1 | 严格重跑 | `--rerun-failed` | 选择数/原因正确 |  |
| H2 | gates | `--gates` | passed=true，无缺失/意外 |  |
| H3 | 基线比较 | `--baseline` | 可比性标记正确 |  |
| I1 | 长稳 | soak.py | 指标记录完整 |  |
| I2 | 分发 | package.ps1 + 干净 PATH | 示例可运行 |  |

## 5. 结果判读

- 退出码：0 成功/显式跳过；1 断言；2 脚本；3 超时；4 包/版本/参数/选择；5 环境；6 内部错误/崩溃/协议/恢复；7 取消。批量按 6>4>5>3>2>1>7>0 聚合。
- `summary.tasks[].strictStatus` 与 `finalStatus` 必须分开看；重试通过不代表首次失败消失。
- `summary.selection`：`baseline.no-failures` 是空成功；`selection.unmapped`/`selection.target-mismatch` 是失败身份无法映射，应退出 4。
- `summary.startup`：检查发现/执行/总耗时，不要把启动成本算成业务耗时。
- `run-plan.json`：对照计划任务与实际终态，确认没有漏跑。
- `report.html`：查看任务级 strict/final、首次失败证据、崩溃/恢复链接；HTML 只是汇总入口，最终以 JSON 为准。
- `summary.comparison.reasons` 非空时，不能把耗时/状态变化直接归因于代码或模型调优。

## 6. 常见问题

| 现象 | 优先检查 |
|---|---|
| 退出 4，提示 schemaVersion | manifest/gates 是否 v2；gates 是否有 `schemaVersion=2` |
| 退出 4，`selection.empty`/`unmapped` | 基线是否来自当前工作区；caseId/targetId/profile/round 是否变化 |
| 抓帧黑屏或桌面 | DDA 被遮挡、窗口最小化、WGC 不可用、显示器旋转/跨屏 |
| 输入无效 | 是否 `--allow-input`；窗口是否前台；ADB 是否支持 hold；WGC 仍需 SendInput |
| ADB 目标找不到 | adb path/serial；5555+index*2；同一 adb.exe；设备是否授权 |
| VM 抓帧失败 | Tools/权限/用户/passwordEnv；VM 是否运行；provider/name 是否正确 |
| 模型检测失败 | models-root/meta/hash/contractVersion；`--list-adapters` 的 deviceId/名称；是否允许 CPU 回落 |
| 16 路内存高 | 是否同一模型/设备会话复用；队列是否积压；是否误用 isolated_workers |
| 崩溃后没有重启 | `healthCommand`/`restartCommand` 是否配置；`restartAttempts` 是否 0；健康检查是否成功 |
| 停止不生效 | 是否显式 `--control-stdin`；GUI/supervisor 是否传入；取消预算是否足够 |

## 7. 验收记录模板

每次真机验收至少保存：

```text
日期：
执行人：
构建/runner 版本（必须同轮）：
git 提交：
结果契约版本：2；targetInspect.v1 是否可用：
Windows / 驱动：
GPU / deviceId / LUID：
显示器 / 分辨率 / DPI / 游戏 UI 缩放：
游戏版本 / 窗口模式 / 客户区尺寸：
雷电安装路径 / 实例 index / PID：
设备串号映射（哪些已核对，哪些未核对）：
profile / 模型 hash / 模板/ROI 来源：
可视化用例 / flow 修订 / 录制图片：
运行范围：当前设备 / 勾选设备；调试 / 批量
targets.json / gates.json：
运行模式：isolated_workers / in_process_lanes
并发数 / repeat / 自动重启配置：
确认摘要（应用/串号/方案/逐设备参数）：
冻结包输入清单 / 摘要耗时 / 复制耗时：
summary.json：
run-plan.json：
report.html：
退出码：
通过项：
失败项（环境/业务/包/协议分类）：
O01–O08 结果：
N01–N22 结果：
J0–J8 可视化手动验收结果：
崩溃重启次数 / 恢复结果：
内存/显存/句柄采样：
遗留问题与复现步骤：
```

验收结论必须区分：

- **工程通过**：自动化测试和离线示例通过；
- **真机通过**：真实游戏窗口/输入/识别/负载通过；
- **环境阻断**：设备、桌面、驱动、凭据或权限导致无法测试；
- **未覆盖**：本轮没有执行的矩阵项。

只有前两项可以写入发布结论；环境阻断不能计为业务通过。

## 8. 0.5.7 手动验收优先级

0.5.7 的 O、N、J 组当前都只有回归源和编译检查，没有运行证据。场景定义见 [O01–O08](../docs/game_visual_workspace_review_057.md#回归清单) 与 [N01–N22](../docs/game_visual_workspace_056_optimization_plan.md#6-回归与验收清单)；建议按下面顺序实际执行，前一组未通过不要跳到下一组：

1. **阻断与安全（优先）**
   - O01 停止 A 后立即准备 B，旧任务不能取消/覆盖 B；
   - O02 手工映射核对、PID/串号变化后重新确认；
   - O03/O04 历史证据切换、坏图/无图、连续解码只保留最新请求；
   - N01/N02 录制图片进入冻结包、子流程/升级目标/禁用步骤；
   - N03 manifest A→B 重载失败硬拦；
   - N05/N06 录制在途离线试跑、离线生命周期与探针迟到回执；
   - N07/N08 批量 ADB 在线预检、未核对/别名映射；
   - N09 当前/调试/批量目标清单、等待状态与最终尝试归属。
2. **编辑与跨页（J3/J5）**
   - O05 源码/可视化往返；O06/O07 第二条错误定位与自检磁盘范围；O08 目录预算/取消；
   - N04 普通保存/冲突/方案刷新；N10/N11 应用归属与批量默认应用；
   - N12 两页手动选择固定历史；N13/N14 非法输入、副本与监听。
3. **性能与准备（J4）**
   - N15 编译/摘要/复制分别取消；N16 准备失败恢复后新连接不带旧原因；
   - N17 16 目标多组配置编译去重、输入变化和 UI 响应；
   - N18 多目标多轮图片缓存；N19 大目录/历史结果/工作区快速切换。
4. **自检与契约（J7）**
   - N20 输入错误中文定位；N21 builtin 安装差异；N22 10000 文件/512MiB 预算与历史 2GiB 失效说明。
5. **真实设备与发布底座**
   - 继续第 3 节 A–I：2/4/8/16 路、真实输入、崩溃重启、gates、长稳、干净机器分发；
   - 真实雷电/游戏矩阵和 16 路长稳必须单独记录，不能用离屏 UI 测试代替。

验收结论仍按第 7 节区分“工程通过 / 真机通过 / 环境阻断 / 未覆盖”；O、N、J 中未执行或仅有源码回归的项必须写入“未覆盖”，不能写成通过。既有 `game_visual_ui_tests`、`game_ui_tests` 和 Python runner 协议入口已补回归源；CI 输出 JUnit 与 CTest 日志。测试源编译、CI 执行、真实游戏验收必须分别记录，首个失败不得被后续重试覆盖。

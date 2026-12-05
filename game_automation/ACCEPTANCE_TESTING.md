# 游戏自动化真机验收测试指南

日期：2026-12-05

适用版本：当前 0.5.6 工作区（结果契约 v2、gates schemaVersion=2）

本指南面向准备在真实游戏、真实 ADB 模拟器或真实虚拟机上做验收的开发者。自动化合成回归只能证明框架链路，不能替代真实游戏识别、输入接收、负载和长稳结果。

相关文档：

- 使用与配置说明：[README.md](README.md)
- 已执行记录：[VALIDATION.md](VALIDATION.md)
- 兼容矩阵与边界：[COMPATIBILITY.md](COMPATIBILITY.md)
- 优化方案：[../docs/game_automation_optimization_plan.md](../docs/game_automation_optimization_plan.md)

雷电可视化操作与本轮状态一致性回归，先按 [VISUAL_GUIDE.md](VISUAL_GUIDE.md) L、M、N、O 组执行；下文继续覆盖桌面/ADB/VM 执行底座。

0.5.5 先结束旧版本会话/worker，使用同轮构建的 GUI 和 runner。优先验证 [T01–T24](../docs/game_visual_workspace_next_refactor_plan.md#6-回归与验收清单) 中的设备互斥、单设备/调试覆盖、恢复 FPS、跨页重载和无图尝试；源代码测试已补充但本轮未执行。历史实测结果不代表这些新增路径通过。

0.5.6 优先执行 [N01–N22](../docs/game_visual_workspace_056_optimization_plan.md#6-回归与验收清单) 中的 N01–N06；新增只读查询、应用配置、异步图片与目录加载也需实测。使用同轮 GUI/runner，确认 targetInspect.v1；源码测试编译不能替代运行断言。

## 0. 最小验收路径

时间有限时，至少按下面顺序跑完一条真实游戏闭环：

1. `--check-package` 确认包、模型、profile、后端和凭据；
2. `window_smoke` 不传 `--allow-input`，确认客户区抓帧和证据；
3. 一个已知初态的真实输入用例，传 `--allow-input`，确认点击/按键和恢复；
4. 2 路 ADB/VM `--multi`，确认结果目录和证据不串；
5. 16 路 `in_process_lanes` 暖机 + 30 分钟采样，记录内存/显存/吞吐；
6. 外部强杀游戏，确认自动重启并从入口重跑；
7. 用 `--gates` 和 `--rerun-failed` 检查发布门槛与失败重跑。

任何一步出现无法解释的 skip、证据缺失或环境错误，都不能用后续“看起来跑通”覆盖。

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

### 2.5 通过开发工作区验收（可选）

除 CLI 外，也可以在同一套 runner 上用开发工作区做人工验收：

```powershell
./build/RelWithDebInfo/auto_code.exe --game-dev
```

步骤：

1. 在工作区菜单选择完整视觉 runner、模型根目录和当前用例包。
2. 核对工具栏 gameId/id、目标和 profile；载入真实截图，按实际 UI 缩放标定 ROI/模板。
3. 先“试匹配模板 / 试跑模型”，确认模型 hash、EP、设备名和阈值符合预期。
4. 选择 targets.json 后运行并发用例；在“预览”下拉中切换目标/尝试，确认每个目标只显示自己的证据图和最后观测。
5. 运行中查看诊断：默认打开 `snapshotFile`（实际执行副本），原始源码作为子项提供。
6. 点击停止，确认状态依次显示取消/释放并保留终态；运行中关闭窗口应先请求停止。
7. 外部修改脚本或 case.json 后再运行，确认不会用旧编辑器缓冲覆盖磁盘；冲突时应保留副本或明确覆盖。

GUI 验收不能替代 CLI 的 16 路长稳、崩溃重启和 gates 检查，但可以验证人工操作路径、证据预览和保存冲突行为。

## 3. 验收级别与执行顺序

建议按 A → H 顺序执行，任一级失败先修复再进入下一级。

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

## 4. 检查表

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
构建/runner 版本：
git 提交：
结果契约版本：2
Windows / 驱动：
GPU / deviceId / LUID：
显示器 / 分辨率 / DPI / 游戏 UI 缩放：
游戏版本 / 窗口模式 / 客户区尺寸：
profile / 模型 hash / 模板来源：
targets.json / gates.json：
运行模式：isolated_workers / in_process_lanes
并发数 / repeat：
summary.json：
run-plan.json：
report.html：
退出码：
通过项：
失败项（环境/业务/包/协议分类）：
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

## 0.5.7 优先回归

新增 [O01–O08 场景](../docs/game_visual_workspace_review_057.md#回归清单)，尚未运行。先执行取消后立即重跑、实例重启后重新确认、A 加载/B 缓存切换和连续解码，再检查模式往返、自检磁盘范围/第二条错误定位、目录预算及取消。随后继续 N01–N22 与真实设备矩阵。

既有 game_visual_ui_tests/game_ui_tests 和 Python runner 协议入口已补回归源；CI 输出 JUnit 与 CTest 日志。测试源编译、CI 执行、真实游戏验收分别记录，失败与未运行项不能标成通过。

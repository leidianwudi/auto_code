# 多游戏 UI 自动化测试框架

`game_automation/` 是正式产品模块，包含 runner、能力层和开发工作区；`tests/` 是框架自身的验证代码。目录由原 game_test 更名，执行程序仍为 game_runner。

游戏差异放在独立 .gcase 配置和 .ac 脚本中；抓帧、模板、ONNX、输入、进程看护和报告共用同一实现。魔兽世界是首个待真机标定的示例，不是框架中的专用分支。

## 可视化连接雷电（0.5.7）

启动完整分发包 auto_code.exe，进入“工作区 → 游戏测试”，默认使用可视化编排。支持雷电发现/启动/连接、截图预览、点按/滑动/长按、取点/取图、图片试匹配、步骤树、变量/条件/循环/子流程、操作录制、单步调试和设备勾选运行。

首次操作见 [VISUAL_GUIDE.md](VISUAL_GUIDE.md)。模板匹配需要视觉 runner；真实模拟器和游戏待用户验证。CLI 与工作区共用执行器，截图预览不是视频流。

0.5.7 修复取消后重跑的任务归属、设备重启后的免确认遗漏、历史证据加载残留和用例模式重载；自检明确磁盘范围并定位选中错误。证据单任务解码、目录流式扫描，预算与回归清单见 [本轮实施记录](../docs/game_visual_workspace_review_057.md)。功能与真机验收待执行，发布 ZIP 未更新。

0.5.1 修正了未完成流程的保存/恢复、指定帧匹配、多设备步骤状态隔离、子流程参数作用域和本机设备设置。连接不自动写回用例，新增“新建方案 / 保存默认设备”显式入口；任意步骤重试已关闭，优先使用条件等待及任务恢复。本轮仅完成编译与静态验证，新增测试待开发者或 CI 执行；旧 0.5.0 ZIP 未更新。

0.5.4 补齐取消刷新、无会话交接、变量/资产事务、原子切例、录制重置、源码运行选择、外部文件监听、后台诊断和冻结运行包。逐项见 [本轮交付](../docs/game_visual_workspace_review_054.md)。本轮编译/静态检查与功能/真机验收分别记录；旧 ZIP 未更新。

0.5.3 修复可视化覆盖串用、离线/恢复状态、旧画面归属和只读绕过；采用先校验/确认后保存的运行流程，加入尝试选择、相同配置免确认、同级复制、有界请求预算及临时目录回收。常见诊断中文化，对话框和有界数值输入复用统一 UI。逐项交付见 [本轮修正清单](../docs/game_visual_workspace_review_053.md)，操作与回归步骤见 [VISUAL_GUIDE.md](VISUAL_GUIDE.md)。本轮只做编译及静态检查，测试源与真机体验待开发者/CI 验证。

0.5.2 增加准备阶段锁定与运行确认、动作/截图分离回执、识别框替换、统一精确数值输入、正常结束恢复预览、多版本草稿选择、问题定位和首次使用引导。工作区中的“游戏名称”是本机包名别名。新版本需配套支持 actionOutcome.v1 的 runner；旧 ZIP 未更新。本轮仍只做编译及静态验证。

0.5.5 实施设备必需串号租约、单设备/调试覆盖、依赖闭包冻结、完整配置重载、尝试同步和设备摘要。逐项状态见 [0.5.5 改造记录](../docs/game_visual_workspace_review_055.md)。源码与回归测试源已更新，编译与运行验收分别记录；旧 ZIP 未更新。业务注释约定见 [COMMENTING.md](COMMENTING.md)。

0.5.6 修复录制图片冻结、失败重载继续运行、离线试跑破坏设备状态等问题；新增只读批量预检、独立应用配置、未提交属性保留、图片缓存预算、按需文件树和可视化运行前检查。逐项行为与验证边界见 [0.5.6 实施记录](../docs/game_visual_workspace_review_056.md)。新 UI 继续复用 Aui；本轮编译/静态检查不等于运行或真机通过，旧 ZIP 未更新。

## 已实现与验证边界

- 纯 CLI，无 Qt Widgets/MySQL 依赖；游戏工作区复用原编辑器和主题。
- 包/版本/路径/资产校验，setup/entry/teardown/recovery，串行批量、重复运行。
- 独立 worker、Job Object、显式 `--control-stdin` 取消、阶段/总超时、输入账本和父进程兜底释放。
- 业务断言不可被 catch 吞掉；坏包、脚本错误、环境错误、超时、崩溃分别报告。
- DXGI 客户区抓帧，WIC Unicode 图像读写，OpenCV ROI 模板匹配。
- ONNX Runtime DirectML、显式 CPU 离线基准，YOLOv8 原始输出及 xyxy/score/class 输出。
- JSONL、每次尝试的 JSON/证据、汇总 JSON 和本地 HTML。
- 有界性能样本、P50/P95/P99、工作集/私有提交量。
- 截图拖框、ROI/模板保存、常驻离线调参、诊断跳转、YOLO 导入/导航/导出与负样本。
- 显式分辨率 profile、精度回退门槛、CI 工作流及结果保留工具。

受控 Win32 窗口已验证抓帧、实际输入消息、强杀后释放、桌面互斥和恢复；真实游戏输入兼容性、显示配置、模型精度和游戏性能仍需运行游戏后验证。没有内置魔兽世界模型、模板、账号操作、自动战斗或反作弊规避。

真机验收步骤、检查表和记录模板见 [ACCEPTANCE_TESTING.md](ACCEPTANCE_TESTING.md)；已执行结果见 [VALIDATION.md](VALIDATION.md)，兼容矩阵见 [COMPATIBILITY.md](COMPATIBILITY.md)。

## 构建

环境：Windows x64、VS 2022 C++/Windows SDK、Qt 6.12 MSVC。可传 Qt/CMake 路径，不需要修改全局 PATH。

```powershell
# 完整视觉 runner；固定 OpenCV 4.12.0、ORT 1.24.4、DirectML 1.15.4。
./game_automation/tools/build.ps1 -CMake 'D:/tool/Qt/Tools/CMake_64/bin/cmake.exe' -QtRoot 'D:/tool/Qt/6.12.0/msvc2022_64'
# 同时构建 IDE 和测试。
./game_automation/tools/build.ps1 -CMake '<cmake.exe>' -QtRoot '<Qt MSVC 根目录>' -WithIde
# 不下载视觉依赖的核心版本。
./game_automation/tools/build.ps1 -CMake '<cmake.exe>' -CoreOnly
```

完整 runner 位于 build/game-vision/Release/game_runner.exe。普通源码工程默认不下载外部依赖，常规构建中的 runner 若 vision=false，就不能执行模板/模型检测；请使用完整构建或在 IDE 选择视觉 runner。

依赖放在 build/game-deps，CRT 与 Qt 一致。ORT 显式加载；父进程、--version 和 IDE 不初始化推理会话。

## 先跑离线用例

```powershell
$runner = './build/game-vision/Release/game_runner.exe'
& $runner --version --json
& $runner --list-adapters --json
& $runner --run './game_automation/script/examples/offline' --output './build/game-results'
& $runner --run './game_automation/script/examples/offline' --output './build/game-results' --repeat 10
```

图片由 tools/generate_fixtures.py 生成。示例验证匹配、坐标和多游戏包隔离，不证明真实游戏识别精度。

summary 事件打印 summaryPath，打开同目录 report.html。每次尝试保留 result.json、events.jsonl、stderr.log、evidence/。stdout 为 JSONL，诊断走 stderr。大批量 summary 事件只带路径和数量，完整结果读取 summary.json。summary v2 以 `tasks` 聚合同一 taskId 的全部尝试，保留 `firstFailure`、`strictStatus`、`finalStatus`、`flaky` 与恢复结论；`selection` 记录失败重跑的选择结果。

## 开发工作区

```powershell
./build/RelWithDebInfo/auto_code.exe --game-dev
./build/RelWithDebInfo/auto_code.exe --open '<用例包或套件目录>'
```

也可从代码生成窗口“工作区 → 游戏测试”进入。首次使用在工作区菜单选择完整视觉 runner、模型根目录。

1. 打开或新建包，编辑 manifest.json、case.json 和脚本。
2. 载入截图，拖框保存命名 ROI 或模板；滚轮缩放，坐标始终为原图物理像素。
3. “离线用例”执行完整脚本；“试匹配模板 / 试跑模型”只运行所选截图上的能力，并复用独立进程中的模型会话，不发送输入。
4. 运行用例使用包内数据源；勾选“允许真实输入”才传 --allow-input。
5. 停止走取消协议，父进程仍提交结果；运行中关闭先请求停止。
6. 返回代码生成时隐藏游戏窗口，保留编辑状态；设置使用 gamedev 分区。

可通过 tools/validate_dataset.py 校验类别、框坐标、文件配对和重复样本；--require-splits 检查训练/验证集都非空。

可导入带 classes.json、images/{train,val,test}、labels/{train,val,test} 的 YOLO 数据集；类别、框、配对及跨 split 内容重复先校验。Alt+Left/Right 导航、撤销目标框，未导出的修改在编辑后约 500ms 自动写入独占恢复草稿；切换数据集、载入新截图和关闭时可保留草稿、放弃或取消。启动会提示恢复，也可使用“恢复标注草稿”。草稿不写原数据集，正式标注仍需显式导出。UI 限制 10000 张、100000 框和 16 MiB 标签。

数据标注可添加多个目标框，也支持已建立类别映射后的空标签负样本，显式选择 train/val/test 导出。类别 ID 保序，相同图像跨 split 会拒绝；仍需按采集场次划分相邻帧，工具无法自动推断场次。data.yaml 记录导出时的绝对根目录，移动数据集后需更新 path。

## 用例包

.gcase 是目录，至少含 manifest.json、case.json、main.ac。普通 Windows 扩展名文件关联不适用于这个目录约定。

```json
{
  "schemaVersion": 2,
  "engineApiVersion": 1,
  "capabilityVersion": 1,
  "gameId": "my_game",
  "id": "menu_smoke",
  "name": "菜单状态回归",
  "entry": "main.ac",
  "setup": "setup.ac",
  "teardown": "teardown.ac",
  "recovery": "recovery.ac",
  "target": {"title":"My Game","match":"contains","activate":true},
  "timeouts": {"startup":10000,"setup":10000,"entry":30000,"teardown":10000,"attempt":60000,"cancelGrace":500},
  "retry": {"count":0,"reasons":[]}
}
```

source.type 为 window/image/adb/vm/none；window 可用 source.capture 选择 dda（默认，DXGI 桌面复制，窗口不能被遮挡）或 wgc（Windows Graphics Capture，窗口被其它应用遮挡时仍可抓帧，但不能最小化）；image.path 相对包根；adb 需要 source.adb.serial（例如 127.0.0.1:5555），可选 source.adb.path 指定 adb.exe，抓帧与输入都在后台完成，不受窗口遮挡和前台焦点影响。wgc 只解决抓帧，真实键鼠仍走 SendInput、要求窗口在前台；需要后台操作请使用 adb 或对应 VM 通道。--image 显式覆盖数据源便于复现，结果写 --output。不同游戏可以共享 runner；suite 只枚举直接子目录中的 .gcase。Windows 下用例组合身份按大小写不敏感判重，并拒绝设备名及尾部点号；非法包终态使用保留的内部命名空间，避免覆盖真实用例。

setup 失败跳过 entry，正常错误仍执行 teardown；取消或强杀后的恢复依靠看护和独立 recovery，不依赖脚本 finally。runner 的 VM 模式关闭源码目录的磁盘缓存，框架不向只读包生成 .ac_cache；IDE 默认缓存行为保留。

真实用例失败且不能确认基线已恢复时，停止后续真实输入并记录 skipped 原因。

重试最多一次，仅匹配 retry.reasons，重新启动 worker 并执行 setup。首次失败保留；重试通过仍返回非零，summary.flakyCases 单列波动用例。`--rerun-failed` 默认按严格结论选择，因此波动用例会再次执行；只有显式 `--rerun-policy final` 才跳过最终通过的任务。

## .ac 能力

统一调用 call("game","函数",{参数})。现有引擎语句式 call 直接传第三个值，表达式式 call 将实参包装成数组；适配器兼容两条路径，保留旧脚本语义。

| 函数 | 参数 / 结果 |
|---|---|
| metrics | {}，当前 worker 工作集/私有提交量、句柄、各 DXGI 设备显存使用量；不包含游戏进程 |
| echo / now / params | 参数回显 / 单调计时 / case.params |
| step | {name,state:"begin"或"end"}，步骤耗时和分位数 |
| capture | {}，帧 ID/尺寸/更新时间，不返回像素 |
| findTemplate / findAll | {name,roi?,threshold?,scale?,scales?,maxCount?}，found/items、坐标和分数 |
| detect / detectCached | {roi?,classes?,conf?,iou?,maxCount?,maxAgeMs?}，框、模型版本/hash、EP 和耗时 |
| windowInfo | {}，客户区位置/尺寸、DPI，不暴露 hwnd |
| key / keyDown / keyUp | {code,holdMs?}，持续输入纳入账本 |
| click / clickOn | {x,y,button?,holdMs?} 或 {name,...}，客户区物理像素 |
| mouseMoveRel | {dx,dy}，游戏是否接受合成输入需实测 |
| sleep / waitFor | {ms} 或 {name,timeoutMs,intervalMs?}，可取消；waitFor 自动更新帧 |
| assert / assertFound | {condition,message?} 或 {name,...}，失败不能由 catch 擦除 |
| log / saveEvidence | {text} 或 {tag}，有界日志和 PNG 证据 |

detector.classes 提供包默认类别过滤；调用参数 classes 优先，显式 [] 清除过滤，未声明类别名报错。返回 effectiveConfig 和 modelMetadataHash 可追溯实际处理配置。

findTemplate 支持可选 scales 数组（0.1..4，最多 16 档）做多尺度兜底搜索：逐档匹配取全档最高分，结果附带命中的 scale；模板在某一档放不下时跳过该档而不是报错。findAll 与 scales 互斥（findAll 只支持单 scale）。多尺度用于分辨率变化后的粗定位，正式标定仍应固定单一 scale。

普通未命中返回 found=false/空 items。参数错误可 catch；包/环境/内部故障有独立致命记录。输入后旧像素失效，下次识别前必须 capture。

分辨率守卫使用 guards.w/h/dpiScale，标注保存 case.calibration。不同分辨率的 ROI/模板使用独立配置；尚未实现自动锚点迁移或通用缩放适配。

## 模型契约

--models-root 下每个模型 ID 一个目录，含 model.onnx、meta.json：

```json
{
  "contractVersion":1,
  "file":"model.onnx",
  "modelVersion":"my-detector-v1",
  "inputLayout":"NCHW",
  "inputType":"float32",
  "inputSize":640,
  "color":"RGB",
  "normalization":"0_1",
  "letterbox":"center_114",
  "outputFormat":"yolo_v8",
  "classes":["npc","unit","item"]
}
```

manifest.models.detector 为 {id,hash,contractVersion:1}，hash 是 ONNX 的 SHA-256。case.detector.model 引用别名 detector；ep 默认 directml，deviceId 为 DXGI 适配器索引，多显卡/远程显示环境的序号可能变化，先执行 --list-adapters；可额外设置 detector.deviceName（例如 A750）校验名称。检测结果和 environment.device 会记录实际名称、LUID 与 deviceId，不能只按旧序号宣称使用了某张卡。

支持单文件内嵌权重、固定 batch=1/NCHW/float32；不支持动态尺寸、外置权重、多输入/输出、FP16/量化或任意 YOLO 变体。yolo_v8 输出 [1,4+类别数,N]，xyxy_score_class 输出 [1,N,6]，后者为模型输入像素坐标。

DirectML 关闭 memory pattern，顺序 Run，默认禁止 CPU EP 回落。可显式设置 allowCpuNodes，但须另用 profiling 证明重计算未回落；ep 字段表示选择的后端，不代表所有节点都在 GPU。CPU 仅作显式离线基准，window 源拒绝 CPU。OpenVINO 保留接口边界，当前未接入。

## 魔兽世界验证步骤

1. 在自有/授权测试环境运行客户端，无边框窗口化，客户区完整位于一个未旋转显示器。
2. 修改 examples/world_of_warcraft 包的窗口规则；示例标题不保证匹配全部语言/版本。
3. 先运行 window_smoke，不加 --allow-input，检查客户区证据。
4. 自行采集 ready/opened 模板和 ROI，按 UI 缩放/DPI 标定。
5. ui_state、input_roundtrip 默认 skip=true；补齐模板、已知初态、键位、清理/恢复后再启用，不能将跳过算作业务通过。
6. 准备验证输入时才加 --allow-input，焦点失去或最小化会中止。

```powershell
& $runner --run './game_automation/script/examples/world_of_warcraft/window_smoke.gcase' --output './build/wow-results'
```

## 测试和分发

```powershell
python ./game_automation/tests/test_runner.py --runner '<game_runner.exe>'
# --vision 的合成 ONNX 测试需要 Python onnx/numpy，无需训练模型。
python ./game_automation/tests/test_runner.py --runner '<视觉 game_runner.exe>' --vision
./game_automation/tools/package.ps1 -Runner '<视觉 game_runner.exe>' -QtBin '<Qt/bin>' -Destination '<新的分发目录>'
```

退出码：0 成功/显式跳过，1 断言，2 脚本，3 超时，4 包/版本/参数，5 环境，6 内部错误/崩溃/协议/恢复，7 取消。批量优先级 6>4>5>3>2>1>7>0。没有用例为 4；跳过数量在 summary.counts 中明确列出。

timings 分位数覆盖最近 2048 个样本，count 为累计数量，sampleCount 为窗口大小；phase:* 包括阶段解析与执行。游戏闭环用 step 显式圈定，并另外测游戏响应。不能将离线模板或合成模型耗时写成真实游戏达标。

DDA 当前同步复制到拥有内存的单帧，未建设并行环形管线；拒绝旋转输出和跨屏客户区。设备/会话失效最多重建一次原进程绑定，仍不满足条件则中止并进入恢复；保留进程句柄以拒绝 PID 复用。普通 CI 可跑离线测试，游戏回归需要有效交互桌面的专用机器。

模型训练由外部工具完成，真实留出集可使用下述评估入口；尚无游戏数据，因此未宣称真实精度达标。分发体积、显存、长稳和新机器运行，以实测报告为准。配置/脚本/模型均来自受信任来源，本框架不是脚本安全沙箱。


## 常驻离线调参与 profile

`--probe-session <包目录> [--models-root <目录>]` 使用 stdin/stdout JSONL。收到 probeReady 后发送：

```json
{"type":"probe","requestId":"1","image":"D:/samples/frame.png","action":"template","args":{"name":"button","threshold":0.9}}
{"type":"probe","requestId":"2","image":"D:/samples/frame.png","action":"detect","args":{"conf":0.25,"classes":["unit"]}}
{"type":"shutdown"}
```

每次请求重新加载包和模板；模型、运行时参数及磁盘版本不变时复用会话，回复 sessionReused。配置错误与未命中分别返回错误码和空结果。GUI 的单次请求看护 30 秒，空闲 60 秒释放；Python tools/probe_client.py 提供同样的请求看护和子进程清理。试跑不执行 setup/entry/teardown，也不绑定真实窗口。

case.json 可显式选择 profile，每项需要 w/h/dpiScale/uiScale，可包含完整的 rois/templates/detector 替换段：

```json
{"profile":"1080p-100","profiles":{"1080p-100":{"w":1920,"h":1080,"dpiScale":1,"uiScale":1,"rois":{},"templates":{}}},"source":{"type":"window","capture":"wgc"}}
```

ADB 模拟器示例（窗口可被遮挡、可最小化，输入走 `adb shell input`）：

```json
{"source":{"type":"adb","adb":{"path":"D:/LDPlayer/adb.exe","serial":"127.0.0.1:5555"}}}
```

ADB 输入支持点击和按键，点击在按下时立即执行，不支持 `holdMs` 长按与相对鼠标移动；真实输入仍需 `--allow-input`。

雷电模拟器 9 安装目录自带 `adb.exe`（例如 `E:/leidian/LDPlayer14/adb.exe`），也可以用 Android platform-tools 的 adb。多开实例的 ADB 端口公式是 `5555 + index*2`：`5555`、`5557`、`5559`……；`adb devices` 也可能显示为 `emulator-5554`、`emulator-5556` 等，两种写法都可作为 `serial`。若找不到自带 adb，确认模拟器设置中的 ADB 调试/本地连接已开启，并在安装目录执行 `adb devices` 确认实例已注册。所有 ADB 目标建议共用同一个 `adb.exe`，避免不同版本 adb server 争抢 5037 端口。

### 多目标并发（--multi）

同一个用例可以在多个 ADB/VM 目标上并发执行，各目标共用串行 runner 的独立 worker 看护、阶段预算、输入账本、恢复和严格重试流程：

```powershell
game_runner --run <case.gcase> --multi --targets <targets.json> --output <dir> [--repeat N] [--allow-input]
```

```json
{
  "concurrency": 8,
  "executionMode": "isolated_workers",
  "targets": [
    {"id": "ld-0", "type": "adb", "profile": "1080p", "androidPackage": "com.game.demo",
     "restartAttempts": 2,
     "adb": {"path": "D:/LDPlayer/adb.exe", "serial": "127.0.0.1:5555"}},
    {"id": "ld-1", "type": "adb", "adb": {"serial": "127.0.0.1:5557"}},
    {"id": "vb-0", "type": "vm", "vm": {"provider": "virtualbox", "path": "C:/Program Files/Oracle/VirtualBox/VBoxManage.exe", "name": "win10"}},
    {"id": "vmw-0", "type": "vm", "vm": {"provider": "vmware", "path": "C:/Program Files (x86)/VMware/VMware Workstation/vmrun.exe", "name": "D:/vm/win10.vmx", "user": "guest", "passwordEnv": "GAME_VM_PASSWORD"}}
  ]
}
```

- `executionMode` 可选 `isolated_workers`（默认，每路独立 worker）或 `in_process_lanes`（多路共用一个受父进程看护的组 worker）。同一模型与执行设备的 lane 共用一个会话，阈值、类别和 ROI 按请求切换；不同权重/执行设备分别建会话。排队有界，等待期间检查取消和帧时效。两种多目标模式只接受 adb/vm/none，window 通过普通串行执行。
- `profile` 为每目标显式选择 profile；缺失时使用 case.profile，未知 profile 在启动设备前拒绝。
- 两种模式均执行 `healthCommand`/`restartCommand`（字符串数组），支持 `{serial}` `{device}` `{package}` `{activity}` 占位符；`restartAttempts` 有重启命令时默认 1，范围 0..5，显式 0 禁用重启。`healthIntervalMs` 默认 1000，`healthTimeoutMs` 默认 5000，均为整数 100..60000；重启和就绪检查共用一次绝对超时预算。重启命令必须配健康检查，成功返回也检查目标存活。ADB 可通过 `androidPackage`/`androidActivity` 自动生成命令。恢复后从入口整段重跑，脚本须幂等；结果保留 crashes/crashCount/recovered，失败记录 recovery_exhausted。普通串行用例可在 manifest.targetHealth 使用同一组字段（命令不展开多目标占位符）。

- `--multi` 只接受单个 `.gcase`，`targets` 只支持 `adb`、`vm` 和无设备的 `none`（用于离线试跑）；`window` 不支持，因为 SendInput 只能操作前台单窗口。
- 每路独立结果目录位于 `<output>/<runId>/lanes/<targetId>/<laneRunId>/<caseId>/r<round>-a<n>/`，汇总的 `attempts[].resultDirectory` 是结果定位依据。外层根目录写 `summary.json`；取消后未开始的目标与轮次也产生终态。
- `concurrency` 为 1..64，默认取目标数并最多 64。独立 worker 模式按路加载模型；组模式复用会话并输出 `summary.detectorPool` 的会话创建数、队列容量和峰值。按实际权重和设备负载选择并发数，16 路合成模型回归不代表真实游戏吞吐达标。
- 独立 worker 原生调用卡住时终止本路 Job。组模式中可协作的脚本错误/超时按 lane 结束；原生调用无法响应时，父进程在阶段/尝试预算到期后给 500ms 取消宽限，再终止整组 Job。父进程持有设备租约和已确认输入账本，补发松键并补齐终态；最多重启组一次，只重跑未完成且非超时责任方的任务。已完成结果和原始组失败保留，因此后续重跑通过仍是严格非零退出。无法确认输入释放时不重启组。
- VirtualBox 抓帧用 `screenshotpng`，原生输入只支持键盘（`keyboardputscancode`）；鼠标输入需要给 `vm.inputCommand` 配一个访客代理命令。
- VMware 抓帧用 `vmrun captureScreen`（需要 `user`/`userEnv`、`passwordEnv` 环境变量和 VMware Tools）；`vmrun` 没有原生输入注入，也必须配置 `vm.inputCommand`。
- `vm.inputCommand` 是字符串数组，首项为程序，其余为参数，支持 `{device}` `{code}` `{down}` `{x}` `{y}` `{dx}` `{dy}` `{button}` 占位符，例如 `["C:/agent/vm-input.exe", "{device}", "{code}", "{down}", "{x}", "{y}"]`。

选取后自动生成尺寸/DPI 守卫与图片标定；不自动猜测游戏 UI 缩放或迁移模板。兼容状态见 [COMPATIBILITY.md](COMPATIBILITY.md)。

## 精度回归、长稳和保留策略

```powershell
python game_automation/tools/evaluate_model.py --runner '<game_runner.exe>' --package '<模型用例>' --models-root '<模型根>' --dataset '<YOLO 数据集>' --split test --output build/precision.json
# 更换模型后附加 --baseline '<上次 precision.json>'。
python game_automation/tools/soak.py --runner '<game_runner.exe>' --output '<新的结果目录>' --seconds 1800 --warmup 120 --gpu 1
python game_automation/tools/prune_results.py --root '<运行结果根>' --days 14 --max-bytes 10737418240
# 查看清理计划后，添加 --apply 才删除已完成且被识别的运行目录。
```

精度评估走 runner 实际解码/NMS 路径，单进程加载一次模型。按类做 IoU50 贪心配对、101 点插值 AP；置信度采集默认 0.001，操作召回默认 0.25，输出上限沿用运行时的每帧 50 框。负样本参与误检统计，缺少任一类别留出样本不能通过默认门槛。默认 mAP50≥0.75、每类召回≥0.70、相同数据集/阈值下 mAP 回退≤0.02；数据字节、标签、类别与 split 一起构成基线身份。合成测试只验证计算链路。

保留工具默认只预览；跳过未完成运行、无效 summary 和含链接的目录。日志和证据每次尝试已有配额，跨运行存储通过保留工具管理；工具不会自动删除任意输出根的旧文件。

普通 Windows CI 运行核心/视觉离线测试；专用交互工作流仅手动触发，需配置 machine 环境变量 GAME_TEST_RUNNER/SUITE/MODELS，并显式勾选 allow_input。可选 DATASET/MODEL_CASE/MODEL_BASELINE 接入真实模型门槛。工作流文件已提供，远端运行与真实游戏验收尚未执行。


## 0.4.0 结果 v2、任务身份与失败重跑

- result、summary、report 和 gates 统一为 `resultSchemaVersion=2`；旧 summary 直接拒绝并提示重新生成，不提供迁移工具。
- `taskId` 由逻辑用例、目标、profile 和轮次组成；`attemptId` 在任务内附加尝试号。结果目录使用独立的短名称（`<caseId>/r<round>-a<n>`），不把逻辑身份当路径。
- summary.tasks 保留每次尝试链、首次失败、严格/最终状态、flaky、是否进入入口和恢复结论；retry 通过不会清除 firstFailure。
- 加载失败的包保留工作区相对 `packageKey` 和可解析的 `logicalCaseId`，身份未知时使用 `invalid.<hash>` 内部身份；修复配置后可在同一 `--run` 工作区重新映射。
- 预检/快照失败的逻辑身份保持真实 caseId；重跑默认 strict，包含先失败后通过；`--rerun-policy final` 为显式替代策略。
- 空选择不再静默成功：确实没有失败时退出 0 并记录 `selection.empty`；失败身份无法映射到当前工作区时退出 4。部分映射在 `selection.unmapped` 和 `selection.warning` 中提示。
- 控制通道必须显式传 `--control-stdin`；未传时 stdin（包括空管道、DEVNULL、CI 批处理）一律忽略。GUI、supervisor 启动 worker 和需要取消的测试都显式传入；控制管道断开按失联取消。运行时输出 `runState` 的 preparing/running/cancelling/releasing/finished，GUI 在停止过程中显示当前步骤。
- 并发事件统一携带 runId/taskId/targetId/attemptId；GUI 按复合键保存每次尝试的证据图和最后观测，目标切换不串图，运行截图与标注样本上下文分离。
- 编辑文件保存前复核磁盘摘要；未修改缓冲自动重载外部更新，双方都修改时提供保留副本/重载/显式覆盖，未解决冲突不再启动运行或资产写入。
- waitFor/waitForDetection 使用显式谓词和帧时效：absent 只表示数量 0，countAtLeast/countBelow 才接受 minCount；capture 区分 sampledAt、contentChangedAt 和 updated，detect 的 maxAgeMs 使用最近有效采样时间。
- 外部命令按块排空 stdout/stderr 并执行运行期配额；超限、超时、取消、启动失败和命令失败分别归类，诊断尾部有界并在出口统一脱敏。
- 快照只复制显式输入清单，先在 staging 校验后原子发布；run-plan.json 记录计划任务、目标、profile、快照和资源。
- `--check-package <case-or-suite> [--models-root <dir>] [--gates <json>]` 执行无副作用检查：资产、模型、profile、后端命令和凭据存在性，不启动设备、不发送输入。
- 两种执行模式共用生命周期、执行标记、事件封装、健康恢复和结果整理。组模式的原生故障隔离边界为整组，具体看护/重启规则见多目标章节；取消在准备、排队、执行和目标恢复阶段均可处理。
- 快照写入已选 profile 的有效配置和守卫；worker 重读时与调度器预检一致，避免按默认 profile 执行却标注成目标 profile。版本为 0.4.0，结果继续使用 v2，旧 v1 不兼容。

## 0.2.1 可靠性更新

- 父进程 stdout 改为独立写线程与 1 MiB 有界队列，另有至多一条正在写入的消息。看护、取消和输入账本处理不等待外部消费者读取日志。积压时优先丢弃进度，必要时淘汰旧 attempt 通知以保留汇总入口；落盘结果不受影响。退出限时排空并取消系统写入。
- stdout 是实时通知通道。持续不读取或关闭管道可能导致通知丢弃、尾行截断或汇总未送达；完整结果读取 summary.json、result.json 和 events.jsonl。summary.stdout 记录入队/退出排空前的丢弃数、峰值与故障快照，不把它当作最终传输确认。需要完整实时事件的调用方应持续消费 stdout。
- 标注草稿保存在用户应用数据目录的 gamedev/annotation-drafts；GAME_AUTOMATION_DRAFT_ROOT 可显式覆盖。草稿采用原子写入和跨进程锁，支持进程异常退出后的认领恢复；恢复前核对原图内容和尺寸，原图变更时拒绝套用旧坐标。保存草稿、正式导出和放弃修改是不同动作；全部待导出修改完成后删除该草稿，部分导出仍保留其他图片的恢复数据。
- 精度报告升级为 schemaVersion=2，保存实际 ROI/profile、预处理、解码/NMS、置信度、类别、小框过滤、输出上限及配置 SHA-256，另保存模型元数据 hash、样本尺寸与基线来源摘要。
- 基线比较默认要求有效配置一致。确需对比调参结果时显式传 --allow-config-change；报告保留前后配置、差异字段和许可标记，精度门槛仍执行。旧报告缺少有效配置时需用新版 runner 重新生成，不能静默当作同条件基线。


## 项目上下文、运行快照与发布门槛

工作区区分“运行当前用例”和“运行整个套件”。双击用例文件或用例目录选择当前用例，工具栏显示 gameId/id、目标和 profile。离线匹配、模型试跑及 ROI/模板保存始终使用当前用例。选择 profile 后资产写入该 profile；首次覆盖 templates/rois 整节时继承原有效内容，图片尺寸不一致时拒绝保存。新建包须提供独立用例 ID。选择 targets.json 后，“运行当前用例”使用并发模式；清除目标选择后恢复单目标。

每次执行先把显式输入清单复制到运行目录：manifest、case 配置、setup/entry/teardown/recovery、静态 import 闭包、模板/图片和 manifest.inputs 声明的额外文件；未被引用的 `.env`、草稿、缓存、VCS 与输出目录不会进入快照。`.env` 等敏感/生成文件只有写入 manifest.inputs 才允许冻结。快照先在 staging 中复制、校验哈希和源版本，再写 run-snapshot.json 完成标记并原子发布；失败或取消不会留下可运行半成品。run-snapshot.json 记录源路径映射、SHA-256、输入类别、模型/metadata 指纹和内容 snapshotId；同一次运行的多轮、重试和恢复共用固定脚本与资产。--image 也复制进快照。summary.runOptions 保存 runner 版本、引擎模式、输入权限及轮数，gatePolicy 保存本轮完整覆盖门槛。快照上限 10000 个文件、512 MiB 和 120 秒启动预算，拒绝目录链接及包内输出目录。模型不重复复制，重新加载时核对其内容；改动模型或 metadata 后复现会明确失败，须恢复原文件。可直接 --run <运行目录中的 snapshot 包> 复现。静态 import 之外，脚本主动读取的数据库、网络和任意动态路径仍是外部依赖，须由用例准备流程控制；需要冻结时加入 manifest.inputs。

设备租约覆盖 Windows 登录会话桌面、ADB serial、VM provider/name，跨 runner 生效。VMware 路径规范化。ADB 设备别名、VirtualBox 名称/UUID 等无法仅凭文本自动等价，使用别名时必须为所有指向同一设备的 source 指定相同的 resourceId；targets 中资源重复会被拒绝。VM 密码使用 passwordEnv 引用进程环境变量，运行快照拒绝明文 vm.password；不要把凭据写入脚本或其他资产。VMware 工具自身仍使用凭据参数，运行主机需受控。

manifest 可声明 requiredCapabilities 数组，例如 ["capture","template","key.hold"]，运行前先检查后端能力，检查失败不触碰设备。能力名为 capture、template、detect、key.tap、key.hold、mouse.tap、mouse.hold、mouse.relative；vision 能力取决于构建。ADB 仅 key.tap/mouse.tap，keyDown/keyUp 与非零 holdMs 会明确失败，省略 holdMs 的 key/click 是完整 tap。VirtualBox 原生仅键盘，VM 外部输入代理需满足所声明的键盘/鼠标协议。--list-capabilities --json 返回每个函数的参数、返回值和完成语义，编辑器据此补全函数名/参数名；工具栏“能力 API 说明”列出签名。

waitFor 与 waitForDetection 使用显式谓词：state 为 present（数量≥1）、absent（数量=0）、countAtLeast（数量≥minCount）或 countBelow（数量<minCount）；countAtLeast/countBelow 只用于检测并必须提供 minCount，absent/present 携带 minCount>1 会报配置错误。稳定性可选 stableFrames（连续满足采样数，默认 1）、stableNewFrames（连续满足且画面更新的新帧数）和 stableMs（连续满足持续时间）；requireNewFrame=true 时至少观察到一帧操作后的新内容才开始计数。结果包含 observedCount、frameId、frameSampledAt、frameUpdated、frameSource、稳定计数、elapsedMs 和 termination（matched/timeout）。

失败断言在调用时记录文件、行号、阶段、正在执行的步骤和最后模板/检测观测；catch/finally 后仍保留首次失败。file 指向原始源码，snapshotFile 指向实际执行的固定副本，截图和观测保留在结果中。

```powershell
game_runner --run <case-or-suite> --output <dir> --gates <policy.json>
game_runner --run <case-or-suite> --output <dir> --baseline <previous-summary.json>
game_runner --run <case-or-suite> --output <dir> --rerun-failed <previous-summary.json>
```

gates 使用 schemaVersion=2，支持 minExecuted、maxSkipRatio（0..1）、maxFlakyItems、requiredCases（完整 gameId.id）、requiredTargets（targets 的 id）和 requiredItems（caseId/targetId/profile/requiredRounds/minSuccessfulBusinessAssertions）。按 taskId 对照 run-plan 逐项检查缺失、重复和意外终态；skip 不能算执行，严格结论才计入 passed，重试通过不能掩盖首次失败。requiredItems 可表达具体 case/target/profile 组合和轮次通过要求，业务用例可要求成功断言。summary.gates 另外报告 flaky、recoveryFailed、unexecuted、assertion 总数/成功/失败。任何门槛失败返回断言失败码 1；已有更严重失败保留。旧门槛没有 schemaVersion=2 会直接拒绝。基线对比记录严格/最终状态、快照和可比性：runner、引擎模式、模型、profile 或设备变化时标记不可直接比较；耗时差值只在双方都有足够重复样本时给出。`--rerun-failed` 默认使用严格结论，先失败后通过的任务也会重新执行，`--rerun-policy final` 才只选择最终失败的任务。旧版 summary 不再读取，必须用当前 runner 重新生成；空选择输出 `selection.empty` 并区分“没有失败”和“失败身份无法映射”。

当前没有独立拖动 API，mouse.drag 不属于已支持能力。当前支持和验收状态见 COMPATIBILITY.md。合成数据、模拟命令协议通过均不代表魔兽世界、真实 ADB/VM 或实际输入已经验收。

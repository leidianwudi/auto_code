# 游戏自动化测试工具（game_test）开发计划

> 版本 v0.2 · 2026-12-03 · 状态：已定案（Q1 脚本模型、Q2 目标形态已决，见 D9/D10）
>
> 前置阅读：[architecture.md](architecture.md)（引擎分层与执行路径）、[ac_language_spec.md](ac_language_spec.md)（语言语义）、[ui_architecture.md](ui_architecture.md)（UI 规范）
>
> 本计划覆盖两个产物：`auto_code` 新增的**游戏脚本开发工作区**，以及独立可执行 **`game_runner`**。计划中的所有行号/文件引用均基于当前代码实测，不是估算。

---

## 1. 目标与边界

### 1.1 目标

面向**自有或已获授权的游戏**做 UI 层自动化测试与回归，不读内存、不注入、不做反作弊绕过。

三条硬指标（来自需求方）：

| 指标 | 目标 | 说明 |
|---|---|---|
| 执行效率 | 单帧闭环 P95 ≤ 33ms（1080p，HUD 模板 + 世界目标检测各一次） | 对应 30fps 稳定运行；3D 形态下 GPU 推理是硬前提（D11） |
| 内存占用 | 进程基线 ≤ 150MB；含推理会话 ≤ 350MB（不含模型权重） | 模型文件外置，按用例加载/释放 |
| 可扩展 | 新增一项能力 = 加一个 C++ 函数 + 一条 schema 版本，不改引擎核心 | 经 `FunMgr` 注册，见 §5.3 |

另加两条工程指标：

| 指标 | 目标 |
|---|---|
| 安装包 | ≤ 60MB（不含模型与模板资产） |
| 回归 | `auto_code_tests` 全绿，代码生成工作区零回归 |

### 1.2 非目标（明确排除，防止范围蔓延）

- 不做内存读写、进程注入、驱动级模拟、反作弊对抗。
- 不做商业网游的挂机刷资源（合规边界见 §11 R1）。
- 首期只支持 Windows x64，不做 Linux/macOS/移动端。
- 不做"可视化任务树编排"（`auto_dev` 那套路线封存，理由见 §8）。
- 不做脚本语言的语法糖（裸名函数）——首期只用 `call("game", …)` 泛化路由。
- 不做 `.acb` 预编译分发（回归跑量上来后再评估）。
- **不内置模型训练**：工具只负责"产出数据集 + 消费 ONNX"，训练在外部（Ultralytics/PyTorch）完成，不把训练框架塞进 Qt 工程。

### 1.3 成功标准（可验证）

1. 拿 3 个真实用例，从空包到跑通 ≤ 10 分钟（新手路径实测计时）。
2. 20 条用例 headless 连跑 10 轮，无崩溃、无漏跑、退出码正确。
3. 故意让某用例死循环/触发崩溃，runner 存活且其余用例正常完成。
4. 30 分钟 soak，RSS 增长 < 5%。
5. 脚本层耗时占单帧 < 5%（插桩实测，而非估算）。
6. 3D 检测：留出集 `mAP50 ≥ 0.75`（自建数据集，目标类别 ≥ 3 类）；单帧推理 P95 ≤ 12ms（A770 + DirectML）。
7. 同一用例在 1080p 与 2K 下判定一致率 ≥ 95%（允许的阈值差异须记录在 `guards`）。

---

## 2. 已定架构决策

| 编号 | 决策 | 理由 | 不可违反的约束 |
|---|---|---|---|
| D1 | 两个产物：`auto_code`（含代码生成 + 游戏开发两个工作区）、`game_runner`（独立 exe） | runner 要能上测试机/进 CI，不能被 IDE 绑架 | runner 绝不依赖 `ac_ui` |
| D2 | 引擎共用同一个 `ac_engine` target，**不复制源码** | 语言仍在活跃迭代，复制必然漂移 | 跨项目只共享库，不共享源文件副本 |
| D3 | 能力层通过 `FunMgr::registerFuncs` 注册，不改引擎解释器/编译器 | 接口已公开，`shared_mutex` 保护，线程安全 | 不在 `ac_vm.cpp` / `ac_interpreter_*.cpp` 里加游戏逻辑 |
| D4 | 首期脚本用 `call("game", …)`，**不动 `ac_language.h`** | 裸名函数需进 `AcBuiltin::kAll`，且 `UndeclaredIdentValidator` 会拦截（`undeclared_ident_validator.cpp:211`） | 语言层改动只由 `auto_code` 提交 |
| D5 | 三层分离：数据 JSON / 逻辑 `.ac` / 能力 C++ | 纯 JSON 会退化成没有解析器的 DSL（无法表达条件与重试） | 像素、句柄、`cv::Mat` 禁止进入脚本值模型 |
| D6 | Dev 的"运行"一律启动 `game_runner` 子进程 | 避免两套执行路径漂移 | Dev 不得在自己进程内"预览执行"当做真实结果 |
| D7 | 设置按工作区加前缀分区 | 共用窗口几何/最近打开会互相覆盖 | `codegen/*` 与 `gamedev/*` 不交叉读 |
| D8 | runner 单二进制双模式：参数为空→薄面板，`--run`→headless | 少一个二进制就少一份版本同步 | headless 不加载 GUI 平台插件 |
| D9 | **定案**：脚本模型为 `.ac` 文本，可视化任务树封存 | 表达力完整、可 diff、可 import 复用、有行号诊断 | `Core/Game/Task` 与 `DevLoop*` 不进新工程 |
| D10 | **定案**：目标为 3D → 检测分两路：HUD/UI 走模板，世界目标走检测模型 | 3D 目标有姿态/尺度/遮挡变化，纯模板必失效；HUD 又是准静态的，用模板最省 | 不承诺"一个模型包打天下"；两路各自有阈值与证据 |
| D11 | GPU 推理为硬前提：ONNX Runtime + DirectML（备选 OpenVINO EP） | CPU EP 在 640 输入下通常 40–80ms，直接击穿 33ms 预算 | 无可用 GPU 时 runner 报环境不满足（退出码 5），不静默降级 |

---

## 3. 总体架构

### 3.1 进程与依赖

```
┌─────────────────────────────── auto_code.exe（QApplication）───────────────────────────────┐
│  Qt Widgets + ac_ui_codegen                                                                 │
│                                                                                             │
│  ┌ 工作区 A：代码生成（现有 MainDevUi，一行不改）┐   ┌ 工作区 B：游戏脚本开发（GameDevUi）┐ │
│  │ 文件树 / 编辑器 / 输出 / 问题 / 调试          │   │ 用例树 / 编辑器 / 预览标注 / 结果   │ │
│  └───────────────────────────────────────────────┘   └────────────────────────────────────┘ │
│                            │ 菜单「工作区」切换（hide ⇄ show，同进程）                        │
│                            ▼                                                                 │
│                   ac_engine（Qt::Core 静态库）  +  可选能力模块（DLL，进 B 才加载）            │
└─────────────────────────────────────────────────────────────────────────────────────────────┘
                                      │ QProcess 启动
                                      ▼
┌─────────────────────────────── game_runner.exe（console 子系统）───────────────────────────┐
│  无参 → 薄面板（QApplication）        --run <case> → headless（QCoreApplication）            │
│                                                                                             │
│  父进程：用例调度（进程池 N=1..4）、超时强杀、结果汇总                                        │
│  子进程：capability 注册 game 类 → AcEngine 执行 .ac → stdout 输出 JSON 行                    │
│            capability：DXGI 抓帧 / 模板+ONNX 检测 / SendInput / 资产                        │
└─────────────────────────────────────────────────────────────────────────────────────────────┘
```

### 3.2 分层职责

| 层 | 归属 | 内容 | 不许做的事 |
|---|---|---|---|
| 语言层 | `auto_code/src/engine` | 词法/语法/类型检查/诊断/解释器/VM/`FunMgr`/`AcEngine` | 不出现任何 DXGI/OpenCV/游戏概念 |
| 能力层 | `game_test/capability` | 抓帧、HUD 模板匹配、ONNX 检测、输入、资产、DPI 换算 | 不解析脚本、不写业务判断；推理会话只存在于 runner 子进程 |
| 用例层 | 用例包（`.ac` + JSON） | 流程、重试、断言、参数 | 不持有像素/句柄 |
| 编排层 | `game_test/runner` | 包校验、进程池、超时、结果 | 不外泄内部句柄给 UI |
| 展示层 | `auto_code` 工作区 B + runner 薄面板 | 标注、预览、结果渲染 | 不自己执行脚本（除调试） |

### 3.3 为什么头部要"同进程双窗口"

- 切换成本：`hide` / `show`，毫秒级；不影响主题、日志、单例状态。
- 零重构：`MainDevUi` 是硬编码布局的 `QMainWindow`（`main_dev_ui.h:39`），改造成可插拔工作区要动 `main_dev_mgr` 七个分文件，风险远大于新建窗口。
- 代价：任务栏出现两个入口按钮（可接受，标题区分明显）。

---

## 4. 目录与文件规划

### 4.1 新增顶层目录

```
D:\work\github\auto_code\
├── game_test\                         ← 新增，独立 CMake 子工程
│   ├── CMakeLists.txt                 ← 目标：game_runner、game_capability（静态库/可选 DLL）
│   ├── README.md                      ← 构建与运行说明
│   ├── runner\
│   │   ├── main.cpp                   ← 分支入口：--run / 无参
│   │   ├── case_package.h/.cpp        ← manifest 解析与三元组校验
│   │   ├── case_executor.h/.cpp       ← 子进程内：注册 game + AcEngine 执行
│   │   ├── process_pool.h/.cpp        ← 调度、超时、TerminateProcess、孤儿清理
│   │   ├── result_writer.h/.cpp       ← 结果 JSON / 退出码
│   │   └── panel\                     ← 薄面板（用例列表、运行、结果）
│   ├── capability\
│   │   ├── game_api.h/.cpp            ← 向 FunMgr 注册 "game" 类
│   │   ├── screen\dxgi_capture.h/.cpp ← Desktop Duplication + 窗口裁剪
│   │   ├── screen\window_enum.h/.cpp  ← 迁移自 auto_dev WinScreen
│   │   ├── screen\frame_buffer.h/.cpp ← 环形帧缓冲（2–3 帧）
│   │   ├── input\send_input.h/.cpp    ← SendInput 封装
│   │   ├── detect\template_match.h/.cpp ← HUD/UI 用（准静态元素）
│   │   ├── detect\detector_onnx.h/.cpp  ← 世界目标检测（ONNX Runtime + DirectML EP）
│   │   ├── detect\preprocess.h/.cpp     ← letterbox / 归一化 / 通道转换
│   │   ├── detect\postprocess.h/.cpp    ← 解码 + NMS + 类别映射
│   │   ├── detect\scene_state.h/.cpp    ← 加载/战斗/死亡判定（HUD 组合）
│   │   ├── assets\asset_store.h/.cpp    ← 模板/ROI/模型清单缓存
│   │   └── util\{dpi.h/.cpp, img_convert.h/.cpp}
│   ├── ui\                            ← 仅被 auto_code 工作区 B 链接
│   │   ├── game_dev_ui.h/.cpp/.ui
│   │   ├── annotator\roi_scene.h/.cpp ← 迁移自 auto_dev CutImgScene
│   │   ├── annotator\template_pick.h/.cpp
│   │   ├── annotator\dataset_export.h/.cpp ← 检测框标注 → YOLO 数据集导出
│   │   ├── panel\preview_panel.h/.cpp
│   │   ├── panel\result_panel.h/.cpp
│   │   └── workspace_switch.h/.cpp    ← 工作区切换 + 单实例
│   ├── models\                        ← ONNX 模型 + classes.json（不入安装包）
│   ├── dataset\                       ← 导出的 YOLO 数据集（images/ labels/ data.yaml）
│   ├── script\examples\               ← 示例用例包（3 个）
│   └── tests\                         ← 能力层单测 + 单帧 bench
├── src\engine\ac_api_version.h        ← 新增：引擎脚本 API 版本常量（见 §5.4）
└── docs\game_test_tool_plan.md        ← 本文件
```

### 4.2 需要改动的既有文件

| 文件 | 改动 | 风险 |
|---|---|---|
| `CMakeLists.txt` | 把 `ac_core` / `ac_engine` / `ac_ui` 的 target 定义下沉到 `src/*/CMakeLists.txt`，顶层只保留 app 编排、install、windeployqt | 中（构建脚本回归） |
| `src/ui/main_dev/*` | **不改** | 无 |
| `src/ui`（新入口） | 增加"工作区"菜单项与单实例转发 | 低 |
| `src/engine/ac_language.h` | 仅新增版本常量（不改函数名列表） | 低 |
| `docs/architecture.md` | M5 更新 §3 目录树与 §4 执行链路 | 低 |

### 4.3 关键约束

- `game_test` **不得** include `src/ui/main_dev` 下任何头文件。
- `game_runner` 链接 `ac_core` + `ac_engine` + `game_capability` + `Qt::Core`，**不链** `Qt::Widgets`、`ac_ui`。
- 能力模块若做 DLL：`game_runner` 与 `auto_code` 必须使用**同一个 Qt 版本、同一编译器、同一种 CRT**（`/MD`），接口面只暴露工厂函数，不跨边界传所有权。
- **推理会话只在 `game_runner` 子进程里创建**；`auto_code` 工作区 B 只做"试跑一帧"的短生命周期会话，用完即释放（显存与句柄都不便宜）。
- `onnxruntime.dll` / `DirectML.dll` 随能力模块分发，`auto_code` 主程序**不静态链接**；否则 IDE 一启动就要求 GPU 环境，违背"代码生成工作区独立可用"。

---

## 5. 接口契约

### 5.1 用例包格式（`.gcase` = 目录）

```
battle_loop/
├── manifest.json        元数据与版本（含模型 id 与 hash）
├── main.ac              入口脚本
├── case.json            ROI / HUD 模板 / 检测器配置 / 窗口绑定
├── assets/tpl/*.png     HUD 模板图片
├── assets/samples/      训练/失败样本（可选）
└── evidence/            运行时生成（截图、日志）
```

`manifest.json`：

| 字段 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `schemaVersion` | int | 是 | 包格式版本 |
| `engineApiVersion` | int | 是 | 引擎脚本 API 版本，见 §5.4 |
| `capabilityVersion` | int | 是 | `game` 能力 schema 版本 |
| `name` | string | 是 | 用例名 |
| `entry` | string | 是 | 入口脚本相对路径 |
| `target` | object | 是 | `{title, className, match: "contains"\|"exact"}` |
| `guards` | object | 否 | `{minWidth, dpiScale:[...]}` 环境断言 |
| `models` | object | 3D 必填 | `{detector: {id, hash}}`；包内不存权重，只存引用与校验值 |

`case.json`：

| 段 | 结构 | 说明 |
|---|---|---|
| `window` | 同 `manifest.target` | 冗余存一份，便于标注器单独打开 |
| `rois` | `{名字: {x,y,w,h}}` | 坐标=窗口客户区物理像素 |
| `templates` | `{名字: {path, threshold, roi?, scale?}}` | `path` 相对包根；仅用于 HUD/UI |
| `detector` | `{model, classes, conf, iou, inputSize, roi?, minBoxPx?}` | 世界目标检测；`model` 引用 `game_test/models/` 下的 id |

**ROI 与模板一律按名字引用**，坐标不写进脚本——这是"改参数不用改代码"的前提。

**两路检测的边界**：`templates` 只用于**准静态**元素（血条、技能图标、小地图边框、按钮）；`detector` 只用于**会动**的世界目标（怪物、NPC、掉落物）。混用会同时牺牲准确率和帧时间。

### 5.2 结果 JSON

```json
{
  "case": "battle_loop",
  "status": "pass",
  "exitCode": 0,
  "durationMs": 12340,
  "timings": { "capture": 3100, "template": 1200, "infer": 9400, "input": 420, "script": 22 },
  "steps": [ { "index": 1, "name": "detect(monster)", "costMs": 9.4 } ],
  "failure": null,
  "logs": []
}
```

失败时 `failure` 结构：`{line, message, screenshot, roi, confidence, modelVersion}`。脚本错误必须带**行号**（来自 `AcLoc`，见 `ac_type.h` 的定位字段）。`modelVersion` 仅在检测失败时出现，用于区分"模型换坏了"还是"脚本写错了"。

退出码约定（父进程与 CI 都依赖）：

| 码 | 含义 |
|---|---|
| 0 | pass |
| 1 | 断言/用例失败 |
| 2 | 脚本错误（解析/类型/运行时） |
| 3 | 超时被杀 |
| 4 | 版本三元组不匹配 / 包结构非法 |
| 5 | 环境不满足（窗口未找到、分辨率/DPI 守卫失败） |

### 5.3 `game` 能力函数表（首期）

参数均为一个对象值（`AcJsonValue`），返回值亦为对象；失败一律 `FunMgr::setError`，脚本在调用行中止。

3D 场景的分工：`findTemplate` 只查 HUD，世界目标一律走 `detect`；不要拿模板去匹配会动的东西。

| 函数 | 参数 | 返回 | 备注 |
|---|---|---|---|
| `capture` | `{roi?}` | `{ok,w,h,ts,costMs}` | 抓帧进能力层缓冲，**不返回像素** |
| `findTemplate` | `{name, roi?, threshold?, scale?}` | `{found,x,y,w,h,conf,costMs}` | 坐标=客户区物理像素 |
| `findAll` | `{name, roi?, threshold?, maxCount?}` | `{items:[{x,y,w,h,conf}]}` | 多目标 |
| `click` | `{x,y,button?,holdMs?}` | `{ok}` | 立即 + 可选位移抖动 |
| `clickOn` | `{name,index?,offsetX?,offsetY?}` | `{ok,x,y}` | 识别+点击一次完成，减少脚本往返 |
| `key` | `{code,holdMs?}` | `{ok}` | `code` 支持 `"VK_F1"` / `"A"` / `"Enter"` |
| `moveTo` | `{x,y,durationMs?}` | `{ok}` | 平滑移动 |
| `sleep` | `{ms}` | `{ok}` | 脚本阻塞；runner 内为单线程，安全 |
| `waitFor` | `{name,timeoutMs,intervalMs?}` | `{found,elapsedMs}` | 轮询到命中或超时 |
| `log` | `{text}` | `{ok}` | 进结果 `logs` |
| `windowInfo` | `{title?,className?}` | `{hwnd,rect,clientRect,dpiScale}` | 调试与守卫用 |
| `saveEvidence` | `{tag}` | `{path}` | 保存当前帧到 `evidence/` |
| `assertFound` | `{name,threshold?}` | `{ok}` | 失败即中止并附证据 |
| `detect` | `{conf?,iou?,roi?,classes?,maxCount?}` | `{items:[{cls,x,y,w,h,conf}],costMs}` | 世界目标；输入固定 640，坐标已映射回客户区 |
| `detectCached` | `{maxAgeMs?}` | 同 `detect` | 帧时间戳未变则复用上次结果，省一次推理 |
| `selectTarget` | `{cls?,strategy?}` | `{found,x,y,w,h,conf,distPx}` | `strategy: nearest\|center\|largest`，默认 center |
| `hudState` | `{name}` | `{state}` | 加载/战斗/死亡等场景判定，先判场景再检测 |
| `hpRatio` | `{roi}` | `{ratio}` | 血条颜色占比 0–1，用于脱战/撤退判断 |
| `waitStable` | `{timeoutMs,diffThreshold?}` | `{stable,elapsedMs}` | 等画面稳定，跳过镜头旋转的糊帧 |
| `keyDown` | `{code}` | `{ok}` | 3D 移动/转向常需按住 |
| `keyUp` | `{code}` | `{ok}` | 与 `keyDown` 配对，用例结束必须兜底释放 |
| `mouseMoveRel` | `{dx,dy}` | `{ok}` | 相对移动（视角旋转）；需游戏支持原始输入 |

脚本调用形式（首期）：

```
let r = call("game", "findTemplate", {name: "hp_bar", roi: "hud", threshold: 0.86})
let m = call("game", "detect", {classes: "monster", conf: 0.45})
```

3D 等待目标出现不进新函数：用 `while` + `detectCached` 轮询，超时自己 `break`——保持函数表最小。

**关于裸名 `findTemplate(...)`**：当前不可用。`AcExecutor::execute()` 里无条件执行 `UndeclaredIdentValidator`（`ac_executor.cpp:268-273`），它只认 `AcBuiltin::kAll` 里的名字（`undeclared_ident_validator.cpp:211`）。要支持裸名必须改 `ac_language.h`（加常量 + 进 `kAll`）并在 `builtin.d.ac` 加声明——这属于语言层变更，放到 v2 再评估。

**关于错误处理**：当前关键字表里没有 `try/catch`，错误即中止脚本。重试逻辑写在脚本的 `for/while` 循环里，或由 runner 做用例级重试（最多 1 次，见 M3）。

### 5.4 版本三元组

| 版本 | 维护位置 | 何时递增 |
|---|---|---|
| `schemaVersion` | `game_test/runner/case_package.cpp` 常量 | 包结构变化 |
| `engineApiVersion` | `src/engine/ac_api_version.h`（新增） | 语言语义、`AcJsonValue` 形态、内置函数签名变化 |
| `capabilityVersion` | `game_test/capability/game_api.cpp` 常量 | `game` 函数增删、返回值字段变化、检测结果结构变化 |

runner 启动先校验三者，不匹配直接退出码 4 并打印期望值/实际值。

> 注意：现有 `AcBytecodeCache::engineCacheVersion()` 当前为 3（`ac_bytecode_cache.h:22`），它只用于字节码缓存失效，**不能**当作脚本 API 版本使用。

**模型版本独立于三元组**：`models/<id>/meta.json` 记录 `modelVersion`、输入尺寸、类别表；检测结果里带 `modelVersion`，失败回溯时能确定"这次用的到底是哪版模型"。

---

## 6. 里程碑计划

> 工期为单人粗估，含联调与自测，不含需求变更。**3D 形态下合计约 60 人日**（较 2D 版 +13：M2 +7、M4 +4、M5 +2）。

### M0 工程解耦（4 人日）

**目标**：让"新工程能干净地链引擎"，且 `auto_code` 零回归。

| ID | 任务 | 产出 | 估算 |
|---|---|---|---|
| M0-1 | 顶层 CMake 拆分：`src/core/CMakeLists.txt`、`src/engine/CMakeLists.txt` 承载 target，顶层仅编排 | 构建通过，target 名不变 | 1.0 |
| M0-2 | `ac_ui` 拆分：`ac_ui_core`（编辑器/高亮/面板/组件）与 `ac_ui_codegen`（jsonvue/json_source/main_dev/setting/create/help） | 无符号缺失 | 1.5 |
| M0-3 | `fun_db` 拆为独立 `ac_engine_db`；`ac_engine` 不再 `PUBLIC` 暴露 mysql 头路径 | 依赖树无 mysql | 0.5 |
| M0-4 | 统一工具链：`game_test` 使用 Qt 6.12.0（与 `auto_code` 一致）+ 相同 C++ 标准 | 同机可并构建 | 0.5 |
| M0-5 | `game_test` 骨架：console 子系统 exe，`--run` 空包返回 0 | 可执行 | 0.5 |

**验收**
- `cmake --build --target auto_code` 成功，`auto_code_tests` 返回 0。
- `game_runner` 的链接依赖里没有 `libmysql`、没有 `Qt::Widgets`。
- 增量构建时间无明显上升（记录改造前后一次全量构建耗时对比）。

**风险**：CMake 拆分是本计划唯一"动既有工程"的步骤，必须独立提交、独立验证。

---

### M1 引擎缝打通（4 人日）

**目标**：脚本能调到 C++ 能力，错误能带行号，两个二进制结果一致。

| ID | 任务 | 产出 | 估算 |
|---|---|---|---|
| M1-1 | `game_api` 骨架：`echo`、`now` 两个函数，注册到 `FunMgr::ins().registerFuncs("game", …)` | 可调用 | 0.5 |
| M1-2 | 脚本验证 `call("game","echo",{...})`；构造一次失败验证行号定位 | 用例 + 结论记录 | 1.0 |
| M1-3 | `case_executor`：子进程内 `FunMgr::init()` → 注册 `game` → `AcEngine::execute()` → stdout 输出结果行 | 可跑单用例 | 1.5 |
| M1-4 | 新增 `ac_api_version.h` 与常量；在 `changelog.md` 记录版本语义 | 版本可读 | 0.5 |
| M1-5 | 解释器 / `--vm` 双模式跑同一脚本，断言结果一致（沿用 `test_ac_vm` 思路） | 对拍结论 | 0.5 |

**验收**
- 脚本调用返回值正确；错误消息含行号且与源码一致。
- 同一脚本 `AC_EXEC_MODE=vm` 与默认解释器结果一致（含错误串）。
- 单次 `echo` 往返 < 100µs（排除首次加载）。

**关键结论预判**：`AcInterpreter::callBuiltin` 对 `call` 有专门分支，直接走 `FunMgr::ins().call(cls, func, args)`（`ac_interpreter_expr.cpp:803-819`），因此**注册即生效，无需改解析器**。VM 侧需在 `kCallFunc` 的 `c=1` 路径对齐，M1-5 就是对拍这件事。

---

### M2 能力层最小闭环（17 人日）

**目标**：抓帧 → HUD 模板 + 世界目标检测 → 点击 → 计时，跑通 3D 单帧闭环并拿到真实性能数据。

| ID | 任务 | 产出 | 估算 |
|---|---|---|---|
| M2-1 | 窗口枚举与绑定（迁移 `auto_dev` 的 `EnumWindows` + 标题/类名模糊匹配） | `windowInfo` 可用 | 1.0 |
| M2-2 | DXGI Desktop Duplication 抓帧 + 按窗口 rect 裁剪 + 黑帧/独占全屏自检 | 1080p 稳定抓帧，异常可判 | 3.0 |
| M2-3 | 帧缓冲环形队列（2–3 帧）+ 零拷贝包装为 `cv::Mat` | 无深拷贝 | 1.0 |
| M2-4 | DPI：`PER_MONITOR_AWARE_V2` + 客户区坐标换算工具 | 坐标不偏 | 1.0 |
| M2-5 | 模板匹配：`matchTemplate(TM_CCOEFF_NORMED)` + ROI + 灰度 + 早退 | `findTemplate` 可用 | 1.5 |
| M2-6 | 输入：`SendInput` 的 click / key / move | `click`/`key` 可用 | 1.5 |
| M2-7 | 资产层：模板载入缓存、ROI 解析、模型清单、缺资产报错 | `asset_store` | 1.0 |
| M2-8 | ONNX Runtime + DirectML EP 接入；模型加载与合法性校验（输入尺寸、类别表、hash） | 推理能跑、能自检 | 2.5 |
| M2-9 | 预处理（letterbox/归一化/通道转换）+ 后处理（解码 + NMS + 类别映射） | `detect` 可用 | 1.5 |
| M2-10 | 双路调度：`templates` 与 `detector` 各自 ROI、阈值、缓存键，互不干扰 | HUD 与世界目标分离 | 1.0 |
| M2-11 | `detectCached`（帧时间戳复用）+ `waitStable`（糊帧跳过） | 降低平均帧时间 | 1.0 |
| M2-12 | 尺度/距离：框高→距离估算；`selectTarget` 三策略 | 目标选择稳定 | 1.0 |

**验收**
- 单帧闭环 P50 / P95 / P99 实测数据（不是估算）记入 `game_test/README.md`。
- **推理耗时**：A770 + DirectML，640 输入，`P95 ≤ 12ms`；CPU EP 数据同时记录，作为"不可用"证据。
- 连续运行 10 分钟：RSS 增长 < 5%，无帧泄漏。
- 100 次匹配的坐标抖动为 0（同帧同模板）；静止画面连续 10 帧检测框 IoU ≥ 0.9。
- 留出集 `mAP50 ≥ 0.75`（≥ 3 类目标，样本 ≥ 500 张）。
- 若 A770 上 P95 超 12ms：先把输入降到 512/416，或切 OpenVINO EP；仍不达标**不进入 M4**。

**必须避开的两个坑**（详见 §7）：抓屏不能再用 `QScreen::grabWindow`；输入不能用 `PostMessage`。

---

### M3 Runner（6 人日）

**目标**：能做 CI、能扛崩溃、结果可机读。

| ID | 任务 | 产出 | 估算 |
|---|---|---|---|
| M3-1 | 包加载 + 三元组校验 + 结构校验（缺入口/缺资产/坐标越界） | 退出码 4 | 1.0 |
| M3-2 | 进程池：并发 1–4、单用例超时、`TerminateProcess`、孤儿清理 | 稳定调度 | 2.0 |
| M3-3 | 结果 JSON schema + 汇总（通过率、五段耗时分布：capture/template/infer/input/script） | 可供 CI 解析 | 1.0 |
| M3-4 | CLI：`--run <dir> [--case name] [--jobs N] [--json out]` | CI 可用 | 1.0 |
| M3-5 | 薄面板：用例列表、启动、进度、结果、打开证据 | 手动可用 | 1.0 |

**验收**
- 20 用例 × 10 轮：通过/失败的判定与预期一致，无漏跑。
- 注入"死循环用例"与"崩溃用例"各 1 条：runner 存活，其余用例正常，退出码正确（3 / 1）。
- 超时设置为 30s，实测强杀时刻误差 < 1s。
- 孤儿进程检查：连续 3 轮后任务管理器无残留子进程。

---

### M4 游戏脚本开发工作区（17 人日）

**目标**：从空包到跑通一条用例 ≤ 10 分钟（含标定）。

| ID | 任务 | 产出 | 估算 |
|---|---|---|---|
| M4-1 | 工作区切换：菜单项 + 启动时选择 + `QLocalServer` 单实例转发 | 双向切换 | 1.5 |
| M4-2 | `GameDevUi` 四区布局（用例树 / 编辑器 / 预览标注 / 结果） | 可用窗口 | 2.0 |
| M4-3 | 标注器：迁移 `CutImgScene` 拖框，输出 `{name, rect}` 并写 `case.json` | ROI 闭环 | 3.0 |
| M4-4 | 取模板 + 试匹配 + 阈值建议（复刻 `auto_dev` 的"参数→试算→耗时"顺序） | 模板闭环 | 2.5 |
| M4-5 | 运行：`QProcess` 调 runner，实时日志 + 结果面板 + 失败证据打开 | 单路径 | 2.0 |
| M4-6 | 设置分区（`gamedev/*`）+ 会话恢复（上次打开的包） | 不串状态 | 1.0 |
| M4-7 | DPI/缩放下的标注坐标校验（125%/150% 各测一遍） | 坐标一致 | 1.0 |
| M4-8 | 数据集标注：世界目标拉框 → `dataset/images` + `labels`（YOLO txt）+ `data.yaml` | 数据集闭环 | 3.0 |
| M4-9 | 模型试跑：选模型 → 跑一帧 → 叠加检测框/置信度/耗时 → 调阈值或换模型即重跑 | 3D 版"试匹配" | 1.5 |

**验收**
- 新机器上按 README 从零到跑通一个示例用例 ≤ 10 分钟（计时记录）。
- 关闭 A 打开 B 再切回 A：编辑器 tab、光标位置、分割器比例均保持。
- 不加载能力模块时，`auto_code` 内存增量 < 10MB。
- 标注得到的 ROI 与 `clickOn` 实际点击位置误差 ≤ 1 物理像素。
- 标注 100 张世界目标图 ≤ 15 分钟（键盘快捷键 + 自动跳到下一张）。
- 导出的数据集可直接被 Ultralytics 训练脚本读取（`data.yaml` 路径与类别 id 校验通过）。

---

### M5 加固与交付（12 人日）

| ID | 任务 | 产出 | 估算 |
|---|---|---|---|
| M5-1 | 批量回归：N 次重复的成功率、波动、最慢步骤 Top10 | 回归视图 | 2.0 |
| M5-2 | 报告导出：JSON + 单页 HTML（含失败截图） | 可交付 | 1.5 |
| M5-3 | 兼容矩阵：1080p/2K、DPI 100/125/150、窗口化/无边框/全屏 | 矩阵结果表 | 2.0 |
| M5-4 | CI 接入：runner 退出码 + 结果 JSON 消费 | 流水线 | 1.0 |
| M5-5 | 性能剖析与优化（ROI 收敛、灰度、线程拆分、模型外置、输入尺寸权衡） | 优化报告 | 1.5 |
| M5-6 | 打包：`windeployqt`、依赖清单、模型与数据集不进主包 | 可分发包 | 1.0 |
| M5-7 | 文档：更新 `architecture.md`、`ui_architecture.md`、新增 `game_test/README.md` | 文档同步 | 1.0 |
| M5-8 | 模型版本与精度回归：`models/<id>/meta.json` + 每次换模型跑固定验证集 | 精度不退化 | 2.0 |

**验收**
- 安装包 ≤ 60MB；解压即用（不依赖本机 Qt/OpenCV）；模型与数据集单独分发。
- CI 上 20 用例全绿；失败用例的 `failure.screenshot` 可直接打开。
- 换一版模型后固定验证集 mAP50 下降 ≤ 2 个百分点，否则阻止发布。
- 文档覆盖：构建、运行、包格式、能力函数表、退出码。

---

## 7. 关键技术要点

### 7.1 DXGI 抓帧（替代 `QScreen::grabWindow`）

- 用 Desktop Duplication（`IDXGIOutputDuplication::AcquireNextFrame`），按窗口 `GetWindowRect` 裁剪。
- **3D 游戏强制要求"无边框窗口化"**：真独占全屏会让 DDA 返回黑帧或 `ACCESS_LOST`，这一条写进 `guards`（检测到独占全屏直接退出码 5，不静默跑出一堆假失败）。
- `AcquireNextFrame` 超时正常返回（`DXGI_ERROR_WAIT_TIMEOUT`）不当作错误，静态画面时这是常态；连续超时要降频，不要空转烧 CPU。
- 黑帧自检：启动时取 3 帧，若全黑且窗口标题匹配，报"抓帧不可用"（常见于独占全屏、受保护内容、远程桌面）。
- 旋转/多显示器/负坐标要单独处理；输出是 BGRA，注意 stride 与行对齐。
- 锁屏/切换用户会导致复制会话失效，必须能重建（`DUPLICATIONSTATUS` 变化时重建）。

### 7.2 零拷贝与内存

- staging texture → `Map` → 直接构造 `cv::Mat` 包装（`Mat(rows, cols, CV_8UC4, ptr, stride)`），不做 `QImage` 中转。
- 只在预览/证据保存时才转 `QImage`，且在工作线程转换后一次性投递。
- 帧缓冲固定 2–3 帧，不做无界队列；这是 RSS 稳定的关键。

### 7.3 坐标系统（最容易返工的一处）

- 进程启动即设 DPI 感知（Per-Monitor V2），否则 125% 缩放下坐标全错。
- 统一口径：**窗口客户区 + 物理像素**。所有 ROI、模板坐标、点击坐标都按此约定，写入 `case.json` 前不换算。
- `click` 前做 `ClientToScreen`，并处理窗口有边框/标题栏的偏移。
- 标注器显示的是缩放后的图，必须记录 `scaleX/scaleY` 再反算回物理像素。

### 7.4 模板匹配

- `TM_CCOEFF_NORMED` + 灰度化 + ROI 限定；无 ROI 的全屏匹配在 1080p 上通常超 30ms。
- 阈值经验区间 0.80–0.92；低于 0.75 的匹配结果要视为不可信并记录证据，不要静默通过。
- 多尺度（`scale`）只在明确需要时开启，否则耗时翻几倍。
- 模板必须来自**同一 DPI、同一分辨率**的截图；跨分辨率复用导致的误判，应在 `guards` 里拦截。

### 7.5 输入模拟

- 用 `SendInput`，不用 `PostMessage`/`SendMessage`。后者对 DirectInput/Raw Input 的游戏完全无效。
- 键值用虚拟键码 + 扫描码（`MapVirtualKey`），否则部分游戏只认扫描码。
- 需要前台焦点的游戏，点击前先 `SetForegroundWindow`；后台消息注入不可靠，别指望。
- 随机化延迟只用于规避"固定频率导致的抖动误判"，不作为绕过检测的手段。
- **3D 视角旋转用相对移动**（`mouseMoveRel`）：用 Raw Input 的游戏不认 `SetCursorPos`，绝对坐标会被丢弃；相对位移量按"游戏内灵敏度"标定，不要写死像素/度。

### 7.6 脚本层边界

- 脚本只传"名字 + 阈值 + 超时"，返回只含"坐标/置信度/耗时"的小对象。
- 禁止把 `cv::Mat`、窗口句柄、文件句柄塞进 `AcJsonValue`。值模型是 COW 的 JSON 形态，塞大对象会直接毁掉内存指标。
- 若某能力必须返回大数组（如 `findAll` 上限 50 个），先截断再返回。

### 7.7 进程模型与看护

- 每个用例一个子进程；父进程只做调度与聚合。
- 超时 → `TerminateProcess`，随后检查是否有孙进程残留（游戏本身不归我们管，但不要留下我们启动的东西）。
- 用例级重试最多 1 次；重试必须在结果里标注 `retried: true`，方便统计真实失败率。
- 父进程不做任何图像处理，避免把 UI 卡顿和识别耗时混在一起。

### 7.8 单实例与文件关联

- `QLocalServer` + 共享内存做单实例：第二次启动把参数（如 `--open 包路径`）转发给已有实例并激活对应工作区。
- `auto_code` 关联 `.gcase`（编辑）；`game_runner` 通过右键"用 runner 运行"使用，不抢文件关联。

### 7.9 DLL 边界（v2 再做）

- 能力模块若做 DLL：同 Qt、同编译器、`/MD`；只暴露 `extern "C"` 工厂函数；不跨边界传 `QObject` 所有权；加载一次常驻，**不做热卸载**。

### 7.10 字节码

- 首期不用。`.`ac` 的解析+类型检查在毫秒级，一次用例跑几分钟，收益可忽略。
- 回归跑量上去（同脚本数百次）后，再评估 `AC_EXEC_MODE=vm` + `.acb` 缓存；注意 `engineCacheVersion()` 只用于缓存失效。

### 7.11 3D 检测管线（与 HUD 分离）

- 两路并行：HUD/UI 用模板（快、稳定、可解释）；世界目标用检测模型（容忍姿态/尺度/遮挡）。
- 每帧只跑一次推理：先 `capture`，再按需 `detect`；`detectCached` 在帧时间戳未变时直接返回上次结果。
- letterbox 参数必须回写坐标：模型输出映射回客户区物理像素，误差超过 1px 就是 bug，单测覆盖四边与越界裁剪。
- 小目标（远处怪）在 640 输入下会丢：`minBoxPx < 8` 的框直接丢弃，别让它污染 `selectTarget`。
- 检测与模板可以并行跑（两个线程），但**不要**让推理线程碰 `QWidget`。

### 7.12 GPU 推理（DirectML / OpenVINO）

- ONNX Runtime 用 DirectML EP（A770 可用）；备选 OpenVINO EP——Intel GPU 上通常更快，但生态较新，需要单独验证。
- 会话创建是秒级成本：子进程内建一次，用例结束随进程释放；**不要每帧重建**。
- 模型固定 batch=1、关闭动态 shape，避免每次输入变化触发图重排。
- 首次推理有图编译开销（可达数百毫秒）：预热 3 帧后再开始计时与断言，否则第一帧必然超时。
- EP 自检：启动时跑一张固定图，输出与基准比对；失败直接退出码 5，不静默回落 CPU。

### 7.13 尺度、距离与目标选择

- 3D 目标的框高与距离近似反比：`dist ≈ k / h`，`k` 由已知场景标定一次（不同 FOV 各一组）。
- 选择优先级：屏幕中心（准星附近）> 最大框（最近）> 置信度。**优先用游戏自带锁定/寻路**，它对坐标精度要求最低，也最稳。
- 目标框逐帧抖动会让准星来回跳：加死区（位移 < 5px 不重新点击）。
- 点击落点取框的**下沿中心**（脚部），不要取框中心——3D 里中心往往是身体，容易点到背景。

### 7.14 帧稳定性（3D 特有）

- 镜头旋转/快速移动时帧是糊的，此时检测不可信：`waitStable` 用相邻帧差分阈值判定，糊帧直接跳过。
- 加载界面、过场动画会短暂出现"同类目标"误检：先用 `hudState` 判场景，再决定是否检测。
- 帧率波动大的游戏，按"帧时间戳变化"而不是"固定 sleep"驱动主循环，避免越跑越偏。

---

## 8. 从 `auto_dev` 迁移清单

> `auto_dev` 实测：手写 C++ 4,844 行、`.ui` 3,410 行；`Protobuf/` 62,605 行为第三方运行时。

| 来源（`D:\work\github\auto_dev`） | 行数 | 动作 | 去向 | 改造点 |
|---|---|---|---|---|
| `Ui/Dev/MainDev_CutImg.{h,cpp}` | 240 | **改造迁移** | `game_test/ui/annotator/roi_scene` | 输出 `{name,rect}`；支持缩放与 DPI 反算；叠加识别结果 |
| `Ui/Dev/DevTouchColorUi` + `DevTouchFindPanMgr` | 573（+1,373 `.ui`） | **改造迁移** | `ui/annotator` + `capability/detect` | 控件改 model/view；把"颜色点"扩展为"模板+阈值"；保留"试算显示耗时"顺序 |
| `Tool/Img/ToolOpCv.{h,cpp}` | 226 | 直接迁移 | `capability/util/img_convert` | 去掉头文件里的 `using namespace cv;` |
| `Tool/Str/{Str,ToolStr}` | 396 | 直接迁移 | `capability/util` | 坐标/矩形互转保留；命名统一 |
| `Tool/App/Windows/WinScreen`（枚举部分） | ~100 | 改造迁移 | `capability/screen/window_enum` | 抓屏替换为 DXGI；去掉静态全局状态 |
| `Tool/Ui/{ComboView,DvDragTableView,DvMessageBox,DvColorWidget,ToolUi}` | 540 | 选搬 | `game_test/ui` | 按需，避免带上无关依赖 |
| `Tool/Common/*`、`Tool/Dll` | 170 | 直接迁移 | `capability/util` | 保留 Singleton/日志 |
| `Tool/Str/JsonHelp` | 138 | 可选 | `capability/util` | `QMetaProperty` 反射可读性一般，新代码建议显式序列化 |
| `Core/File/{FileIni,WinIni,Face_TitleClass,Pro_KeySycn}` | 145 | 改造 | `capability/assets` | protobuf 换成 JSON |
| `Tool/App/Windows/WinKey` | 42 | **重写** | `capability/input/send_input` | `PostMessage` 无效；`MAKELPARAM(pos.x, pos.x)` 是 y 用 x 的 bug |
| `Tool/App/{FileMgr,ScreenMgr}`、`Windows/{WinFile,Gdi}` | 357 | 参考 | — | 结构与职责可借鉴，实现重写 |
| `Core/Game/Task/*` + `Ui/Dev/DevLoop*` + `DevCellDelegate` | 约 1,200（+1,700 `.ui`） | **封存** | — | D9 已定案走 `.ac` 文本，这套树只作"3D 场景对象关系"的参考，不迁移代码 |
| `Protobuf/` | 62,605 | **丢弃** | — | 仅为 14 行窗口配置服务，改 JSON |

**净收益估算**：约 1,800 行可直接搬（省 3–5 天），约 1,500 行需改造（省的是"知道坑在哪"的时间），其中真正独有的是标注拖框与取色试算两处交互。

**不建议**把 `auto_dev` 继续当底座的原因：裸指针任务树无所有权管理、protobuf 重依赖、CMake 无 target 边界（`include_directories`/`link_directories` 全局）、Qt 6.10.1 与 `auto_code` 6.12.0 不一致。

---

## 9. 测试与验收策略

| 层级 | 方式 | 通过标准 |
|---|---|---|
| 能力单测 | 坐标换算表驱动用例、合成图模板匹配、输入 API 桩 | 全通过；坐标误差 0 |
| 单帧基准 | `game_test/tests` 内 bench，输出 P50/P95/P99（分 capture/template/infer） | P95 ≤ 33ms；infer P95 ≤ 12ms |
| 模型精度 | 固定留出集（≥ 500 张）跑 mAP50 与各类召回 | mAP50 ≥ 0.75；每类召回 ≥ 0.70 |
| EP 自检 | 同一张固定图在 DirectML / OpenVINO / CPU 三路输出比对 | 框坐标差 ≤ 2px，超出即记录并降级告警 |
| 坐标映射 | letterbox 反变换单测（四边、越界裁剪、缩放比） | 误差 ≤ 1 物理像素 |
| 双模式对拍 | 同一脚本解释器 / `--vm` 各跑一遍 | 结果串与退出码一致 |
| 稳定性 | 30 分钟 soak，采样 RSS | 增长 < 5% |
| 容错 | 死循环、崩溃、缺资产、版本不符各 1 条 | 退出码正确，runner 存活 |
| 兼容 | 1080p/2K × DPI 100/125/150 × 三种窗口模式 | 坐标与识别全对 |
| 回归 | `auto_code_tests` | 返回 0 |

**验证原则**：所有性能数字必须来自实测插桩，不接受经验值估算；所有"能跑"的结论必须来自 runner 真实退出码，不接受"界面上看着像跑通了"。

---

## 10. 待决事项

> Q1、Q2 已定案（2026-12-03），保留在表中作为决策记录；后续变更走 §2 决策表与 §13.3 维护约定。

| 编号 | 问题 | 影响 | 状态 / 建议 |
|---|---|---|---|
| Q1 | 脚本模型：`.ac` 文本脚本，还是可视化任务树？ | 决定 `Core/Game/Task` 与 `DevLoop*` 约 1,200 行是否封存；决定 M4 工作量 | **已定案（D9）**：`.ac` 文本，任务树封存；M4 不含编排分支 |
| Q2 | 目标游戏形态：2D 固定 UI / 3D 动态场景？ | 决定是否 M2 就引入 ONNX/YOLO | **已定案（D10）**：3D；M2 纳入检测管线（+7 人日） |
| Q3 | 是否分发给他人使用？ | 决定独立仓库与能力模块 DLL 化（+3 人日） | M0 先按"自用"设计，接口留好 |
| Q4 | 是否需要 Linux CI runner？ | 需要则要脱离 Qt/QString，成本 +15 人日以上 | 首期不做 |
| Q5 | 首期是否需要 OCR（背包数量、文本判定）？ | +5 人日（Tesseract 或 PaddleOCR）；3D 下主要用于 HUD 数字 | M5 再评估 |
| Q6 | 是否需要"录制回放"生成脚本骨架？ | +6 人日，收益在降低首包成本 | 不做，等 M4 反馈 |

---

## 11. 风险登记

| 编号 | 风险 | 概率 | 影响 | 缓解 |
|---|---|---|---|---|
| R1 | 合规/封号：对商业网游做自动化 | 中 | 高 | 仅用于自有游戏或授权测试服；计划内不含任何检测规避实现 |
| R2 | Qt 版本冲突：`auto_dev` 6.10.1 vs `auto_code` 6.12.0 | 高 | 中 | M0-4 统一；移植代码按目标工程编译，不引入第二套 Qt |
| R3 | 独占全屏抓不到帧（3D 游戏常见） | 高 | 高 | 3D 用例强制无边框窗口化，写进 `guards`；启动黑帧自检，失败即退出码 5 |
| R4 | 高 DPI 坐标错位 | 高 | 中 | 物理像素口径 + PerMonitorV2 + M4-7 专项验收 |
| R5 | 识别鲁棒性不足（光照/分辨率/遮挡/姿态） | 高 | 高 | HUD 走 ROI+阈值证据化；世界目标走模型 + `guards` 拦截环境不符 |
| R6 | 双程序版本漂移（"开发能跑、测试机跑不了"） | 中 | 高 | 版本三元组 + 模型版本 + runner 强制校验（退出码 4） |
| R7 | 内存增长（帧泄漏/大图常驻/显存泄漏） | 中 | 中 | 固定帧缓冲 + 会话随进程释放 + 10/30 分钟 soak 硬指标 |
| R8 | 语言层耦合被低估（想做裸名函数时才发现要改引擎） | 中 | 低 | D4 明确：首期不改；v2 变更走 `auto_code` 仓库单独提交 |
| R9 | 单人排期风险（60 人日为粗估，3D 联调常被低估） | 高 | 中 | 按里程碑交付，M2 结束先拿到真机数据再决定 M4 投入 |
| R10 | GPU/驱动/EP 兼容：DirectML 在部分驱动上建会话失败或结果异常 | 中 | 高 | M2 先做 EP 自检（固定图比对输出），失败即退出码 5；备选 OpenVINO EP |
| R11 | 3D 目标姿态/尺度/遮挡导致召回不足 | 高 | 高 | 分距离段评估召回；小目标丢弃；必要时降检测频率（每 2–3 帧一次） |
| R12 | 训练数据成本被低估（每类 500+ 样本、多光照/距离/角度） | 高 | 中 | M4-8 数据集工具优先做；先 3 类小范围验证再扩类 |
| R13 | 3D 在线游戏的反作弊强度与合规风险高于 2D | 高 | 高 | 只在自有/授权测试环境运行；不做注入、不做检测规避 |

---

## 12. 排期（单人，周为单位）

| 周 | 内容 | 关键交付 |
|---|---|---|
| W1 | M0 工程解耦 | 两个工程可并构建，`auto_code_tests` 绿 |
| W2 | M1 引擎缝 | 脚本调 `game` 成功，错误带行号 |
| W3–W5 | M2 能力闭环（含检测管线） | 单帧 P95、infer P95、mAP50 实测数据 |
| W6–W7 | M3 Runner | 20 用例 10 轮通过 |
| W8–W10 | M4 工作区（含数据集标注） | 从空包到跑通 ≤ 10 分钟；数据集可训练 |
| W11–W12 | M5 回归、模型回归与打包 | 批量统计 + 报告 + 安装包 + CI |
| W13 | 缓冲/文档/复盘 | 文档同步、遗留清单 |

> 里程碑之间设"止损点"：M2 结束若 P95 明显超 33ms，先解决抓帧与 ROI，不进入 M4；若 GPU 推理不达标，先换 EP 或降输入尺寸，仍不行则回到 D11 重议形态。

---

## 13. 附录

### 13.1 依据的代码事实（便于复核）

| 事实 | 位置 |
|---|---|
| 默认解释器模式 | `src/engine/script/ac_engine.h:73`、`ac_executor.h:118` |
| 环境变量 `AC_EXEC_MODE=vm` 切 VM | `ac_executor.cpp:117-125` |
| 字节码分支与缓存 | `ac_executor.cpp:305-323` |
| `call()` 泛化路由直达 `FunMgr` | `ac_interpreter_expr.cpp:803-819` |
| 未声明标识符校验只认 `kAll` | `undeclared_ident_validator.cpp:211`、`ac_executor.cpp:268-273` |
| `FunMgr` 公开注册接口 | `src/engine/function/fun_mgr.h:77-96` |
| 引擎只依赖 QtCore/Network | `CMakeLists.txt:146-153` |
| UI 层依赖 Widgets/Sql/Svg/dwmapi | `CMakeLists.txt:387-396` |
| `MainDevUi` 为硬编码布局的 QMainWindow | `src/ui/main_dev/main_dev_ui.h:39-187` |
| headless 入口 `--run/--root/--vm` | `src/engine/script/ac_headless_runner.h:35-61` |

### 13.2 术语

| 术语 | 含义 |
|---|---|
| 用例包 / `.gcase` | 一个目录：manifest + 脚本 + case.json + 资产 |
| 能力层 | C++ 实现的抓帧/识别/输入，向 `FunMgr` 注册为 `game` 类 |
| 三元组 | `schemaVersion` / `engineApiVersion` / `capabilityVersion` |
| 单帧闭环 | 抓帧→识别→决策→输入→日志的完整一轮 |
| HUD 路 | 血条/技能/按钮等准静态元素，用模板匹配 |
| 世界路 | 怪物/NPC/掉落物等动态目标，用 ONNX 检测模型 |
| 模型包 | `game_test/models/<id>/`：ONNX + classes.json + meta.json |

### 13.3 本文件维护约定

- 里程碑状态变更、决策调整（D1–D11）必须在此文件同步，不留口头约定。
- 新增 `game` 函数必须同时更新 §5.3 与 `capabilityVersion`。
- 换模型必须同步 `models/<id>/meta.json` 的 `modelVersion` 与验证集结果（§6 M5-8）。
- 语言层若有变更（版本常量、`kAll`），同步 `changelog.md` 与 §5.4。

---

*变更记录：v0.1（2026-12-03）初稿，基于 `auto_code` 与 `auto_dev` 代码实测；v0.2（2026-12-03）Q1/Q2 定案（`.ac` 文本 + 3D），新增 D9–D11、检测管线与数据集工具，总工期 47→60 人日。*

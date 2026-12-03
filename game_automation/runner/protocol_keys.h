/**
 * @file protocol_keys.h
 * @brief game_runner 与工作区 UI 之间的 JSONL 协议键
 *
 * runner 输出、UI 解析、测试断言共用同一组键名；集中定义避免某一端改名或拼错
 * 造成静默失联（协议字段没有编译器保护）。
 */

#pragma once

namespace GameTest {
namespace Protocol {

// ── 版本字段（manifest.json 与 --version --json 输出共用）──
constexpr const char *kSchemaVersion = "schemaVersion";            ///< 结构版本
constexpr const char *kEngineApiVersion = "engineApiVersion";      ///< 脚本引擎 API 版本
constexpr const char *kCapabilityVersion = "capabilityVersion";    ///< 能力接口版本

// ── 事件负载字段 ──
constexpr const char *kResultDirectory = "resultDirectory";  ///< 本次尝试/套件的报告目录
constexpr const char *kRequestId = "requestId";              ///< 离线试跑请求标识

// ── JSONL 事件类型（event["type"] 的取值）──
constexpr const char *kWorkerStarted = "workerStarted";  ///< 子进程已启动
constexpr const char *kWorker = "worker";                ///< 子进程事件包装
constexpr const char *kAttempt = "attempt";              ///< 单次尝试结果
constexpr const char *kSummary = "summary";              ///< 套件汇总
constexpr const char *kError = "error";                  ///< runner 级错误
constexpr const char *kObservation = "observation";      ///< 观测结果（模板/检测）
constexpr const char *kArtifact = "artifact";            ///< 工件（证据截图等）
constexpr const char *kLog = "log";                      ///< 脚本日志
constexpr const char *kStep = "step";                    ///< 步骤事件
constexpr const char *kPhase = "phase";                  ///< 阶段事件

// ── 离线试跑会话（probe-session）──
constexpr const char *kProbeReady = "probeReady";    ///< 会话就绪
constexpr const char *kProbeResult = "probeResult";  ///< 试跑结果
constexpr const char *kProbe = "probe";              ///< 试跑请求命令
constexpr const char *kShutdown = "shutdown";        ///< 关闭会话命令

// ── 控制命令 ──
constexpr const char *kCancel = "cancel";  ///< 取消当前运行

}  // namespace Protocol
}  // namespace GameTest

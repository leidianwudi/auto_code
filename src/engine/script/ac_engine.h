/**
 * @file ac_engine.h
 * @brief .ac 脚本引擎头文件 — 解析并执行 .ac 脚本文件
 *
 * AcEngine 是 auto_code 的脚本执行引擎，由调用方持有独立实例。
 * 核心流程：
 *   1. 设置项目根目录（setRootDir）
 *   2. 注册日志回调（setLogCallback）
 *   3. 调用 execute() 传入 .ac 文件路径，解析并执行脚本
 *   4. 通过 generatedFiles() 获取本次生成的文件列表
 *
 * 脚本解析和执行的具体工作委托给 AcExecutor 完成。
 */

#pragma once

#include <QString>
#include <QStringList>
#include <atomic>
#include <functional>

#include "ac_executor.h"

class AcDebugger;

/**
 * @class AcEngine
 * @brief .ac 脚本引擎 — 解析并执行 .ac 脚本文件
 *
 * 每个实例管理独立脚本会话的路径、取消状态和生成结果：
 * - 读取 .ac 源文件
 * - 调用 AcExecutor 解析并执行脚本
 * - 收集执行过程中生成的文件列表
 * - 通过回调机制将 print() 输出传递给 UI
 */
class AcEngine {
public:
  AcEngine() = default;

  using LogCallback = std::function<void(const QString &text, bool isError)>;

  void setLogCallback(LogCallback cb) { m_logCallback = std::move(cb); }
  void setRootDir(const QString &dir) { m_rootDir = dir; }
  /// @brief 设置调试器（为空则不启用调试）
  void setDebugger(AcDebugger *dbg) { m_debugger = dbg; }
  /// @brief 设置执行模式（默认解释器；另支持环境变量 AC_EXEC_MODE=vm 灰度）
  void setExecMode(AcExecMode mode) { m_execMode = mode; }
  AcExecMode execMode() const { return m_execMode; }
  /// @brief 只读宿主可关闭磁盘缓存，保留现有 IDE 默认缓存行为。
  void setBytecodeCacheEnabled(bool enabled) { m_bytecodeCacheEnabled = enabled; }

  /// @brief 请求取消正在执行的脚本（工作线程中由解释器轮询检查）
  void requestCancel() { m_cancelRequested.store(true); }
  /// @brief 复位取消标志（每次执行前调用）
  void resetCancel() { m_cancelRequested.store(false); }
  /// @brief 是否已请求取消
  bool isCancelRequested() const { return m_cancelRequested.load(); }

  /**
   * @brief 执行 .ac 脚本文件
   * @param acFilePath .ac 文件的绝对路径
   * @return 错误信息，空字符串表示执行成功
   */
  QString execute(const QString &acFilePath);

  QStringList generatedFiles() const { return m_generatedFiles; }

  /// @brief 返回最近一次执行的结构化诊断，供 CLI 与编辑器直接定位。
  const AcDiagCollector &diagnostics() const { return m_diagnostics; }

private:
  QString readFileUtf8(const QString &path);

  bool m_bytecodeCacheEnabled = true;
  AcDiagCollector m_diagnostics;
  QString m_rootDir;
  QStringList m_generatedFiles;
  LogCallback m_logCallback;
  AcDebugger *m_debugger = nullptr;                  ///< 调试器（为空则不启用调试）
  AcExecMode m_execMode = AcExecMode::kInterpreter;  ///< 执行模式（默认解释器）
  std::atomic<bool> m_cancelRequested{false};        ///< 取消标志（工作线程执行时检查）
};

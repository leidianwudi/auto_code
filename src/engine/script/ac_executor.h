/**
 * @file ac_executor.h
 * @brief .ac 脚本执行器头文件 — 编排解析执行全流程
 *
 * AcExecutor 封装了词法分析 → 语法分析 → 模块链接 → 语义验证 → 解释执行的完整流程，
 * 作为 AcEngine 和子模块之间的编排层。
 */

#pragma once

#include <QSet>
#include <QString>
#include <QStringList>
#include <atomic>
#include <functional>

#include "ac_diagnostic.h"
#include "ac_interpreter.h"
#include "ac_lexer.h"
#include "ac_parser.h"
#include "ac_symbol_table.h"
#include "ac_type.h"
#include "ac_type_checker.h"
#include "ac_compiler.h"
#include "ac_vm.h"
#include "../validation_result.h"

/// @brief 执行模式：解释器 / 字节码 VM（双模式并存，默认解释器，对拍稳定后切换）
enum class AcExecMode { kInterpreter, kBytecode };

/// @brief .ac 脚本执行器 — 将 .ac 脚本解析为 AST 并解释执行
///
/// 封装了词法分析 → 语法分析 → 模块链接 → 语义验证 → 解释执行的完整流程。
/// 内部调用 AcLexer、AcParser、AcInterpreter 完成各阶段工作。
class AcExecutor {
public:
  AcExecutor();

  /// @brief legacy 错误串（冻结点：新代码禁止再依赖本接口，一律走
  ///        diagnostics()/validationResults() 结构化诊断；既有调用方待逐步迁移后删除）
  QString error() const { return m_error; }
  void setScriptDir(const QString &dir) { m_scriptDir = dir; }
  void setScriptFile(const QString &path) { m_scriptFile = path; }
  void setRootDir(const QString &dir) { m_rootDir = dir; }
  QStringList generatedFiles() const { return m_interpreter.generatedFiles(); }

  /// @brief 获取本次 parse+execute 全流程的结构化诊断
  ///        （parse() 时清空并累积，execute() 继续追加验证阶段诊断）
  const AcDiagCollector &diagnostics() const { return m_diags; }

  /// @brief 全流程结构化诊断 → 带位置的 ValidationResult（API 边界统一出口）
  ///        与 legacy error() 双轨并存：诊断消息为干净文本，行号/列号结构化
  QVector<ValidationResult> validationResults() const;

  /// @brief 设置取消标志（工作线程中由解释器轮询检查）
  void setCancelFlag(std::atomic<bool> *flag) { m_cancelFlag = flag; }

  /// @brief 设置调试器（为空则不启用调试）
  void setDebugger(AcDebugger *dbg) { m_debugger = dbg; }

  /// 日志回调：print() 的输出通过此回调通知 UI
  using LogCallback = std::function<void(const QString &text, bool isError)>;
  void setLogCallback(LogCallback cb) { m_logCallback = std::move(cb); }

  /// @brief 设置执行模式（默认解释器；字节码模式与解释器语义对拍）
  void setExecMode(AcExecMode mode) { m_execMode = mode; }
  AcExecMode execMode() const { return m_execMode; }
  /// @brief 只读宿主可关闭磁盘缓存，保留现有 IDE 默认缓存行为。
  void setBytecodeCacheEnabled(bool enabled) { m_bytecodeCacheEnabled = enabled; }

  bool parse(const QString &source);
  /// @brief 执行脚本（值模型统一为 AcJsonValue；UI 边界需要 QJson 时调 toQJsonValue()）
  accore::AcJsonValue execute();

  /// @brief 解析后调用，运行静态类型检查
  /// @return 类型错误信息列表
  QStringList validateTypes();

  /// @brief 获取符号表（用于悬停提示、跳转、查找引用）
  AcSymbolTable &symbolTable() { return m_symbolTable; }
  const AcSymbolTable &symbolTable() const { return m_symbolTable; }

  /// @brief 获取 AST 根节点（用于符号表构建）
  const Block &program() const { return m_program; }

  /// @brief 获取源码行列表（用于引用上下文显示）
  const QStringList &sourceLines() const { return m_sourceLines; }

private:
  // ── 模块链接 ──
  /// @brief 处理 import 语句，加载并链接导出符号
  bool linkImports();
  /// @brief 递归处理模块链接
  /// @param program 当前 AST
  /// @param baseDir 基准目录（解析相对路径）
  /// @param visited 已处理文件集合（循环引用保护）
  bool linkImportsRecursive(Block &program, const QString &baseDir, QSet<QString> &visited);

  /// @brief 收集解析后 AST 中的 import 文件绝对路径（直接+传递，去重）——缓存失效键用
  QStringList collectImportFiles() const;

  /// @brief 解释器/VM 原始运行时诊断 → AC5001（保持文件/行号）
  void addRuntimeDiagnostic(AcDiagnostic diagnostic);

  // ── 子模块 ──
  AcLexer m_lexer;
  AcParser m_parser;
  AcInterpreter m_interpreter;

  // ── 状态 ──
  QString m_scriptDir;           ///< .ac 文件所在目录
  QString m_scriptFile;          ///< .ac 入口文件绝对路径（循环导入检测用）
  QString m_rootDir;             ///< 项目根目录
  QString m_error;               ///< 错误信息
  QVector<Token> m_tokens;       ///< 词法分析结果
  QSet<QString> m_declaredVars;  ///< 已用 let 声明的变量名
  Block m_program;               ///< 解析后的 AST 根节点
  QStringList m_typeErrors;      ///< 类型检查错误列表
  bool m_bytecodeCacheEnabled = true;
  AcDiagCollector m_diags;       ///< 结构化诊断收集器（全阶段累积）
  AcExecMode m_execMode = AcExecMode::kInterpreter;  ///< 执行模式
  LogCallback m_logCallback;
  AcSymbolTable m_symbolTable;                ///< 符号表
  QStringList m_sourceLines;                  ///< 源码行列表（用于引用上下文）
  std::atomic<bool> *m_cancelFlag = nullptr;  ///< 取消标志（指向 AcEngine 的原子标志）
  AcDebugger *m_debugger = nullptr;           ///< 调试器（为空则不启用调试）
};

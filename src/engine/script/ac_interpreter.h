/**
 * @file ac_interpreter.h
 * @brief 解释执行器 — 执行 AST 并返回结果
 */

#pragma once

#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QSet>
#include <QString>
#include <QStringList>
#include <atomic>
#include <functional>

#include "ac_debugger.h"
#include "ac_diagnostic.h"
#include "ac_object_manager.h"
#include "ac_type.h"
#include "src/core/json/ac_json_value.h"

class TplEngine;
class AcBuiltinEval;

/// @brief 解释执行器 — 执行 AST 并返回结果
class AcInterpreter {
  friend class AcBuiltinEval;

public:
  /// 日志回调：print() 的输出通过此回调通知 UI
  using LogCallback = std::function<void(const QString &text, bool isError)>;

  /// @brief 执行 AST
  /// @param program AST 根节点
  /// @param error 错误信息输出
  /// @return 执行结果
  accore::AcJsonValue execute(const Block &program, QString &error);

  /// @brief 设置日志回调
  void setLogCallback(const LogCallback &cb) { m_logCallback = cb; }

  /// @brief 当前未处理错误的原始位置，不从 legacy 文本反解文件与行号。
  AcDiagnostic runtimeDiagnostic() const {
    if (m_error == m_recordedError) return m_runtimeDiagnostic;
    AcDiagnostic unknown;
    unknown.message = m_error;
    return unknown;
  }

  /// @brief 设置脚本目录
  void setScriptDir(const QString &dir) { m_scriptDir = dir; }

  /// @brief 设置入口脚本文件绝对路径（用于调用栈顶层帧定位）
  void setScriptFile(const QString &path) { m_scriptFile = path; }

  /// @brief 设置取消标志（工作线程中由解释器轮询检查）
  void setCancelFlag(std::atomic<bool> *flag) { m_cancelFlag = flag; }

  /// @brief 设置调试器（为空则不启用调试，零开销）
  void setDebugger(AcDebugger *dbg) { m_debugger = dbg; }

  /// @brief 设置项目根目录
  void setRootDir(const QString &dir) { m_rootDir = dir; }

  /// @brief 获取本次执行生成的文件列表
  /// @return 文件路径列表
  QStringList generatedFiles() const { return m_generatedFiles; }

  /// @brief 获取已解析的类定义集合（供类型检查器使用）
  const QHash<QString, ClassDef> &classes() const { return m_classes; }

  /// @brief 比较两个 JSON 值（用于 == 和数组 indexOf/includes）
  static int compareValues(const accore::AcJsonValue &l, const accore::AcJsonValue &r);

  /// @brief 判断值是否为真
  static bool isTruthy(const accore::AcJsonValue &cond);

  /// @brief 推导类型名称
  static QString inferTypeName(const accore::AcJsonValue &val);

  /// @brief 记录变量的推导类型（供类型检查使用）
  void recordInferredType(const QString &name, const accore::AcJsonValue &val);

  /// @brief 调用函数引用值（数组 map/filter/sort 等高阶方法的回调入口）
  /// @param funcRef FuncRef 值（function 表达式求值结果）
  /// @param callArgs 参数值数组（AcJsonValue 数组）
  /// @return 回调返回值；失败时设置内部错误并返回 Null
  accore::AcJsonValue callFunctionValue(const accore::AcJsonValue &funcRef,
                                        const accore::AcJsonValue &callArgs);

  /// @brief 取出并清除当前错误（供内置方法在回调后检查并传播失败）
  QString takeError();

private:
  // ── 执行 ──
  void execBlock(const Block &block);
  void execStmt(const Block::Stmt &stmt);
  void execIfStmt(const IfStmt &ifStmt);
  accore::AcJsonValue evalExpr(const Expr &expr);
  accore::AcJsonValue evalExprWithThis(const Expr &expr, const accore::AcJsonValue &thisObj);
  /// @brief 设置带行号的错误信息
  void setError(const QString &msg, int line);
  /// @brief 解析类名.属性访问（静态属性 + 类对象回退），返回属性值；失败返回 Null
  accore::AcJsonValue resolveClassAccess(const QString &className, const QString &propName);
  /// @brief 解析类的静态属性或方法访问，返回属性值/类引用；失败返回 Null
  accore::AcJsonValue resolveClassPropOrMethod(const QString &className, const QString &propName);
  /// @brief 创建类引用对象 { __class__: className }
  accore::AcJsonValue makeClassRef(const QString &className) const;
  /// @brief 从对象中取属性值（处理 length/数组索引/普通属性/enum fallback）
  accore::AcJsonValue getPropertyValue(const accore::AcJsonValue &obj, const QString &prop,
                                       const QString &ident);
  /// @brief 计算链式属性访问 (ident.prop 或 propObject->prop)
  accore::AcJsonValue evalPropertyChain(const Expr &expr);
  /// @brief 应用复合赋值运算符
  accore::AcJsonValue applyCompoundOp(const accore::AcJsonValue &currentVal,
                                      const accore::AcJsonValue &newVal, CompoundOp op, int line);
  /// @brief 将修改后的值回写到变量/this/属性
  void writeBackVar(const Expr &objectExpr, const accore::AcJsonValue &val);
  /// @brief 执行静态属性赋值
  void execStaticAssign(const QString &className, const QString &propName,
                        const accore::AcJsonValue &val);
  /// @brief 执行 this 属性赋值
  void execThisAssign(const QString &propName, const accore::AcJsonValue &val);
  /// @brief 执行索引赋值（对象[key]/数组[idx]）
  void assignToIndex(const accore::AcJsonValue &objVal, const accore::AcJsonValue &idxVal,
                     const accore::AcJsonValue &newVal, const Expr &objectExpr);
  /// @brief 执行属性赋值（obj.prop = newVal，支持复合赋值）
  void assignToProperty(const accore::AcJsonValue &objVal, const QString &prop,
                        accore::AcJsonValue newVal, const Expr &objectExpr, CompoundOp op);
  accore::AcJsonValue evalBinary(const Expr &expr);
  accore::AcJsonValue evalUnary(const Expr &expr);
  /// @brief 执行 ++/-- 统一入口（前置/后置）：支持标识符、属性（obj.prop）、
  ///        索引（obj[key]）三种左值的回写；postReturnOld 为 true 时返回旧值（后置语义）
  accore::AcJsonValue applyIncDec(const Expr &expr, double delta, bool postReturnOld);
  accore::AcJsonValue evalMethodCall(const Expr &expr);
  accore::AcJsonValue evalJSONBuiltin(const Expr &expr);
  accore::AcJsonValue resolveMethodCallTarget(const Expr &expr);
  accore::AcJsonValue evalNewInstance(const Expr &expr);
  accore::AcJsonValue callBuiltin(const QString &name,
                                  const std::vector<std::unique_ptr<Expr>> &args, int line);
  accore::AcJsonValue evalStringBuiltin(const QString &obj, const QString &method,
                                        const std::vector<std::unique_ptr<Expr>> &args, int line);
  accore::AcJsonValue evalArrayBuiltin(const accore::AcJsonValue &arr, const QString &method,
                                       const std::vector<std::unique_ptr<Expr>> &args, int line,
                                       accore::AcJsonValue &modifiedArr);
  /// @brief 执行类方法调用（native 类 + 用户类 + super）
  accore::AcJsonValue evalClassMethod(const accore::AcJsonValue &obj, const QString &className,
                                      const Expr &expr, bool isChained, bool isSuper);

  // ── 变量操作 ──
  accore::AcJsonValue resolveVar(const QString &name) const;
  void setVar(const QString &name, const accore::AcJsonValue &val);
  /// @brief 在最新作用域内声明变量，不覆盖外层同名变量；isConst 时登记为常量（赋值报错）
  void declareVar(const QString &name, const accore::AcJsonValue &val, bool isConst = false);
  /// 记录变量的声明位置（文件 + 行号），供调试面板定位
  void recordVarLoc(const QString &name, const QString &filePath, int line);
  bool containsVar(const QString &name) const;
  void pushScope();
  void popScope();

  // ── 引用计数辅助 ──
  /// 如果值是受管理的实例，retain
  void retainIfInstance(const accore::AcJsonValue &val);
  /// 如果值是受管理的实例，release（引用计数归零时触发析构）
  void releaseIfInstance(const accore::AcJsonValue &val);
  /// 如果值是受管理的实例，release（用户自定义类需执行 __destruct__ AST）
  void releaseIfInstanceWithDestruct(const accore::AcJsonValue &val);
  /// 递归遍历值中的嵌套数据（数组/普通对象），跳过实例类关键字
  void traverseNested(const accore::AcJsonValue &val,
                      const std::function<void(const accore::AcJsonValue &)> &onChild);
  /// 递归释放值中的所有受管理实例（数组/对象内部的实例）
  void releaseDeep(const accore::AcJsonValue &val);

  // ── 标记-清扫（处理循环引用） ──
  /// 从根（存活作用域、静态变量）出发标记所有可达实例，回收未标记的循环引用垃圾
  void collectCycles();
  /// 递归标记 accore::AcJsonValue 中所有可达的受管理实例
  void markFromValue(const accore::AcJsonValue &val);
  /// 执行单个实例的析构（释放属性引用 + 调用 __destruct__）
  void processDestructInfo(const AcObjectManager::DestructInfo &info);

  /// @brief 普通对象的内置方法（keys/values/has/size）
  accore::AcJsonValue evalObjectBuiltin(const accore::AcJsonValue &obj, const QString &method,
                                        const std::vector<std::unique_ptr<Expr>> &args, int line);
  /// @brief 执行 try/catch/finally（错误经 m_error 通道在块边界拦截）
  void execTryStmt(const TryStmt &ts);
  // ── 类方法执行 ──
  accore::AcJsonValue execMethod(const MethodDef &method, const accore::AcJsonValue &thisObj,
                                 const accore::AcJsonValue &callArgs);
  /// @brief 执行带 this 上下文的函数体（method/function 通用）
  accore::AcJsonValue execCallBody(const QVector<ParamDef> &params,
                                   const accore::AcJsonValue &callArgs, const Block &body,
                                   const accore::AcJsonValue *thisObj,
                                   const QString &funcName = QString());
  void initStaticVars(const ClassDef &cd);

  // ── 继承辅助 ──
  const MethodDef *findMethod(const QString &className, const QString &methodName) const;
  accore::AcJsonValue createBaseInstance(const QString &baseClassName);

  // ── 顶层函数执行 ──
  accore::AcJsonValue execUserFunction(const MethodDef &func, const accore::AcJsonValue &callArgs);

  // ── 调试支持 ──
  /// 暂停时构建调用栈与变量快照
  void buildDebugSnapshot(QVector<AcDebugFrame> &stack, QList<AcDebugVar> &vars) const;

  // ── 运行状态 ──
  QString m_error;
  QString m_recordedError;
  QString m_activeFile;
  AcDiagnostic m_runtimeDiagnostic;
  QString m_scriptDir;
  QString m_scriptFile;  ///< 入口脚本文件绝对路径（用于调用栈顶层帧定位）
  QString m_rootDir;
  std::atomic<bool> *m_cancelFlag = nullptr;  ///< 取消标志（指向 AcEngine 的原子标志）
  AcDebugger *m_debugger = nullptr;           ///< 调试器（为空则不启用调试）
  int m_callDepth = 0;
  int m_exprDepth = 0;                ///< 表达式嵌套深度（evalExpr 递归计数，防超深嵌套打爆栈）
  QVector<AcDebugFrame> m_callStack;  ///< 调用栈（仅调试时维护）
  AcObjectManager m_objMgr;
  /// 环回收节流：上次 mark-sweep 时的托管对象数（popScope 用，避免每次退出作用域全堆清扫）
  int m_objectsAtLastGc = 0;
  QVector<QHash<QString, accore::AcJsonValue>> m_scopeStack;
  QVector<QSet<QString>> m_constVars;  ///< 每层作用域的 const 变量名（与 m_scopeStack 平行）
  QVector<QVector<QString>> m_usingStack;
  /// 变量声明位置（与 m_scopeStack 一一对应）：变量名 → (文件, 行号)
  QVector<QHash<QString, QPair<QString, int>>> m_varLocStack;
  QString m_currentFuncName;  ///< 当前正在执行的函数名（用于变量定位列展示）
  QHash<QString, ClassDef> m_classes;
  QHash<QString, MethodDef> m_functions;
  int m_funcExprCounter = 0;  ///< 函数表达式计数器（生成唯一 lambda 名）
  QHash<QString, accore::AcJsonValue> m_staticVars;
  QSet<QString> m_staticInited;
  accore::AcJsonValue m_currentThis;
  accore::AcJsonValue m_modifiedThis;
  QHash<QString, QString> m_inferredTypes;  ///< 推导类型映射：变量名 → 类型名
  bool m_hasReturned = false;
  bool m_hasBreak = false;
  bool m_hasContinue = false;
  accore::AcJsonValue m_returnValue;
  QStringList m_generatedFiles;

  LogCallback m_logCallback;
};

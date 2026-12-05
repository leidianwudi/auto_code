/**
 * @file flow_debugger.cpp
 * @brief 在流程步骤边界暂停和恢复，并把调试等待从业务截止预算中扣除。
 */
#include "flow_debugger.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>

#include "game_automation/capability/game_context.h"
#include "game_types.h"

namespace GameTest {
FlowDebugger::FlowDebugger(GameContext &context, const QString &untilStep)
    : m_context(context), m_until(untilStep) {
  QObject::connect(
      &m_debugger, &AcDebugger::paused, &m_debugger,
      [this](const QString &step, int, const QVector<AcDebugFrame> &,
             const QList<AcDebugVar> &variables) {
        QJsonObject values;
        for (const auto &variable : variables) values[variable.name] = variable.value;
        m_context.writer.event("debugState",
                               {{"state", "paused"}, {"stepId", step}, {"variables", values}});
      },
      Qt::DirectConnection);
  QObject::connect(
      &m_debugger, &AcDebugger::resumed, &m_debugger,
      [this] { m_context.writer.event("debugState", {{"state", "running"}}); },
      Qt::DirectConnection);
  m_debugger.begin();
}
/// @brief 首步或目标步骤触发断点；变量快照有界，避免暂停时消息无限增长。
void FlowDebugger::beforeStep(const QString &id, const QJsonObject &variables) {
  QElapsedTimer clock;
  clock.start();
  m_waiting = true;
  const int ordinal = ++m_ordinal;
  const bool breakpoint = (m_first && m_until.isEmpty()) || id == m_until;
  m_first = false;
  if (breakpoint) m_debugger.addBreakpoint(id, ordinal);
  const bool proceed = m_debugger.onStatement(
      id, ordinal, 0, [&](QVector<AcDebugFrame> &, QList<AcDebugVar> &snapshot) {
        int bytes = 0;
        for (auto it = variables.begin(); it != variables.end(); ++it) {
          AcDebugVar variable;
          variable.scope = "flow";
          variable.name = it.key();
          const int size = QJsonDocument(QJsonArray{it.value()}).toJson().size();
          bytes += size;
          variable.value =
              bytes <= 16384 ? it.value() : QJsonValue(QStringLiteral("值过大，预览已截断"));
          snapshot.append(variable);
          if (snapshot.size() >= 100) break;
        }
      });
  if (breakpoint) m_debugger.removeBreakpoint(id, ordinal);
  // 调试等待不算业务运行耗时，但停止仍通过同一取消状态退出尝试。
  const qint64 elapsed = clock.elapsed();
  m_pausedMs += elapsed;
  if (m_context.phaseDeadline > 0) m_context.phaseDeadline += elapsed;
  m_waiting = false;
  if (!proceed) {
    m_context.cancelled = true;
    throw Error(ExitCancelled, "cancelled", "Debug stopped");
  }
}
/// @brief 将协议控制命令映射到引擎调试器，不在此处直接执行脚本步骤。
void FlowDebugger::command(const QString &command) {
  if (command == "continue")
    m_debugger.continueRun();
  else if (command == "next")
    m_debugger.stepInto();
  else if (command == "stop")
    m_debugger.stop();
}
}  // namespace GameTest

#pragma once
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QString>
namespace GameTest {
/// @brief 运行结果按 run/target/attempt 隔离，设备选择只改变投影，不改变记录。
class FlowRunState {
public:
  /// @brief 新运行清除旧结果，防止相同步骤 ID 串入下一次执行。
  void reset() {
    m_run.clear();
    m_selected.clear();
    m_latest.clear();
    m_states.clear();
    m_terminal.clear();
  }
  /// @brief 接收父进程封装或直接事件，失败终态之后的迟到步骤不覆盖原始失败。
  void consume(const QJsonObject &event) {
    const auto detail = event["type"] == "worker" ? event["event"].toObject() : event;
    const QString run = event["runId"].toString(detail["runId"].toString());
    if (!run.isEmpty()) {
      if (m_run.isEmpty()) m_run = run;
      if (m_run != run) return;
    }
    const QString target = event["targetId"].toString(detail["targetId"].toString());
    const QString attempt = detail["attemptId"].toString().isEmpty()
                                ? event["attemptId"].toString()
                                : detail["attemptId"].toString();
    if (attempt.isEmpty()) return;
    const QString key = target + '\n' + attempt;
    if (!m_states.contains(key)) {
      m_states[key] = {};
      m_latest[target] = key;
    }
    if (m_terminal.contains(key)) return;
    const QString type = detail["type"].toString();
    if (type == "flowStep")
      m_states[key][detail["stepId"].toString()] =
          detail["state"] == "started" ? QStringLiteral("执行中") : QStringLiteral("完成");
    if (type == "debugState" && detail["state"] == "paused")
      m_states[key][detail["stepId"].toString()] = QStringLiteral("暂停（尚未执行）");
    if (type == "attempt" || type == "result") {
      const auto failure = detail["failure"].toObject();
      if (!failure["flowStepId"].toString().isEmpty())
        m_states[key][failure["flowStepId"].toString()] =
            QStringLiteral("失败：") + failure["message"].toString();
      m_terminal.insert(key);
    }
  }
  void select(const QString &target, const QString &attempt = {}) {
    m_selected = attempt.isEmpty() ? m_latest.value(target) : target + '\n' + attempt;
  }
  QString selectedKey() const { return m_selected; }
  QString selectedState(const QString &step) const {
    return m_states.value(m_selected).value(step);
  }
  QMap<QString, QString> selected() const { return m_states.value(m_selected); }

private:
  QString m_run, m_selected;
  QMap<QString, QString> m_latest;
  QMap<QString, QMap<QString, QString>> m_states;
  QSet<QString> m_terminal;
};
}  // namespace GameTest

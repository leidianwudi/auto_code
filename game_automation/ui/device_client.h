#pragma once
#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QTimer>
#include <memory>

#include "game_automation/common/runner_events.h"

class QTemporaryDir;
namespace GameTest {
class WorkerJob;
/// @brief GUI 与独立设备会话通信；同设备单请求在途，超时终止整个工具 Job。
class DeviceClient : public QObject {
  Q_OBJECT
public:
  explicit DeviceClient(QObject *parent = nullptr);
  ~DeviceClient() override;
  /// @brief 启动前验证工具路径；收到 ready 后才发送 connect。
  void connectDevice(const QString &runner, const QJsonObject &source);
  /// @brief 请求只在连接且空闲时下发，返回 false 表示没有进入队列。
  bool request(const QString &action, const QJsonObject &args = {},
               const QString &displayedFrame = {});
  /// @brief 等当前有界命令退出并释放租约，stopped 后才允许自动运行接管。
  void stop();
  bool connected() const { return m_connected && !m_stopping; }
  bool active() const { return m_process.state() != QProcess::NotRunning; }
  enum class StopResult { NoSession, Clean, Forced };
  StopResult stopResult() const { return m_stopResult; }
  bool stoppedCleanly() const { return m_stopResult != StopResult::Forced; }
  bool busy() const { return !m_requestId.isEmpty(); }
  /// @brief 最近一条设备命令从下发到完成的耗时（毫秒）。
  qint64 lastRequestMs() const { return m_lastRequestMs; }
  QJsonObject frame() const { return m_frame; }
  QJsonObject source() const { return m_source; }
  QString sessionId() const { return m_sessionId; }
  qint64 requestSequence() const { return m_sequence; }
signals:
  void frameReceived(const QJsonObject &frame);
  void completed(const QString &action, const QJsonObject &args, const QJsonObject &result);
  void failed(const QString &message);
  /// @brief 保留类别和动作回执，界面不再解析本地化文字前缀。
  void requestFailed(const QJsonObject &failure);
  /// @brief ADB 报告设备已消失/离线；宿主应收起预览会话并提示重新连接。
  void deviceLost(const QString &message);
  void stateChanged();
  void stopped();

private:
  void consume();
  void abort(const QString &message);
  QProcess m_process;
  QTimer m_deadline;
  RunnerEventDecoder m_decoder;
  std::unique_ptr<QTemporaryDir> m_temporary;
  std::unique_ptr<WorkerJob> m_job;
  QJsonObject m_source, m_frame, m_requestArgs;
  QString m_requestId, m_action, m_sessionId;
  QElapsedTimer m_requestClock;
  qint64 m_lastRequestMs = 0;
  qint64 m_sequence = 0;
  int m_requestBudgetMs = 0, m_captureFailures = 0;
  StopResult m_stopResult = StopResult::NoSession;
  bool m_connected = false, m_stopping = false, m_cleanStop = true;
  /// @brief 一次会话只报告一次离线，避免停止过程中的重试再次刷屏。
  bool m_deviceLostReported = false;
};
}  // namespace GameTest

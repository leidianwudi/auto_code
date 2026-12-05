#include "device_client.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QUuid>

#include "game_automation/common/device_session_policy.h"
#include "game_automation/runner/worker_job.h"

namespace GameTest {
DeviceClient::DeviceClient(QObject *parent) : QObject(parent) {
  m_deadline.setSingleShot(true);
  connect(&m_deadline, &QTimer::timeout, this,
          [this] { abort(QStringLiteral("设备命令超时，已释放会话；请重新连接")); });
  connect(&m_process, &QProcess::started, this, [this] {
    try {
      m_job = std::make_unique<WorkerJob>();
      m_job->attach(m_process.processId());
    } catch (const Error &error) {
      abort(error.message);
    }
  });
  connect(&m_process, &QProcess::readyReadStandardOutput, this, &DeviceClient::consume);
  connect(&m_process, &QProcess::readyReadStandardError, this,
          [this] { m_process.readAllStandardError(); });
  connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
    if (error == QProcess::FailedToStart)
      abort(QStringLiteral("设备会话无法启动：") + m_process.errorString());
  });
  connect(&m_process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
    consume();
    m_cleanStop = code == 0 && status == QProcess::NormalExit;
    m_stopResult = m_cleanStop ? StopResult::Clean : StopResult::Forced;
    m_deadline.stop();
    m_requestId.clear();
    m_connected = false;
    m_frame = {};
    m_job.reset();
    if (!m_stopping && code != 0) emit failed(QStringLiteral("设备会话异常结束，请重新连接"));
    emit stateChanged();
    emit stopped();
  });
}
DeviceClient::~DeviceClient() {
  m_stopping = true;
  m_process.disconnect(this);
  m_deadline.stop();
  m_job.reset();
  if (m_process.state() != QProcess::NotRunning) {
    m_process.kill();
    m_process.waitForFinished(1000);
  }
}
/// @brief 会话配置写入专属临时目录，收到协议就绪消息后才允许连接设备。
void DeviceClient::connectDevice(const QString &runner, const QJsonObject &source) {
  if (m_process.state() != QProcess::NotRunning) {
    emit failed(QStringLiteral("请先断开当前设备会话"));
    return;
  }
  if (!QFileInfo::exists(runner)) {
    emit failed(QStringLiteral("请在工作区菜单选择可视化版本的 game_runner.exe"));
    return;
  }
  m_temporary = std::make_unique<QTemporaryDir>(QDir::tempPath() + "/game-device-XXXXXX");
  if (!m_temporary->isValid()) {
    emit failed(QStringLiteral("无法创建设备预览目录"));
    return;
  }
  const QString path = m_temporary->filePath("session.json");
  QSaveFile file(path);
  m_sessionId = QUuid::createUuid().toString(QUuid::Id128);
  const auto bytes =
      QJsonDocument(QJsonObject{{"sessionId", m_sessionId}, {"source", source}}).toJson();
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
    emit failed(QStringLiteral("无法保存设备会话配置"));
    return;
  }
  m_cleanStop = false;
  m_stopResult = StopResult::Forced;
  m_source = source;
  m_frame = {};
  m_connected = false;
  m_stopping = false;
  m_deviceLostReported = false;
  m_requestId.clear();
  m_captureFailures = 0;
  m_lastRequestMs = 0;
  m_decoder = RunnerEventDecoder{};
  m_process.setProgram(runner);
  m_process.setArguments({"--device-session", path, "--output", m_temporary->path(),
                          "--control-stdin", "--allow-input"});
  m_process.start();
  m_deadline.start(DeviceSessionPolicy::ReadyMs);
  emit stateChanged();
}
/// @brief 每台设备只允许一个在途请求，关联帧身份并按动作设置有界预算。
bool DeviceClient::request(const QString &action, const QJsonObject &args,
                           const QString &displayedFrame) {
  if (m_stopping || m_process.state() != QProcess::Running || busy() ||
      (!m_connected && action != "connect"))
    return false;
  m_requestId = QString::number(++m_sequence);
  m_action = action;
  m_requestArgs = args;
  m_lastRequestMs = 0;
  m_requestClock.start();
  const QJsonObject request{{"requestId", m_requestId},
                            {"action", action},
                            {"args", args},
                            {"frameId", displayedFrame.isEmpty() ? m_frame.value("frameId")
                                                                 : QJsonValue(displayedFrame)}};
  m_process.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
  m_requestBudgetMs = DeviceSessionPolicy::requestBudget(action);
  m_deadline.start(m_requestBudgetMs);
  emit stateChanged();
  return true;
}
/// @brief 消费完整 JSONL 回执：匹配请求身份后更新帧，再通知界面动作结果。
void DeviceClient::consume() {
  if (!m_decoder.append(m_process.readAllStandardOutput(), 1024 * 1024)) {
    abort(QStringLiteral("设备消息超过容量限制"));
    return;
  }
  QJsonObject event;
  while (m_decoder.next(&event)) {
    if (event["type"] == "deviceReady") {
      if (m_stopping) continue;
      if (event["deviceSessionVersion"].toInt() != 1 ||
          (!event["features"].toArray().contains("framePinnedMatch.v1") ||
           !event["features"].toArray().contains("actionOutcome.v1") ||
           !event["features"].toArray().contains("safeAdbLease.v1"))) {
        abort(QStringLiteral("runner 不支持当前设备会话协议"));
        return;
      }
      m_deadline.stop();
      request("connect");
    } else if (event["type"] == "deviceResult") {
      const auto message = event;
      if (message["requestId"].toString() != m_requestId) continue;
      m_deadline.stop();
      const QString action = m_action;
      const auto args = m_requestArgs;
      m_lastRequestMs = m_requestClock.isValid() ? m_requestClock.elapsed() : 0;
      m_requestId.clear();
      const int exitCode = message["exitCode"].toInt();
      const QString failure = (message["actionState"] == "unknown"
                                   ? QStringLiteral("动作结果未知，请核对画面，不要直接重复操作：")
                                   : QString()) +
                              message["message"].toString();
      // 动作结果未知、帧失效和设备离线分开通知，不能因同一退出码误断连接。
      if (exitCode != 0) {
        const QString category =
            message.value("errorCategory")
                .toString(DeviceSessionPolicy::errorCategory(message["kind"].toString(), failure));
        emit requestFailed(QJsonObject{{"category", category},
                                       {"action", action},
                                       {"actionState", message["actionState"]},
                                       {"message", message["message"]},
                                       {"sessionId", m_sessionId}});
        if (action == "capture" && category != "frame") ++m_captureFailures;
        if (action == "connect") {
          m_connected = false;
          emit failed(failure);
        } else if (m_connected &&
                   (category == "deviceLost" ||
                    (action == "capture" &&
                     m_captureFailures >= DeviceSessionPolicy::CaptureFailureLimit))) {
          // 设备被关闭或 ADB 掉线：停止后续抓帧，宿主在 stopped 后恢复未连接状态。
          m_connected = false;
          if (!m_deviceLostReported) {
            m_deviceLostReported = true;
            emit deviceLost(failure);
          }
        } else {
          emit failed(failure);
        }
      } else {
        if (action == "capture" || action == "connect") m_captureFailures = 0;
        m_connected = true;
        const auto result = message["result"].toObject();
        if (result.contains("previewError")) m_frame = {};
        if (result["frame"].isObject()) {
          auto frame = result["frame"].toObject();
          const QString canonical = QFileInfo(frame["image"].toString()).canonicalFilePath();
          if (!canonical.startsWith(m_temporary->path() + '/', Qt::CaseInsensitive)) {
            abort(QStringLiteral("设备图片路径越界"));
            return;
          }
          frame["requestSequence"] = m_sequence;
          m_frame = frame;
          emit frameReceived(frame);
        }
        emit completed(action, args, result);
      }
      if (m_stopping) m_deadline.start(DeviceSessionPolicy::StopMarginMs);
      emit stateChanged();
    }
  }
}
/// @brief 无会话可直接交接；有会话排队退出，宽限覆盖当前操作剩余预算。
void DeviceClient::stop() {
  if (m_stopping && m_process.state() != QProcess::NotRunning) return;
  m_stopping = true;
  if (m_process.state() == QProcess::NotRunning) {
    m_stopResult = StopResult::NoSession;
    emit stopped();
    return;
  }
  m_process.write("{\"action\":\"shutdown\"}\n");
  // shutdown 排在当前请求后，给在途操作剩余预算，避免抓帧尚未结束就强杀。
  const int remaining = busy() ? qMax(0, m_requestBudgetMs - int(m_requestClock.elapsed())) : 0;
  m_deadline.start(remaining + DeviceSessionPolicy::StopMarginMs);
}
void DeviceClient::abort(const QString &message) {
  m_deadline.stop();
  m_cleanStop = false;
  emit failed(message);
  m_connected = false;
  m_requestId.clear();
  m_frame = {};
  m_job.reset();
  const bool stoppedAlready = m_process.state() == QProcess::NotRunning;
  if (!stoppedAlready) m_process.kill();
  emit stateChanged();
  if (stoppedAlready) emit stopped();
}
}  // namespace GameTest

#pragma once
#include <QElapsedTimer>
#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QProcess>
#include <QTimer>
#include <QWidget>
#include <atomic>
#include <functional>
#include <memory>

#include "device_client.h"
#include "game_automation/authoring/flow_run_state.h"
#include "run_request.h"

class QComboBox;
class QPushButton;
class QAction;
class QAbstractItemModel;
class QTemporaryDir;
class QLabel;
class QCheckBox;
class QSpinBox;
class QTreeWidget;
class QPlainTextEdit;
namespace GameTest {
class DeviceCanvas;
class FlowEditor;
/// @brief 连接、画面、录制和流程编排共用当前用例；运行交给宿主 runner。
class VisualWorkspace : public QWidget {
  Q_OBJECT
public:
  explicit VisualWorkspace(QWidget *parent = nullptr);
  ~VisualWorkspace() override;
  /// @brief 设备交接完成后再启动自动运行，强制中断后要求用户重新连接核对。
  void handoff(std::function<void()> callback);
  /// @brief runner 路径由工作区统一配置，界面不内嵌抓帧或命令执行器。
  void setRunner(const QString &path) { m_runner = path; }
  bool openCase(const QString &path);
  bool resolveUnsaved();
  /// @brief runner 检查可能异步等待，启动前再次复核本次可视化输入身份。
  bool validatePendingRun(QString *error) const;
  void handleEvent(const QJsonObject &event);
  void setRunning(bool value);
  void setStopping();
  /// @brief 准备阶段与运行阶段采用同一把 UI 锁，禁止切换请求上下文。
  enum class RunPhase { Idle, Preparing, Running, Paused, Stopping };
  bool locked() const { return m_phase != RunPhase::Idle; }
  bool preparing() const { return m_phase == RunPhase::Preparing; }
  void cancelPreparation(bool restore = false,
                         const QString &reason = QStringLiteral("准备已取消"));
  /// @brief 证据选择与步骤状态使用同一设备/尝试身份。
  void selectRunAttempt(const QString &target, const QString &attempt);
  void setAttemptModel(QAbstractItemModel *model);
  void selectAttemptKey(const QString &key);
  void showRunPreview(const QImage &image, const QJsonObject &observation = {});
  /// @brief 供设备夹具和刷新流程应用同一发现结果，不模拟用户设备成功。
  void applyDiscovery(const QJsonObject &result);
  FlowEditor *flowEditor() const { return m_flow; }
  int repeatCount() const;
  bool allowRunInput() const;
  QString parameterFile() const { return m_parameterFile; }
  std::function<bool(const QJsonObject &, int, int)> bindSource;
  std::function<bool(const QString &)> selectProfile;
  std::function<bool(int, int)> createProfile;
  std::function<bool(const QImage &, const QRect &, const QString &, QString *)> saveTarget;
  std::function<bool(const QImage &, const QRect &, const QString &, QString *)> saveRoi;
  std::function<QJsonObject()> assetConfig;
  std::function<bool(const QJsonArray &, QString *)> commitAssets;
signals:
  void message(const QString &text);
  void interactionLockedChanged(bool value);
  void createRequested();
  void openRequested();
  void runRequested(const GameTest::RunRequest &request);
  void attemptSelected(const QString &key);
  void stopRequested();
  void debugRequested(const QString &command);
  void targetSelected(const QString &targetId);

private:
  void beginPreparation();
  void restorePreview();
  void showGuide();
  QString caseLabel() const;
  bool confirmRun(const QJsonArray &targets, bool debug);
  QByteArray confirmationFingerprint(const QJsonArray &targets, bool debug) const;
  void clearFrame();
  bool canEditFrame() const;
  void clearRestoreReservation();
  void sendDebug(const QString &command);
  void requestStop();
  std::shared_ptr<QTemporaryDir> m_runTemporary;
  std::shared_ptr<std::atomic_bool> m_copyCancelled;
  QByteArray m_confirmedFingerprint;
  RunPhase m_phase = RunPhase::Idle;
  enum class FrameOrigin { None, Live, Recorded, Evidence, Imported };
  FrameOrigin m_frameOrigin = FrameOrigin::None;
  QString m_frameCase, m_frameSession;
  QJsonObject m_frameSource;
  qint64 m_minFrameSequence = 0;
  quint64 m_restoreGeneration = 0;
  QAction *m_stopAction = nullptr, *m_continueAction = nullptr, *m_nextAction = nullptr;
  QList<QAction *> m_editActions, m_frameActions;
  QList<QWidget *> m_editWidgets;
  QPushButton *m_connectButton = nullptr;
  QComboBox *m_attempts = nullptr;
  QMap<QString, QString> m_renderedStates;
  QJsonObject m_resumeSource;
  QString m_resumeCase;
  bool m_restorePending = false;
  QCheckBox *m_restorePreview = nullptr;
  void scan();
  void rememberDevices();
  void selectInstance();
  void connectSelected();
  void operate(const QString &action, const QJsonObject &args);
  void recordCompleted(const QString &action, const QJsonObject &args);
  void refreshState();
  void manageAssets();
  void runFlow(bool debug);
  void renderRunStates();
  FlowRunState m_runStates;
  QString m_runTarget, m_runAttempt;
  QJsonObject selectedSource() const;
  /// @brief 按当前模式和录制状态决定预览截图间隔；操作/取图/录制固定 1 FPS。
  void updateRefreshInterval();
  /// @brief 保存状态文字并重建「状态 + 指标」单行显示。
  void setStatusText(const QString &text);
  /// @brief 刷新帧率、帧龄、命令/检测耗时、帧体积和丢帧指标。
  void updateMetricsText();
  DeviceClient m_client;
  QProcess m_discovery;
  QTimer m_refresh, m_scanDeadline, m_debugHeartbeat, m_metricsTimer;
  QString m_statusText;
  QList<qint64> m_frameStamps;
  qint64 m_lastSampledAt = 0;
  qint64 m_lastFrameAgeMs = -1;
  qint64 m_lastFrameBytes = 0;
  qint64 m_bandwidthBytes = 0;
  double m_bandwidthKBps = 0;
  QElapsedTimer m_bandwidthClock;
  int m_lastFrameNumber = -1;
  int m_droppedFrames = 0;
  qint64 m_lastCommandMs = 0;
  qint64 m_lastMatchMs = 0;
  QComboBox *m_install = nullptr, *m_instances = nullptr, *m_serial = nullptr, *m_apps = nullptr,
            *m_mode = nullptr;
  QComboBox *m_execution = nullptr;
  QCheckBox *m_record = nullptr;
  QSpinBox *m_concurrency = nullptr, *m_repeat = nullptr, *m_restartAttempts = nullptr,
           *m_healthTimeout = nullptr;
  QCheckBox *m_runInput = nullptr, *m_autoRestart = nullptr;
  QComboBox *m_profile = nullptr;
  QComboBox *m_rate = nullptr;
  QTreeWidget *m_variablesView = nullptr;
  QTreeWidget *m_devices = nullptr;
  QLabel *m_status = nullptr;
  /// @brief 指标首次获得有效值后保留上次值（懒加载），无新数据时不消失，避免整行重排。
  double m_displayedFps = 0;
  double m_displayedBandwidthKBps = 0;
  QPlainTextEdit *m_messages = nullptr;
  DeviceCanvas *m_canvas = nullptr;
  FlowEditor *m_flow = nullptr;
  QImage m_image;
  QImage m_recordFrame;
  QString m_recordAction;
  qint64 m_recordAt = 0, m_lastRecorded = 0, m_recordBytes = 0;
  int m_recordCount = 0;
  bool m_convertingTarget = false;
  QJsonObject m_discovered;
  QString m_runner, m_case, m_parameterFile, m_displayedFrame;
  QJsonObject m_parameters;
  QByteArray m_discoveryBytes;
  bool m_frozen = false;
  /// @brief 设备在预览会话中被关闭或 ADB 掉线；停止回调不得再启动运行。
  bool m_deviceOffline = false;
  bool m_offlineNotice = false;
  bool m_structuredFailurePending = false;
  std::function<void()> m_afterStop;
};
}  // namespace GameTest

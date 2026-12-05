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
#include "game_automation/authoring/package_inputs.h"
#include "preparation_session.h"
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
class QTreeWidgetItem;
class QPlainTextEdit;
namespace GameTest {
class DeviceCanvas;
class FlowEditor;
/**
 * @brief 游戏可视化工作区，协调设备、画面、录制、流程和运行请求。
 *
 * 编辑上下文、设备会话与运行结果分别持有身份；准备期间禁止修改请求输入。
 * 实际执行交给独立 runner，本类不直接执行 ADB 或解释脚本。
 */
class VisualWorkspace : public QWidget {
  Q_OBJECT
public:
  explicit VisualWorkspace(QWidget *parent = nullptr);
  ~VisualWorkspace() override;
  /// @brief 设备交接完成后再启动自动运行，强制中断后要求用户重新连接核对。
  void handoff(std::function<void()> callback);
  /// @brief runner 路径由工作区统一配置，界面不内嵌抓帧或命令执行器。
  void setRunner(const QString &path) { m_runner = path; }
  void setModelsRoot(const QString &path) { m_modelsRoot = path; }
  /// @brief 候选用例加载成功后再发布上下文，失败保留原编辑内容。
  bool openCase(const QString &path);
  bool resolveUnsaved();
  /// @brief 接收本机配置写入，刷新两页共享配置并更新监听基线。
  void configurationWritten(const QString &path);
  /// @brief runner 检查可能异步等待，启动前再次复核本次可视化输入身份。
  bool validatePendingRun(QString *error) const;
  void handleEvent(const QJsonObject &event);
  void setRunning(bool value);
  /// @brief 离线任务只占用执行入口，不清理设备画面、录制或恢复预约。
  void setOfflineBusy(bool value);
  /// @brief 固定真实运行目标，设备行状态与结果选择不再从勾选状态推断。
  void setRunTargets(const QJsonArray &targets);
  void cancelQueries() {
    if (m_appQueryCancelled) m_appQueryCancelled->store(true);
  }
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
  bool canInspectRunResult() const { return m_recordAction.isEmpty(); }
  bool followLatestAttempts() const;
  void setFollowLatestAttempts(bool value);
  void clearRunPreview(const QString &reason);
  void showRunPreview(const QImage &image, const QJsonObject &observation = {},
                      const QString &timestamp = {});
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
  void caseContextAccepted(const QString &directory);

private:
  PreparationTicket beginPreparation();
  bool preparationCurrent(const PreparationTicket &ticket) const {
    return preparing() && m_preparation.current(ticket);
  }
  /// @brief 后台收集输入；等待时保持事件处理，取消或旧代次结果不能继续运行。
  bool prepareInputPlan(const QJsonArray &targets, const PreparationTicket &ticket);
  QJsonObject queryTargets(const QJsonArray &targets, bool includeApps,
                           std::shared_ptr<std::atomic_bool> cancelled, QString *error);
  void loadApplications();
  bool preflightTargets(const QJsonArray &targets, const PreparationTicket &ticket, QString *error);
  QJsonArray m_executionTargets;
  QString m_defaultPackage, m_appSerial;
  std::shared_ptr<std::atomic_bool> m_appQueryCancelled;
  void restorePreview();
  void showGuide();
  QString caseLabel() const;
  bool confirmRun(const QJsonArray &targets, bool debug);
  QByteArray confirmationFingerprint(const QJsonArray &targets, bool debug) const;
  QJsonArray mappingConfirmation(const QJsonArray &targets) const;
  void clearFrame();
  void setViewMode();
  /// @brief 检查整个设备表的串号冲突，不只检查勾选目标。
  bool validateDeviceMap(QString *error) const;
  /// @brief 按实际预览会话串号查找当前行，合并该行方案和设备参数。
  QJsonObject currentTarget() const;
  /// @brief 设备摘要与提示同源生成，避免绑定/参数更新互相覆盖。
  void updateDeviceDetails();
  QString mappingIdentity(QTreeWidgetItem *row) const;
  void savePreferences();
  void loadPreferences();
  bool canEditFrame() const;
  void clearRestoreReservation();
  void sendDebug(const QString &command);
  void requestStop();
  std::shared_ptr<QTemporaryDir> m_runTemporary;
  std::shared_ptr<PackageInputs> m_inputPlan;
  QString m_modelsRoot;
  struct PreparationProgress {
    std::atomic_int stage{0}, files{0};
    std::atomic_llong bytes{0};
  };
  std::shared_ptr<PreparationProgress> m_progress;
  QTimer m_preparationTimer;
  QElapsedTimer m_preparationClock;
  PreparationSession m_preparation;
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
  /// @brief 查看使用用户频率，操作/录制降到 1 FPS；取点/取图保留所见帧。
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
  QComboBox *m_execution = nullptr, *m_scope = nullptr;
  QLabel *m_deviceDetails = nullptr, *m_frameDetails = nullptr;
  QPushButton *m_deviceParameters = nullptr;
  QString m_preparationReason, m_selectedApp;
  QCheckBox *m_followAttempts = nullptr;
  bool m_syncingSelection = false;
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
  bool m_frozen = false, m_offlineBusy = false;
  /// @brief 设备在预览会话中被关闭或 ADB 掉线；停止回调不得再启动运行。
  bool m_deviceOffline = false;
  bool m_offlineNotice = false;
  bool m_structuredFailurePending = false;
  std::function<void()> m_afterStop;
};
}  // namespace GameTest

#pragma once

#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QMainWindow>
#include <QProcess>
#include <QStringList>
#include <atomic>
#include <functional>
#include <memory>

#include "game_automation/common/runner_events.h"
#include "game_automation/ui/annotation_session.h"

class CodeEditor;
class QTreeWidget;
class QTreeWidgetItem;
class QPlainTextEdit;
class QCheckBox;
class QComboBox;
class QSplitter;
class QLabel;
class QWidget;
class QCloseEvent;
class QEventLoopLocker;
class QFileSystemWatcher;
class QTimer;
class QStackedWidget;
class AuiToolButton;

namespace GameTest {
class ImageAnnotator;
class AnnotationDraft;
struct RunRequest;
class VisualWorkspace;
class EvidenceLoader;
struct EvidenceRequest;
struct EvidenceResult;
/// @brief 多游戏开发工作区；观测与执行委托独立 runner，图像标注保留原始像素坐标。
class GameDevUi : public QMainWindow {
public:
  explicit GameDevUi(QWidget *parent = nullptr);
  ~GameDevUi() override;
  /// @brief 加载一个包或 suite，仅显示包内相关脚本和 JSON 文件。
  void openPackage(const QString &path);
  /// @brief 按用户提供的游戏 ID 创建可编辑包骨架，不生成虚构模板/模型。
  void createPackage();
  /// @brief 明确当前用例，suite 文件树和资产操作使用相同上下文。
  bool setActiveCase(const QString &path, QString *error = nullptr);
  QString activeCase() const { return m_activeCase; }
  /// @brief 原子保存显式 profile 选择，拒绝不存在的标定配置。
  bool selectProfile(const QString &name, QString *error = nullptr);
  /// @brief 将原图区域保存到当前 profile，供工具栏和无对话框回归共用。
  bool saveRegion(const QString &name, const QRect &rectangle, bool asTemplate,
                  QString *error = nullptr, const QImage &sourceImage = {});
  /// @brief 创建以 flow.json 为唯一编辑源的可视化包。
  void createVisualPackage();
  /// @brief 导入显式 YOLO split 与类别映射，失败返回原因且不修改现有工作区。
  bool openDataset(const QString &root, QString *error = nullptr);
  /// @brief 标注变更与恢复入口；草稿独立于正式数据集，导出成功后清理对应修改。
  bool addAnnotation(const QRect &rectangle, const QString &category);
  QJsonArray currentAnnotations() const { return m_session.boxes(); }
  bool hasUnsavedAnnotations() const { return m_session.hasUnsaved(); }
  bool saveAnnotationDraft(QString *error = nullptr);
  bool restoreAnnotationDraft(const QString &path, QString *error = nullptr);
  bool discardAnnotationDraft();
  QString annotationDraftPath() const;
  bool exportAnnotations(const QString &directory, const QString &split, QString *error = nullptr);
  /// @brief 离线注入一条 runner JSONL 事件，供无设备 UI 回归使用。
  bool injectRunnerEvent(const QJsonObject &event);
  /// @brief 已登记尝试的复合键列表（taskId + targetId + attemptId）。
  QStringList attemptKeys() const;
  QString currentAttemptKey() const { return m_currentAttempt; }
  /// @brief 切换预览到指定尝试；不改变标注数据集样本。
  bool selectAttempt(const QString &key);
  QJsonObject attemptObservation(const QString &key) const;
  QImage attemptImage(const QString &key) const;
  QString attemptImagePath(const QString &key) const;
  QString attemptResultDirectory(const QString &key) const;
  /// @brief 当前预览上的识别标签，供并发隔离回归断言。
  QStringList previewLabels() const;
  /// @brief 显式保存当前编辑器；返回 false 表示冲突未解决或写入失败。
  bool saveCurrentFile() { return saveEditor(); }
  /// @brief 宿主提供工作区切换动作，避免 game_automation include main_dev 头。
  std::function<void()> onCodegen;

protected:
  void closeEvent(QCloseEvent *event) override;

private:
  /// @brief 文件内容摘要与元数据；保存前复核，避免旧缓冲覆盖外部修改。
  struct DiskVersion {
    QByteArray digest;
    qint64 size = 0;
    qint64 modifiedMs = 0;
    bool valid = false;
  };
  /// @brief 保存/放弃/取消处理，切换文件和退出前共用。
  bool resolveUnsaved();
  /// @brief 切换标注上下文或退出前明确保留草稿、放弃或取消。
  bool resolveAnnotations();
  void resetAnnotationContext();
  void annotationChanged();
  bool showAnnotationImage(const QString &path);
  /// @brief 原子保存当前编辑文件，编码固定 UTF-8。
  bool saveEditor();
  /// @brief 打开脚本/JSON 并应用对应高亮。
  void openFile(const QString &path);
  /// @brief 从磁盘重载当前文件，保留尽量接近的光标位置。
  void reloadFileFromDisk();
  /// @brief 文件监控只提示变化；未修改缓冲自动重载，已修改缓冲等待显式冲突处理。
  void onWatchedFileChanged();
  void watchCurrentFile();
  void acceptCaseContext(const QString &directory);
  void notifyFileWritten();
  /// @brief 带版本的配置读写；外部修改未确认时拒绝覆盖。
  bool readVersionedJson(const QString &path, QJsonObject *object, QString *error);
  bool saveVersionedJson(const QString &path, const QJsonObject &object, QString *error);
  static QByteArray digestBytes(const QByteArray &bytes);
  DiskVersion diskVersion(const QString &path) const;
  /// @brief 启动 runner；probe 只消费已选择图片。
  void run(bool probe, bool suite = false, const RunRequest *request = nullptr);
  /// @brief 幂等停止请求；重复点击只更新状态，不重复写入取消。
  void requestStop();
  /// @brief 校验 runner 兼容性后启动；缓存按 runner 文件身份失效。
  void checkRunnerForRun(const QStringList &arguments);
  void startRun(const QStringList &arguments);
  void invalidateRunnerContract();
  void updateContext();
  /// @brief 异步加载能力 API；缓存按 runner 文件身份失效。
  void loadApiContract(bool announce = false);
  /// @brief 解析 JSONL 并更新日志、报告和证据入口。
  void consumeOutput();
  /// @brief 把识别结果叠加到预览：框 + 名称 + 置信度，按类别配色。
  void showObservation(const QJsonObject &result);
  /// @brief 常驻离线能力试跑与单请求看护，复用独立模型会话。
  void trial(bool detector);
  void consumeProbe();
  void stopProbe();
  /// @brief 将当前矩形写成 ROI 或裁剪模板。
  void saveSelection(bool asTemplate);
  /// @brief 按原图切换数据集样本并恢复尚未导出的标注。
  void selectSample(int index);
  /// @brief 处理一条 runner 事件，按复合身份更新尝试状态。
  void handleRunnerEvent(const QJsonObject &event);
  /// @brief 登记或更新尝试；返回复合键，身份不完整时返回空。
  QString registerAttempt(const QJsonObject &event, const QJsonObject &detail);
  /// @brief 显示指定尝试的证据图和最后观测；不影响标注样本归属。
  void displayAttempt(const QString &key);
  EvidenceRequest evidenceRequest(const QString &key) const;
  void evidenceLoaded(const EvidenceRequest &request, const EvidenceResult &result);
  void applyAttemptImage(const QString &key, const QImage &image);
  void loadTreeDirectory(QTreeWidgetItem *item);
  void checkPackage();
  /// @brief 在当前预览图上绘制一次观测。
  void drawObservation(const QJsonObject &result);
  /// @brief 使用稳定复合键，避免不同目标同名 attemptId 或 frameId 互串。
  static QString attemptKey(const QString &taskId, const QString &targetId,
                            const QString &attemptId);
  /// @brief 清空上一次运行的尝试预览状态。
  void resetAttempts();
  /// @brief 导出手动标注的 YOLO 样本，类别映射稳定且 split 显式选择。
  void exportSample();
  /// @brief 保留几何、分割比例和最近打开包，不串用 codegen 配置。
  void saveState();
  /// @brief 状态栏文字（标题栏下方的 AuiWindow 状态条，替代 QMainWindow 原生状态栏）。
  void showStatus(const QString &text);
  /// @brief 应用主题样式（工具栏/日志面板），主题切换时重调。
  void applyStyle();
  /// @brief 后台校验并通过结果切换数据集（导入入口不阻塞 UI）。
  void importDataset(const QString &root);
  /// @brief 后台校验并恢复草稿（启动提示/工具栏入口不阻塞 UI）。
  void restoreDraft(const QString &path);
  /// @brief 应用已扫描的数据集；调用方负责未导出标注的确认。
  void applyDataset(DatasetSnapshot snapshot);
  /// @brief 应用已校验的草稿；调用方负责未导出标注的确认。
  bool applyDraftRestore(DraftSnapshotData data, QString *error);

  VisualWorkspace *m_visual = nullptr;
  QWidget *m_pageSwitch = nullptr;
  AuiToolButton *m_visualNav = nullptr;
  AuiToolButton *m_sourceNav = nullptr;
  QStackedWidget *m_pages = nullptr;
  QTreeWidget *m_tree = nullptr;
  CodeEditor *m_editor = nullptr;
  QPlainTextEdit *m_log = nullptr;
  ImageAnnotator *m_preview = nullptr;
  QCheckBox *m_allowInput = nullptr;
  QSplitter *m_splitter = nullptr;
  QWidget *m_titleBar = nullptr;
  QLabel *m_statusLabel = nullptr;
  QProcess m_process;
  QProcess m_probe;
  QProcess m_versionProcess;
  QProcess m_contractProcess;
  QStringList m_pendingRunArgs;
  QString m_runnerIdentity;
  QString m_apiContractIdentity;
  bool m_runnerCompatible = false;
  bool m_apiContractRequested = false;
  QTimer *m_probeTimeout = nullptr;
  QTimer *m_probeIdle = nullptr;
  RunnerEventDecoder m_probeDecoder;  ///< 离线试跑 JSONL 解码
  QByteArray m_probeRequest;
  QString m_probeIdentity;
  int m_probeId = 0;
  QTreeWidget *m_diagnostics = nullptr;
  DiskVersion m_fileVersion;
  QByteArray m_diskContentDigest;
  QHash<QString, DiskVersion> m_configVersions;
  QFileSystemWatcher *m_fileWatcher = nullptr;
  bool m_externalConflict = false;
  RunnerEventDecoder m_outputDecoder;  ///< 运行用例 JSONL 解码
  /// @brief 单次尝试的证据图与最后观测；键为 taskId+targetId+attemptId。
  struct AttemptView {
    QString taskId;
    QString targetId;
    QString attemptId;
    QString resultDirectory;
    QString imagePath;
    QJsonObject observation;
    int round = 1;
    int imageFrameId = -1;
    int observationFrameId = -1;
  };
  QHash<QString, AttemptView> m_attempts;
  EvidenceLoader *m_evidenceLoader = nullptr;
  quint64 m_treeGeneration = 0, m_treeRequest = 0;
  std::shared_ptr<std::atomic_bool> m_treeCancelled, m_checkCancelled;
  bool m_checking = false;
  QString m_currentAttempt;
  QStringList m_attemptOrder;
  QComboBox *m_attemptFilter = nullptr;
  QImage m_annotationImage;  ///< 标注样本原图，与运行截图预览分离
  bool m_showingRunPreview = false;
  QString m_package;
  QString m_activeCase;
  QString m_targets;
  QJsonArray m_apiContract;
  QLabel *m_contextLabel = nullptr;
  QComboBox *m_profiles = nullptr;
  QString m_file;
  QString m_runner;
  QString m_models;
  QString m_resultRoot;
  std::unique_ptr<QEventLoopLocker> m_runLock;
  QImage m_image;
  AnnotationSession m_session;
  std::shared_ptr<AnnotationDraft> m_draft;
  QTimer *m_draftTimer = nullptr;
  bool m_datasetScanning = false;
  bool m_draftRestoring = false;
  bool m_stopRequested = false;
  bool m_offlineRun = false;
  QString m_probeContext;
};

/// @brief --game-dev/--open 转发到已有工作区；普通代码生成启动保持既有行为。
bool forwardGameWorkspace(const QStringList &arguments);
/// @brief 安装懒创建工作区菜单与本机请求接收，不让 IDE 加载能力库。
void installGameWorkspace(QWidget *codegen, const QStringList &arguments);
}  // namespace GameTest

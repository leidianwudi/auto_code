#pragma once

#include <QImage>
#include <QJsonArray>
#include <QMainWindow>
#include <QMap>
#include <QProcess>
#include <QSet>
#include <functional>
#include <memory>

class CodeEditor;
class QTreeWidget;
class QPlainTextEdit;
class QCheckBox;
class QSplitter;
class QLabel;
class QWidget;
class QCloseEvent;
class QEventLoopLocker;
class QTimer;

namespace GameTest {
class ImageAnnotator;
class AnnotationDraft;
/// @brief 多游戏开发工作区；观测与执行委托独立 runner，图像标注保留原始像素坐标。
class GameDevUi : public QMainWindow {
public:
  explicit GameDevUi(QWidget *parent = nullptr);
  ~GameDevUi() override;
  /// @brief 加载一个包或 suite，仅显示包内相关脚本和 JSON 文件。
  void openPackage(const QString &path);
  /// @brief 按用户提供的游戏 ID 创建可编辑包骨架，不生成虚构模板/模型。
  void createPackage();
  /// @brief 导入显式 YOLO split 与类别映射，失败返回原因且不修改现有工作区。
  bool openDataset(const QString &root, QString *error = nullptr);
  /// @brief 标注变更与恢复入口；草稿独立于正式数据集，导出成功后清理对应修改。
  bool addAnnotation(const QRect &rectangle, const QString &category);
  QJsonArray currentAnnotations() const { return m_boxes; }
  bool hasUnsavedAnnotations() const { return !m_dirtyImages.isEmpty(); }
  bool saveAnnotationDraft(QString *error = nullptr);
  bool restoreAnnotationDraft(const QString &path, QString *error = nullptr);
  bool discardAnnotationDraft();
  QString annotationDraftPath() const;
  bool exportAnnotations(const QString &directory, const QString &split, QString *error = nullptr);
  /// @brief 宿主提供工作区切换动作，避免 game_automation include main_dev 头。
  std::function<void()> onCodegen;

protected:
  void closeEvent(QCloseEvent *event) override;

private:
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
  /// @brief 启动 runner；probe 只消费已选择图片。
  void run(bool probe);
  /// @brief 解析 JSONL 并更新日志、报告和证据入口。
  void consumeOutput();
  /// @brief 常驻离线能力试跑与单请求看护，复用独立模型会话。
  void trial(bool detector);
  void consumeProbe();
  void stopProbe();
  /// @brief 将当前矩形写成 ROI 或裁剪模板。
  void saveSelection(bool asTemplate);
  /// @brief 按原图切换数据集样本并恢复尚未导出的标注。
  void selectSample(int index);
  /// @brief 导出手动标注的 YOLO 样本，类别映射稳定且 split 显式选择。
  void exportSample();
  /// @brief 保留几何、分割比例和最近打开包，不串用 codegen 配置。
  void saveState();
  /// @brief 状态栏文字（标题栏下方的 AuiWindow 状态条，替代 QMainWindow 原生状态栏）。
  void showStatus(const QString &text);
  /// @brief 应用主题样式（工具栏/日志面板），主题切换时重调。
  void applyStyle();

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
  QTimer *m_probeTimeout = nullptr;
  QTimer *m_probeIdle = nullptr;
  QByteArray m_probePending;
  QByteArray m_probeRequest;
  QString m_probeIdentity;
  int m_probeId = 0;
  QTreeWidget *m_diagnostics = nullptr;
  QByteArray m_pending;
  QString m_package;
  QString m_file;
  QString m_imagePath;
  QString m_runner;
  QString m_models;
  QString m_resultRoot;
  QString m_attemptRoot;
  std::unique_ptr<QEventLoopLocker> m_runLock;
  QImage m_image;
  QJsonArray m_boxes;
  QString m_datasetRoot;
  QSet<QString> m_dirtyImages;
  QMap<QString, QString> m_annotationHashes;
  QMap<QString, QSize> m_annotationSizes;
  QMap<QString, QJsonArray> m_annotationBaselines;
  std::unique_ptr<AnnotationDraft> m_draft;
  QTimer *m_draftTimer = nullptr;
  bool m_restoringDraft = false;
  QStringList m_datasetImages;
  QMap<QString, QJsonArray> m_annotations;
  QJsonArray m_datasetClasses;
  int m_sampleIndex = -1;
};

/// @brief --game-dev/--open 转发到已有工作区；普通代码生成启动保持既有行为。
bool forwardGameWorkspace(const QStringList &arguments);
/// @brief 安装懒创建工作区菜单与本机请求接收，不让 IDE 加载能力库。
void installGameWorkspace(QWidget *codegen, const QStringList &arguments);
}  // namespace GameTest

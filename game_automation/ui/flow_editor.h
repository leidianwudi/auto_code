#pragma once
#include <QFileSystemWatcher>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>
#include <QWidget>
#include <atomic>
#include <functional>
#include <memory>

#include "flow_draft_store.h"
#include "game_automation/authoring/flow_compiler.h"
#include "game_automation/authoring/flow_document.h"
class QLockFile;

class QTreeWidget;
class QTreeWidgetItem;
class QFormLayout;
class QPlainTextEdit;
class QLabel;
namespace GameTest {
/**
 * @brief 可视化流程编辑器，管理编辑缓冲、历史、草稿、诊断和步骤映射。
 *
 * 树与属性只是文档视图；运行状态不写入编辑历史。
 * 后台预览按修订丢弃迟到结果，运行准备独立保存已校验输入。
 */
class FlowEditor : public QWidget {
  Q_OBJECT
public:
  explicit FlowEditor(QWidget *parent = nullptr);
  ~FlowEditor() override;
  /// @brief 区分可视化、源码、清空和失败，宿主据此决定页面上下文。
  enum class OpenResult { VisualLoaded, SourceOnly, Cleared, Failed };
  /// @brief 加载当前用例；外部变更不会静默覆盖未保存编辑。
  OpenResult loadCase(const QString &directory, bool reload = false);
  /// @brief 切换/关闭统一处理未提交内容，非法文本也必须明确保留或放弃。
  bool resolvePendingEdits();
  /// @brief 完整重读入口、配置与流程；候选失败不覆盖当前缓冲。
  bool reloadCase();
  /// @brief 登记本机成功写入，文件监听仅忽略字节一致的后续通知。
  void acceptLocalWrite(const QString &path);
  /// @brief 关闭后保留手工浏览位置，重新启用立即定位最近执行步骤。
  void setFollowExecution(bool value);
  /// @brief 自检入口复用已有问题定位，不复制另一套属性跳转。
  void focusFirstProblem();
  /// @brief 按检查结果的流程和步骤定位；跨流程前处理未保存编辑，缺失目标不会跳到其他问题。
  bool focusProblem(const QString &flow, const QString &step, const QString &field,
                    QString *error = nullptr);
  void reportInputFailure(const QJsonObject &diagnostic);
  bool openCase(const QString &directory) {
    return loadCase(directory) == OpenResult::VisualLoaded;
  }
  /// @brief 保存前核对磁盘摘要，冲突保留用户内容和草稿。
  bool save(QString *error = nullptr);
  bool modified() const;
  bool hasPendingEdits() const;
  void flushProperties();
  /// @brief 放弃当前缓冲并保留独立恢复草稿，供切换/关闭的明确选择使用。
  void discardChanges();
  QJsonObject document() const;
  /// @brief 整个用例的运行参数始终来自主流程，子流程编辑不改变运行入口。
  QJsonObject runVariables() const;
  /// @brief 首次引导复用正常步骤插入、历史与草稿路径。
  void appendTargetSequence(const QString &target);
  void appendTemplateCheck(const QString &target);
  QString directory() const { return m_directory; }
  QString currentFile() const { return m_path; }
  /// @brief 录制与取点复用动作插入，不允许绕开历史和修改状态。
  void appendAction(const QString &type, const QJsonObject &args = {});
  /// @brief 录制证据跟随新步骤保存，不改变实际执行的动作参数。
  void appendRecorded(const QString &type, const QJsonObject &args, const QJsonObject &recording);
  void convertSelectedTarget(const QString &target);
  QJsonObject selectedNode() const;
  /// @brief 运行事件按稳定步骤 ID 定位，不按显示名称猜测。
  bool showStep(const QString &stepId, const QString &state);
  /// @brief 仅恢复源摘要仍匹配的草稿，不覆盖外部更新。
  bool restoreDraft(QString *error = nullptr);
  QString selectedStep() const;
  QString stepName(const QString &runtimeId);
  QString debugUntil() const { return m_debugUntil; }
  /// @brief 普通调试与首次引导从首步开始，不沿用上次“运行到”的目标。
  void clearDebugTarget() {
    m_debugUntil.clear();
    m_debugSelection.clear();
  }
  void refreshAssets(bool acceptConfiguration = false);
  /// @brief 本机写入可被识别，但重载成功前不授予运行资格。
  void invalidateContext();
  bool contextCurrent(QString *error = nullptr) const;
  /// @brief 在内存中从主入口校验当前缓冲；确认运行前不写入流程文件。
  bool prepareRun(QString *error, const QString &profile = {}, const QJsonObject &parameters = {});
  /// @brief 按有效方案和参数去重，在后台完成本轮目标编译与依赖摘要。
  bool prepareTargets(const QJsonArray &targets, const QJsonObject &parameters, QString *error,
                      std::shared_ptr<std::atomic_bool> cancelled);
  QByteArray preparedFingerprint() const;
  QJsonObject preparedStatistics() const { return m_preparationStats; }
  FlowCompilation preparedCompilation() const { return m_preparedCompilation; }
  /// @brief 切换运行投影时只清理状态列，不改变编辑文档与撤销历史。
  void clearRunStates();
  /// @brief 运行中保留步骤查看能力，关闭编辑、拖拽和勾选操作。
  void setReadOnly(bool value);
  void setApiContract(const QJsonArray &api) {
    m_api = api;
    preview();
  }
signals:
  void runRequested(bool debug);
  void createRequested();
  void message(const QString &text);
  void caseReloaded(const QString &directory);
  void recordedTargetRequested(const QString &image);

private:
  friend class VisualWorkspace;
  bool commitPreparedRun(QString *error);
  bool verifyPreparedRun(QString *error) const;
  QMap<QString, QByteArray> m_preparedDigests;
  QJsonObject m_preparedDocument;
  QString m_preparedPath;
  FlowCompilation m_preparedCompilation;
  QStringList m_preparedDependencies;
  std::shared_ptr<std::atomic_bool> m_preparedCancelled;
  QString m_debugSelection;
  bool resolveDebugSelection(QString *error);
  void rebuild(const QJsonObject &document, const QString &selection = {});
  void properties();
  void updateSelected(const std::function<void(QJsonObject &)> &change);
  void changed();
  void saveDraft();
  /// @brief 属性原始文本按步骤与字段保留，控件重建不改变最后有效文档。
  void capturePendingInputs();
  QJsonArray pendingInputProblems() const;
  bool saveCopy(const QString &path, const QJsonObject &flow, QString *error);
  void preview();
  void restoreHistory(int delta);
  void variablesDialog();
  void chooseDraft();
  void updateProblems(const QJsonArray &diagnostics = {});
  void watchCaseFiles();
  QFileSystemWatcher m_watcher;
  QMap<QString, QByteArray> m_watchedDigests, m_localWrites;
  bool m_followExecution = true;
  QString m_followStep;
  quint64 m_revision = 0;
  bool m_analysisRunning = false, m_analysisPending = false, m_externalChanged = false;
  void editSubflow();
  void returnToEntry();
  QJsonArray collect(QTreeWidgetItem *parent = nullptr) const;
  void populate(const QJsonArray &steps, QTreeWidgetItem *parent = nullptr);
  QTreeWidget *m_tree = nullptr, *m_problems = nullptr;
  QWidget *m_properties = nullptr;
  QFormLayout *m_form = nullptr;
  QPlainTextEdit *m_code = nullptr;
  QLabel *m_status = nullptr;
  QString m_directory, m_path, m_entryPath;
  FlowDraftStore m_drafts;
  FlowDocument m_documentModel;
  QTimer m_editTimer;
  QJsonArray m_runtimeMap;
  QByteArray m_diskDigest, m_manifestDigest, m_configDigest;
  bool m_contextValid = false;
  QJsonObject m_config, m_variables, m_pendingInputs, m_preparationStats;
  QString m_propertyStep;
  QJsonArray m_api;
  QString m_flowId = "visual", m_debugUntil;
  void indexSteps();
  QHash<QString, QTreeWidgetItem *> m_items;
  QHash<QString, QString> m_runtimeSources;
  bool m_indexDirty = true;
  bool m_loading = false, m_readOnly = false;
};
}  // namespace GameTest

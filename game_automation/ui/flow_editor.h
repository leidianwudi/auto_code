#pragma once
#include <QFileSystemWatcher>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>
#include <QWidget>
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
/// @brief 可视化步骤树是 flow.json 的编辑视图，生成代码只读且运行前重新编译。
class FlowEditor : public QWidget {
  Q_OBJECT
public:
  explicit FlowEditor(QWidget *parent = nullptr);
  ~FlowEditor() override;
  /// @brief 加载当前用例；外部变更不会静默覆盖未保存编辑。
  enum class OpenResult { VisualLoaded, SourceOnly, Cleared, Failed };
  OpenResult loadCase(const QString &directory);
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
  void refreshAssets();
  /// @brief 在内存中从主入口校验当前缓冲；确认运行前不写入流程文件。
  bool prepareRun(QString *error);
  QByteArray preparedFingerprint() const;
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
  void recordedTargetRequested(const QString &image);

private:
  friend class VisualWorkspace;
  bool commitPreparedRun(QString *error);
  bool verifyPreparedRun(QString *error) const;
  QMap<QString, QByteArray> m_preparedDigests;
  QJsonObject m_preparedDocument;
  QString m_preparedPath;
  FlowCompilation m_preparedCompilation;
  QString m_debugSelection;
  bool resolveDebugSelection(QString *error);
  void rebuild(const QJsonObject &document, const QString &selection = {});
  void properties();
  void updateSelected(const std::function<void(QJsonObject &)> &change);
  void changed();
  void saveDraft();
  void preview();
  void restoreHistory(int delta);
  void variablesDialog();
  void chooseDraft();
  void updateProblems(const QJsonArray &diagnostics = {});
  void watchCaseFiles();
  QFileSystemWatcher m_watcher;
  QMap<QString, QByteArray> m_watchedDigests;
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
  QByteArray m_diskDigest;
  QJsonObject m_config, m_variables;
  QJsonArray m_api;
  QString m_flowId = "visual", m_debugUntil;
  void indexSteps();
  QHash<QString, QTreeWidgetItem *> m_items;
  QHash<QString, QString> m_runtimeSources;
  bool m_indexDirty = true;
  bool m_loading = false, m_readOnly = false;
};
}  // namespace GameTest

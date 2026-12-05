#pragma once
#include <QJsonDocument>
#include <QJsonObject>
#include <QVector>

namespace GameTest {
/// @brief 编辑文档与有限撤销历史独立于控件；保存基线不受运行事件改变。
class FlowDocument {
public:
  /// @brief 新文档或磁盘重载建立独立的撤销与保存基线。
  void reset(const QJsonObject &document) {
    m_history = {document};
    m_index = 0;
    markSaved(document);
  }
  /// @brief 仅记录实际内容变化，避免程序刷新构造重复历史。
  bool update(const QJsonObject &document) {
    if (m_index >= 0 && encode(m_history[m_index]) == encode(document)) return false;
    m_history.resize(m_index + 1);
    m_history.append(document);
    ++m_index;
    if (m_history.size() > 100) {
      m_history.removeFirst();
      --m_index;
    }
    return true;
  }
  /// @brief 返回目标历史文档；越界时保持当前编辑内容。
  bool move(int delta, QJsonObject *document) {
    const int index = m_index + delta;
    if (index < 0 || index >= m_history.size()) return false;
    m_index = index;
    *document = m_history[index];
    return true;
  }
  /// @brief 成功落盘后更新基线，保留撤销能力。
  void markSaved(const QJsonObject &document) { m_saved = document; }
  bool modified(const QJsonObject &document) const { return encode(document) != encode(m_saved); }
  QJsonObject saved() const { return m_saved; }

private:
  static QByteArray encode(const QJsonObject &document) {
    return QJsonDocument(document).toJson(QJsonDocument::Compact);
  }
  QVector<QJsonObject> m_history;
  int m_index = -1;
  QJsonObject m_saved;
};
}  // namespace GameTest

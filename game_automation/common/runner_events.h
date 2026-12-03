/**
 * @file runner_events.h
 * @brief runner stdout JSONL 解码器（与 UI 解耦，可纯单测）
 *
 * 工作区原先在 consumeOutput/consumeProbe 里各自写"拼缓冲 → 找换行 → 解析 →
 * 判空"的重复逻辑。抽成纯解码器后：字节流进、对象事件出，非法/空行按协议忽略，
 * 缓冲上限由调用方决定。
 */

#pragma once

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace GameTest {

/// @brief runner stdout 的 JSONL 解码器（非线程安全，单线程使用）。
class RunnerEventDecoder {
public:
  /// @brief 追加原始字节；超过上限视为协议异常。
  /// @param bytes    新到达的字节
  /// @param maxBytes 缓冲上限（超过时清空缓冲并返回 false，调用方应取消运行）
  /// @return 是否仍在安全范围内
  bool append(const QByteArray &bytes, qsizetype maxBytes) {
    m_pending += bytes;
    if (m_pending.size() > maxBytes) {
      m_pending.clear();
      return false;
    }
    return true;
  }

  /// @brief 取出下一个完整行解析出的对象事件；没有完整行时返回 false。
  /// 空行、非 JSON 与空对象行被跳过（与既有消费逻辑一致）。
  bool next(QJsonObject *event) {
    if (!event) return false;
    while (true) {
      const qsizetype end = m_pending.indexOf('\n');
      if (end < 0) return false;
      const QByteArray line = m_pending.left(end);
      m_pending.remove(0, end + 1);
      if (line.trimmed().isEmpty()) continue;
      const auto document = QJsonDocument::fromJson(line);
      if (!document.isObject()) continue;
      const auto object = document.object();
      if (object.isEmpty()) continue;
      *event = object;
      return true;
    }
  }

  /// @brief 清空未消费缓冲（开始新一次运行/停止会话时调用）。
  void clear() { m_pending.clear(); }

  /// @brief 当前未消费字节数。
  qsizetype pendingBytes() const { return m_pending.size(); }

private:
  QByteArray m_pending;
};

}  // namespace GameTest

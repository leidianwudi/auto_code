#include "console_output.h"

#include <windows.h>

#include <QJsonDocument>
#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

#include "game_types.h"
#include "protocol_keys.h"

namespace GameTest {
namespace {
constexpr qsizetype kQueueLimit = 1024 * 1024;
struct PendingOutput {
  QByteArray bytes;
  bool optional = false;
};

/// @brief 状态由写线程共同持有，取消系统写入的极端竞态也不会造成悬垂访问。
struct OutputState {
  std::mutex mutex;
  std::condition_variable changed;
  std::deque<PendingOutput> queue;
  qsizetype queuedBytes = 0;
  qsizetype peakBytes = 0;
  qint64 dropped = 0;
  qint64 writeErrors = 0;
  bool closing = false;
  bool abandon = false;
  bool broken = false;
};

class ConsoleOutput {
public:
  ConsoleOutput() : m_state(std::make_shared<OutputState>()) {
    const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    m_thread = std::thread([state = m_state, output] {
      while (true) {
        PendingOutput item;
        {
          std::unique_lock lock(state->mutex);
          state->changed.wait(
              lock, [&] { return state->closing || state->abandon || !state->queue.empty(); });
          if (state->abandon || (state->closing && state->queue.empty())) return;
          item = std::move(state->queue.front());
          state->queue.pop_front();
          state->queuedBytes -= item.bytes.size();
        }
        qsizetype offset = 0;
        while (offset < item.bytes.size()) {
          {
            std::lock_guard lock(state->mutex);
            if (state->abandon) return;
          }
          DWORD written = 0;
          if (!WriteFile(output, item.bytes.constData() + offset, DWORD(item.bytes.size() - offset),
                         &written, nullptr) ||
              written == 0) {
            std::lock_guard lock(state->mutex);
            ++state->writeErrors;
            state->broken = true;
            state->dropped += qint64(state->queue.size()) + 1;
            state->queue.clear();
            state->queuedBytes = 0;
            return;
          }
          offset += written;
        }
      }
    });
  }

  ~ConsoleOutput() {
    {
      std::lock_guard lock(m_state->mutex);
      m_state->closing = true;
    }
    m_state->changed.notify_all();
    HANDLE thread = m_thread.native_handle();
    if (WaitForSingleObject(thread, 200) != WAIT_OBJECT_0) {
      {
        std::lock_guard lock(m_state->mutex);
        m_state->abandon = true;
        m_state->dropped += qint64(m_state->queue.size());
        m_state->queue.clear();
        m_state->queuedBytes = 0;
      }
      m_state->changed.notify_all();
      // 重复取消覆盖检查标志后、进入 WriteFile 前的竞态，等待总量有上限。
      for (int attempt = 0; attempt < 30; ++attempt) {
        CancelSynchronousIo(thread);
        if (WaitForSingleObject(thread, 10) == WAIT_OBJECT_0) break;
      }
    }
    if (WaitForSingleObject(thread, 0) == WAIT_OBJECT_0)
      m_thread.join();
    else
      m_thread.detach();  // shared state 保持存活，进程退出关闭剩余系统调用。
  }

  void enqueue(QJsonObject event) {
    const bool optional = event.value("type") == Protocol::kWorker;
    std::lock_guard lock(m_state->mutex);
    if (m_state->broken || m_state->abandon) {
      ++m_state->dropped;
      return;
    }
    if (event.value("type") == Protocol::kSummary) event["stdout"] = statisticsLocked();
    QByteArray bytes = QJsonDocument(event).toJson(QJsonDocument::Compact) + '\n';
    if (optional && m_state->queuedBytes + bytes.size() > kQueueLimit) {
      ++m_state->dropped;
      return;
    }
    // 保留终态入口，优先淘汰进度。极慢消费者下旧 attempt 通知也可淘汰，磁盘结果不丢弃。
    while (m_state->queuedBytes + bytes.size() > kQueueLimit && !m_state->queue.empty()) {
      auto found = std::find_if(m_state->queue.begin(), m_state->queue.end(),
                                [](const PendingOutput &item) { return item.optional; });
      if (found == m_state->queue.end()) found = m_state->queue.begin();
      m_state->queuedBytes -= found->bytes.size();
      m_state->queue.erase(found);
      ++m_state->dropped;
      if (event.value("type") == Protocol::kSummary) {
        event["stdout"] = statisticsLocked();
        bytes = QJsonDocument(event).toJson(QJsonDocument::Compact) + '\n';
      }
    }
    m_state->queuedBytes += bytes.size();
    m_state->peakBytes = std::max(m_state->peakBytes, m_state->queuedBytes);
    m_state->queue.push_back({std::move(bytes), optional});
    m_state->changed.notify_one();
  }

  QJsonObject statistics() const {
    std::lock_guard lock(m_state->mutex);
    return statisticsLocked();
  }

private:
  QJsonObject statisticsLocked() const {
    return {{"mode", "boundedAsync"},
            {"queueLimitBytes", kQueueLimit},
            {"peakQueuedBytes", m_state->peakBytes},
            {"droppedEvents", m_state->dropped},
            {"writeErrors", m_state->writeErrors},
            {"scope", "snapshotBeforeShutdownDrain"}};
  }
  std::shared_ptr<OutputState> m_state;
  std::thread m_thread;
};
std::unique_ptr<ConsoleOutput> g_output;
}  // namespace

void startConsoleOutput() {
  if (!g_output) g_output = std::make_unique<ConsoleOutput>();
}
void finishConsoleOutput() { g_output.reset(); }
QJsonObject consoleOutputStatistics() {
  return g_output ? g_output->statistics() : QJsonObject{{"mode", "synchronous"}};
}
void publishConsoleEvent(const QJsonObject &event) {
  const auto bytes = QJsonDocument(event).toJson(QJsonDocument::Compact) + '\n';
  if (bytes.size() > 64 * 1024 + 1) throw Error(ExitInternal, "protocol", "Event exceeds 64 KiB");
  if (g_output) {
    g_output->enqueue(event);
    return;
  }
  if (std::fwrite(bytes.constData(), 1, bytes.size(), stdout) != size_t(bytes.size()) ||
      std::fflush(stdout) != 0)
    throw Error(ExitInternal, "protocol", "Cannot write protocol event");
}
}  // namespace GameTest

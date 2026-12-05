#pragma once
#include <QtGlobal>
#include <atomic>
#include <memory>

namespace GameTest {
/// @brief 准备任务的不可变身份；取消只影响该代任务，不借用工作区可变成员。
struct PreparationTicket {
  quint64 generation = 0;
  std::shared_ptr<std::atomic_bool> cancelled;
};

/// @brief 集中撤销旧准备资格，所有等待返回和设备交接必须核对同一张票据。
class PreparationSession {
public:
  /// @brief 开始新准备前撤销旧令牌，让旧线程即使稍后返回也失去发布资格。
  PreparationTicket begin() {
    cancel();
    m_ticket = {++m_generation, std::make_shared<std::atomic_bool>(false)};
    return m_ticket;
  }
  PreparationTicket ticket() const { return m_ticket; }
  /// @brief 等待、确认或交接返回后复核资格，不能仅依据界面仍在准备中。
  bool current(const PreparationTicket &ticket) const {
    return ticket.generation == m_ticket.generation && ticket.cancelled &&
           ticket.cancelled == m_ticket.cancelled && !ticket.cancelled->load();
  }
  /// @brief 幂等撤销当前准备；令牌继续由后台任务持有直到其自行收尾。
  void cancel() {
    if (m_ticket.cancelled) m_ticket.cancelled->store(true);
  }

private:
  quint64 m_generation = 0;
  PreparationTicket m_ticket;
};
}  // namespace GameTest

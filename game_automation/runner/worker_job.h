#pragma once
#include <windows.h>

#include "game_types.h"

namespace GameTest {
/// @brief 看护框架子进程及派生工具；关闭 Job 兜底终止无法响应取消的调用。
class WorkerJob {
public:
  WorkerJob() {
    m_job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!m_job || !SetInformationJobObject(m_job, JobObjectExtendedLimitInformation, &limits,
                                           sizeof(limits))) {
      if (m_job) CloseHandle(m_job);
      m_job = nullptr;
      throw Error(ExitInternal, "capability", "Cannot create worker Job Object");
    }
  }
  ~WorkerJob() {
    if (m_job) CloseHandle(m_job);
  }
  WorkerJob(const WorkerJob &) = delete;
  void attach(qint64 pid) {
    HANDLE process = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, DWORD(pid));
    const bool assigned = process && AssignProcessToJobObject(m_job, process);
    if (process) CloseHandle(process);
    if (!assigned) throw Error(ExitInternal, "capability", "Cannot assign worker to Job Object");
  }

private:
  HANDLE m_job = nullptr;
};
}  // namespace GameTest

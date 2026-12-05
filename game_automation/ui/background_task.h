#pragma once
#include <QEventLoop>
#include <QFutureWatcher>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>
#include <atomic>
#include <memory>
#include <optional>
#include <type_traits>

namespace GameTest {
/// @brief 后台任务只捕获值；等待期间处理 UI 事件，取消后不等待旧结果回填。
template <typename Work>
auto backgroundTask(Work work, std::shared_ptr<std::atomic_bool> cancelled)
    -> std::optional<std::invoke_result_t<Work>> {
  using Result = std::invoke_result_t<Work>;
  QFutureWatcher<Result> watcher;
  QEventLoop loop;
  QTimer poll;
  poll.setInterval(50);
  QObject::connect(&watcher, &QFutureWatcher<Result>::finished, &loop, &QEventLoop::quit);
  QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
    if (cancelled && cancelled->load()) loop.quit();
  });
  watcher.setFuture(QtConcurrent::run(std::move(work)));
  poll.start();
  if (!watcher.isFinished() && !(cancelled && cancelled->load())) loop.exec();
  if (!watcher.isFinished() || (cancelled && cancelled->load())) return std::nullopt;
  return watcher.result();
}
}  // namespace GameTest

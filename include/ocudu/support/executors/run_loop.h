// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "ocudu/support/executors/task_executor.h"
#include <condition_variable>
#include <deque>
#include <mutex>

namespace ocudu {

/// \brief Executor whose tasks are run by the thread that creates it, while it waits for a condition.
///
/// Every dispatched task is enqueued, including the ones dispatched from the thread that runs the loop. The queue is
/// unbounded, so dispatching a task never fails.
class run_loop : public task_executor
{
public:
  // See the task_executor interface for documentation.
  [[nodiscard]] bool execute(unique_task task) override
  {
    push(std::move(task));
    return true;
  }

  // See the task_executor interface for documentation.
  [[nodiscard]] bool defer(unique_task task) override
  {
    push(std::move(task));
    return true;
  }

  /// Runs the dispatched tasks, blocking while there are none, until the given predicate returns true.
  template <typename Predicate>
  void run_until(const Predicate& pred)
  {
    while (not pred()) {
      unique_task task;
      {
        std::unique_lock<std::mutex> lock(mutex);
        cvar.wait(lock, [this]() { return not tasks.empty(); });
        task = std::move(tasks.front());
        tasks.pop_front();
      }
      task();
    }
  }

  /// \brief Runs the dispatched tasks until the given predicate returns true, calling an idle handler whenever there
  /// are none.
  ///
  /// The loop does not block while there are no tasks, so the idle handler should block or sleep for a while.
  template <typename Predicate, typename IdleHandler>
  void run_until(const Predicate& pred, IdleHandler&& on_idle)
  {
    while (not pred()) {
      if (not try_run_next()) {
        on_idle();
      }
    }
  }

private:
  void push(unique_task task)
  {
    // The notification is sent with the lock held, as the loop may be destroyed as soon as the task it was waiting
    // for runs.
    std::lock_guard<std::mutex> lock(mutex);
    tasks.push_back(std::move(task));
    cvar.notify_one();
  }

  bool try_run_next()
  {
    unique_task task;
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (tasks.empty()) {
        return false;
      }
      task = std::move(tasks.front());
      tasks.pop_front();
    }
    task();
    return true;
  }

  /// Protects the queue of dispatched tasks.
  std::mutex mutex;
  /// Signals the dispatch of a task.
  std::condition_variable cvar;
  /// Queue of dispatched tasks.
  std::deque<unique_task> tasks;
};

} // namespace ocudu

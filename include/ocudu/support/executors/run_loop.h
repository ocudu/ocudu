// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "ocudu/support/executors/manual_task_worker.h"

namespace ocudu {

/// \brief Executor whose tasks are run by the thread that creates it, while it waits for a condition.
///
/// Every dispatched task is enqueued, including the ones dispatched from the thread that runs the loop. The queue grows
/// on demand, so dispatching a task never fails.
class run_loop : public task_executor
{
public:
  run_loop() : worker(true) {}

  // See the task_executor interface for documentation.
  [[nodiscard]] bool execute(unique_task task) override { return worker.execute(std::move(task)); }

  // See the task_executor interface for documentation.
  [[nodiscard]] bool defer(unique_task task) override { return worker.defer(std::move(task)); }

  /// Runs the dispatched tasks, blocking while there are none, until the given predicate returns true.
  template <typename Predicate>
  void run_until(const Predicate& pred)
  {
    while (not pred()) {
      worker.run_next_blocking();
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
      if (not worker.try_run_next()) {
        on_idle();
      }
    }
  }

private:
  /// Queue of dispatched tasks.
  unbounded_manual_task_worker worker;
};

} // namespace ocudu

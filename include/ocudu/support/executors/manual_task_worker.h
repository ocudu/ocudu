// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "ocudu/adt/blocking_queue.h"
#include "ocudu/support/executors/task_executor.h"
#include <atomic>

namespace ocudu {

namespace detail {

/// \brief Task worker that implements the executor interface and requires manual calls to run pending deferred tasks.
/// \tparam Queue Blocking queue of the pending tasks.
template <typename Queue>
class base_manual_task_worker : public task_executor
{
public:
  template <typename... QueueArgs>
  base_manual_task_worker(bool blocking_mode_, bool explicit_mode_, QueueArgs&&... queue_args) :
    t_id(std::this_thread::get_id()),
    pending_tasks(std::forward<QueueArgs>(queue_args)...),
    blocking_mode(blocking_mode_),
    explicit_mode(explicit_mode_)
  {
  }

  std::thread::id get_thread_id() const { return t_id; }

  [[nodiscard]] bool execute(unique_task task) override
  {
    if (std::this_thread::get_id() == t_id and not explicit_mode) {
      task();
      return true;
    }
    return defer(std::move(task));
  }

  [[nodiscard]] bool defer(unique_task task) override
  {
    // Blocking the owning thread on a full queue would deadlock, as it is the only one draining it.
    if (blocking_mode and std::this_thread::get_id() != t_id) {
      return pending_tasks.push_blocking(std::move(task)).has_value();
    }
    return pending_tasks.try_push(std::move(task)).has_value();
  }

  size_t max_pending_tasks() const { return pending_tasks.max_size(); }

  bool has_pending_tasks() const { return not pending_tasks.empty(); }

  bool is_stopped() const { return pending_tasks.is_stopped(); }

  void stop()
  {
    if (not is_stopped()) {
      pending_tasks.stop();
    }
  }

  void request_stop()
  {
    // Stopping right away would drop the tasks a full queue already accepted, so stop once they ran.
    if (not defer([this]() { stop(); })) {
      stop_requested.store(true, std::memory_order_relaxed);
    }
  }

  /// Run all pending tasks until queue is emptied.
  bool run_pending_tasks()
  {
    assert_thread_id();
    bool ret = false, success = false;
    do {
      unique_task t;
      success = pending_tasks.try_pop(t);
      if (success) {
        t();
        ret = true;
      }
    } while (success);
    stop_if_drained();
    return ret;
  }

  /// Run next pending task if it is enqueued.
  bool try_run_next()
  {
    assert_thread_id();
    unique_task t;
    bool        success = pending_tasks.try_pop(t);
    if (not success) {
      stop_if_drained();
      return false;
    }
    t();
    return true;
  }

  /// Run next pending task once it is enqueued.
  bool run_next_blocking()
  {
    assert_thread_id();
    if (stop_if_drained()) {
      return false;
    }
    bool        success = false;
    unique_task t       = pending_tasks.pop_blocking(&success);
    if (not success) {
      return false;
    }
    t();
    return true;
  }

private:
  bool stop_if_drained()
  {
    if (stop_requested.load(std::memory_order_relaxed) and pending_tasks.empty()) {
      stop();
      return true;
    }
    return false;
  }

  bool has_thread_id() const { return t_id != std::thread::id{}; }

  void assert_thread_id()
  {
    ocudu_assert(t_id == std::this_thread::get_id(), "run() caller thread should not change.");
  }

  std::thread::id t_id;
  Queue           pending_tasks;
  bool            blocking_mode;
  bool            explicit_mode;
  /// Set when a stop was requested but its task could not be queued.
  std::atomic<bool> stop_requested{false};
};

} // namespace detail

/// \brief Task worker that implements the executor interface and requires manual calls to run pending deferred tasks.
/// Useful for unit testing.
class manual_task_worker : public detail::base_manual_task_worker<blocking_queue<unique_task>>
{
public:
  manual_task_worker(size_t q_size, bool blocking_mode_ = true, bool explicit_mode_ = false) :
    base_manual_task_worker(blocking_mode_, explicit_mode_, q_size)
  {
  }
};

/// \brief Manual task worker whose queue of pending tasks grows on demand, so dispatching a task never fails while the
/// worker is not stopped.
class unbounded_manual_task_worker : public detail::base_manual_task_worker<unbounded_blocking_queue<unique_task>>
{
public:
  explicit unbounded_manual_task_worker(bool explicit_mode_ = false) : base_manual_task_worker(true, explicit_mode_) {}
};

} // namespace ocudu

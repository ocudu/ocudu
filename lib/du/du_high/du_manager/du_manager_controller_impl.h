// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "procedures/du_proc_context_view.h"
#include "ocudu/du/du_high/du_manager/du_manager.h"
#include "ocudu/support/async/eager_async_task.h"
#include "ocudu/support/timers.h"
#include <chrono>

namespace ocudu {

class fifo_async_task_scheduler;

namespace ocudu_ntn {
class ntn_configuration_manager;
}

namespace odu {

class du_manager_controller_impl final : public du_manager_controller
{
public:
  du_manager_controller_impl(const du_proc_context_view&           proc_ctxt_,
                             fifo_async_task_scheduler&            main_task_sched_,
                             ocudu_ntn::ntn_configuration_manager* ntn_mng_);
  ~du_manager_controller_impl() override;

  async_task<void> start(task_executor& continuation_exec) override;

  async_task<void> stop(task_executor& continuation_exec) override;

private:
  /// Connects to the CU-CP and sets up the F1 interface.
  async_task<void> launch_du_setup(unsigned max_setup_attempts);

  /// Tears down the activity of the DU, if it is running.
  async_task<void> launch_du_stop();

  /// Main control loop of tasks in the DU-high.
  fifo_async_task_scheduler&  main_task_sched;
  const du_proc_context_view& proc_ctxt;
  /// NTN configuration manager of this DU, or nullptr when no NTN cell is configured. Owned by the DU manager and
  /// declared before this controller, so it stays alive for as long as this controller can stop it.
  ocudu_ntn::ntn_configuration_manager* ntn_mng;

  /// Whether a start was accepted and not yet followed by a stop. Only accessed from the DU manager execution context.
  bool started = false;
  /// Wait between attempts to schedule the DU stop on a full main loop.
  static constexpr std::chrono::milliseconds stop_retry_period{100};
  /// Timer for the wait between DU stop scheduling attempts.
  unique_timer stop_retry_timer;
  /// Main loop task, once the stop took it from the main loop.
  eager_async_task<void> stopped_main_loop;
};

} // namespace odu
} // namespace ocudu

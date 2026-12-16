// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "du_manager_controller_impl.h"
#include "du_manager_context.h"
#include "procedures/du_setup_procedure.h"
#include "procedures/du_stop_procedure.h"
#include "ocudu/adt/format.h"
#include "ocudu/ntn/ntn_configuration_manager.h"
#include "ocudu/support/async/async_timer.h"
#include "ocudu/support/async/execute_on_blocking.h"
#include "ocudu/support/async/fifo_async_task_scheduler.h"
#include "ocudu/support/executors/task_executor.h"
#include "ocudu/support/ocudu_assert.h"

using namespace ocudu;
using namespace odu;

du_manager_controller_impl::du_manager_controller_impl(const du_proc_context_view&           proc_ctxt_,
                                                       fifo_async_task_scheduler&            task_sched_,
                                                       ocudu_ntn::ntn_configuration_manager* ntn_mng_) :
  main_task_sched(task_sched_),
  proc_ctxt(proc_ctxt_),
  ntn_mng(ntn_mng_),
  stop_retry_timer(proc_ctxt.params.services.timers.create_unique_timer(proc_ctxt.params.services.du_mng_exec))
{
}

du_manager_controller_impl::~du_manager_controller_impl()
{
  ocudu_assert(not started, "DU manager destroyed while running. Stop it first.");
}

async_task<void> du_manager_controller_impl::start(task_executor& continuation_exec)
{
  return launch_async([this, &continuation_exec](coro_context<async_task<void>>& ctx) {
    CORO_BEGIN(ctx);

    CORO_AWAIT(defer_on_blocking(proc_ctxt.params.services.du_mng_exec, proc_ctxt.params.services.timers));

    if (std::exchange(started, true)) {
      proc_ctxt.logger.warning("Discarding DU start request. Cause: DU Manager already started.");
      CORO_AWAIT(defer_on_blocking(continuation_exec, proc_ctxt.params.services.timers));
      CORO_EARLY_RETURN();
    }

    // Configure the cells before the F1 interface is set up, so that the layers below are ready to run by the time the
    // start completes. They are only activated once the CU-CP accepted the F1 Setup.
    configure_du_cells(proc_ctxt);

    // Report the DU metrics also while the DU is not connected to the CU-CP.
    proc_ctxt.metrics.start();

    if (proc_ctxt.params.f1ap.retry_tnl_connection) {
      // When the F1-C TNL connection is retried indefinitely, the wait for the setup is unbounded, and awaiting it
      // would leave the application unable to process a shutdown request for as long as the CU-CP is unreachable. The
      // setup then runs in the background instead.
      main_task_sched.schedule(launch_du_setup(du_start_request::unlimited_retries));
    } else {
      // A single attempt is made, which either completes the setup or closes the application.
      CORO_AWAIT(when_coroutine_completed_on_task_sched(main_task_sched, launch_du_setup(1)));
    }

    CORO_AWAIT(defer_on_blocking(continuation_exec, proc_ctxt.params.services.timers));
    CORO_RETURN();
  });
}

async_task<void> du_manager_controller_impl::stop(task_executor& continuation_exec)
{
  return launch_async([this, &continuation_exec, stop_scheduled = expected<default_success_t>{}](
                          coro_context<async_task<void>>& ctx) mutable {
    CORO_BEGIN(ctx);

    CORO_AWAIT(defer_on_blocking(proc_ctxt.params.services.du_mng_exec, proc_ctxt.params.services.timers));

    if (not std::exchange(started, false)) {
      CORO_AWAIT(defer_on_blocking(continuation_exec, proc_ctxt.params.services.timers));
      CORO_EARLY_RETURN();
    }

    // Notify other procedures that the DU needs to stop.
    // Note: If the DU is in the process of being setup, this cancels the procedure.
    proc_ctxt.ctxt.stop_command_received = true;

    // The stop is queued behind a setup procedure that may still be retrying the F1-C connection, so it only runs once
    // that procedure returned.
    // The main loop queue is bounded, so the stop is retried until there is room for it.
    CORO_AWAIT_VALUE(stop_scheduled, when_coroutine_completed_on_task_sched(main_task_sched, launch_du_stop()));
    if (not stop_scheduled.has_value()) {
      proc_ctxt.logger.warning("Unable to schedule DU stop. Cause: DU manager task queue is full. Retrying...");
    }
    while (not stop_scheduled.has_value()) {
      CORO_AWAIT(async_wait_for(stop_retry_timer, stop_retry_period));
      CORO_AWAIT_VALUE(stop_scheduled, when_coroutine_completed_on_task_sched(main_task_sched, launch_du_stop()));
    }

    // The main loop is destroyed from a separate task, as this coroutine is resumed from within the main loop.
    CORO_AWAIT(defer_on_blocking(proc_ctxt.params.services.du_mng_exec, proc_ctxt.params.services.timers));
    {
      auto main_loop = main_task_sched.request_stop();
    }

    proc_ctxt.metrics.stop();

    proc_ctxt.ctxt.stop_command_received = false;

    CORO_AWAIT(defer_on_blocking(continuation_exec, proc_ctxt.params.services.timers));
    CORO_RETURN();
  });
}

async_task<void> du_manager_controller_impl::launch_du_setup(unsigned max_setup_attempts)
{
  return launch_async([this, max_setup_attempts](coro_context<async_task<void>>& ctx) {
    CORO_BEGIN(ctx);

    // Connect to CU-CP and send F1 Setup Request and await for F1 setup response.
    // Note: If the retries are enabled, the setup is repeated indefinitely, so that the DU does not require the CU-CP
    // to be reachable on startup. Otherwise, a single attempt is made and the application is closed if it fails.
    // Note: A setup that completes after a stop request has already activated the cells and set up the F1 interface,
    // so the DU is marked as running for the stop to tear them down.
    CORO_AWAIT_VALUE(proc_ctxt.ctxt.running,
                     launch_async<du_setup_procedure>(proc_ctxt, du_start_request{max_setup_attempts}));

    // The NTN updates are applied to the running DU.
    if (proc_ctxt.ctxt.running and ntn_mng != nullptr) {
      CORO_AWAIT(ntn_mng->start(proc_ctxt.params.services.du_mng_exec));
    }

    CORO_RETURN();
  });
}

async_task<void> du_manager_controller_impl::launch_du_stop()
{
  return launch_async([this](coro_context<async_task<void>>& ctx) {
    CORO_BEGIN(ctx);

    // The NTN manager holds references to the layers that the stop tears down.
    if (ntn_mng != nullptr) {
      CORO_AWAIT(ntn_mng->stop(proc_ctxt.params.services.du_mng_exec));
    }

    if (proc_ctxt.ctxt.running) {
      // Tear down activity in remaining layers. There is nothing to tear down if the setup was cancelled while it
      // was still connecting to the CU-CP: no cell was activated, no UE exists and no F1 interface was set up.
      CORO_AWAIT(launch_async<du_stop_procedure>(proc_ctxt.ue_mng, proc_ctxt.cell_mng, proc_ctxt.params.f1ap.conn_mng));
    }

    // Cleared from within the main loop, so that the tasks queued behind the stop see a stopped DU.
    proc_ctxt.ctxt.running = false;

    CORO_RETURN();
  });
}

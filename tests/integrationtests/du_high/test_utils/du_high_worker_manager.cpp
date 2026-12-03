// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "du_high_worker_manager.h"
#include "ocudu/support/executors/strand_executor.h"
#include <thread>

using namespace ocudu;

static constexpr unsigned nof_ue_strands   = 2;
static constexpr unsigned nof_cell_strands = 2;

du_high_worker_manager::du_high_worker_manager()
{
  using exec_config = odu::du_high_executor_config;

  exec_config cfg;
  cfg.cell_executors = exec_config::strand_based_worker_pool{
      nof_cell_strands, task_worker_queue_size, std::vector<task_executor*>{&high_prio_exec}};
  cfg.ue_executors       = {exec_config::ue_executor_config::map_policy::per_cell,
                            nof_ue_strands,
                            task_worker_queue_size,
                            task_worker_queue_size,
                            &low_prio_exec,
                            &low_prio_exec,
                            &low_prio_exec};
  cfg.ctrl_executors     = {task_worker_queue_size, &high_prio_exec};
  cfg.is_rt_mode_enabled = true;
  cfg.trace_exec_tasks   = false;

  exec_mapper = odu::create_du_high_executor_mapper(cfg);

  time_exec = std::make_unique<task_strand<priority_task_worker_pool_executor, concurrent_queue_policy::lockfree_mpmc>>(
      high_prio_exec, 128);
}

du_high_worker_manager::~du_high_worker_manager()
{
  stop();
}

void du_high_worker_manager::stop()
{
  worker_pool.stop();
}

void du_high_worker_manager::flush_pending_dl_pdus()
{
  std::vector<scoped_sync_token> tokens;
  tokens.reserve(nof_ue_strands);
  for (unsigned i = 0; i != nof_ue_strands; ++i) {
    tokens.push_back(ev.get_token());
  }
  for (unsigned i = 0; i != nof_ue_strands; ++i) {
    bool ret = exec_mapper->ue_mapper().f1u_dl_pdu_executor(to_du_ue_index(i)).defer([t = std::move(tokens[i])]() {});
    report_fatal_error_if_not(ret, "unable to dispatch task");
  }
  ev.wait();
  test_worker.run_pending_tasks();
}

void du_high_worker_manager::flush_pending_msg3_pdus()
{
  task_executor& exec = exec_mapper->ue_mapper().mac_ul_pdu_executor(INVALID_DU_UE_INDEX);
  // The queue is drained by pool workers, so a full queue eventually frees up.
  while (not exec.defer([t = ev.get_token()]() {})) {
    std::this_thread::yield();
  }
  ev.wait();
}

void du_high_worker_manager::flush_pending_control_tasks()
{
  bool ret = exec_mapper->du_control_executor().defer([t = ev.get_token()]() {
    // do nothing, just signal
  });
  report_fatal_error_if_not(ret, "unable to dispatch task");
  ev.wait();
  test_worker.run_pending_tasks();
}

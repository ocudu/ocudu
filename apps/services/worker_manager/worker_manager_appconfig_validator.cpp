// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "worker_manager_appconfig_validator.h"
#include "worker_manager_appconfig.h"

using namespace ocudu;

bool ocudu::validate_expert_execution_appconfig(const expert_execution_appconfig& config)
{
  if (config.threads.main_pool.nof_threads.has_value() &&
      (*config.threads.main_pool.nof_threads < main_thread_pool_appconfig::min_nof_threads)) {
    fmt::print("Invalid expert execution config: the main pool number of threads (i.e., {}) must be at least {}\n",
               *config.threads.main_pool.nof_threads,
               main_thread_pool_appconfig::min_nof_threads);
    return false;
  }

  // Ensure the number of non-real time threads does not exceed the number of CPU cores.
  auto&    cpu_desc  = cpu_architecture_info::get();
  uint32_t nof_cores = cpu_desc.get_host_nof_available_cpus();
  if (config.threads.main_pool.nof_threads.has_value() && (*config.threads.main_pool.nof_threads > nof_cores)) {
    fmt::print("Invalid expert execution config: the main pool number of threads (i.e., {}) must not exceed the number "
               "of available CPU cores (i.e., {})\n",
               *config.threads.main_pool.nof_threads,
               nof_cores);
    return false;
  }

  // Ensure the main pool affinity mask, if set, has at least a CPU for each main pool thread.
  const os_sched_affinity_bitmask& main_pool_mask = config.affinities.main_pool_cpu_cfg.mask;
  if (config.threads.main_pool.nof_threads.has_value() && main_pool_mask.any() &&
      (*config.threads.main_pool.nof_threads > main_pool_mask.count())) {
    fmt::print("Invalid expert execution config: the main pool number of threads (i.e., {}) must not exceed the {} "
               "CPUs in the main pool affinity mask (i.e., {})\n",
               *config.threads.main_pool.nof_threads,
               main_pool_mask.count(),
               span<const size_t>(main_pool_mask.get_cpu_ids()));
    return false;
  }

  // Ensure the round-robin pinning policy has a main pool affinity mask to distribute the threads over.
  if ((config.affinities.main_pool_cpu_cfg.pinning_policy == sched_affinity_mask_policy::round_robin) &&
      main_pool_mask.none()) {
    fmt::print("Invalid expert execution config: the main pool pinning policy (i.e., {}) requires a main pool "
               "affinity mask\n",
               to_string(config.affinities.main_pool_cpu_cfg.pinning_policy));
    return false;
  }

  return true;
}

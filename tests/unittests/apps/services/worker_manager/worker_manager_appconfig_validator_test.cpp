// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "apps/services/worker_manager/worker_manager_appconfig.h"
#include "apps/services/worker_manager/worker_manager_appconfig_validator.h"
#include <gtest/gtest.h>

using namespace ocudu;

namespace {

/// Number of CPUs the tests need, so that only the main pool affinity mask rule can reject the configuration.
constexpr unsigned nof_required_cpus = 3;

class worker_manager_appconfig_validator_test : public ::testing::Test
{
protected:
  void SetUp() override
  {
    if (cpu_architecture_info::get().get_host_nof_available_cpus() < nof_required_cpus) {
      GTEST_SKIP() << "The tests need at least " << nof_required_cpus << " available CPUs.";
    }
  }

  /// Returns an expert execution configuration with a main pool affinity mask of CPUs 0 and 1.
  static expert_execution_appconfig make_config_with_two_cpu_mask()
  {
    expert_execution_appconfig config;
    config.affinities.main_pool_cpu_cfg.mask.set(0);
    config.affinities.main_pool_cpu_cfg.mask.set(1);
    return config;
  }
};

} // namespace

TEST_F(worker_manager_appconfig_validator_test, as_many_threads_as_main_pool_cpus_is_valid)
{
  expert_execution_appconfig config    = make_config_with_two_cpu_mask();
  config.threads.main_pool.nof_threads = 2;
  ASSERT_TRUE(validate_expert_execution_appconfig(config));
}

TEST_F(worker_manager_appconfig_validator_test, fewer_threads_than_main_pool_cpus_is_valid)
{
  expert_execution_appconfig config = make_config_with_two_cpu_mask();
  config.affinities.main_pool_cpu_cfg.mask.set(2);
  config.threads.main_pool.nof_threads = 2;
  ASSERT_TRUE(validate_expert_execution_appconfig(config));
}

TEST_F(worker_manager_appconfig_validator_test, single_main_pool_thread_is_invalid)
{
  expert_execution_appconfig config;
  config.threads.main_pool.nof_threads = 1;
  ASSERT_FALSE(validate_expert_execution_appconfig(config));
}

TEST_F(worker_manager_appconfig_validator_test, more_threads_than_main_pool_cpus_is_invalid)
{
  expert_execution_appconfig config    = make_config_with_two_cpu_mask();
  config.threads.main_pool.nof_threads = 3;
  ASSERT_FALSE(validate_expert_execution_appconfig(config));
}

TEST_F(worker_manager_appconfig_validator_test, main_pool_cpus_without_nof_threads_is_valid)
{
  ASSERT_TRUE(validate_expert_execution_appconfig(make_config_with_two_cpu_mask()));
}

TEST_F(worker_manager_appconfig_validator_test, nof_threads_without_main_pool_cpus_is_valid)
{
  expert_execution_appconfig config;
  config.threads.main_pool.nof_threads = nof_required_cpus;
  ASSERT_TRUE(validate_expert_execution_appconfig(config));
}

TEST_F(worker_manager_appconfig_validator_test, round_robin_pinning_without_main_pool_cpus_is_invalid)
{
  expert_execution_appconfig config;
  config.affinities.main_pool_cpu_cfg.pinning_policy = sched_affinity_mask_policy::round_robin;
  ASSERT_FALSE(validate_expert_execution_appconfig(config));
}

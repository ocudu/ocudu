// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "tests/integrationtests/du_high/test_utils/du_high_env_simulator.h"
#include "tests/test_doubles/f1ap/f1ap_test_message_validators.h"
#include "tests/test_doubles/f1ap/f1ap_test_messages.h"
#include "tests/test_doubles/scheduler/cell_config_builder_profiles.h"
#include "tests/unittests/f1ap/du/f1ap_du_test_helpers.h"
#include "ocudu/support/async/async_then.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace odu;

static du_high_env_sim_params create_few_ues_config()
{
  // Reduce number of PUCCH resources, so we do not have to create so many UEs to reach the saturation point.
  du_high_env_sim_params params;
  params.builder_params = cell_config_builder_profiles::create(duplex_mode::TDD);
  params.builder_params.value().tdd_ul_dl_cfg_common =
      tdd_ul_dl_config_common{subcarrier_spacing::kHz30, {10, 8, 5, 1, 4}};
  params.pucch_cfg.emplace();
  params.pucch_cfg->res_set_size          = 8;
  params.pucch_cfg->nof_cell_sr_resources = 1;
  return params;
}

static du_high_env_sim_params create_many_ues_config()
{
  du_high_env_sim_params params;
  params.builder_params = cell_config_builder_profiles::create(duplex_mode::TDD);
  params.pucch_cfg.emplace();
  params.pucch_cfg->res_set_size             = 8;
  params.pucch_cfg->nof_cell_res_set_configs = 2;
  params.pucch_cfg->nof_cell_sr_resources    = 80;
  params.pucch_cfg->nof_cell_csi_resources   = 80;
  params.sched_ue_expert_cfg.emplace();
  params.sched_ue_expert_cfg->max_pucchs_per_slot = 64;
  auto& f1_params                                 = params.pucch_cfg->f0_or_f1_params.emplace<pucch_f1_params>();
  f1_params.nof_cyc_shifts                        = pucch_nof_cyclic_shifts::twelve;
  f1_params.occ_supported                         = true;
  return params;
}

struct test_params {
  unsigned slots_between_ue_creations = 0;
  unsigned expected_max_ues           = 1;
};

void PrintTo(const test_params& value, ::std::ostream* os)
{
  *os << fmt::format(
      "period_per_ue_creation={}slots, #ues={}", value.slots_between_ue_creations, value.expected_max_ues);
}

class du_high_many_ues_tester : public du_high_env_simulator, public testing::TestWithParam<test_params>
{
protected:
  du_high_many_ues_tester() : du_high_env_simulator(create_many_ues_config())
  {
    // Reset the last sent F1AP PDU (e.g. F1 setup).
    cu_notifier.f1ap_ul_msgs.clear();
  }

  uint16_t next_rnti = 0x4601;
};

TEST_P(du_high_many_ues_tester, when_many_ues_are_created_concurrently_then_ues_complete_conres_and_rrc_setup)
{
  const unsigned max_ues                    = GetParam().expected_max_ues;
  const unsigned slot_diff_per_ue_creations = GetParam().slots_between_ue_creations;
  unsigned       ue_count                   = 0;

  // Launch async tasks for UE creation and RRC setup.
  for (; ue_count != max_ues; ++ue_count) {
    rnti_t rnti             = to_rnti(next_rnti++);
    auto   ue_creation_task = launch_ue_creation_task(rnti, to_du_cell_index(0), true);
    auto   rrc_setup_task   = launch_rrc_setup_task(rnti, true);
    this->schedule_task(async_then(std::move(ue_creation_task), std::move(rrc_setup_task)));
    for (unsigned count = 0; count != slot_diff_per_ue_creations; ++count) {
      this->run_slot();
    }
  }

  // Await completion of all tasks.
  this->run_until_all_pending_tasks_completion();
}

INSTANTIATE_TEST_SUITE_P(du_high_many_ues_test,
                         du_high_many_ues_tester,
                         testing::Values(test_params{0, 60}, test_params{5, 590}));

static du_high_env_sim_params create_ra_under_load_config()
{
  du_high_env_sim_params params = create_many_ues_config();
  // FDD offers a PRACH occasion every 10ms and makes every slot a candidate for the RAR PDCCH.
  params.builder_params = cell_config_builder_profiles::create(duplex_mode::FDD);
  return params;
}

class du_high_ra_under_load_tester : public du_high_env_simulator, public testing::Test
{
protected:
  du_high_ra_under_load_tester() : du_high_env_simulator(create_ra_under_load_config())
  {
    // Reset the last sent F1AP PDU (e.g. F1 setup).
    cu_notifier.f1ap_ul_msgs.clear();
  }

  // The MAC allocates the TC-RNTIs of the detected preambles from 0x4601 onwards, so the UEs created over CCCH take
  // their RNTIs from a disjoint range.
  uint16_t next_rnti = 0x8001;
};

/// \brief Checks that the RA scheduler sends the RARs within the RA window when the cell is full of fallback UEs.
///
/// The RAR and the fallback PDCCHs share the common SearchSpace. The fallback scheduler books it up to
/// \c ue_fallback_scheduler::max_dl_slots_ahead_sched slots ahead, which can leave no slot for the RAR.
TEST_F(du_high_ra_under_load_tester, when_many_ues_are_created_in_bursts_then_rars_are_sent_within_the_ra_window)
{
  constexpr unsigned nof_bursts        = 6;
  constexpr unsigned ues_per_burst     = 25;
  constexpr unsigned slots_per_burst   = 60;
  constexpr unsigned nof_rach_attempts = 36;

  // Launch the random access attempts, one per PRACH occasion.
  rach_attempts_result rach_res;
  this->schedule_task(launch_rach_attempts_task(nof_rach_attempts, rach_res));

  // Launch the UE creation and RRC setup tasks in bursts, so that enough UEs are in fallback mode at the same time.
  for (unsigned burst = 0; burst != nof_bursts; ++burst) {
    for (unsigned ue_count = 0; ue_count != ues_per_burst; ++ue_count) {
      rnti_t rnti             = to_rnti(next_rnti++);
      auto   ue_creation_task = launch_ue_creation_task(rnti, to_du_cell_index(0), true);
      auto   rrc_setup_task   = launch_rrc_setup_task(rnti, true);
      this->schedule_task(async_then(std::move(ue_creation_task), std::move(rrc_setup_task)));
    }
    for (unsigned count = 0; count != slots_per_burst; ++count) {
      this->run_slot();
    }
  }

  // Await completion of all tasks.
  this->run_until_all_pending_tasks_completion();

  ASSERT_EQ(rach_res.nof_rars_received, rach_res.nof_attempts)
      << "The RA window of " << (rach_res.nof_attempts - rach_res.nof_rars_received) << " out of "
      << rach_res.nof_attempts << " RARs elapsed before the RA scheduler found room for them";
}

class du_high_few_ues_test : public du_high_env_simulator, public testing::Test
{
protected:
  du_high_few_ues_test() : du_high_env_simulator(create_few_ues_config())
  {
    // Reset the last sent F1AP PDU (e.g. F1 setup).
    cu_notifier.f1ap_ul_msgs.clear();
  }

  uint16_t next_rnti = 0x4601;
};

TEST_F(du_high_few_ues_test, when_du_runs_out_of_resources_then_ues_start_being_rejected)
{
  unsigned       ue_count          = 0;
  const unsigned ue_count_limit    = 15;
  auto           sched_ue_creation = [this]() {
    rnti_t rnti             = to_rnti(next_rnti++);
    auto   ue_creation_task = launch_ue_creation_task(rnti, to_du_cell_index(0), true);
    auto   rrc_setup_task   = launch_rrc_setup_task(rnti, false);
    this->schedule_task(async_then(std::move(ue_creation_task), std::move(rrc_setup_task)));
  };

  for (; ue_count != ue_count_limit; ++ue_count) {
    sched_ue_creation();
  }
  this->run_until_all_pending_tasks_completion();

  ASSERT_GT(ue_count, 5) << "The number of UEs accepted by DU was too low";
  ASSERT_LT(this->ues.size(), ue_count_limit)
      << "The DU is accepting UEs past its configured number of PUCCH resources";

  // If we try to add more UEs, they also fail.
  unsigned nof_ues = this->ues.size();
  sched_ue_creation();
  this->run_until_all_pending_tasks_completion();
  ASSERT_EQ(this->ues.count(to_rnti(next_rnti - 1)), 0) << "UE got accepted even if DU is out of resources";
  ASSERT_EQ(this->ues.size(), nof_ues);

  // Once we remove a UE, we have space again for another UE.
  ASSERT_TRUE(this->run_ue_context_release(to_rnti(0x4601)));
  ASSERT_EQ(this->ues.size(), nof_ues - 1);
  sched_ue_creation();
  this->run_until_all_pending_tasks_completion();
  ASSERT_EQ(this->ues.count(to_rnti(next_rnti - 1)), 1) << "UE did not get accepted even if DU now has resources";
  ASSERT_EQ(this->ues.size(), nof_ues);
}

TEST_F(du_high_few_ues_test, when_positioning_info_is_requested_for_ue_without_pcell_resources_then_failure_is_sent)
{
  const unsigned ue_count_limit = 15;
  for (unsigned i = 0; i != ue_count_limit; ++i) {
    rnti_t rnti             = to_rnti(next_rnti++);
    auto   ue_creation_task = launch_ue_creation_task(rnti, to_du_cell_index(0), true);
    auto   rrc_setup_task   = launch_rrc_setup_task(rnti, false);
    this->schedule_task(async_then(std::move(ue_creation_task), std::move(rrc_setup_task)));
  }
  this->run_until_all_pending_tasks_completion();

  // The DU is out of resources, so a new UE gets no PCell resources. Its context lives until the RRC Reject is sent.
  rnti_t rejected_rnti = to_rnti(next_rnti++);
  this->schedule_task(launch_ue_creation_task(rejected_rnti, to_du_cell_index(0), true));
  this->run_until_all_pending_tasks_completion();
  const ue_sim_context& rejected_ue = this->ues.at(rejected_rnti);
  ASSERT_TRUE(rejected_ue.du_ue_id.has_value());

  cu_notifier.f1ap_ul_msgs.clear();
  f1ap_message req =
      test_helpers::generate_positioning_information_request(*rejected_ue.du_ue_id, *rejected_ue.cu_ue_id);
  this->du_hi->get_f1ap_pdu_handler().handle_message(req);
  ASSERT_TRUE(this->run_until([this]() { return not cu_notifier.f1ap_ul_msgs.empty(); }));
  const f1ap_message& resp = cu_notifier.f1ap_ul_msgs.rbegin()->second;
  ASSERT_EQ(resp.pdu.type().value, asn1::f1ap::f1ap_pdu_c::types_opts::unsuccessful_outcome);
  ASSERT_EQ(resp.pdu.unsuccessful_outcome().value.type().value,
            asn1::f1ap::f1ap_elem_procs_o::unsuccessful_outcome_c::types_opts::positioning_info_fail);
}

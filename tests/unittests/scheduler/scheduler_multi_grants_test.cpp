// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "lib/scheduler/support/sched_result_helpers.h"
#include "test_utils/scheduler_test_simulator.h"
#include "tests/test_doubles/scheduler/cell_config_builder_profiles.h"
#include "tests/test_doubles/scheduler/scheduler_config_helper.h"
#include "ocudu/ran/du_types.h"
#include "ocudu/scheduler/rrm/pucch_resource_manager.h"
#include <gtest/gtest.h>

using namespace ocudu;

namespace {

scheduler_expert_config create_custom_sched_cfg(unsigned max_ul_grants = 32)
{
  scheduler_expert_config cfg   = config_helpers::make_default_scheduler_expert_config();
  cfg.ue.max_ul_grants_per_slot = max_ul_grants;
  return cfg;
}

class base_sched_grants_per_slot_test : public scheduler_test_simulator
{
protected:
  base_sched_grants_per_slot_test(unsigned max_ul_grants_per_slot = 32) :
    scheduler_test_simulator(scheduler_test_sim_config{create_custom_sched_cfg(max_ul_grants_per_slot),
                                                       4,
                                                       subcarrier_spacing::kHz30,
                                                       true,
                                                       true}),
    params(cell_config_builder_profiles::create(duplex_mode::TDD))
  {
    auto sched_cell_cfg_req = sched_config_helper::make_default_sched_cell_configuration_request(params);
    pucch_resource_builder_params pucch_basic_params{
        .res_set_size = 8, .nof_cell_sr_resources = 8, .nof_cell_csi_resources = 8};
    auto& f1_params                                 = pucch_basic_params.f0_or_f1_params.emplace<pucch_f1_params>();
    f1_params.nof_cyc_shifts                        = pucch_nof_cyclic_shifts::twelve;
    f1_params.occ_supported                         = true;
    sched_cell_cfg_req.ran.init_bwp.pucch.resources = pucch_basic_params;
    sched_cell_cfg_req.rrm                          = make_cell_rrm_config(sched_cell_cfg_req.ran);
    add_cell(sched_cell_cfg_req);

    // Create PUCCH builder that will be used to add UEs.
    cell_rrm = sched_cell_cfg_req.rrm;
    pucch_cfg_builder.add_cell(to_du_cell_index(0), cell_cfg(to_du_cell_index(0)).params, cell_rrm);
  }

  void add_ue(bool with_dl_traffic = true)
  {
    // Add UE to scheduler.
    du_ue_index_t next_ue_idx = to_du_ue_index(nof_ues++);
    auto ue_cfg = sched_config_helper::create_default_sched_ue_creation_request(cell_cfg(to_du_cell_index(0)).params,
                                                                                {LCID_MIN_DRB});
    ue_cfg.ue_index = next_ue_idx;
    ue_cfg.crnti    = to_rnti(0x4601 + (unsigned)next_ue_idx);
    report_fatal_error_if_not(pucch_cfg_builder.alloc_resources(*ue_cfg.cfg.cells.value()[0].ded),
                              "Failed to allocate PUCCH resources");
    ue_cfg.starts_in_fallback = false;
    scheduler_test_simulator::add_ue(ue_cfg);

    if (with_dl_traffic) {
      // Enqueue enough bytes for continuous DL tx.
      const unsigned                     DL_BS_VALUE = std::numeric_limits<unsigned>::max() / 2;
      dl_buffer_state_indication_message dl_buf_st{next_ue_idx, LCID_MIN_DRB, DL_BS_VALUE, this->next_slot_rx()};
      this->push_dl_buffer_state(dl_buf_st);
    }

    // Enqueue BSR.
    const unsigned            BSR_VALUE = std::numeric_limits<uint32_t>::max() / 2;
    ul_bsr_indication_message bsr{to_du_cell_index(0),
                                  next_ue_idx,
                                  ue_cfg.crnti,
                                  bsr_format::LONG_BSR,
                                  ul_bsr_lcg_report_list{{uint_to_lcg_id(2), BSR_VALUE}}};
    this->push_bsr(bsr);
  }

  cell_config_builder_params params;
  cell_rrm_config            cell_rrm;
  pucch_resource_manager     pucch_cfg_builder{64};
  unsigned                   nof_ues = 0;
};

} // namespace

class sched_limited_grants_per_slot_test : public base_sched_grants_per_slot_test, public ::testing::Test
{
public:
  sched_limited_grants_per_slot_test() : base_sched_grants_per_slot_test(8) {}
};

TEST_F(sched_limited_grants_per_slot_test, test_max_ul_grants_per_slot_lower_than_limit)
{
  for (unsigned i = 0; i != 32; ++i) {
    add_ue();
  }

  unsigned nof_test_slots = 100;
  for (unsigned i = 0; i != nof_test_slots; ++i) {
    run_slot();

    unsigned ul_grants = this->last_sched_result(to_du_cell_index(0))->ul.pucchs.size() +
                         this->last_sched_result(to_du_cell_index(0))->ul.puschs.size();
    EXPECT_LE(ul_grants, sched_cfg.ue.max_ul_grants_per_slot) << "UL grants exceeded the limit of grants per slot";
  }
}

TEST_F(sched_limited_grants_per_slot_test, puschs_leave_grants_reserved_for_the_common_harq_ack)
{
  const unsigned nof_reserved_grants = get_nof_ul_grants_reserved_for_common_pucch(sched_cfg.ue.max_pucchs_per_slot,
                                                                                   sched_cfg.ue.max_ul_grants_per_slot);
  ASSERT_GT(nof_reserved_grants, 0U);
  const unsigned max_grants_for_ues = sched_cfg.ue.max_ul_grants_per_slot - nof_reserved_grants;

  // UEs with UL traffic only, so that the PUCCHs of the slots are the periodic ones.
  for (unsigned i = 0; i != 32; ++i) {
    add_ue(false);
  }

  // Skip the slots where the periodic PUCCHs of the new UEs are still being allocated after the PUSCHs.
  for (unsigned i = 0; i != 100; ++i) {
    run_slot();
  }

  unsigned max_ul_grants_in_a_slot = 0;
  for (unsigned i = 0; i != 200; ++i) {
    run_slot();

    // The periodic PUCCHs may use the reserved grants, so only the slots with PUSCHs are checked.
    const unsigned nof_puschs = this->last_sched_result(to_du_cell_index(0))->ul.puschs.size();
    if (nof_puschs == 0) {
      continue;
    }
    const unsigned ul_grants = this->last_sched_result(to_du_cell_index(0))->ul.pucchs.size() + nof_puschs;
    EXPECT_LE(ul_grants, max_grants_for_ues) << "The PUSCHs used the grants reserved for the common HARQ-ACK";
    max_ul_grants_in_a_slot = std::max(max_ul_grants_in_a_slot, ul_grants);
  }

  // The PUSCHs use all the UL grants that are not reserved.
  ASSERT_EQ(max_ul_grants_in_a_slot, max_grants_for_ues);
}

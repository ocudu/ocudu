// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/du/du_cell_config_helpers.h"
#include "ocudu/du/du_cell_config_validation.h"
#include "ocudu/scheduler/config/scheduler_expert_config_factory.h"
#include <gtest/gtest.h>

using namespace ocudu;

namespace {

/// PRACH configuration index of format A1 with 6 time-domain occasions per slot in FDD FR1 (TS 38.211 Table 6.3.3.2-2).
constexpr unsigned prach_config_index_6_occasions = 98;

class du_cell_config_prach_validation_test : public ::testing::Test
{
protected:
  du_cell_config_prach_validation_test()
  {
    cell_config_builder_params params;
    params.dl_carrier = carrier_configuration{bs_channel_bandwidth::MHz20, 427000, nr_band::n1, 1};
    cell_cfg          = config_helpers::make_default_du_cell_config(params);

    // A short preamble also needs the Msg1 SCS and the L_RA = 139 root sequences (TS 38.211 Table 6.3.3.1-2).
    auto& rach_cfg                               = *cell_cfg.ran.ul_cfg_common.init_ul_bwp.rach_cfg_common;
    rach_cfg.rach_cfg_generic.prach_config_index = prach_config_index_6_occasions;
    rach_cfg.rach_cfg_generic.msg1_fdm           = 1;
    rach_cfg.msg1_scs                            = cell_cfg.ran.ul_cfg_common.init_ul_bwp.generic_params.scs;
    rach_cfg.is_prach_root_seq_index_l839        = false;
    rach_cfg.nof_ssb_per_ro                      = ssb_per_rach_occasions::one;
  }

  /// Transmits two SS/PBCH blocks, each on its own beam.
  void transmit_two_ssbs()
  {
    cell_cfg.ran.ssb_cfg.ssb_beams.reset();
    cell_cfg.ran.ssb_cfg.ssb_beams.set_beam(0, to_beam_id(0));
    cell_cfg.ran.ssb_cfg.ssb_beams.set_beam(1, to_beam_id(1));
  }

  odu::du_cell_config cell_cfg;
};

} // namespace

TEST_F(du_cell_config_prach_validation_test, time_multiplexed_occasions_are_accepted_with_several_ssbs)
{
  transmit_two_ssbs();

  const auto result = is_du_cell_config_valid(cell_cfg, config_helpers::make_default_scheduler_expert_config());
  ASSERT_TRUE(result.has_value()) << result.error();
}

TEST_F(du_cell_config_prach_validation_test, two_step_rach_is_rejected_with_time_multiplexed_occasions)
{
  cell_cfg.ran.ul_cfg_common.init_ul_bwp.rach_cfg_common->two_step_rach_cfg.emplace();

  const auto result = is_du_cell_config_valid(cell_cfg, config_helpers::make_default_scheduler_expert_config());
  ASSERT_FALSE(result.has_value());
  ASSERT_NE(result.error().find("2-step RACH is not supported with time multiplexed PRACH occasions"),
            std::string::npos)
      << result.error();
}

TEST_F(du_cell_config_prach_validation_test, fractional_ssb_per_rach_occasion_is_rejected_with_several_ssbs)
{
  transmit_two_ssbs();
  cell_cfg.ran.ul_cfg_common.init_ul_bwp.rach_cfg_common->nof_ssb_per_ro = ssb_per_rach_occasions::one_eighth;

  const auto result = is_du_cell_config_valid(cell_cfg, config_helpers::make_default_scheduler_expert_config());
  ASSERT_FALSE(result.has_value());
  ASSERT_NE(result.error().find("Only one SSB per RACH occasion is supported with multiple SSB candidates"),
            std::string::npos)
      << result.error();
}

TEST_F(du_cell_config_prach_validation_test, total_nof_preambles_not_split_evenly_among_the_ssbs_is_rejected)
{
  auto& rach_cfg                  = *cell_cfg.ran.ul_cfg_common.init_ul_bwp.rach_cfg_common;
  rach_cfg.nof_ssb_per_ro         = ssb_per_rach_occasions::four;
  rach_cfg.total_nof_ra_preambles = 62;

  const auto result = is_du_cell_config_valid(cell_cfg, config_helpers::make_default_scheduler_expert_config());
  ASSERT_FALSE(result.has_value());
  ASSERT_NE(result.error().find("number of SSBs per RACH occasion"), std::string::npos) << result.error();
}

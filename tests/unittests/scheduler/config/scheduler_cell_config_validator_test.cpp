// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "tests/test_doubles/scheduler/scheduler_config_helper.h"
#include "ocudu/scheduler/config/scheduler_cell_config_validator.h"
#include "ocudu/scheduler/config/scheduler_expert_config_factory.h"
#include "ocudu/scheduler/sched_consts.h"
#include <gtest/gtest.h>

using namespace ocudu;

static error_type<std::string> validate(unsigned max_nof_ue_contexts)
{
  sched_cell_configuration_request_message msg = sched_config_helper::make_default_sched_cell_configuration_request();
  msg.max_nof_ue_contexts                      = max_nof_ue_contexts;
  return config_validators::validate_sched_cell_configuration_request_message(
      msg, config_helpers::make_default_scheduler_expert_config());
}

TEST(scheduler_cell_config_validator_test, default_nof_ue_contexts_is_valid)
{
  ASSERT_TRUE(
      validate(sched_config_helper::make_default_sched_cell_configuration_request().max_nof_ue_contexts).has_value());
}

TEST(scheduler_cell_config_validator_test, nof_ue_contexts_at_cell_limit_is_valid)
{
  ASSERT_TRUE(validate(MAX_NOF_DU_UES_PER_CELL).has_value());
}

TEST(scheduler_cell_config_validator_test, zero_nof_ue_contexts_is_invalid)
{
  ASSERT_FALSE(validate(0).has_value());
}

TEST(scheduler_cell_config_validator_test, nof_ue_contexts_above_cell_limit_is_invalid)
{
  ASSERT_FALSE(validate(MAX_NOF_DU_UES_PER_CELL + 1).has_value());
}

/// Validates a cell with the given number of DL antenna ports and maximum number of DL layers.
static error_type<std::string> validate_dl_layers(unsigned nof_dl_ports, unsigned max_dl_layers)
{
  sched_cell_configuration_request_message msg = sched_config_helper::make_default_sched_cell_configuration_request();
  msg.ran.dl_carrier.nof_ant                   = nof_dl_ports;
  msg.ran.init_bwp.pdsch.max_nof_layers        = max_dl_layers;
  // The CSI report of a multi-port cell does not fit in the default PUCCH resources. Without CSI, only the checks on
  // the layers apply.
  msg.ran.init_bwp.csi.reset();
  return config_validators::validate_sched_cell_configuration_request_message(
      msg, config_helpers::make_default_scheduler_expert_config());
}

TEST(scheduler_cell_config_validator_test, four_dl_layers_is_valid)
{
  const auto result = validate_dl_layers(8, 4);
  ASSERT_TRUE(result.has_value()) << result.error();
}

// A single codeword carries at most four layers, and the scheduler does not transmit a second codeword.
TEST(scheduler_cell_config_validator_test, more_than_four_dl_layers_is_invalid)
{
  const auto result = validate_dl_layers(8, 5);
  ASSERT_FALSE(result.has_value());
  ASSERT_NE(result.error().find("DL layers"), std::string::npos) << result.error();
}

TEST(scheduler_cell_config_validator_test, more_dl_layers_than_dl_antenna_ports_is_invalid)
{
  const auto result = validate_dl_layers(2, 4);
  ASSERT_FALSE(result.has_value());
  ASSERT_NE(result.error().find("DL layers"), std::string::npos) << result.error();
}

TEST(scheduler_cell_config_validator_test, zero_dl_layers_is_invalid)
{
  const auto result = validate_dl_layers(1, 0);
  ASSERT_FALSE(result.has_value());
  ASSERT_NE(result.error().find("DL layers"), std::string::npos) << result.error();
}

TEST(scheduler_cell_config_validator_test, periodic_csi_report_that_does_not_fit_in_the_pucch_is_invalid)
{
  sched_cell_configuration_request_message msg = sched_config_helper::make_default_sched_cell_configuration_request();
  ASSERT_TRUE(msg.ran.init_bwp.csi->csi_report_slot_offset.has_value()) << "This test assumes periodic CSI reports";

  // A PUCCH Format 2 resource of 1 RB, 1 symbol and the lowest code rate carries a single bit.
  msg.ran.init_bwp.pucch.resources.f2_or_f3_or_f4_params =
      pucch_f2_params{.nof_syms      = pucch_f2_params::nof_symbols{1},
                      .max_nof_rbs   = pucch_f2_params::nof_rbs{1},
                      .max_code_rate = max_pucch_code_rate::dot_08};

  auto result = config_validators::validate_sched_cell_configuration_request_message(
      msg, config_helpers::make_default_scheduler_expert_config());
  ASSERT_FALSE(result.has_value());
  ASSERT_NE(result.error().find("CSI report"), std::string::npos) << result.error();
}

TEST(scheduler_cell_config_validator_test, pdsch_repetition_row_with_k0_above_the_maximum_is_invalid)
{
  sched_cell_configuration_request_message msg = sched_config_helper::make_default_sched_cell_configuration_request();
  const auto& common_list                      = msg.ran.dl_cfg_common.init_dl_bwp.pdsch_common.pdsch_td_alloc_list;
  msg.rrm.pdsch.rep_td_alloc_list.assign(common_list.begin(), common_list.end());
  msg.rrm.pdsch.rep_td_alloc_list.push_back(common_list.front());
  ASSERT_TRUE(config_validators::validate_sched_cell_configuration_request_message(
                  msg, config_helpers::make_default_scheduler_expert_config())
                  .has_value());

  msg.rrm.pdsch.rep_td_alloc_list.back().k0 = SCHEDULER_MAX_K0 + 1;
  const auto result                         = config_validators::validate_sched_cell_configuration_request_message(
      msg, config_helpers::make_default_scheduler_expert_config());
  ASSERT_FALSE(result.has_value());
  ASSERT_NE(result.error().find("k0"), std::string::npos) << result.error();
}

/// Validates a cell with a Type 2 CG, after \c modify has been applied to its dedicated PDCCH configuration.
template <typename Modifier>
static error_type<std::string> validate_cg_type2(const Modifier& modify)
{
  sched_cell_configuration_request_message msg = sched_config_helper::make_default_sched_cell_configuration_request();
  msg.ran.init_bwp.cg_cfg                      = cg_builder_params{.type = cg_builder_params::cg_type::type2};
  msg.rrm.cg                                   = make_cell_cg_rrm_config(msg.ran);
  modify(*msg.ran.init_bwp.pdcch_cfg);
  return config_validators::validate_sched_cell_configuration_request_message(
      msg, config_helpers::make_default_scheduler_expert_config());
}

TEST(scheduler_cell_config_validator_test, cg_type2_with_a_ue_specific_dci_f0_1_search_space_is_valid)
{
  const auto result = validate_cg_type2([](pdcch_config&) {});
  ASSERT_TRUE(result.has_value()) << result.error();
}

TEST(scheduler_cell_config_validator_test, cg_type2_without_a_dci_f0_1_search_space_is_invalid)
{
  // The activation DCI is a DCI format 0_1: with only fallback formats monitored, no UE could ever be activated.
  const auto result = validate_cg_type2([](pdcch_config& pdcch_cfg) {
    for (search_space_configuration& ss : pdcch_cfg.search_spaces) {
      if (not ss.is_common_search_space()) {
        ss.set_non_ss0_monitored_dci_formats(search_space_configuration::ue_specific_dci_format::f0_0_and_f1_0);
      }
    }
  });
  ASSERT_FALSE(result.has_value());
  ASSERT_NE(result.error().find("DCI format 0_1"), std::string::npos) << result.error();
}

/// Validates a cell with a CG of the given type, after \c modify has been applied to the cell request.
template <typename Modifier>
static error_type<std::string> validate_cg_request(cg_builder_params::cg_type type, const Modifier& modify)
{
  sched_cell_configuration_request_message msg = sched_config_helper::make_default_sched_cell_configuration_request();
  msg.ran.init_bwp.cg_cfg                      = cg_builder_params{.type = type};
  msg.rrm                                      = make_cell_rrm_config(msg.ran);
  modify(msg);
  return config_validators::validate_sched_cell_configuration_request_message(
      msg, config_helpers::make_default_scheduler_expert_config());
}

TEST(scheduler_cell_config_validator_test, cell_with_a_cg_and_without_cg_resources_in_the_rrm_is_invalid)
{
  const auto result = validate_cg_request(cg_builder_params::cg_type::type1,
                                          [](sched_cell_configuration_request_message& msg) { msg.rrm.cg.reset(); });
  ASSERT_FALSE(result.has_value());
  ASSERT_NE(result.error().find("Configured Grant"), std::string::npos) << result.error();
}

TEST(scheduler_cell_config_validator_test, cell_without_a_cg_and_with_cg_resources_in_the_rrm_is_invalid)
{
  sched_cell_configuration_request_message msg = sched_config_helper::make_default_sched_cell_configuration_request();
  msg.ran.init_bwp.cg_cfg                      = cg_builder_params{.type = cg_builder_params::cg_type::type1};
  msg.rrm                                      = make_cell_rrm_config(msg.ran);
  msg.ran.init_bwp.cg_cfg.reset();

  const auto result = config_validators::validate_sched_cell_configuration_request_message(
      msg, config_helpers::make_default_scheduler_expert_config());
  ASSERT_FALSE(result.has_value());
  ASSERT_NE(result.error().find("Configured Grant"), std::string::npos) << result.error();
}

TEST(scheduler_cell_config_validator_test, cell_whose_cg_grant_in_the_rrm_does_not_match_the_cg_type_is_invalid)
{
  // A Type 1 CG without grant.
  auto result = validate_cg_request(cg_builder_params::cg_type::type1,
                                    [](sched_cell_configuration_request_message& msg) { msg.rrm.cg->type1.reset(); });
  ASSERT_FALSE(result.has_value());
  ASSERT_NE(result.error().find("Configured Grant"), std::string::npos) << result.error();

  // A Type 2 CG with a grant.
  result = validate_cg_request(cg_builder_params::cg_type::type2, [](sched_cell_configuration_request_message& msg) {
    msg.rrm.cg->type1 = cell_cg_rrm_config::type1_grant{};
  });
  ASSERT_FALSE(result.has_value());
  ASSERT_NE(result.error().find("Configured Grant"), std::string::npos) << result.error();
}

TEST(scheduler_cell_config_validator_test, two_step_rach_with_time_multiplexed_prach_occasions_is_invalid)
{
  sched_cell_configuration_request_message msg = sched_config_helper::make_default_sched_cell_configuration_request();
  auto&                                    rach_cfg = *msg.ran.ul_cfg_common.init_ul_bwp.rach_cfg_common;
  // TS 38.211 Table 6.3.3.2-2, index 98: format A1 with six time-domain occasions per PRACH slot.
  rach_cfg.rach_cfg_generic.prach_config_index = 98;
  rach_cfg.two_step_rach_cfg.emplace();

  const auto result = config_validators::validate_sched_cell_configuration_request_message(
      msg, config_helpers::make_default_scheduler_expert_config());
  ASSERT_FALSE(result.has_value());
  ASSERT_NE(result.error().find("2-step RACH is not supported with time multiplexed PRACH occasions"),
            std::string::npos)
      << result.error();
}

TEST(scheduler_cell_config_validator_test, fractional_ssb_per_rach_occasion_that_fits_an_association_period_is_valid)
{
  sched_cell_configuration_request_message msg = sched_config_helper::make_default_sched_cell_configuration_request();
  // One PRACH occasion per system frame, so the eight occasions of the only SS/PBCH block fit in eight frames.
  msg.ran.ul_cfg_common.init_ul_bwp.rach_cfg_common->nof_ssb_per_ro = ssb_per_rach_occasions::one_eighth;

  const auto result = config_validators::validate_sched_cell_configuration_request_message(
      msg, config_helpers::make_default_scheduler_expert_config());
  ASSERT_TRUE(result.has_value()) << result.error();
}

TEST(scheduler_cell_config_validator_test, fractional_ssb_per_rach_occasion_beyond_the_association_period_is_invalid)
{
  sched_cell_configuration_request_message msg = sched_config_helper::make_default_sched_cell_configuration_request();
  auto&                                    rach_cfg = *msg.ran.ul_cfg_common.init_ul_bwp.rach_cfg_common;
  // TS 38.211 Table 6.3.3.2-2, index 0: one PRACH occasion every 16 system frames, the longest association period
  // (TS 38.213 Table 8.1-1), whereas the only SS/PBCH block needs eight.
  rach_cfg.rach_cfg_generic.prach_config_index = 0;
  rach_cfg.nof_ssb_per_ro                      = ssb_per_rach_occasions::one_eighth;

  const auto result = config_validators::validate_sched_cell_configuration_request_message(
      msg, config_helpers::make_default_scheduler_expert_config());
  ASSERT_FALSE(result.has_value());
  ASSERT_NE(result.error().find("cannot map the 1 active SS/PBCH blocks"), std::string::npos) << result.error();
}

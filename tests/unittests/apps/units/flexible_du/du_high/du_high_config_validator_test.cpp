// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "apps/units/flexible_o_du/o_du_high/du_high/du_high_config_cli11_schema.h"
#include "apps/units/flexible_o_du/o_du_high/du_high/du_high_config_validator.h"
#include "tests/ocudu_test_requirements.h"
#include "ocudu/ran/band_helper.h"
#include "ocudu/ran/configured_grant/cg_parameters.h"
#include "ocudu/ran/ntn.h"
#include "ocudu/ran/pusch/pusch_constants.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace std::chrono_literals;

// The receiver soft-combines every reception of a transport block into one buffer -- the occasions of a repetition
// bundle and the HARQ retransmissions of that bundle alike -- and admits a bounded number of them. A configuration
// asking for more is rejected at startup rather than left to discard occasions silently in the PHY.
class du_high_pusch_repetition_config_test : public ::testing::Test
{
protected:
  du_high_pusch_repetition_config_test() : app("du_high config validator test")
  {
    // Build the configuration the way the application does: several fields are filled in by the CLI11 schema and the
    // auto-derivation step rather than defaulted in the struct, and the validator expects them to be set.
    configure_cli11_with_du_high_config_schema(app, parsed_cfg);
    app.parse("");
    autoderive_du_high_parameters_after_parsing(parsed_cfg.config);
  }

  du_high_unit_pusch_config& pusch_cfg() { return parsed_cfg.config.cells_cfg.front().cell.pusch_cfg; }

  bool validate() const { return validate_du_high_config(parsed_cfg.config); }

  CLI::App              app;
  du_high_parsed_config parsed_cfg;
};

TEST_F(du_high_pusch_repetition_config_test, default_configuration_is_valid)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-SVCS-16-8-d");

  ASSERT_TRUE(validate());
}

TEST_F(du_high_pusch_repetition_config_test, repetitions_within_the_soft_combining_budget_are_valid)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-SVCS-16-8-d");

  // (1 + 3) * 8 == 32, exactly the budget.
  pusch_cfg().max_nof_harq_retxs = 3;
  pusch_cfg().max_nof_rep        = 8;

  ASSERT_EQ((1U + pusch_cfg().max_nof_harq_retxs) * pusch_cfg().max_nof_rep,
            pusch_constants::MAX_NOF_SOFT_COMBINED_PUSCH_TXS);
  ASSERT_TRUE(validate());
}

TEST_F(du_high_pusch_repetition_config_test, repetitions_beyond_the_soft_combining_budget_are_rejected)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-SVCS-16-8-d");

  // (1 + 4) * 8 == 40, over the budget by one retransmission.
  pusch_cfg().max_nof_harq_retxs = 4;
  pusch_cfg().max_nof_rep        = 8;

  ASSERT_FALSE(validate());
}

TEST_F(du_high_pusch_repetition_config_test, the_initial_transmission_counts_towards_the_budget)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-SVCS-16-8-d");

  // (1 + 1) * 16 == 32 fits, while (1 + 2) * 16 == 48 does not: the budget covers the initial transmission too, not
  // just the retransmissions.
  pusch_cfg().max_nof_rep        = 16;
  pusch_cfg().max_nof_harq_retxs = 1;
  ASSERT_TRUE(validate());

  pusch_cfg().max_nof_harq_retxs = 2;
  ASSERT_FALSE(validate());
}

class du_high_pdsch_res_alloc_config_test : public ::testing::Test
{
protected:
  du_high_pdsch_res_alloc_config_test() : app("du_high config validator test")
  {
    configure_cli11_with_du_high_config_schema(app, parsed_cfg);
    app.parse("");
    autoderive_du_high_parameters_after_parsing(parsed_cfg.config);
  }

  du_high_unit_pdsch_config& pdsch_cfg() { return parsed_cfg.config.cells_cfg.front().cell.pdsch_cfg; }

  bool validate() const { return validate_du_high_config(parsed_cfg.config); }

  CLI::App              app;
  du_high_parsed_config parsed_cfg;
};

TEST_F(du_high_pdsch_res_alloc_config_test, resource_allocation_type0_without_interleaving_is_valid)
{
  pdsch_cfg().res_alloc = resource_allocation::type_0;
  ASSERT_TRUE(validate());

  pdsch_cfg().res_alloc = resource_allocation::dynamic_switch;
  ASSERT_TRUE(validate());
}

TEST_F(du_high_pdsch_res_alloc_config_test, resource_allocation_type0_with_interleaving_is_rejected)
{
  pdsch_cfg().interleaving_bundle_size = vrb_to_prb::mapping_type::interleaved_n2;
  pdsch_cfg().res_alloc                = resource_allocation::type_1;
  ASSERT_TRUE(validate());

  pdsch_cfg().res_alloc = resource_allocation::type_0;
  ASSERT_FALSE(validate());

  pdsch_cfg().res_alloc = resource_allocation::dynamic_switch;
  ASSERT_FALSE(validate());
}

// The Differential Koffset of a UE is derived from the T_TA it last reported, so the T_TA grows past what the UE was
// told between two reports. The margin is what keeps the Koffset it applies covering its T_TA meanwhile.
class du_high_ue_koffset_config_test : public ::testing::Test
{
protected:
  du_high_ue_koffset_config_test() : app("du_high ue koffset config test")
  {
    configure_cli11_with_du_high_config_schema(app, parsed_cfg);
    app.parse("");
    parsed_cfg.config.cells_cfg.resize(1);

    du_high_unit_base_cell_config& c = parsed_cfg.config.cells_cfg[0].cell;
    c.dl_f_ref_arfcn                 = 437000;
    c.band                           = nr_band::n256;
    // An NTN cell must broadcast SIB19, which in turn needs an SI window position and a SIB below SIB15 before it.
    c.sib_cfg.si_window_len_slots = 5;
    c.sib_cfg.si_sched_info       = {{.sib_mapping_info = {2}, .si_period_rf = 16},
                                     {.sib_mapping_info = {19}, .si_period_rf = 16, .si_window_position = 2}};
    c.sib_cfg.sib2_cfg            = du_high_unit_sib_config::sib2_config{};

    auto& serving                       = c.ntn_cfg.emplace().serving.emplace();
    serving.cell_specific_koffset       = 40ms;
    serving.sat_ref.epoch_timestamp     = std::chrono::system_clock::time_point{};
    serving.sat_ref.ephemeris_info      = ecef_coordinates_t{.position_x  = 20922195,
                                                             .position_y  = 1967783,
                                                             .position_z  = 19770302,
                                                             .velocity_vx = 0,
                                                             .velocity_vy = 0,
                                                             .velocity_vz = 0};
    serving.ue_specific_koffset_enabled = true;
  }

  void set_koffset_params(float threshold, std::chrono::milliseconds margin)
  {
    auto& serving                      = *parsed_cfg.config.cells_cfg[0].cell.ntn_cfg->serving;
    serving.ta_report_offset_threshold = threshold;
    serving.ue_specific_koffset_margin = margin;
  }

  bool validate()
  {
    unit_cfg = parsed_cfg.config;
    autoderive_du_high_parameters_after_parsing(unit_cfg);
    return validate_du_high_config(unit_cfg);
  }

  CLI::App              app;
  du_high_parsed_config parsed_cfg;
  du_high_unit_config   unit_cfg;
};

TEST_F(du_high_ue_koffset_config_test, a_margin_covering_the_threshold_is_valid)
{
  // 1ms of drift between reports, and a margin that covers it.
  set_koffset_params(1.0F, 2ms);

  ASSERT_TRUE(validate());
}

TEST_F(du_high_ue_koffset_config_test, a_margin_short_of_the_threshold_is_rejected)
{
  set_koffset_params(4.0F, 2ms);

  ASSERT_FALSE(validate());
}

TEST_F(du_high_ue_koffset_config_test, a_disabled_dl_harq_feedback_is_rejected)
{
  set_koffset_params(1.0F, 2ms);
  parsed_cfg.config.cells_cfg[0].cell.pdsch_cfg.harq_feedback_disabled.set(0, true);

  ASSERT_FALSE(validate());
}

TEST_F(du_high_ue_koffset_config_test, an_uplink_harq_process_in_mode_b_is_rejected)
{
  set_koffset_params(1.0F, 2ms);
  parsed_cfg.config.cells_cfg[0].cell.pusch_cfg.harq_mode_b.set(0, true);

  ASSERT_FALSE(validate());
}

TEST_F(du_high_ue_koffset_config_test, a_margin_matching_the_threshold_is_valid)
{
  // The T_TA report rounds up when the Koffset is derived from it, so a margin equal to the threshold still covers
  // the drift until the UE reports again.
  set_koffset_params(2.0F, 2ms);

  ASSERT_TRUE(validate());
}

TEST_F(du_high_ue_koffset_config_test, a_wider_threshold_asks_for_a_wider_margin)
{
  set_koffset_params(2.0F, 4ms);
  ASSERT_TRUE(validate());

  // The margin has not moved, and the T_TA now drifts a millisecond more between reports than the margin covers.
  set_koffset_params(5.0F, 4ms);
  ASSERT_FALSE(validate());
}

// A Type 2 CG is activated by a DCI format 0_1 scrambled with the CS-RNTI, which only a UE-specific SearchSpace
// monitored with that format can carry. A configuration that leaves SearchSpace#2 without it is rejected at startup,
// rather than every UE failing the reconfiguration that adds its CG.
class du_high_cg_type2_config_test : public ::testing::Test
{
protected:
  du_high_cg_type2_config_test() : app("du_high config validator test")
  {
    configure_cli11_with_du_high_config_schema(app, parsed_cfg);
    app.parse("");
    autoderive_du_high_parameters_after_parsing(parsed_cfg.config);
    cell().cg_cfg.periodicity_slots = 40;
    cell().cg_cfg.type2             = true;
  }

  du_high_unit_base_cell_config& cell() { return parsed_cfg.config.cells_cfg.front().cell; }

  bool validate() const { return validate_du_high_config(parsed_cfg.config); }

  CLI::App              app;
  du_high_parsed_config parsed_cfg;
};

TEST_F(du_high_cg_type2_config_test, ue_specific_search_space_with_dci_f0_1_is_valid)
{
  ASSERT_TRUE(validate());
}

TEST_F(du_high_cg_type2_config_test, common_search_space_is_rejected)
{
  cell().pdcch_cfg.dedicated.ss2_type               = search_space_configuration::type_t::common;
  cell().pdcch_cfg.dedicated.dci_format_0_1_and_1_1 = false;
  ASSERT_FALSE(validate());
}

TEST_F(du_high_cg_type2_config_test, fallback_dci_formats_are_rejected)
{
  cell().pdcch_cfg.dedicated.dci_format_0_1_and_1_1 = false;
  ASSERT_FALSE(validate());
}

// The scheduler checks the CG configuration of each UE when the reconfiguration that adds its CG is applied. A cell
// configuration that every UE CG would fail is rejected at startup instead.
class du_high_cg_config_test : public ::testing::TestWithParam<bool>
{
protected:
  du_high_cg_config_test() : app("du_high config validator test")
  {
    configure_cli11_with_du_high_config_schema(app, parsed_cfg);
    app.parse("");
    autoderive_du_high_parameters_after_parsing(parsed_cfg.config);
    cell().cg_cfg.periodicity_slots = 40;
    cell().cg_cfg.type2             = GetParam();
  }

  du_high_unit_base_cell_config& cell() { return parsed_cfg.config.cells_cfg.front().cell; }

  bool validate() const { return validate_du_high_config(parsed_cfg.config); }

  CLI::App              app;
  du_high_parsed_config parsed_cfg;
};

TEST_P(du_high_cg_config_test, default_cg_config_is_valid)
{
  ASSERT_TRUE(validate());
}

TEST_P(du_high_cg_config_test, fewer_cg_harq_processes_than_the_configured_grant_timer_are_rejected)
{
  cell().cg_cfg.nof_harq_processes = CG_TIMER;
  ASSERT_TRUE(validate());

  cell().cg_cfg.nof_harq_processes = CG_TIMER - 1;
  ASSERT_FALSE(validate());
}

TEST_P(du_high_cg_config_test, pusch_transform_precoding_is_rejected)
{
  cell().pusch_cfg.enable_transform_precoding = true;
  ASSERT_FALSE(validate());
}

TEST_P(du_high_cg_config_test, cg_period_without_dynamic_ul_slots_in_the_tdd_period_is_rejected)
{
  // Move the cell to a TDD band and derive again the band-dependent parameters, e.g., the TDD pattern.
  cell().dl_f_ref_arfcn = 520002;
  cell().band.reset();
  cell().prach_cfg.prach_config_index.reset();
  autoderive_du_high_parameters_after_parsing(parsed_cfg.config);
  ASSERT_TRUE(cell().band.has_value());
  ASSERT_EQ(band_helper::get_duplex_mode(cell().band.value()), duplex_mode::TDD);
  ASSERT_TRUE(cell().tdd_ul_dl_cfg.has_value());
  tdd_ul_dl_pattern_unit_config& pattern = cell().tdd_ul_dl_cfg->pattern1;
  ASSERT_FALSE(cell().tdd_ul_dl_cfg->pattern2.has_value());

  // CG period longer than the TDD period.
  cell().cg_cfg.periodicity_slots = 2 * pattern.dl_ul_period_slots;
  ASSERT_TRUE(validate());

  // CG period equal to the TDD period, with more than one full UL slot left for the dynamic PUSCHs.
  pattern.nof_ul_slots            = 2;
  cell().cg_cfg.periodicity_slots = pattern.dl_ul_period_slots;
  ASSERT_TRUE(validate());

  // CG period equal to the TDD period, with a single full UL slot.
  pattern.nof_ul_slots = 1;
  ASSERT_FALSE(validate());

  // CG period shorter than the TDD period.
  pattern.nof_ul_slots            = 2;
  cell().cg_cfg.periodicity_slots = pattern.dl_ul_period_slots / 2;
  ASSERT_FALSE(validate());
}

INSTANTIATE_TEST_SUITE_P(cg_type,
                         du_high_cg_config_test,
                         ::testing::Bool(),
                         [](const ::testing::TestParamInfo<bool>& param_info) {
                           return param_info.param ? "type2" : "type1";
                         });

// A periodic SRS configuration whose reuse factors offer more resources per slot than the scheduler can place is
// accepted, as the resource manager caps them, but the operator is warned that the extra resources are not used.
class du_high_srs_config_test : public ::testing::Test
{
protected:
  du_high_srs_config_test() : app("du_high config validator test")
  {
    configure_cli11_with_du_high_config_schema(app, parsed_cfg);
    app.parse("");
    autoderive_du_high_parameters_after_parsing(parsed_cfg.config);
    srs_cfg().srs_type_enabled = "periodic";
  }

  du_high_unit_srs_config& srs_cfg() { return parsed_cfg.config.cells_cfg.front().cell.srs_cfg; }

  // Validates the configuration and returns what the validator printed.
  std::string validate_and_capture_output(bool& is_valid) const
  {
    ::testing::internal::CaptureStdout();
    is_valid = validate_du_high_config(parsed_cfg.config);
    return ::testing::internal::GetCapturedStdout();
  }

  CLI::App              app;
  du_high_parsed_config parsed_cfg;
};

TEST_F(du_high_srs_config_test, default_periodic_srs_configuration_is_valid_without_warning)
{
  bool              is_valid = false;
  const std::string output   = validate_and_capture_output(is_valid);
  ASSERT_TRUE(is_valid);
  ASSERT_EQ(output.find("SRS resources in a slot"), std::string::npos) << output;
}

TEST_F(du_high_srs_config_test, srs_reuse_factors_beyond_the_slot_capacity_are_valid_with_a_warning)
{
  // 2 symbol intervals x TX comb 4 x sequence ID reuse 10 = 80 SRS resources per slot.
  srs_cfg().tx_comb                  = 4;
  srs_cfg().max_nof_symbols_per_slot = 2;
  srs_cfg().nof_symbols              = 1;
  srs_cfg().sequence_id_reuse_factor = 10;

  bool              is_valid = false;
  const std::string output   = validate_and_capture_output(is_valid);
  ASSERT_TRUE(is_valid);
  ASSERT_NE(output.find("Warning: the SRS parameters"), std::string::npos) << output;
  ASSERT_NE(output.find("allow up to 80 SRS resources in a slot"), std::string::npos) << output;
}

TEST_F(du_high_srs_config_test, warning_starts_beyond_the_srs_pdus_of_a_slot_left_to_the_cell_ues)
{
  // 6 symbol intervals x TX comb 4 = 24 SRS resources per slot, all of them available to the cell's UEs.
  srs_cfg().tx_comb                  = 4;
  srs_cfg().max_nof_symbols_per_slot = 6;
  srs_cfg().nof_symbols              = 1;
  bool        is_valid               = false;
  std::string output                 = validate_and_capture_output(is_valid);
  ASSERT_TRUE(is_valid);
  ASSERT_EQ(output.find("SRS resources in a slot"), std::string::npos) << output;

  // 4 symbol intervals x TX comb 4 x cyclic shift reuse 2 = 32 SRS resources per slot, more than the cell's UEs can
  // use, as the slot keeps some SRS PDUs for positioning UEs of other cells.
  srs_cfg().max_nof_symbols_per_slot  = 4;
  srs_cfg().cyclic_shift_reuse_factor = 2;
  output                              = validate_and_capture_output(is_valid);
  ASSERT_TRUE(is_valid);
  ASSERT_NE(output.find("allow up to 32 SRS resources in a slot"), std::string::npos) << output;
}

TEST_F(du_high_srs_config_test, srs_symbols_of_fully_ul_slots_are_not_counted_without_fully_ul_slots)
{
  // Move the cell to a TDD band and derive again the band-dependent parameters, e.g., the TDD pattern.
  du_high_unit_base_cell_config& cell = parsed_cfg.config.cells_cfg.front().cell;
  cell.dl_f_ref_arfcn                 = 520002;
  cell.band.reset();
  cell.prach_cfg.prach_config_index.reset();
  autoderive_du_high_parameters_after_parsing(parsed_cfg.config);
  ASSERT_TRUE(cell.tdd_ul_dl_cfg.has_value());
  ASSERT_FALSE(cell.tdd_ul_dl_cfg->pattern2.has_value());

  // TDD pattern without fully-UL slots, whose special slot has 2 UL symbols: 2 symbol intervals x TX comb 4 x
  // sequence ID reuse 2 = 16 SRS resources per slot. The 6 symbols of max_nof_sym_per_slot do not apply.
  tdd_ul_dl_pattern_unit_config& pattern = cell.tdd_ul_dl_cfg->pattern1;
  pattern.dl_ul_period_slots             = 10;
  pattern.nof_dl_slots                   = 9;
  pattern.nof_dl_symbols                 = 8;
  pattern.nof_ul_slots                   = 0;
  pattern.nof_ul_symbols                 = 2;
  srs_cfg().tx_comb                      = 4;
  srs_cfg().sequence_id_reuse_factor     = 2;
  srs_cfg().max_nof_symbols_per_slot     = 6;
  srs_cfg().nof_symbols                  = 1;
  bool        is_valid                   = false;
  std::string output                     = validate_and_capture_output(is_valid);
  ASSERT_EQ(output.find("SRS resources in a slot"), std::string::npos) << output;

  // With a fully-UL slot, max_nof_sym_per_slot applies: 6 symbol intervals x TX comb 4 x sequence ID reuse 2 = 48 SRS
  // resources per slot.
  pattern.nof_dl_slots = 8;
  pattern.nof_ul_slots = 1;
  output               = validate_and_capture_output(is_valid);
  ASSERT_NE(output.find("allow up to 48 SRS resources in a slot"), std::string::npos) << output;
}

TEST_F(du_high_srs_config_test, warning_names_the_source_of_the_srs_symbols)
{
  // Move the cell to a TDD band and derive again the band-dependent parameters, e.g., the TDD pattern.
  du_high_unit_base_cell_config& cell = parsed_cfg.config.cells_cfg.front().cell;
  cell.dl_f_ref_arfcn                 = 520002;
  cell.band.reset();
  cell.prach_cfg.prach_config_index.reset();
  autoderive_du_high_parameters_after_parsing(parsed_cfg.config);
  ASSERT_TRUE(cell.tdd_ul_dl_cfg.has_value());
  ASSERT_FALSE(cell.tdd_ul_dl_cfg->pattern2.has_value());

  // DDDSU pattern whose special slot has 4 UL symbols: 4 symbol intervals x TX comb 4 x cyclic shift reuse 2 = 32 SRS
  // resources per slot, which the special slot sets, as max_nof_sym_per_slot is 2.
  tdd_ul_dl_pattern_unit_config& pattern = cell.tdd_ul_dl_cfg->pattern1;
  pattern.dl_ul_period_slots             = 5;
  pattern.nof_dl_slots                   = 3;
  pattern.nof_dl_symbols                 = 6;
  pattern.nof_ul_slots                   = 1;
  pattern.nof_ul_symbols                 = 4;
  srs_cfg().tx_comb                      = 4;
  srs_cfg().cyclic_shift_reuse_factor    = 2;
  srs_cfg().max_nof_symbols_per_slot     = 2;
  srs_cfg().nof_symbols                  = 1;
  bool        is_valid                   = false;
  std::string output                     = validate_and_capture_output(is_valid);
  ASSERT_TRUE(is_valid);
  ASSERT_NE(output.find("allow up to 32 SRS resources in a slot with 4 SRS symbols, set by the UL symbols of the TDD "
                        "special slot,"),
            std::string::npos)
      << output;

  // Lowering max_nof_sym_per_slot does not change the count.
  srs_cfg().max_nof_symbols_per_slot = 1;
  output                             = validate_and_capture_output(is_valid);
  ASSERT_NE(output.find("allow up to 32 SRS resources in a slot with 4 SRS symbols, set by the UL symbols of the TDD "
                        "special slot,"),
            std::string::npos)
      << output;

  // With as many symbols as the special slot, both set the count.
  srs_cfg().max_nof_symbols_per_slot = 4;
  output                             = validate_and_capture_output(is_valid);
  ASSERT_NE(output.find("with 4 SRS symbols, set by srs.max_nof_sym_per_slot and the UL symbols of the TDD special "
                        "slot,"),
            std::string::npos)
      << output;

  // With more symbols than the special slot, max_nof_sym_per_slot sets the count.
  srs_cfg().max_nof_symbols_per_slot = 6;
  output                             = validate_and_capture_output(is_valid);
  ASSERT_NE(output.find("allow up to 48 SRS resources in a slot with 6 SRS symbols, set by srs.max_nof_sym_per_slot,"),
            std::string::npos)
      << output;
}

TEST_F(du_high_srs_config_test, srs_resources_per_slot_count_the_cyclic_shifts_that_tx_comb_2_gives)
{
  // With TX comb 2 there are 8 cyclic shifts, so a cyclic shift reuse factor of 3 gives 4 cyclic shifts: 2 symbol
  // intervals x TX comb 2 x 4 cyclic shifts x sequence ID reuse 2 = 32 SRS resources per slot, not 24.
  srs_cfg().tx_comb                   = 2;
  srs_cfg().cyclic_shift_reuse_factor = 3;
  srs_cfg().sequence_id_reuse_factor  = 2;
  srs_cfg().max_nof_symbols_per_slot  = 2;
  srs_cfg().nof_symbols               = 1;
  bool        is_valid                = false;
  std::string output                  = validate_and_capture_output(is_valid);
  ASSERT_TRUE(is_valid);
  ASSERT_NE(output.find("allow up to 32 SRS resources in a slot"), std::string::npos) << output;

  // A cyclic shift reuse factor of 6 gives 8 cyclic shifts: 1 symbol interval x TX comb 2 x 8 cyclic shifts x sequence
  // ID reuse 2 = 32 SRS resources per slot, not 24.
  srs_cfg().cyclic_shift_reuse_factor = 6;
  srs_cfg().max_nof_symbols_per_slot  = 1;
  output                              = validate_and_capture_output(is_valid);
  ASSERT_TRUE(is_valid);
  ASSERT_NE(output.find("allow up to 32 SRS resources in a slot"), std::string::npos) << output;
}

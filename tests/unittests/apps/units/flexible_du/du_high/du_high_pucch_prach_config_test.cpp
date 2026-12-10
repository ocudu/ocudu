// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "apps/units/flexible_o_du/o_du_high/du_high/du_high_config_cli11_schema.h"
#include "apps/units/flexible_o_du/o_du_high/du_high/du_high_config_translators.h"
#include "apps/units/flexible_o_du/o_du_high/du_high/du_high_config_validator.h"
#include "ocudu/adt/format.h"
#include "ocudu/du/du_cell_config_validation.h"
#include "ocudu/du/du_high/du_high_configuration.h"
#include "ocudu/du/du_update_config_helpers.h"
#include "ocudu/ran/band_helper.h"
#include "ocudu/ran/prach/prach_configuration.h"
#include "ocudu/ran/prach/prach_frequency_mapping.h"
#include "ocudu/ran/prach/prach_preamble_information.h"
#include "ocudu/ran/pucch/pucch_configuration.h"
#include "ocudu/ran/pucch/pucch_info.h"
#include "ocudu/scheduler/config/pucch_resource_generator.h"
#include "ocudu/support/config_parsers.h"
#include <gtest/gtest.h>
#include <sstream>

using namespace ocudu;

namespace {

/// Carrier of a single cell.
struct carrier_params {
  unsigned band;
  unsigned dl_arfcn;
  unsigned scs_khz;
  unsigned bw_mhz;
};

void PrintTo(const carrier_params& params, std::ostream* os)
{
  *os << fmt::format("band=n{} scs={}kHz bw={}MHz", params.band, params.scs_khz, params.bw_mhz);
}

/// Parses a YAML configuration through the CLI11 schema, as the application does, and auto-derives its parameters.
du_high_unit_config parse_config(const std::string& yaml)
{
  CLI::App app{"du_high_pucch_prach_config_test"};
  app.config_formatter(create_yaml_config_parser());
  app.allow_config_extras(CLI::config_extras_mode::error);

  du_high_parsed_config parsed_cfg;
  configure_cli11_with_du_high_config_schema(app, parsed_cfg);

  std::istringstream input(yaml);
  app.parse_from_stream(input);
  autoderive_du_high_parameters_after_parsing(parsed_cfg.config);

  return parsed_cfg.config;
}

class du_high_pucch_prach_config_test : public ::testing::TestWithParam<carrier_params>
{};

/// PRACH configuration of an FDD cell, for which the PRACH frequency start is auto-derived.
struct prach_guardband_params {
  unsigned bw_mhz;
  unsigned prach_config_index;
  unsigned nof_prach_guardbands_rbs;
};

void PrintTo(const prach_guardband_params& params, std::ostream* os)
{
  *os << fmt::format("bw={}MHz prach_config_index={} nof_prach_guardbands_rbs={}",
                     params.bw_mhz,
                     params.prach_config_index,
                     params.nof_prach_guardbands_rbs);
}

class du_high_prach_guardband_config_test : public ::testing::TestWithParam<prach_guardband_params>
{};

} // namespace

/// With the default PUCCH and PRACH parameters, the PRACH and its guardbands fit in between the PUCCH resources.
TEST_P(du_high_pucch_prach_config_test, default_pucch_and_prach_config_is_valid)
{
  const carrier_params&     params = GetParam();
  const du_high_unit_config cfg    = parse_config(fmt::format(R"(
cell_cfg:
  dl_arfcn: {}
  band: {}
  channel_bandwidth_MHz: {}
  common_scs: {}
  pci: 1
)",
                                                           params.dl_arfcn,
                                                           params.band,
                                                           params.bw_mhz,
                                                           params.scs_khz));
  ASSERT_TRUE(validate_du_high_config(cfg));

  const std::vector<odu::du_cell_config> cells = generate_du_cell_config(cfg);
  ASSERT_EQ(cells.size(), 1);
  const validator_result du_check = is_du_cell_config_valid(cells.front(), generate_du_high_config(cfg).ran.sched_cfg);
  EXPECT_TRUE(du_check.has_value()) << (du_check.has_value() ? std::string{} : du_check.error());
}

INSTANTIATE_TEST_SUITE_P(narrow_and_wide_bandwidths,
                         du_high_pucch_prach_config_test,
                         ::testing::Values(carrier_params{78, 650000, 30, 10},
                                           carrier_params{78, 650000, 30, 15},
                                           carrier_params{78, 650000, 30, 20},
                                           carrier_params{78, 650000, 30, 100},
                                           carrier_params{41, 520002, 15, 5},
                                           carrier_params{41, 520002, 15, 10},
                                           carrier_params{3, 368500, 15, 5},
                                           carrier_params{3, 368500, 15, 20}));

class du_high_pucch_f3_srs_config_test : public ::testing::TestWithParam<std::string>
{};

TEST_P(du_high_pucch_f3_srs_config_test, pucch_f3_rbs_fit_the_payload_in_the_symbols_left_by_the_srs)
{
  constexpr unsigned        f3_max_payload_bits = 40;
  const du_high_unit_config cfg                 = parse_config(fmt::format(R"(
cell_cfg:
  dl_arfcn: 650000
  band: 78
  channel_bandwidth_MHz: 100
  common_scs: 30
  pci: 1
  pucch:
    formats: f1_and_f3
    f3_max_payload: {}
    f3_max_code_rate: dot08
  srs:
    type_enabled: {}
    max_nof_sym_per_slot: 4
)",
                                                           f3_max_payload_bits,
                                                           GetParam()));
  ASSERT_TRUE(validate_du_high_config(cfg));

  const std::vector<odu::du_cell_config> cells = generate_du_cell_config(cfg);
  ASSERT_EQ(cells.size(), 1);
  const pucch_resource_builder_params& pucch_cfg = cells.front().ran.init_bwp.pucch.resources;
  ASSERT_TRUE(std::holds_alternative<pucch_f3_params>(pucch_cfg.f2_or_f3_or_f4_params));
  const auto& f3_params = std::get<pucch_f3_params>(pucch_cfg.f2_or_f3_or_f4_params);

  // The PUCCH takes the symbols of the slot that the SRS leaves free.
  const unsigned nof_srs_symbols = cfg.cells_cfg.front().cell.srs_cfg.max_nof_symbols_per_slot;
  const unsigned expected_nof_pucch_symbols =
      NOF_OFDM_SYM_PER_SLOT_NORMAL_CP - (GetParam() == "disabled" ? 0U : nof_srs_symbols);
  ASSERT_EQ(pucch_cfg.max_nof_symbols.value(), expected_nof_pucch_symbols);
  const auto f3_nof_rbs = [&](unsigned nof_symbols) {
    return get_pucch_format3_max_nof_prbs(f3_max_payload_bits,
                                          nof_symbols,
                                          to_float(f3_params.max_code_rate),
                                          false,
                                          f3_params.additional_dmrs,
                                          f3_params.pi2_bpsk);
  };
  // The payload needs a different number of RBs with and without the SRS symbols, so the test detects a mismatch.
  ASSERT_NE(f3_nof_rbs(NOF_OFDM_SYM_PER_SLOT_NORMAL_CP), f3_nof_rbs(NOF_OFDM_SYM_PER_SLOT_NORMAL_CP - nof_srs_symbols));
  EXPECT_EQ(f3_params.max_nof_rbs.value(), f3_nof_rbs(expected_nof_pucch_symbols));
}

INSTANTIATE_TEST_SUITE_P(srs_types,
                         du_high_pucch_f3_srs_config_test,
                         ::testing::Values("disabled", "periodic", "aperiodic"));

TEST_P(du_high_prach_guardband_config_test, auto_derived_prach_and_guardbands_do_not_overlap_pucch)
{
  const prach_guardband_params& params = GetParam();
  const du_high_unit_config     cfg    = parse_config(fmt::format(R"(
cell_cfg:
  dl_arfcn: 368500
  band: 3
  channel_bandwidth_MHz: {}
  common_scs: 15
  pci: 1
  prach:
    prach_config_index: {}
    nof_prach_guardbands_rbs: {}
)",
                                                           params.bw_mhz,
                                                           params.prach_config_index,
                                                           params.nof_prach_guardbands_rbs));
  ASSERT_TRUE(validate_du_high_config(cfg));

  const std::vector<odu::du_cell_config> cells = generate_du_cell_config(cfg);
  ASSERT_EQ(cells.size(), 1);
  const odu::du_cell_config& cell     = cells.front();
  const validator_result     du_check = is_du_cell_config_valid(cell, generate_du_high_config(cfg).ran.sched_cfg);
  ASSERT_TRUE(du_check.has_value()) << du_check.error();

  const auto&               ul_bwp    = cell.ran.ul_cfg_common.init_ul_bwp;
  const rach_config_common& rach_cfg  = ul_bwp.rach_cfg_common.value();
  const prach_configuration prach_cfg = prach_configuration_get(band_helper::get_freq_range(cell.ran.dl_carrier.band),
                                                                band_helper::get_duplex_mode(cell.ran.dl_carrier.band),
                                                                rach_cfg.rach_cfg_generic.prach_config_index);
  ASSERT_TRUE(is_long_preamble(prach_cfg.format));
  const unsigned prach_nof_prbs =
      prach_frequency_mapping_get(get_prach_preamble_long_info(prach_cfg.format).scs, ul_bwp.generic_params.scs)
          .nof_rb_ra;

  const unsigned     bwp_size      = ul_bwp.generic_params.crbs.length();
  const prb_interval no_pucch_prbs = config_helpers::find_largest_prb_interval_without_pucch(
      cell.ran.init_bwp.pucch.resources,
      bwp_size,
      config_helpers::get_dedicated_pucch_rb_start(
          cell.ran.init_bwp.pucch.resources, ul_bwp.pucch_cfg_common->pucch_resource_common, bwp_size));

  // PRBs that the scheduler reserves in the PRACH slots.
  const unsigned prach_start = rach_cfg.rach_cfg_generic.msg1_frequency_start;
  const unsigned prach_stop  = prach_start + rach_cfg.rach_cfg_generic.msg1_fdm * prach_nof_prbs;
  ASSERT_GE(prach_start, params.nof_prach_guardbands_rbs);
  const prb_interval reserved_prbs{prach_start - params.nof_prach_guardbands_rbs,
                                   prach_stop + params.nof_prach_guardbands_rbs};

  EXPECT_GE(reserved_prbs.start(), no_pucch_prbs.start()) << fmt::format(
      "PRACH reserved PRBs {} overlap with the PUCCH resources outside {}", reserved_prbs, no_pucch_prbs);
  EXPECT_LE(reserved_prbs.stop(), no_pucch_prbs.stop()) << fmt::format(
      "PRACH reserved PRBs {} overlap with the PUCCH resources outside {}", reserved_prbs, no_pucch_prbs);
}

TEST_P(du_high_prach_guardband_config_test, prach_guardbands_overlapping_the_pucch_resources_are_rejected)
{
  const prach_guardband_params& params = GetParam();
  const du_high_unit_config     cfg    = parse_config(fmt::format(R"(
cell_cfg:
  dl_arfcn: 368500
  band: 3
  channel_bandwidth_MHz: {}
  common_scs: 15
  pci: 1
  prach:
    prach_config_index: {}
    nof_prach_guardbands_rbs: {}
)",
                                                           params.bw_mhz,
                                                           params.prach_config_index,
                                                           params.nof_prach_guardbands_rbs));
  ASSERT_TRUE(validate_du_high_config(cfg));
  const scheduler_expert_config sched_cfg = generate_du_high_config(cfg).ran.sched_cfg;

  const std::vector<odu::du_cell_config> cells = generate_du_cell_config(cfg);
  ASSERT_EQ(cells.size(), 1);
  odu::du_cell_config       cell         = cells.front();
  const auto&               ul_bwp       = cell.ran.ul_cfg_common.init_ul_bwp;
  auto&                     rach_generic = cell.ran.ul_cfg_common.init_ul_bwp.rach_cfg_common->rach_cfg_generic;
  const prach_configuration prach_cfg = prach_configuration_get(band_helper::get_freq_range(cell.ran.dl_carrier.band),
                                                                band_helper::get_duplex_mode(cell.ran.dl_carrier.band),
                                                                rach_generic.prach_config_index);
  ASSERT_TRUE(is_long_preamble(prach_cfg.format));
  const unsigned prach_nof_prbs =
      rach_generic.msg1_fdm *
      prach_frequency_mapping_get(get_prach_preamble_long_info(prach_cfg.format).scs, ul_bwp.generic_params.scs)
          .nof_rb_ra;

  const unsigned     bwp_size      = ul_bwp.generic_params.crbs.length();
  const prb_interval no_pucch_prbs = config_helpers::find_largest_prb_interval_without_pucch(
      cell.ran.init_bwp.pucch.resources,
      bwp_size,
      config_helpers::get_dedicated_pucch_rb_start(
          cell.ran.init_bwp.pucch.resources, ul_bwp.pucch_cfg_common->pucch_resource_common, bwp_size));
  const unsigned guardband = params.nof_prach_guardbands_rbs;
  ASSERT_GE(no_pucch_prbs.length(), prach_nof_prbs + 2 * guardband);

  // The lower guardband starts right above the lower PUCCH resources.
  rach_generic.msg1_frequency_start = no_pucch_prbs.start() + guardband;
  EXPECT_TRUE(is_du_cell_config_valid(cell, sched_cfg).has_value());

  // The lower guardband overlaps the highest PRB of the lower PUCCH resources, while the PRACH itself does not.
  rach_generic.msg1_frequency_start = no_pucch_prbs.start() + guardband - 1;
  EXPECT_FALSE(is_du_cell_config_valid(cell, sched_cfg).has_value());

  // The upper guardband ends right below the upper PUCCH resources.
  rach_generic.msg1_frequency_start = no_pucch_prbs.stop() - prach_nof_prbs - guardband;
  EXPECT_TRUE(is_du_cell_config_valid(cell, sched_cfg).has_value());

  // The upper guardband overlaps the lowest PRB of the upper PUCCH resources, while the PRACH itself does not.
  rach_generic.msg1_frequency_start = no_pucch_prbs.stop() - prach_nof_prbs - guardband + 1;
  EXPECT_FALSE(is_du_cell_config_valid(cell, sched_cfg).has_value());
}

INSTANTIATE_TEST_SUITE_P(long_prach_formats,
                         du_high_prach_guardband_config_test,
                         ::testing::Values(prach_guardband_params{10, 0, 3},
                                           prach_guardband_params{10, 16, 3},
                                           prach_guardband_params{10, 27, 3},
                                           prach_guardband_params{20, 16, 1},
                                           prach_guardband_params{20, 16, 3},
                                           prach_guardband_params{20, 27, 5}));

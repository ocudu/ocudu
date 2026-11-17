// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "apps/units/flexible_o_du/split_7_2/helpers/ru_ofh_config.h"
#include "apps/units/flexible_o_du/split_7_2/helpers/ru_ofh_config_cli11_schema.h"
#include "apps/units/flexible_o_du/split_7_2/helpers/ru_ofh_config_validator.h"
#include "ocudu/support/config_parsers.h"
#include "CLI/CLI11.hpp"
#include <gtest/gtest.h>
#include <sstream>

using namespace ocudu;

namespace {

/// Parses a single cell Open Fronthaul configuration with the given extra lines in the base cell section.
ru_ofh_unit_config parse_ru_ofh_config(const std::string& base_cell_lines)
{
  ru_ofh_unit_parsed_config cfg;

  CLI::App app("ru_ofh_config_validator_test");
  app.config_formatter(create_yaml_config_parser());
  app.allow_config_extras(CLI::config_extras_mode::capture);
  configure_cli11_with_ru_ofh_config_schema(app, cfg);

  // IQ scaling has no default, and the rest of the defaults form a valid configuration.
  std::istringstream ss("ru_ofh:\n  iq_scaling: 0.4\n" + base_cell_lines + "  cells:\n    - network_interface: eth0\n");
  app.parse_from_stream(ss);

  return cfg.config;
}

/// Returns a single antenna 30 kHz cell with the given SS/PBCH blocks, PRACH time-domain occasions and SS/PBCH blocks
/// per PRACH occasion.
ru_ofh_cell_validation_config make_cell(unsigned               nof_ssb_beams,
                                        unsigned               nof_prach_td_occasions,
                                        ssb_per_rach_occasions nof_ssb_per_ro = ssb_per_rach_occasions::one)
{
  return ru_ofh_cell_validation_config{.scs                    = subcarrier_spacing::kHz30,
                                       .tx_ant_topology        = antenna_topology::one_port,
                                       .nof_antennas_dl        = 1,
                                       .nof_antennas_ul        = 1,
                                       .nof_prach_ports        = 1,
                                       .nof_ssb_beams          = nof_ssb_beams,
                                       .nof_prach_td_occasions = nof_prach_td_occasions,
                                       .nof_ssb_per_ro         = nof_ssb_per_ro};
}

} // namespace

TEST(ru_ofh_config_validator_test, single_ssb_with_time_multiplexed_occasions_is_valid_without_the_switch)
{
  const ru_ofh_unit_config            config = parse_ru_ofh_config("");
  const ru_ofh_cell_validation_config cell   = make_cell(1, 6);

  ASSERT_TRUE(validate_ru_ofh_config(config, {&cell, 1}));
}

TEST(ru_ofh_config_validator_test, several_ssbs_with_time_multiplexed_occasions_require_the_switch)
{
  const ru_ofh_cell_validation_config cell = make_cell(2, 6);

  ASSERT_FALSE(validate_ru_ofh_config(parse_ru_ofh_config(""), {&cell, 1}));
  ASSERT_TRUE(validate_ru_ofh_config(parse_ru_ofh_config("  prach_multiple_td_occasions: true\n"), {&cell, 1}));
}

TEST(ru_ofh_config_validator_test, several_ssbs_in_the_first_occasion_are_valid_without_the_switch)
{
  const ru_ofh_unit_config config = parse_ru_ofh_config("");

  // Every SS/PBCH block maps to the first PRACH occasion when they all fit in one occasion.
  for (ssb_per_rach_occasions nof_ssb_per_ro : {ssb_per_rach_occasions::two, ssb_per_rach_occasions::eight}) {
    const ru_ofh_cell_validation_config cell = make_cell(2, 6, nof_ssb_per_ro);
    ASSERT_TRUE(validate_ru_ofh_config(config, {&cell, 1}));
  }

  // Four SS/PBCH blocks spill over two per occasion into the second occasion.
  const ru_ofh_cell_validation_config cell = make_cell(4, 6, ssb_per_rach_occasions::two);
  ASSERT_FALSE(validate_ru_ofh_config(config, {&cell, 1}));
}

TEST(ru_ofh_config_validator_test, switch_requires_the_prach_control_plane)
{
  const ru_ofh_cell_validation_config cell = make_cell(1, 6);

  // Without the PRACH Control-Plane the configuration is valid, until the switch is enabled.
  ASSERT_TRUE(validate_ru_ofh_config(parse_ru_ofh_config("  is_prach_cp_enabled: false\n"), {&cell, 1}));
  ASSERT_FALSE(validate_ru_ofh_config(
      parse_ru_ofh_config("  is_prach_cp_enabled: false\n  prach_multiple_td_occasions: true\n"), {&cell, 1}));
}

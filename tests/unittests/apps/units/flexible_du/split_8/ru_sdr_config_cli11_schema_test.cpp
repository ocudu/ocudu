// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "apps/units/flexible_o_du/split_8/helpers/ru_sdr_config.h"
#include "apps/units/flexible_o_du/split_8/helpers/ru_sdr_config_cli11_schema.h"
#include "apps/units/flexible_o_du/split_8/helpers/ru_sdr_config_yaml_writer.h"
#include "ocudu/support/config_parsers.h"
#include "CLI/CLI11.hpp"
#include <gtest/gtest.h>
#include <sstream>

using namespace ocudu;

namespace {

/// Name of the custom section of the tests.
const std::string custom_section = "ru_custom";

/// Parses the given YAML text with the SDR Radio Unit schema registered in the given section, and autoderives the
/// parameters.
ru_sdr_unit_config parse_ru_sdr_config(const std::string& yaml_text, std::string_view section_name)
{
  ru_sdr_unit_config cfg;

  CLI::App app("ru_sdr_config_cli11_schema_test");
  app.config_formatter(create_yaml_config_parser());
  app.allow_config_extras(CLI::config_extras_mode::error);
  configure_cli11_with_ru_sdr_config_schema(app, cfg, section_name);

  std::istringstream ss(yaml_text);
  app.parse_from_stream(ss);
  autoderive_ru_sdr_parameters_after_parsing(app, cfg, 1, section_name);

  return cfg;
}

} // namespace

TEST(ru_sdr_config_cli11_schema_test, reads_the_parameters_from_the_given_section)
{
  ru_sdr_unit_config cfg =
      parse_ru_sdr_config(custom_section + ":\n  srate: 23.04\n  device_driver: uhd\n  tx_gain: 31\n", custom_section);

  EXPECT_DOUBLE_EQ(cfg.srate_MHz, 23.04);
  EXPECT_EQ(cfg.device_driver, "uhd");
  EXPECT_DOUBLE_EQ(cfg.tx_gain_dB, 31.0);
}

TEST(ru_sdr_config_cli11_schema_test, does_not_register_the_default_section_with_a_custom_name)
{
  EXPECT_THROW(parse_ru_sdr_config("ru_sdr:\n  srate: 23.04\n", custom_section), CLI::ConfigError);
}

TEST(ru_sdr_config_cli11_schema_test, keeps_the_common_sections_at_the_top_level)
{
  ru_sdr_unit_config cfg = parse_ru_sdr_config(custom_section + ":\n  srate: 23.04\n"
                                                                "log:\n  radio_level: debug\n"
                                                                "metrics:\n  layers:\n    enable_ru: true\n",
                                               custom_section);

  EXPECT_EQ(cfg.loggers.radio_level, ocudulog::basic_levels::debug);
  EXPECT_TRUE(cfg.metrics_cfg.enable_ru_metrics);
}

TEST(ru_sdr_config_cli11_schema_test, autoderives_the_gains_from_the_given_section)
{
  // With the ZMQ driver, the gains that are not configured default to 0 dB.
  ru_sdr_unit_config cfg =
      parse_ru_sdr_config(custom_section + ":\n  device_driver: zmq\n  tx_gain: 10\n", custom_section);

  EXPECT_DOUBLE_EQ(cfg.tx_gain_dB, 10.0);
  EXPECT_DOUBLE_EQ(cfg.rx_gain_dB, 0.0);
}

TEST(ru_sdr_config_cli11_schema_test, writes_the_parameters_in_the_given_section)
{
  ru_sdr_unit_config cfg = parse_ru_sdr_config(custom_section + ":\n  srate: 23.04\n", custom_section);

  YAML::Node node;
  fill_ru_sdr_config_in_yaml_schema(node, cfg, custom_section);

  ASSERT_TRUE(node[custom_section]);
  EXPECT_DOUBLE_EQ(node[custom_section]["srate"].as<double>(), 23.04);
  EXPECT_FALSE(node["ru_sdr"]);
  EXPECT_TRUE(node["log"]);
}

TEST(ru_sdr_config_cli11_schema_test, uses_the_ru_sdr_section_by_default)
{
  ru_sdr_unit_config cfg;

  CLI::App app("ru_sdr_config_cli11_schema_test");
  app.config_formatter(create_yaml_config_parser());
  app.allow_config_extras(CLI::config_extras_mode::error);
  configure_cli11_with_ru_sdr_config_schema(app, cfg);

  std::istringstream ss("ru_sdr:\n  srate: 23.04\n");
  app.parse_from_stream(ss);

  YAML::Node node;
  fill_ru_sdr_config_in_yaml_schema(node, cfg);

  EXPECT_DOUBLE_EQ(cfg.srate_MHz, 23.04);
  ASSERT_TRUE(node["ru_sdr"]);
  EXPECT_DOUBLE_EQ(node["ru_sdr"]["srate"].as<double>(), 23.04);
}

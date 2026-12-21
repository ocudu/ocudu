// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "logger_appconfig_cli11_schema.h"
#include "logger_appconfig.h"
#include "logger_appconfig_cli11_utils.h"
#include "ocudu/support/cli11_utils.h"

using namespace ocudu;

static void configure_cli11_log_args(CLI::App& app, logger_appconfig& log_params)
{
  auto config_level_check = [](const std::string& value) -> std::string {
    if (auto level = ocudulog::str_to_basic_level(value); !level.has_value() ||
                                                          level.value() == ocudulog::basic_levels::error ||
                                                          level.value() == ocudulog::basic_levels::warning) {
      return "Log level value not supported. Accepted values [none,info,debug]";
    }

    return {};
  };

  add_option(app, "--filename", log_params.filename, "Log file output path")->capture_default_str();

  app_helpers::add_log_option(
      app, log_params.all_level, "--all_level", "Default log level for PHY, MAC, RLC, PDCP, RRC, SDAP, NGAP and GTPU");
  app_helpers::add_log_option(
      app,
      log_params.lib_level,
      "--lib_level",
      "Log level for components outside the protocol layers: SCTP/UDP gateways, IO broker, PCAP and ASN.1");
  app_helpers::add_log_option(app, log_params.e2ap_level, " --e2ap_level", "E2AP log level");

  add_option_function<std::string>(
      app, " --config_level", app_helpers::capture_log_level_function(log_params.config_level), "Config log level")
      ->default_str(ocudulog::basic_level_to_string(log_params.config_level))
      ->check(config_level_check);
  add_option(app,
             "--hex_max_size",
             log_params.hex_max_size,
             "Maximum number of bytes to print in hex (zero for no hex dumps, -1 for unlimited bytes)")
      ->capture_default_str()
      ->range(-1, 1024);
  add_option(app,
             "--flush_app_banner",
             log_params.flush_app_banner,
             "Flush the logger when writing the application start and stop banners (not applicable to du_low)")
      ->capture_default_str();
  // Post-parsing callback. This allows us to set the log level to "all" level, if no level is provided.
  app.callback([&]() {
    // Do nothing when all_level is not defined or it is defined as warning.
    if (app.count("--all_level") == 0 || log_params.all_level == ocudulog::basic_levels::warning) {
      return;
    }

    const auto options = app.get_options();
    for (auto* option : options) {
      // Skip all_level option and unrelated options to log level.
      if (option->check_name("--all_level") || option->get_single_name().find("level") == std::string::npos) {
        continue;
      }

      // Do nothing if option is present.
      if (option->count()) {
        continue;
      }

      // Config logger have only subset of levels.
      if (option->check_name("--config_level")) {
        if (log_params.all_level == ocudulog::basic_levels::error) {
          option->default_val<std::string>("none");
          continue;
        }
      }

      // Skip setting options that are not directly related to the stack.
      if (option->check_name("--lib_level")) {
        continue;
      }

      option->default_val<std::string>(ocudulog::basic_level_to_string(log_params.all_level));
    }
  });
}

void ocudu::configure_cli11_with_logger_appconfig_schema(CLI::App& app, logger_appconfig& config)
{
  // Logging section.
  CLI::App* log_subcmd = add_subcommand(app, "log", "Logging configuration")->configurable();
  configure_cli11_log_args(*log_subcmd, config);
}

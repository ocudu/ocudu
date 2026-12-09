// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "CLI/CLI11.hpp"

namespace ocudu {

class ru_plugin;
struct dynamic_o_du_unit_config;

/// \brief Configures the given CLI11 application with the dynamic O-RAN DU unit configuration schema.
///
/// It includes the configuration sections of the given Radio Unit plugin.
void configure_cli11_with_dynamic_o_du_unit_config_schema(CLI::App&                 app,
                                                          dynamic_o_du_unit_config& parsed_cfg,
                                                          ru_plugin&                plugin);

/// Auto derive dynamic O-RAN DU parameters after the parsing.
void autoderive_dynamic_o_du_parameters_after_parsing(CLI::App&                 app,
                                                      dynamic_o_du_unit_config& parsed_cfg,
                                                      ru_plugin&                plugin);

} // namespace ocudu

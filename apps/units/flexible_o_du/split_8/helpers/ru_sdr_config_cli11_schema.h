// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "CLI/CLI11.hpp"
#include <string_view>

namespace ocudu {

struct ru_sdr_unit_config;

/// \brief Configures the given CLI11 application with the SDR RU configuration schema.
///
/// The SDR Radio Unit parameters are registered in the section with the given name. The logging, expert execution,
/// metrics and tracing parameters are registered in their common sections.
void configure_cli11_with_ru_sdr_config_schema(CLI::App&           app,
                                               ru_sdr_unit_config& parsed_cfg,
                                               std::string_view    section_name = "ru_sdr");

/// \brief Auto derive SDR Radio Unit parameters after the parsing.
///
/// The SDR Radio Unit parameters are read from the section with the given name.
void autoderive_ru_sdr_parameters_after_parsing(CLI::App&           app,
                                                ru_sdr_unit_config& parsed_cfg,
                                                unsigned            nof_cells,
                                                std::string_view    section_name = "ru_sdr");

} // namespace ocudu

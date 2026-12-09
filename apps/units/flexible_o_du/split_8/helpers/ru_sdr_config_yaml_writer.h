// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include <string_view>
#include <yaml-cpp/yaml.h>

namespace ocudu {

struct ru_sdr_unit_config;

/// \brief Fills the given node with the SDR RU configuration values.
///
/// The SDR Radio Unit parameters are written in the section with the given name. The logging, expert execution,
/// metrics and tracing parameters are written in their common sections.
void fill_ru_sdr_config_in_yaml_schema(YAML::Node&               node,
                                       const ru_sdr_unit_config& config,
                                       std::string_view          section_name = "ru_sdr");

} // namespace ocudu

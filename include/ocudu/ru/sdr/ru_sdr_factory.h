// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ru/ru.h"
#include "ocudu/ru/ru_controller.h"
#include <memory>

namespace ocudu {

struct ru_sdr_configuration;
struct ru_sdr_dependencies;
struct ru_sdr_controller_config;
struct ru_sdr_controller_dependencies;

/// Returns an SDR Radio Unit using the given configuration.
std::unique_ptr<radio_unit> create_sdr_ru(const ru_sdr_configuration& config, const ru_sdr_dependencies& dependencies);

/// \brief Creates the controller of an SDR Radio Unit.
///
/// The controller starts and stops the radio and the lower PHY sectors. It also gives access to the gain, carrier
/// frequency offset, center frequency and transmit time offset controls, as far as the radio and the lower PHY support
/// them.
std::unique_ptr<ru_controller> create_sdr_ru_controller(const ru_sdr_controller_config&       config,
                                                        const ru_sdr_controller_dependencies& dependencies);

} // namespace ocudu

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/du/du_cell_config.h"
#include "ocudu/support/config/validator_result.h"

namespace ocudu {

struct scheduler_expert_config;

namespace odu {

/// \brief Checks whether the provided DU cell configuration is valid.
///
/// \param cell_cfg DU cell configuration.
/// \param sched_cfg Scheduler expert configuration of the DU.
/// \return in case an invalid parameter is detected, returns a string containing an error message.
validator_result is_du_cell_config_valid(const du_cell_config& cell_cfg, const scheduler_expert_config& sched_cfg);

} // namespace odu
} // namespace ocudu

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/adt/expected.h"
#include "ocudu/scheduler/config/ran_cell_config.h"
#include "ocudu/scheduler/rrm/cell_rrm_config.h"
#include <optional>

namespace ocudu {

/// \brief Checks that the cell's periodic resources (SSB, CSI-RS, DL-PRS, etc.) do not collide with each other in
/// time and frequency, and that they comply with the cell's TDD DL-UL pattern, if configured.
/// \param[in] cell_srs SRS of the cell, as \ref make_cell_srs_rrm_config computes it. Absent if the cell has no SRS.
error_type<std::string> check_periodic_resource_collisions(const ran_cell_config&                    ran,
                                                           const std::optional<cell_srs_rrm_config>& cell_srs);

} // namespace ocudu

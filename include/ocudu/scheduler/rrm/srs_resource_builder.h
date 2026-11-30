// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/positioning/srs_resource.h"
#include "ocudu/scheduler/rrm/cell_rrm_config.h"
#include "ocudu/scheduler/rrm/ue_rrm_config.h"

namespace ocudu {

/// \brief Returns the placeholder SRS configuration of the cell, for the UEs of a cell without SRS.
///
/// It is an aperiodic SRS resource set with one resource, which the DU never triggers.
cell_srs_rrm_config make_placeholder_cell_srs_rrm_config();

/// \brief Builds the SRS resource of a UE from the SRS resources that the RRM allocates to it.
///
/// The SRS frequency hopping is disabled and the SRS occupies all the RBs of its bandwidth, as per TS 38.211,
/// Section 6.4.1.4.3.
srs_resource make_ue_srs_resource(const cell_srs_rrm_config& cell, const ue_srs_rrm_config& ue);

} // namespace ocudu

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/srs/srs_configuration.h"
#include "ocudu/scheduler/rrm/cell_rrm_config.h"
#include "ocudu/scheduler/rrm/ue_rrm_config.h"
#include <optional>

namespace ocudu {

/// \brief Returns the SRS of the cell that the UEs of a cell without SRS use.
///
/// It is an aperiodic SRS with one resource, which the DU never triggers.
cell_srs_rrm_config make_placeholder_cell_srs_rrm_config();

/// \brief Builds the SRS-Config of a UE from the SRS resources that the RRM allocates to it.
///
/// The UE has one SRS resource set with the usage "codebook", with one SRS resource. The PUSCH of the UE uses the
/// codebook-based transmission, thus it needs that resource set, even if the cell does not use SRS. In that case, the
/// UE gets a placeholder resource that the DU never triggers.
///
/// \param[in] cell SRS of the cell. Absent if the cell has no SRS.
/// \param[in] ue SRS resource of the UE. It is absent if and only if the cell has no SRS. If it is absent, the
/// placeholder resource has one port.
srs_config make_ue_srs_config(const std::optional<cell_srs_rrm_config>& cell,
                              const std::optional<ue_srs_rrm_config>&   ue);

} // namespace ocudu

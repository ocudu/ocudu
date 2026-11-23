// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/scheduler/config/ran_cell_config.h"
#include "ocudu/scheduler/rrm/cell_rrm_config.h"
#include "ocudu/scheduler/rrm/ue_rrm_config.h"
#include <memory>
#include <optional>

namespace ocudu {

/// \brief Policy that gives the SRS resources of a cell to its UEs.
///
/// There is one policy per cell. It is built from the SRS of the cell, which \ref make_cell_srs_rrm_config computes.
class srs_cell_rrm_policy
{
public:
  srs_cell_rrm_policy()          = default;
  virtual ~srs_cell_rrm_policy() = default;

  srs_cell_rrm_policy(const srs_cell_rrm_policy&)            = delete;
  srs_cell_rrm_policy& operator=(const srs_cell_rrm_policy&) = delete;

  /// \brief Gives the UE an SRS resource of the cell.
  /// \return false if the cell has no SRS resource left for the UE.
  virtual bool alloc(ue_srs_rrm_config& ue_srs) = 0;

  /// Returns the SRS resources of the UE to the cell.
  virtual void dealloc(const ue_srs_rrm_config& ue_srs) = 0;

  /// Returns the number of UEs that can still get an SRS resource in the cell.
  virtual unsigned nof_free() const = 0;
};

/// \brief Creates the SRS policy of a cell.
/// \param[in] cell_srs SRS of the cell. Absent if the cell has no SRS, in which case the UEs get no SRS resource.
std::unique_ptr<srs_cell_rrm_policy> create_srs_cell_rrm_policy(const ran_cell_config&                    cell_cfg,
                                                                const std::optional<cell_srs_rrm_config>& cell_srs);

} // namespace ocudu

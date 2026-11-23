// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/du_types.h"
#include <optional>

namespace ocudu {

struct cell_srs_rrm_config;
struct ran_cell_config;
struct ue_cell_config;

/// This abstract class defines the methods that the SRS resource manager must implement. The implementation of this
/// class defines different policies for the SRS allocation.
class srs_resource_manager
{
public:
  virtual ~srs_resource_manager() = default;

  /// \brief Add resources for a new DU cell.
  /// \param[in] cell_srs SRS of the cell. Absent if the cell has no SRS.
  virtual void add_cell(du_cell_index_t                           cell_idx,
                        const ran_cell_config&                    cell_cfg,
                        const std::optional<cell_srs_rrm_config>& cell_srs) = 0;

  /// \brief Allocate SRS resources for a given UE. The resources are stored in \c ue_rrm_config::srs of the UE.
  /// \return true if allocation was successful.
  virtual bool alloc_resources(ue_cell_config& ue_cell_cfg) = 0;

  /// \brief Deallocate the SRS resources for a given UE and return the used resource to the common pool.
  /// \remark Call it only for a UE whose \c alloc_resources call succeeded.
  virtual void dealloc_resources(const ue_cell_config& ue_cell_cfg) = 0;

  /// Gets the current number of free SRS resource ID and offset pairs.
  virtual unsigned get_nof_srs_free_res_offsets(du_cell_index_t cell_idx) const = 0;
};

} // namespace ocudu

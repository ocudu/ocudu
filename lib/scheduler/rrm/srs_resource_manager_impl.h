// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/adt/slotted_array.h"
#include "ocudu/scheduler/rrm/srs_resource_manager.h"
#include <memory>

namespace ocudu {

class srs_cell_rrm_policy;

/// SRS resource manager that applies to each cell the SRS policy of the cell's SRS type.
class srs_resource_manager_impl final : public srs_resource_manager
{
public:
  srs_resource_manager_impl();
  ~srs_resource_manager_impl() override;

  void add_cell(du_cell_index_t                           cell_idx,
                const ran_cell_config&                    cell_cfg,
                const std::optional<cell_srs_rrm_config>& cell_srs) override;

  bool alloc_resources(ue_cell_config& ue_cell_cfg) override;

  void dealloc_resources(const ue_cell_config& ue_cell_cfg) override;

  unsigned get_nof_srs_free_res_offsets(du_cell_index_t cell_idx) const override;

private:
  struct cell_context {
    // Whether the cell has SRS. The UEs of a cell without SRS have no SRS resource.
    bool has_srs;
    // SRS policy of the cell.
    std::unique_ptr<srs_cell_rrm_policy> policy;
  };

  // SRS of each cell of the DU.
  slotted_id_table<du_cell_index_t, cell_context, MAX_NOF_DU_CELLS> cells;
};

} // namespace ocudu

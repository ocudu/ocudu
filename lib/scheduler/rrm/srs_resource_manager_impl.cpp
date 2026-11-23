// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "srs_resource_manager_impl.h"
#include "srs_cell_rrm_policy.h"
#include "ocudu/scheduler/scheduler_configurator.h"

using namespace ocudu;

srs_resource_manager_impl::srs_resource_manager_impl()  = default;
srs_resource_manager_impl::~srs_resource_manager_impl() = default;

void srs_resource_manager_impl::add_cell(du_cell_index_t                           cell_idx,
                                         const ran_cell_config&                    cell_cfg,
                                         const std::optional<cell_srs_rrm_config>& cell_srs)
{
  ocudu_assert(not cells.contains(cell_idx), "Cell index={} already configured", cell_idx);
  cells.emplace(
      cell_idx,
      cell_context{.has_srs = cell_srs.has_value(), .policy = create_srs_cell_rrm_policy(cell_cfg, cell_srs)});
}

bool srs_resource_manager_impl::alloc_resources(ue_cell_config& ue_cell_cfg)
{
  ocudu_assert(not ue_cell_cfg.rrm.srs.has_value(), "The UE already has an SRS resource");
  cell_context& cell = cells[ue_cell_cfg.serv_cell_cfg.cell_index];

  // A UE of a cell without SRS gets no SRS resource.
  if (not cell.has_srs) {
    return true;
  }

  ue_srs_rrm_config ue_srs;
  if (not cell.policy->alloc(ue_srs)) {
    return false;
  }
  ue_cell_cfg.rrm.srs = ue_srs;
  return true;
}

void srs_resource_manager_impl::dealloc_resources(const ue_cell_config& ue_cell_cfg)
{
  cell_context& cell = cells[ue_cell_cfg.serv_cell_cfg.cell_index];
  if (not cell.has_srs) {
    return;
  }
  ocudu_assert(ue_cell_cfg.rrm.srs.has_value(), "The UE has no SRS resource to deallocate");
  cell.policy->dealloc(ue_cell_cfg.rrm.srs.value());
}

unsigned srs_resource_manager_impl::get_nof_srs_free_res_offsets(du_cell_index_t cell_idx) const
{
  return cells[cell_idx].policy->nof_free();
}

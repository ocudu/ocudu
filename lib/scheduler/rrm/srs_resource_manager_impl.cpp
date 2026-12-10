// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "srs_resource_manager_impl.h"
#include "srs_cell_rrm_policy.h"
#include "ocudu/scheduler/config/serving_cell_config_factory.h"

using namespace ocudu;

srs_resource_manager_impl::srs_resource_manager_impl()  = default;
srs_resource_manager_impl::~srs_resource_manager_impl() = default;

void srs_resource_manager_impl::add_cell(du_cell_index_t cell_idx, const ran_cell_config& cell_cfg)
{
  ocudu_assert(not cells.contains(cell_idx), "Cell index={} already configured", cell_idx);
  cells.emplace(cell_idx, create_srs_cell_rrm_policy(cell_cfg));
}

bool srs_resource_manager_impl::alloc_resources(ue_cell_config& ue_cell_cfg)
{
  auto& serv_cell_cfg = ue_cell_cfg.serv_cell_cfg;
  ocudu_assert(serv_cell_cfg.ul_config.has_value() and not serv_cell_cfg.ul_config->init_ul_bwp.srs_cfg.has_value(),
               "UE UL config should be non-empty but with an empty SRS config");
  srs_cell_rrm_policy& policy = *cells[serv_cell_cfg.cell_index];

  // Every SRS policy starts from the default SRS configuration of the cell.
  auto& ue_srs_cfg = serv_cell_cfg.ul_config->init_ul_bwp.srs_cfg;
  if (not policy.alloc(ue_srs_cfg.emplace(policy.get_common().default_srs_cfg))) {
    // On failure, the UE keeps no SRS configuration.
    ue_srs_cfg.reset();
    return false;
  }
  return true;
}

void srs_resource_manager_impl::dealloc_resources(const ue_cell_config& ue_cell_cfg)
{
  const auto& serv_cell_cfg = ue_cell_cfg.serv_cell_cfg;
  cells[serv_cell_cfg.cell_index]->dealloc(serv_cell_cfg.ul_config->init_ul_bwp.srs_cfg.value());
}

unsigned srs_resource_manager_impl::get_nof_srs_free_res_offsets(du_cell_index_t cell_idx) const
{
  return cells[cell_idx]->nof_free();
}

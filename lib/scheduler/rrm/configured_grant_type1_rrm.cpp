// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/scheduler/rrm/configured_grant_type1_rrm.h"
#include "ocudu/adt/format.h"
#include "ocudu/ran/resource_allocation/resource_allocation_frequency.h"
#include "ocudu/ran/slot_pdu_capacity_constants.h"
#include "ocudu/scheduler/config/pucch_guardbands.h"
#include "ocudu/scheduler/config/ran_cell_config_helper.h"
#include "ocudu/scheduler/scheduler_configurator.h"
#include "ocudu/scheduler/support/rb_helper.h"

using namespace ocudu;

// Builds the CG allocation grid: one CRB bitmap per slot offset within the CG period, pre-filled with the CRBs taken
// by the PUCCH guardbands.
// NOTE: the grid does not mark the PRACH occasions. The slot offsets that collide with one, as well as those that are
// not full-UL slots, are left out of cell_context::usable_cg_offsets and therefore never allocated.
static std::vector<crb_bitmap> build_alloc_grid(const ran_cell_config& cell_cfg)
{
  ocudu_assert(cell_cfg.init_bwp.cg_cfg.has_value(), "Configured Grant must be configured");
  const auto cg_period_sl = static_cast<unsigned>(cell_cfg.init_bwp.cg_cfg.value().periodicity);

  const crb_bitmap pucch_crbs = compute_pucch_crbs(cell_cfg);
  ocudu_assert(pucch_crbs.size() == cell_cfg.ul_cfg_common.init_ul_bwp.generic_params.crbs.length(),
               "PUCCH CRB bitmap size mismatch with BWP size");

  return std::vector<crb_bitmap>(cg_period_sl, pucch_crbs);
}

configured_grant_type1_rrm::cell_context::cell_context(const ran_cell_config&    cell_cfg_,
                                                       const cell_cg_rrm_config& cell_cg_) :
  cell_cfg(cell_cfg_),
  cell_cg(cell_cg_),
  usable_cg_offsets(config_helpers::compute_cg_usable_slot_offsets(cell_cfg_)),
  cg_alloc_grid(build_alloc_grid(cell_cfg_)),
  nof_rbs_allocated(cg_alloc_grid.size(), 0U),
  nof_ues_allocated(cg_alloc_grid.size(), 0U)
{
}

std::optional<unsigned> configured_grant_type1_rrm::cell_context::find_optimal_cg_offset() const
{
  const unsigned max_cg_rbs = cell_cfg.init_bwp.cg_cfg.value().max_nof_cell_cg_rbs;

  // Pick the usable offset with the fewest RBs already used for CG. The offsets are in increasing order, and the
  // comparison is strict, so ties are broken in favour of the earliest offset.
  std::optional<unsigned> optimal_offset;
  for (unsigned offset : usable_cg_offsets) {
    // Not enough room left at this offset to fit one more UE.
    if (nof_rbs_allocated[offset] + cell_cg.nof_rbs_per_ue > max_cg_rbs or cg_alloc_grid[offset].all()) {
      continue;
    }
    // All the UEs placed on this offset recur on the same slots of the CG slot wheel, whose per-slot list is bounded.
    // The RB budget above does not imply this one: with a small grant at a high MCS, nof_rbs_per_ue is a few PRBs and
    // max_nof_cell_cg_rbs fits far more UEs than the wheel can hold.
    if (nof_ues_allocated[offset] >= MAX_CG_PUSCH_PDUS_PER_SLOT) {
      continue;
    }
    if (not optimal_offset.has_value() or nof_rbs_allocated[offset] < nof_rbs_allocated[optimal_offset.value()]) {
      optimal_offset = offset;
    }
  }

  return optimal_offset;
}

void configured_grant_type1_rrm::add_cell(du_cell_index_t           cell_idx,
                                          const ran_cell_config&    cell_cfg,
                                          const cell_cg_rrm_config& cell_cg)
{
  // NOTE: the consistency of the CG parameters (i.e. that the number of RBs required per UE does not exceed the
  // maximum number of RBs reserved for CG in the cell) is enforced by the DU cell configuration validator, before it is
  // fed to this function.
  cells.emplace(cell_idx, cell_cfg, cell_cg);
}

void configured_grant_type1_rrm::rem_cell(du_cell_index_t cell_idx)
{
  cells.erase(cell_idx);
}

// The logic of this class to assign the CG resources is to first select the offset with the minimum number of RBs used
// for CG. Once the offset is chosen, the class allocates a set of contiguous RBs to the UE.
bool configured_grant_type1_rrm::build_ue_cg_config(ue_cell_config& ue_cell_cfg)
{
  // Skip cells without CG configured (not registered in the CG resource manager).
  if (not cells.contains(ue_cell_cfg.serv_cell_cfg.cell_index)) {
    return true;
  }

  auto&                  cell     = cells[ue_cell_cfg.serv_cell_cfg.cell_index];
  const ran_cell_config& cell_cfg = cell.cell_cfg;

  // Nothing to build for a UE with no UL configuration, which cannot carry a CG at all.
  //
  // Nothing to build either for a UE that already holds a CG allocation: it already has RBs reserved for it in the
  // grid, and allocating a second one would overwrite the offset and VRBs recorded in the UE config, leaving the RBs
  // of the first allocation marked in cg_alloc_grid for good, as reset_ue_cg_config() can only release what the UE
  // config still points at.
  if (not ue_cell_cfg.serv_cell_cfg.ul_config.has_value() or ue_cell_cfg.rrm.cg.has_value()) {
    return true;
  }

  // Find the optimal CG offset (the offset with the min number of RBs for CG).
  const std::optional<unsigned> offset = cell.find_optimal_cg_offset();
  if (offset == std::nullopt) {
    return false;
  }
  const unsigned offset_val = offset.value();

  // Choose RBs.
  crb_interval cg_rbs =
      rb_helper::find_empty_interval_of_length(cell.cg_alloc_grid[offset_val], cell.cell_cg.nof_rbs_per_ue);

  if (cg_rbs.length() < cell.cell_cg.nof_rbs_per_ue) {
    return false;
  }

  // After this point, the allocation cannot fail.

  // Set the allocated offset and RBs in the configured grant of the UE.
  const unsigned bwp_crb_start = cell_cfg.ul_cfg_common.init_ul_bwp.generic_params.crbs.start();
  ue_cell_cfg.rrm.cg.emplace(ue_cg_rrm_config{
      .cg_offset = offset_val,
      .vrbs      = rb_helper::crb_to_vrb_ul_non_interleaved(
          crb_interval{cg_rbs.start() + bwp_crb_start, cg_rbs.stop() + bwp_crb_start}, bwp_crb_start)});
  // NOTE: CS-RNTI is allocated by the MAC layer's RNTI manager during UE reconfiguration and stored back via
  // set_cs_rnti().

  // Register the used resources in the grid and counters.
  cell.nof_rbs_allocated[offset_val] += cg_rbs.length();
  ++cell.nof_ues_allocated[offset_val];
  cell.cg_alloc_grid[offset_val].fill(cg_rbs.start(), cg_rbs.stop());

  return true;
}

void configured_grant_type1_rrm::reset_ue_cg_config(ue_cell_config& ue_cell_cfg)
{
  if (not cells.contains(ue_cell_cfg.serv_cell_cfg.cell_index)) {
    return;
  }
  if (not ue_cell_cfg.serv_cell_cfg.ul_config.has_value() or not ue_cell_cfg.rrm.cg.has_value()) {
    return;
  }

  auto&       cell     = cells[ue_cell_cfg.serv_cell_cfg.cell_index];
  const auto& cell_cfg = cell.cell_cfg;

  // Recover the allocated CRBs from the UE BWP config.
  const auto&        ue_cg         = ue_cell_cfg.rrm.cg;
  const unsigned     bwp_crb_start = cell_cfg.ul_cfg_common.init_ul_bwp.generic_params.crbs.start();
  const crb_interval cg_crbs       = rb_helper::vrb_to_crb_ul_non_interleaved(ue_cg.value().vrbs, bwp_crb_start);
  // Convert to BWP-relative indices used by the allocation grid.
  const unsigned crb_start = cg_crbs.start() - bwp_crb_start;
  const unsigned crb_stop  = cg_crbs.stop() - bwp_crb_start;

  // Remove the CRBs from the allocation grid and counters.
  const unsigned offset = ue_cg.value().cg_offset;
  cell.cg_alloc_grid[offset].fill(crb_start, crb_stop, false);
  ocudu_assert(cell.nof_rbs_allocated[offset] >= ue_cg.value().vrbs.length(),
               "nof_rbs_allocated underflow at slot offset={}",
               offset);
  cell.nof_rbs_allocated[offset] -= ue_cg.value().vrbs.length();
  ocudu_assert(cell.nof_ues_allocated[offset] != 0, "nof_ues_allocated underflow at slot offset={}", offset);
  --cell.nof_ues_allocated[offset];

  // Reset the CG configuration.
  ue_cell_cfg.rrm.cg.reset();
}

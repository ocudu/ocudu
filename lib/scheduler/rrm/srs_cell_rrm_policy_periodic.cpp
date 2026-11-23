// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "srs_cell_rrm_policy_periodic.h"
#include "srs_resource_generator.h"
#include "srs_resource_manager_helpers.h"
#include "ocudu/adt/format.h"

using namespace ocudu;

// Maximum number of SRS resources that can be generated in a cell.
// [Implementation-defined] We assume each UE has one and only one resource.
static constexpr unsigned MAX_NOF_CELL_SRS_RES = MAX_NOF_DU_UES;

static bool is_ul_slot(unsigned offset, const std::optional<tdd_ul_dl_config_common>& tdd_cfg)
{
  if (not tdd_cfg.has_value()) {
    return true;
  }
  const unsigned slot_index = offset % (NOF_SUBFRAMES_PER_FRAME * get_nof_slots_per_subframe(tdd_cfg.value().ref_scs));
  return has_active_tdd_ul_symbols(tdd_cfg.value(), slot_index);
}

static bool is_partially_ul_slot(unsigned offset, const std::optional<tdd_ul_dl_config_common>& tdd_cfg)
{
  if (not tdd_cfg.has_value()) {
    return false;
  }
  const unsigned slot_index = offset % (NOF_SUBFRAMES_PER_FRAME * get_nof_slots_per_subframe(tdd_cfg.value().ref_scs));
  return is_tdd_partial_ul_slot(tdd_cfg.value(), slot_index);
}

srs_periodic_rrm_policy::srs_periodic_rrm_policy(srs_policy_common common_, const ran_cell_config& cell_cfg) :
  srs_cell_rrm_policy(std::move(common_)),
  srs_period(cell_cfg.init_bwp.srs_cfg->srs_period_prohib_time),
  tdd_cfg(cell_cfg.tdd_cfg)
{
  const srs_builder_params& srs_cfg = cell_cfg.init_bwp.srs_cfg.value();
  ocudu_assert(srs_cfg.srs_type_enabled == srs_type::periodic, "Invalid SRS type");

  const auto srs_period_slots = static_cast<unsigned>(srs_period);
  // Set the SRS counter of each offset to 0.
  slot_resource_cnt.assign(srs_period_slots, 0U);
  res_offset_free_list.reserve(MAX_NOF_CELL_SRS_RES);
  nof_res_per_symb_interval = get_srs_nof_res_per_symbol_interval(
      srs_cfg.tx_comb, srs_cfg.cyclic_shift_reuse_factor, srs_cfg.sequence_id_reuse_factor);

  for (unsigned offset = 0; offset != srs_period_slots; ++offset) {
    // We don't generate more than the maximum number of SRS resources per cell.
    if (res_offset_free_list.size() >= MAX_NOF_CELL_SRS_RES) {
      break;
    }

    // Verify whether the offset maps to a partially- or fully-UL slot.
    if (not is_ul_slot(offset, tdd_cfg)) {
      continue;
    }

    // An offset cannot host more resources than the scheduler places in a slot for the cell's UEs. The cell list is
    // ordered from the last symbol interval of the slot backwards, hence the resources kept are the ones the
    // allocation policy prefers.
    unsigned nof_offset_res = 0;
    for (const auto& res : common.cell_srs_res_list) {
      if (nof_offset_res == MAX_UE_SRS_PDUS_PER_SLOT) {
        break;
      }

      // Handle TDD and FDD configurations separately, as we treat partially-UL slots differently from
      // fully-UL slots.
      if (is_partially_ul_slot(offset, tdd_cfg)) {
        // For partially-UL slots, we need to check if the SRS can be placed in the UL symbols of the slot.
        const unsigned slot_index =
            offset % (NOF_SUBFRAMES_PER_FRAME * get_nof_slots_per_subframe(tdd_cfg.value().ref_scs));
        const ofdm_symbol_range srs_symbols = get_srs_symbols_in_partial_ul_slot(
            get_active_tdd_ul_symbols(tdd_cfg.value(), slot_index, cyclic_prefix::NORMAL), srs_cfg.nof_symbols);
        if (not srs_symbols.contains(res.symbols)) {
          continue;
        }
      }
      // NOTE: for TDD, the offset that are not UL slots are skipped above.
      // FDD case and TDD case for fully-UL slot.
      else if (res.symbols.start() < NOF_OFDM_SYM_PER_SLOT_NORMAL_CP - srs_cfg.max_nof_symbols.value()) {
        continue;
      }
      res_offset_free_list.emplace_back(res.cell_res_id, offset);
      ++nof_offset_res;
    }
  }
}

bool srs_periodic_rrm_policy::alloc(srs_config& ue_srs_cfg)
{
  // Verify whether there are SRS resources to allocate a new UE.
  if (res_offset_free_list.empty()) {
    return false;
  }

  // Find the best resource ID and offset for this UE, according to the class policy.
  const auto srs_res_id_offset = find_optimal_ue_srs_resource();
  ocudu_assert(srs_res_id_offset != res_offset_free_list.end(), "No SRS resource returned from a non-empty set");
  const auto [cell_res_id, srs_offset] = *srs_res_id_offset;

  // Update the SRS configuration with the parameters that are specific to this resource and for this UE.
  auto& only_ue_srs_res = ue_srs_cfg.srs_res_list.front();
  fill_ue_srs_resource(only_ue_srs_res, get_du_srs_res(cell_res_id));
  only_ue_srs_res.periodicity_and_offset.emplace(
      srs_config::srs_periodicity_and_offset{.period = srs_period, .offset = static_cast<uint16_t>(srs_offset)});

  // Update the SRS resource set with the SRS id and the p0.
  auto& srs_res_set                   = ue_srs_cfg.srs_res_set_list.front();
  srs_res_set.srs_res_id_list.front() = only_ue_srs_res.id.ue_res_id;
  srs_res_set.p0                      = common.p0;

  // Remove the allocated SRS resource from the free list.
  res_offset_free_list.erase(srs_res_id_offset);

  // Update the SRS resource per slot counter.
  ++slot_resource_cnt[srs_offset];

  return true;
}

void srs_periodic_rrm_policy::dealloc(const srs_config& ue_srs_cfg)
{
  for (const auto& srs_res : ue_srs_cfg.srs_res_list) {
    const unsigned offset_to_deallocate = srs_res.periodicity_and_offset.value().offset;
    res_offset_free_list.emplace_back(srs_res.id.cell_res_id, offset_to_deallocate);

    // Update the used_not_full slot vector.
    ocudu_assert(slot_resource_cnt[offset_to_deallocate] != 0, "The slot resource counter is expected to be non-zero");
    --slot_resource_cnt[offset_to_deallocate];
  }
}

bool srs_periodic_rrm_policy::offset_interval_used_not_full(unsigned offset) const
{
  // The counter of SRS resources counts how many resources have been allocated in the current slot (offset).
  // If the counter is 0, then the offset is free.
  // If the counter is a non-zero multiple (i.e, N) of nof_res_per_symb_interval, then the symbol interval of index
  // N-1 has been filled completely and the next symbol interval of index N is free. In any other case, the symbol
  // interval N-1 is partially filled.
  ocudu_assert(offset < slot_resource_cnt.size(), "Offset out of range");
  return slot_resource_cnt[offset] % nof_res_per_symb_interval != 0U;
}

std::vector<srs_periodic_rrm_policy::pair_res_id_offset>::const_iterator
srs_periodic_rrm_policy::find_optimal_ue_srs_resource() const
{
  // The weights assigned here can be set to arbitrarily value, as long as:
  // - symbol_weight_base is greater than 0;
  // - reuse_slot_discount is less than symbol_weight_base.
  static constexpr unsigned symbol_weight_base = 10U;
  // We give a discount to the symbol weight if the offset is already used but not full.
  static constexpr unsigned partial_symb_interval_discount = symbol_weight_base / 2U;

  const auto weight_function = [&](const pair_res_id_offset& srs_res) {
    if (tdd_cfg.has_value() and is_partially_ul_slot(srs_res.second, tdd_cfg)) {
      return 0U;
    }

    const du_srs_resource& srs_res_cfg = get_du_srs_res(srs_res.first);

    // Give priority to the last symbol intervals within a slot. This reduces the space used for the SRS in a slot.
    const unsigned symb_weight = symbol_weight_base * ((NOF_OFDM_SYM_PER_SLOT_NORMAL_CP - srs_res_cfg.symbols.start()) /
                                                       srs_res_cfg.symbols.length());

    // We consider a discount if the offset is already used but not full; this way, we give an incentive
    // to the SRS resources not to be allocated on a new slot, to avoid taking PUSCH symbols on a new
    // slot.
    const unsigned reuse_slot_discount =
        offset_interval_used_not_full(srs_res.second) ? partial_symb_interval_discount : 0U;

    return symb_weight - reuse_slot_discount;
  };

  return std::min_element(res_offset_free_list.begin(),
                          res_offset_free_list.end(),
                          [&weight_function](const pair_res_id_offset& lhs, const pair_res_id_offset& rhs) {
                            return weight_function(lhs) < weight_function(rhs);
                          });
}

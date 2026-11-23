// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "srs_cell_rrm_policy_aperiodic.h"
#include "ocudu/adt/format.h"
#include "ocudu/ran/srs/srs_constants.h"
#include "ocudu/scheduler/config/pusch_td_resource_indices.h"

using namespace ocudu;

// Helper that computes the slot offset that can be used for the activation of the SRS resource sets (ref. to
// Section 6.2.1, TS 38.214). As per TS 38.214, 6.1.1.1, only 1 SRS Resource Set can be configured for Codebook based
// transmissions. This means that only 1 offset can be chosen.
static unsigned compute_slot_offset(const ran_cell_config& cell_cfg)
{
  const auto& pusch_td_alloc_list = cell_cfg.ul_cfg_common.init_ul_bwp.pusch_cfg_common->pusch_td_alloc_list;

  std::vector<static_vector<uint8_t, pusch_constants::MAX_NOF_PUSCH_TD_RES_ALLOCS>> pusch_td_list_per_slot =
      get_pusch_td_resource_indices_per_slot(cell_cfg.dl_cfg_common.init_dl_bwp.generic_params.scs,
                                             cell_cfg.tdd_cfg,
                                             pusch_td_alloc_list,
                                             cell_cfg.init_bwp.pucch.min_k1);

  // Find the maximum k2 used for UL scheduling.
  unsigned max_used_k2 = 0;
  for (const auto& dl_td_res_vec : pusch_td_list_per_slot) {
    for (const auto td_res_idx : dl_td_res_vec) {
      max_used_k2 = std::max(max_used_k2, static_cast<unsigned>(pusch_td_alloc_list[td_res_idx].k2));
    }
  }

  // [Implementation-defined] Take the max between min_k1 and k2; this way we ensure that:
  // - The slot offset is greater than the min_k1; if we assume the UE's SRS latency requirement is the same as for the
  // PUCCH one, a slot offset > min_k1 ensures the DCI-to-SRS latency constraint is met. Note, the TS sets some min
  // constraints for DCI-to-SRS (as per Section 6.2.1, TS 38.214); however, some test tools work better with looser
  // latency constraints.
  // - If at a given PDCCH slot we trigger an SRS with a given slot_offset, there won't be any PUSCH yet allocated at
  // PDCCH slot + slot_offset.
  const unsigned min_k1                  = cell_cfg.init_bwp.pucch.min_k1;
  const int      slot_offset_lower_bound = static_cast<int>(std::max(min_k1, max_used_k2));

  // FDD Case.
  if (not cell_cfg.tdd_cfg.has_value()) {
    // Return 1 slot offsets value, to ensure that the SRS is allocated before the PUSCH.
    return static_cast<unsigned>(slot_offset_lower_bound + 1);
  }

  const auto& tdd_cfg = cell_cfg.tdd_cfg.value();

  // TDD Case.

  // Get the target UL slot indices, i.e., the slots in which we aim at allocating the SRS. If present, we consider the
  // special slots, else the first UL slot.
  std::vector<unsigned> target_ul_slots_idx;
  if (tdd_cfg.pattern1.nof_ul_symbols != 0) {
    target_ul_slots_idx.emplace_back(tdd_cfg.pattern1.nof_dl_slots);
  }
  if (tdd_cfg.pattern2.has_value() and tdd_cfg.pattern2.value().nof_ul_slots != 0 and
      tdd_cfg.pattern2.value().nof_dl_symbols != 0) {
    target_ul_slots_idx.emplace_back(tdd_cfg.pattern1.dl_ul_tx_period_nof_slots +
                                     tdd_cfg.pattern2.value().nof_dl_slots);
  }
  if (target_ul_slots_idx.empty()) {
    target_ul_slots_idx.emplace_back(tdd_cfg.pattern1.dl_ul_tx_period_nof_slots - tdd_cfg.pattern1.nof_ul_slots);
  }

  const unsigned tdd_period_slots = nof_slots_per_tdd_period(tdd_cfg);

  // Find the candidate UL slot offsets, i.e., the slot offsets that can be used to trigger aperiodic SRS with UL DCIs.
  // These UL slot offsets only exist for DL slots that has at least a k2 value (otherwise, the DL slot can't be used
  // for UL DCIs).
  std::vector<unsigned> candidate_slot_offsets;
  for (unsigned dl_sl_idx = 0, sz = pusch_td_list_per_slot.size(); dl_sl_idx != sz; ++dl_sl_idx) {
    // Skip UL slots.
    if (pusch_td_list_per_slot[dl_sl_idx].empty()) {
      continue;
    }
    // Save the viable offsets that map the DL slots suitable for UL DCI to the candidate SRS UL slots.
    for (const auto target_slot_idx : target_ul_slots_idx) {
      // Consider the offsets that spans over several TDD periods, otherwise the constraint
      // sl_offset > slot_offset_lower_bound might not be met.
      // The maximum period multiplier 3 is the for a 4-slot TDD period to cover the worst case for the constraint
      // sl_offset > SCHEDULER_MAX_K2.
      for (unsigned period_multiplier = 0; period_multiplier != 4; ++period_multiplier) {
        const auto sl_offset =
            static_cast<int>(target_slot_idx + period_multiplier * tdd_period_slots) - static_cast<int>(dl_sl_idx);
        // The constraint offsets > slot_offset_lower_bound ensures the SRS is always allocated before a PUSCH.
        if (sl_offset > slot_offset_lower_bound and sl_offset <= static_cast<int>(srs_constants::MAX_SRS_SLOT_OFFSET)) {
          candidate_slot_offsets.emplace_back(sl_offset);
        }
      }
    }
  }

  ocudu_assert(not candidate_slot_offsets.empty(),
               "The candidate slot offsets list cannot be empty: check if the pusch_td_list_per_slot has been "
               "correctly created");

  // Return the min offset.
  const auto min_it = std::min_element(candidate_slot_offsets.begin(),
                                       candidate_slot_offsets.end(),
                                       [](const unsigned lhs, const unsigned rhs) { return lhs < rhs; });
  ocudu_assert(min_it != candidate_slot_offsets.end(), "A min is expected from a non-empty set");

  return *min_it;
}

srs_aperiodic_rrm_policy::srs_aperiodic_rrm_policy(srs_policy_common common_, const ran_cell_config& cell_cfg) :
  srs_cell_rrm_policy(std::move(common_)), res_usage(common.cell_srs_res_list.size(), 0U)
{
  ocudu_assert(cell_cfg.init_bwp.srs_cfg.has_value() and cell_cfg.init_bwp.srs_cfg->srs_type_enabled == srs_type::aperiodic,
               "Invalid SRS type");
  ocudu_assert(cell_cfg.ul_cfg_common.init_ul_bwp.pusch_cfg_common.has_value(),
               "The SRS aperiodic configuration generation requires PUSCH Config Common and PUCCH parameters");
  ocudu_assert(not res_usage.empty(), "No aperiodic SRS resource fits in the cell");

  slot_offset = compute_slot_offset(cell_cfg);
}

bool srs_aperiodic_rrm_policy::alloc(srs_config& ue_srs_cfg)
{
  // Find the best resource ID this UE, according to the class policy.
  const auto opt_srs_res_it = std::min_element(res_usage.begin(), res_usage.end());
  ocudu_assert(opt_srs_res_it != res_usage.end(), "No SRS resource returned from a non-empty set");
  const auto cell_res_id = static_cast<unsigned>(std::distance(res_usage.begin(), opt_srs_res_it));

  // Update the SRS configuration with the parameters that are specific to this resource and for this UE.
  auto& only_ue_srs_res = ue_srs_cfg.srs_res_list.front();
  fill_ue_srs_resource(only_ue_srs_res, get_du_srs_res(cell_res_id));

  auto& srs_res_set = ue_srs_cfg.srs_res_set_list.front();
  srs_res_set.p0    = common.p0;
  srs_res_set.id    = static_cast<srs_config::srs_res_set_id>(0);
  // [Implementation-defined] Only 1 SRS resource per set.
  srs_res_set.srs_res_id_list.front() = only_ue_srs_res.id.ue_res_id;
  auto& aperiodic_set_type = std::get<srs_config::srs_resource_set::aperiodic_resource_type>(srs_res_set.res_type);
  aperiodic_set_type.slot_offset.emplace(slot_offset);
  // We use the following map to activate the SRS sets (ref to Table 7.3.1.1.2-24, TS 38.212).
  // SRS resource set 0 -> aperiodic_srs_res_trigger 1.
  aperiodic_set_type.aperiodic_srs_res_trigger = static_cast<uint8_t>(srs_res_set.id) + 1U;

  // Update the counter of UEs using this resource.
  ++*opt_srs_res_it;

  return true;
}

void srs_aperiodic_rrm_policy::dealloc(const srs_config& ue_srs_cfg)
{
  for (const auto& srs_res : ue_srs_cfg.srs_res_list) {
    const unsigned res_id_to_deallocate = srs_res.id.cell_res_id;
    ocudu_assert(res_id_to_deallocate < res_usage.size() and res_usage[res_id_to_deallocate] != 0,
                 "The usage counter of SRS resource ID={} is expected to be non-zero",
                 res_id_to_deallocate);
    --res_usage[res_id_to_deallocate];
  }
}

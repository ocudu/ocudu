// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "srs_resource_manager_helpers.h"
#include "ocudu/adt/static_vector.h"
#include "ocudu/ran/srs/srs_bandwidth_configuration.h"
#include "ocudu/ran/srs/srs_constants.h"
#include "ocudu/scheduler/config/pucch_guardbands.h"
#include "ocudu/scheduler/config/pusch_td_resource_indices.h"
#include <algorithm>
#include <ocudu/support/ocudu_assert.h>
#include <utility>

using namespace ocudu;
using namespace srs_res_mng_details;

std::optional<unsigned> ocudu::srs_res_mng_details::compute_c_srs(unsigned nof_avail_rbs)
{
  // Iterate over Table 6.4.1.4.3-1, TS 38.211, and find the minimum \f$C_{SRS}\f$ value that maximizes \f$m_{SRS,0}\f$
  // under the constraint \f$m_{SRS,0}\f$ <= nof_avail_rbs.

  // As per Table 6.4.1.4.3-1, TS 38.211, the maximum value of \f$C_{SRS}\f$ is 63.
  constexpr unsigned max_non_valid_c_srs = 64;
  // Defines the pair of C_SRS and m_SRS values.
  using pair_c_srs_m_srs                          = std::pair<unsigned, unsigned>;
  std::optional<pair_c_srs_m_srs> candidate_c_srs = std::nullopt;
  for (uint8_t c_srs = 0; c_srs != max_non_valid_c_srs; ++c_srs) {
    // As per Table 6.4.1.4.3-1, TS 38.211, we do not consider frequency hopping.
    constexpr uint8_t b_srs_0    = 0;
    auto              srs_params = srs_configuration_get(c_srs, b_srs_0);

    if (not srs_params.has_value()) {
      ocudu_assertion_failure("C_SRS is not compatible with the current BW configuration");
      return std::nullopt;
    }

    // If there is no candidate C_SRS value, we set the first valid C_SRS value as the candidate.
    if (not candidate_c_srs.has_value()) {
      candidate_c_srs = pair_c_srs_m_srs{c_srs, srs_params.value().m_srs};
    }
    // NOTE: the condition srs_params.value().m_srs > candidate_c_srs->second is used to find the minimum C_SRS value
    // that maximizes m_SRS.
    else if (srs_params.value().m_srs <= nof_avail_rbs and srs_params.value().m_srs > candidate_c_srs->second) {
      candidate_c_srs = pair_c_srs_m_srs{c_srs, srs_params.value().m_srs};
    }
    // If we reach this point, no need to keep looking for a valid C_SRS value.
    if (srs_params.value().m_srs > nof_avail_rbs) {
      break;
    }
  }
  return candidate_c_srs.value().first;
}

unsigned ocudu::srs_res_mng_details::compute_srs_rb_start(unsigned c_srs, unsigned nof_avail_rbs)
{
  // As per Section 6.4.1.4.3, the parameter \f$m_{SRS}\f$ = 0 is an index that, along with \f$C_{SRS}\f$, maps to the
  // bandwidth of the SRS resources.
  constexpr uint8_t                      b_srs_0    = 0;
  const std::optional<srs_configuration> srs_params = srs_configuration_get(c_srs, b_srs_0);
  ocudu_sanity_check(srs_params.has_value() and nof_avail_rbs >= srs_params.value().m_srs,
                     "The SRS configuration is not valid");

  return (nof_avail_rbs - srs_params.value().m_srs) / 2;
}

srs_freq_params srs_res_mng_details::compute_srs_freq_params(const ran_cell_config& cell_cfg)
{
  ocudu_assert(cell_cfg.init_bwp.srs_cfg.has_value(), "The cell must have SRS");
  const srs_builder_params& srs_cfg = *cell_cfg.init_bwp.srs_cfg;

  // If the C_SRS is not set as an input parameter, then we compute C_SRS so that the SRS uses the maximum allowed
  // number of RBs and is located at the center of the RB interval available for the SRS.
  if (srs_cfg.c_srs.has_value()) {
    return {static_cast<uint8_t>(srs_cfg.c_srs.value()), static_cast<uint16_t>(srs_cfg.freq_domain_shift.value())};
  }

  // The SRS is restricted to the RBs in between the 2 common PUCCH resource blocks, so that it doesn't starve the
  // common PUCCH resources of RBs.
  const crb_interval srs_avail_crbs = compute_available_crbs_without_common_pucch(
      cell_cfg.ul_cfg_common.init_ul_bwp.generic_params.crbs,
      cell_cfg.ul_cfg_common.init_ul_bwp.pucch_cfg_common->pucch_resource_common);

  // \c compute_c_srs() picks the C_SRS whose corresponding \f$m_{SRS,0}\f$ (i.e., the SRS bandwidth in RBs) is the
  // largest value that still fits within \c srs_avail_crbs.
  const std::optional<unsigned> c_srs = compute_c_srs(srs_avail_crbs.length());
  ocudu_assert(c_srs.has_value(), "SRS parameters didn't provide a valid C_SRS value");

  // When computed automatically, \c freqDomainShift is set so that the SRS is placed at the center of the available RB
  // interval. As per TS 38.211, Section 6.4.1.4.3, if \f$n_{shift} >= BWP_RB_start\f$, the reference point for the SRS
  // subcarriers is the CRB idx 0, else it's the BWP_RB_start; in here, we implicitly assume \f$n_{shift} >=
  // BWP_RB_start\f$.
  return {static_cast<uint8_t>(c_srs.value()),
          static_cast<uint16_t>(compute_srs_rb_start(c_srs.value(), srs_avail_crbs.length()) + srs_avail_crbs.start())};
}

// Helper that computes the slot offset that can be used for the activation of the SRS resource sets (ref. to
// Section 6.2.1, TS 38.214). As per TS 38.214, 6.1.1.1, only 1 SRS Resource Set can be configured for Codebook based
// transmissions. This means that only 1 offset can be chosen.
unsigned srs_res_mng_details::compute_aperiodic_slot_offset(const ran_cell_config& cell_cfg)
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

ofdm_symbol_range ocudu::srs_res_mng_details::get_srs_symbols_in_partial_ul_slot(ofdm_symbol_range ul_symbols,
                                                                                 srs_nof_symbols   nof_symbols)
{
  // The SRS resources are placed back to back from the end of the slot.
  const unsigned nof_res_symbols = static_cast<unsigned>(nof_symbols);
  const unsigned nof_srs_symbols =
      std::min<unsigned>(ul_symbols.length(), srs_constants::MAX_NOF_SRS_SYMBOLS_PER_SLOT) / nof_res_symbols *
      nof_res_symbols;
  return {ul_symbols.stop() - nof_srs_symbols, ul_symbols.stop()};
}

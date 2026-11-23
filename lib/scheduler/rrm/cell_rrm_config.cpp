// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/scheduler/rrm/cell_rrm_config.h"
#include "srs_resource_generator.h"
#include "srs_resource_manager_helpers.h"
#include "ocudu/scheduler/config/csi_helper.h"
#include "ocudu/scheduler/config/pucch_resource_generator.h"
#include "ocudu/scheduler/config/pusch_td_resource_indices.h"
#include "ocudu/scheduler/config/ran_cell_config.h"
#include "ocudu/scheduler/config/ran_cell_config_helper.h"
#include "ocudu/scheduler/config/time_domain_resource_helper.h"

using namespace ocudu;

static cell_pucch_rrm_config make_cell_pucch_rrm_config(const ran_cell_config& cell_cfg)
{
  const pucch_resource_builder_params& params = cell_cfg.init_bwp.pucch.resources;

  cell_pucch_rrm_config pucch;
  pucch.res = config_helpers::generate_cell_pucch_res_list(cell_cfg);

  pucch.sr_period         = cell_cfg.init_bwp.pucch.sr_period;
  pucch.max_code_rate_234 = params.max_code_rate_234();
  for (uint8_t k1 :
       time_domain_resource_helper::generate_k1_candidates(cell_cfg.tdd_cfg, cell_cfg.init_bwp.pucch.min_k1)) {
    pucch.dl_data_to_ul_ack.push_back(k1);
  }

  return pucch;
}

/// Makes the time domain allocation list of the UEs with repetitions: the common list, plus a copy of \c rep_alloc as
/// the repetition entry.
///
/// \return The list, or an empty list if there is no room for the repetition entry.
template <typename TdAlloc>
static std::vector<TdAlloc>
make_rep_td_alloc_list(span<const TdAlloc> common_list, const TdAlloc& rep_alloc, unsigned max_nof_allocs)
{
  if (common_list.size() >= max_nof_allocs) {
    return {};
  }

  std::vector<TdAlloc> list(common_list.begin(), common_list.end());
  list.push_back(rep_alloc);
  return list;
}

std::vector<pdsch_time_domain_resource_allocation> ocudu::make_pdsch_rep_td_alloc_list(const ran_cell_config& cell_cfg)
{
  // The cell has no repetitions when the app does not enable them.
  if (cell_cfg.init_bwp.pdsch.max_nof_repetitions <= 1) {
    return {};
  }

  span<const pdsch_time_domain_resource_allocation> common_list =
      cell_cfg.dl_cfg_common.init_dl_bwp.pdsch_common.pdsch_td_alloc_list;
  const unsigned symbols_per_slot = get_nsymb_per_slot(cell_cfg.dl_cfg_common.init_dl_bwp.generic_params.cp);

  // The repetition entry is a copy of the shortest common entry that ends at the last symbol of the slot, so it is for
  // full DL slots only.
  const pdsch_time_domain_resource_allocation* rep_alloc = nullptr;
  for (const auto& alloc : common_list) {
    if (alloc.symbols.stop() == symbols_per_slot and
        (rep_alloc == nullptr or alloc.symbols.length() < rep_alloc->symbols.length())) {
      rep_alloc = &alloc;
    }
  }
  if (rep_alloc == nullptr) {
    return {};
  }

  // See TS 38.331, \c maxNrofDL-Allocations.
  static constexpr unsigned max_nof_dl_allocs = 16;
  return make_rep_td_alloc_list(common_list, *rep_alloc, max_nof_dl_allocs);
}

/// Makes the dedicated time domain allocation list of a UE from the list of the cell. See \ref
/// make_ue_pdsch_td_alloc_list.
template <typename TdAlloc>
static std::vector<TdAlloc> make_ue_td_alloc_list(span<const TdAlloc>    cell_rep_list,
                                                  unsigned               nof_repetitions,
                                                  std::optional<uint8_t> TdAlloc::* rep)
{
  if (nof_repetitions <= 1 or cell_rep_list.empty()) {
    return {};
  }

  std::vector<TdAlloc> list(cell_rep_list.begin(), cell_rep_list.end());
  list.back().*rep = static_cast<uint8_t>(nof_repetitions);
  return list;
}

cell_csi_rrm_config ocudu::make_cell_csi_rrm_config(const ran_cell_config& cell_cfg)
{
  cell_csi_rrm_config csi;
  if (cell_cfg.init_bwp.csi.has_value()) {
    const csi_helper::csi_meas_config_builder_params csi_params =
        config_helpers::make_csi_meas_config_builder_params(cell_cfg);
    csi.zp_csi_rs_res_list = csi_helper::make_periodic_zp_csi_rs_resource_list(csi_params);
    csi.p_zp_csi_rs_res    = csi_helper::make_periodic_zp_csi_rs_resource_set(csi_params);
  }
  return csi;
}

static cell_pdsch_rrm_config make_cell_pdsch_rrm_config(const ran_cell_config& cell_cfg)
{
  const pdsch_builder_params& params = cell_cfg.init_bwp.pdsch;

  cell_pdsch_rrm_config pdsch;
  pdsch.x_ov_head    = params.x_ov_head;
  pdsch.dmrs_add_pos = params.additional_positions;
  pdsch.rbg_sz       = params.rbg_sz;

  // According to TS 38.214 Section 5.1.2.3, the PRB bundle size must match the VRB-to-PRB mapping type.
  switch (params.interleaving_bundle_size) {
    case vrb_to_prb::mapping_type::non_interleaved:
      // > If $P'_{BWP,i}$ is determined as "wideband", the UE is not expected to be scheduled with non-contiguous
      // > PRBs and the UE may assume that the same precoding is applied to the allocated resource.
      pdsch.prb_bundle_size = pdsch_prb_bundle_size::wideband;
      break;
    case vrb_to_prb::mapping_type::interleaved_n2:
      // > When a UE is configured with nominal RBG size = 2 for bandwidth part i according to clause 5.1.2.2.1, or
      // > when a UE is configured with interleaving unit of 2 for VRB to PRB mapping provided by the higher layer
      // > parameter vrb-ToPRB-Interleaver given by PDSCH-Config for bandwidth part i, the UE is not expected to be
      // > configured with $P'_{BWP,i} = 4$.
      break;
    case vrb_to_prb::mapping_type::interleaved_n4:
      pdsch.prb_bundle_size = pdsch_prb_bundle_size::n4;
      break;
  }

  pdsch.rep_td_alloc_list = make_pdsch_rep_td_alloc_list(cell_cfg);
  return pdsch;
}

std::vector<pdsch_time_domain_resource_allocation>
ocudu::make_ue_pdsch_td_alloc_list(span<const pdsch_time_domain_resource_allocation> cell_rep_list,
                                   unsigned                                          nof_repetitions)
{
  return make_ue_td_alloc_list<pdsch_time_domain_resource_allocation>(
      cell_rep_list, nof_repetitions, &pdsch_time_domain_resource_allocation::rep_number);
}

std::vector<pusch_time_domain_resource_allocation>
ocudu::make_ue_pusch_td_alloc_list(span<const pusch_time_domain_resource_allocation> cell_rep_list,
                                   unsigned                                          nof_repetitions)
{
  return make_ue_td_alloc_list<pusch_time_domain_resource_allocation>(
      cell_rep_list, nof_repetitions, &pusch_time_domain_resource_allocation::nof_repetitions);
}

static cell_pusch_rrm_config make_cell_pusch_rrm_config(const ran_cell_config& cell_cfg)
{
  const pusch_builder_params& params = cell_cfg.init_bwp.pusch;

  cell_pusch_rrm_config pusch;
  pusch.x_ov_head                   = params.x_ov_head;
  pusch.transform_precoding_enabled = params.transform_precoding_enabled;

  pusch.dmrs_add_pos     = params.additional_positions;
  pusch.uci_beta_offsets = params.uci_beta_offsets.value_or(config_helpers::make_default_uci_on_pusch_beta_offsets());

  // The cell has no repetitions when the app does not enable them, or when there is no common list to base them on.
  const auto& pusch_common = cell_cfg.ul_cfg_common.init_ul_bwp.pusch_cfg_common;
  if (params.max_nof_repetitions > 1 and pusch_common.has_value() and not pusch_common->pusch_td_alloc_list.empty()) {
    span<const pusch_time_domain_resource_allocation> common_list = pusch_common->pusch_td_alloc_list;
    const unsigned symbols_per_slot = get_nsymb_per_slot(cell_cfg.ul_cfg_common.init_ul_bwp.generic_params.cp);
    const auto     common_indices_per_slot =
        get_pusch_td_resource_indices_per_slot(cell_cfg.ul_cfg_common.init_ul_bwp.generic_params.scs,
                                               cell_cfg.tdd_cfg,
                                               common_list,
                                               cell_cfg.init_bwp.pucch.min_k1);

    // The repetition entry is a copy of a common entry that ends at the last symbol of the slot, so it is for full UL
    // slots only. A UE is scheduled only in the PDCCH and PUSCH slot pairs of the common list, and with the repetition
    // entry only in the pairs with its k2. Thus, the copied entry is the one whose k2 the most PDCCH slots offer, then
    // the shortest one.
    const pusch_time_domain_resource_allocation* rep_alloc             = nullptr;
    unsigned                                     rep_alloc_pdcch_slots = 0;
    for (const auto& alloc : common_list) {
      if (alloc.symbols.stop() != symbols_per_slot) {
        continue;
      }
      const auto nof_pdcch_slots = static_cast<unsigned>(
          std::count_if(common_indices_per_slot.begin(), common_indices_per_slot.end(), [&](const auto& slot_indices) {
            return std::any_of(
                slot_indices.begin(), slot_indices.end(), [&](uint8_t idx) { return common_list[idx].k2 == alloc.k2; });
          }));
      if (nof_pdcch_slots > rep_alloc_pdcch_slots or
          (nof_pdcch_slots == rep_alloc_pdcch_slots and rep_alloc != nullptr and
           alloc.symbols.length() < rep_alloc->symbols.length())) {
        rep_alloc             = &alloc;
        rep_alloc_pdcch_slots = nof_pdcch_slots;
      }
    }

    if (rep_alloc != nullptr) {
      // See TS 38.331, \c maxNrofUL-Allocations-r16.
      static constexpr unsigned max_nof_ul_allocs = 64;
      pusch.rep_td_alloc_list                     = make_rep_td_alloc_list(common_list, *rep_alloc, max_nof_ul_allocs);
    }
  }
  return pusch;
}

cell_cg_rrm_config ocudu::make_cell_cg_rrm_config(const ran_cell_config& cell_cfg)
{
  ocudu_assert(cell_cfg.init_bwp.cg_cfg.has_value(), "This function cannot be called if CG is not set");
  const cg_builder_params& cg_params = cell_cfg.init_bwp.cg_cfg.value();

  cell_cg_rrm_config cfg{
      .periodicity        = cg_params.periodicity,
      .nof_harq_processes = static_cast<uint8_t>(cg_params.nof_harq_processes),
      .uci_beta_offsets = cg_params.uci_beta_offsets.value_or(config_helpers::make_default_uci_on_pusch_beta_offsets()),
      .nof_rbs_per_ue   = 0};

  // A Type 2 CG has no RRC-configured grant.
  if (not cg_params.is_type2()) {
    // Pick the PUSCH time-domain resource that does not overlap the SRS. The cell configuration validator rejects a
    // cell in which no such resource exists, so falling back to index 0 here would silently place the CG PUSCH on top
    // of the SRS instead.
    const std::optional<unsigned> cg_td_res_idx = config_helpers::find_cg_pusch_td_res_idx(cell_cfg);
    ocudu_assert(cg_td_res_idx.has_value(),
                 "No PUSCH time domain resource of the cell avoids the SRS symbols, so no CG PUSCH can be configured");
    cfg.type1 =
        cell_cg_rrm_config::type1_grant{.time_domain_allocation = static_cast<uint8_t>(cg_td_res_idx.value_or(0U)),
                                        .mcs                    = static_cast<uint8_t>(cg_params.mcs),
                                        .bwp_nof_rbs = cell_cfg.ul_cfg_common.init_ul_bwp.generic_params.crbs.length()};
  }

  cfg.nof_rbs_per_ue = config_helpers::compute_nof_cg_prbs_per_ue(cell_cfg, cfg);

  return cfg;
}

std::optional<cell_srs_rrm_config> ocudu::make_cell_srs_rrm_config(const ran_cell_config& cell_cfg)
{
  if (not cell_cfg.init_bwp.srs_cfg.has_value()) {
    return std::nullopt;
  }
  const srs_builder_params& params = *cell_cfg.init_bwp.srs_cfg;

  cell_srs_rrm_config srs;
  srs.type                    = params.srs_type_enabled;
  srs.period_or_prohibit_time = params.srs_period_prohib_time;
  srs.tx_comb                 = params.tx_comb;
  srs.p0                      = static_cast<int16_t>(params.p0);

  const srs_res_mng_details::srs_freq_params freq_params = srs_res_mng_details::compute_srs_freq_params(cell_cfg);
  srs.c_srs                                              = static_cast<uint8_t>(freq_params.c_srs);
  srs.freq_domain_shift                                  = static_cast<uint16_t>(freq_params.freq_shift);

  if (srs.type == srs_type::aperiodic) {
    srs.aperiodic_slot_offset = srs_res_mng_details::compute_aperiodic_slot_offset(cell_cfg);
    // NOTE: If there is pattern2, then we expect pattern 2 to have the same number of symbols in the special slot as
    // pattern1.
    const bool use_special_slot_only = cell_cfg.tdd_cfg.has_value() and cell_cfg.tdd_cfg->pattern1.nof_ul_symbols != 0;
    srs.res                          = generate_cell_srs_list(cell_cfg, use_special_slot_only);
  } else {
    srs.res = generate_cell_srs_list(cell_cfg);
  }
  return srs;
}

cell_rrm_config ocudu::make_cell_rrm_config(const ran_cell_config& cell_cfg)
{
  return cell_rrm_config{.pucch = make_cell_pucch_rrm_config(cell_cfg),
                         .pdsch = make_cell_pdsch_rrm_config(cell_cfg),
                         .csi   = make_cell_csi_rrm_config(cell_cfg),
                         .pusch = make_cell_pusch_rrm_config(cell_cfg),
                         .srs   = make_cell_srs_rrm_config(cell_cfg),
                         .cg    = cell_cfg.init_bwp.cg_cfg.has_value()
                                      ? std::make_optional(make_cell_cg_rrm_config(cell_cfg))
                                      : std::nullopt};
}

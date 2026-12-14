// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "du_pusch_resource_manager.h"
#include "du_harq_selection.h"
#include "ocudu/adt/format.h"
#include "ocudu/ran/band_helper.h"
#include "ocudu/ran/cyclic_prefix.h"
#include "ocudu/ran/pusch/tx_scheme_configuration.h"
#include "ocudu/support/compiler.h"
#include "ocudu/support/math/math_utils.h"
#include "ocudu/support/math/pow2_utils.h"
#include <algorithm>

using namespace ocudu;
using namespace odu;

/// Sets the SRS ports of the UE, which depend on the UL MIMO capabilities.
static void set_srs_nof_ports(ue_cell_config& cell_cfg, unsigned nof_srs_ports)
{
  if (OCUDU_UNLIKELY(!cell_cfg.serv_cell_cfg.ul_config.has_value() ||
                     !cell_cfg.serv_cell_cfg.ul_config->init_ul_bwp.srs_cfg)) {
    return;
  }

  cell_cfg.init_bwp().ul.srs.nof_ports = static_cast<srs_config::srs_resource::nof_srs_ports>(nof_srs_ports);
  for (auto& srs_res : cell_cfg.serv_cell_cfg.ul_config->init_ul_bwp.srs_cfg->srs_res_list) {
    srs_res.nof_ports = static_cast<srs_config::srs_resource::nof_srs_ports>(nof_srs_ports);
  }
}

du_pusch_resource_manager::du_pusch_resource_manager(span<const du_cell_config> cell_cfg_list_,
                                                     const du_test_mode_config& test_cfg_) :
  cell_cfg_list(cell_cfg_list_), test_cfg(test_cfg_)
{
}

void du_pusch_resource_manager::alloc_resources(cell_group_config& cell_grp_cfg)
{
  apply_config(cell_grp_cfg, std::nullopt);
}

void du_pusch_resource_manager::update_resources(cell_group_config& cell_grp_cfg, const ue_capability_summary& ue_caps)
{
  apply_config(cell_grp_cfg, ue_caps);
}

void du_pusch_resource_manager::dealloc_resources(cell_group_config& /*cell_grp_cfg*/)
{
  // No pool resources to release.
}

void du_pusch_resource_manager::apply_config(cell_group_config&                          cell_grp_cfg,
                                             const std::optional<ue_capability_summary>& ue_caps)
{
  ue_cell_config&       pcell_cfg = cell_grp_cfg.cells.at(SERVING_PCELL_IDX);
  const du_cell_index_t cell_idx  = pcell_cfg.serv_cell_cfg.cell_index;

  ue_pusch_rrm_config& pusch = pcell_cfg.rrm.pusch;

  pusch.mcs_table = select_mcs_table(cell_idx, ue_caps);
  pusch.tx_cfg    = select_tx_cfg(cell_idx, ue_caps);
  set_srs_nof_ports(pcell_cfg, select_srs_nof_ports(cell_idx, ue_caps));
  pusch.nof_harqs           = static_cast<uint8_t>(select_max_nof_harqs(cell_idx, ue_caps));
  pusch.dci_harq_field_size = select_dci_harq_field_size(cell_idx, ue_caps);
  pusch.harq_mode           = select_harq_mode(cell_idx, ue_caps);
  pusch.max_nof_repetitions = static_cast<uint8_t>(select_max_nof_repetitions(cell_idx, ue_caps));
}

pusch_mcs_table du_pusch_resource_manager::select_mcs_table(du_cell_index_t                             cell_idx,
                                                            const std::optional<ue_capability_summary>& ue_caps) const
{
  nr_band               band          = cell_cfg_list[cell_idx].ran.ul_carrier.band;
  const pusch_mcs_table app_mcs_table = cell_cfg_list[cell_idx].ran.init_bwp.pusch.mcs_table;

  if (test_cfg.test_ue.has_value() and test_cfg.test_ue->rnti != rnti_t::INVALID_RNTI) {
    return app_mcs_table;
  }
  if (not ue_caps.has_value()) {
    return pusch_mcs_table::qam64;
  }

  if (app_mcs_table == pusch_mcs_table::qam256) {
    if (ue_caps->bands.count(band) != 0) {
      return ue_caps->bands.at(band).pusch_qam256_supported ? pusch_mcs_table::qam256 : pusch_mcs_table::qam64;
    }
    if (std::none_of(ue_caps->bands.begin(), ue_caps->bands.end(), [](const auto& b) {
          return b.second.pusch_qam256_supported;
        })) {
      return pusch_mcs_table::qam64;
    }
  } else if (app_mcs_table == pusch_mcs_table::qam64LowSe) {
    return ue_caps->pusch_qam64lowse_supported ? pusch_mcs_table::qam64LowSe : pusch_mcs_table::qam64;
  }

  return app_mcs_table;
}

tx_scheme_codebook du_pusch_resource_manager::select_tx_cfg(du_cell_index_t                             cell_idx,
                                                            const std::optional<ue_capability_summary>& ue_caps) const
{
  tx_scheme_codebook tx_cfg{.max_rank        = select_max_rank(cell_idx, ue_caps),
                            .codebook_subset = select_tx_codebook_subset(cell_idx, ue_caps)};

  // The UE reports its coherence, its SRS ports and its PUSCH layers separately, so they may not fit together. The
  // codebook transmission needs at least as many SRS ports as layers, and no partial coherence with two SRS ports
  // (TS 38.214 section 6.1.1.1).
  const unsigned nof_srs_ports = select_srs_nof_ports(cell_idx, ue_caps);
  if (tx_cfg.max_rank.value() > nof_srs_ports) {
    tx_cfg.max_rank = nof_srs_ports;
  }
  if (nof_srs_ports == 2 and tx_cfg.codebook_subset == tx_scheme_codebook_subset::partial_and_non_coherent) {
    tx_cfg.codebook_subset = tx_scheme_codebook_subset::non_coherent;
  }
  return tx_cfg;
}

tx_scheme_codebook_subset
du_pusch_resource_manager::select_tx_codebook_subset(du_cell_index_t                             cell_idx,
                                                     const std::optional<ue_capability_summary>& ue_caps) const
{
  nr_band band = cell_cfg_list[cell_idx].ran.ul_carrier.band;

  if (not ue_caps.has_value() || ue_caps->bands.count(band) == 0) {
    return ue_capability_summary::default_pusch_tx_coherence;
  }

  return ue_caps->bands.at(band).pusch_tx_coherence;
}

unsigned du_pusch_resource_manager::select_srs_nof_ports(du_cell_index_t                             cell_idx,
                                                         const std::optional<ue_capability_summary>& ue_caps) const
{
  if (test_cfg.test_ue.has_value() and test_cfg.test_ue->rnti != rnti_t::INVALID_RNTI) {
    // SRS resources support 1, 2 or 4 ports, and need at least as many ports as PUSCH layers.
    return 1U << log2_ceil(select_max_rank(cell_idx, ue_caps));
  }

  nr_band band = cell_cfg_list[cell_idx].ran.ul_carrier.band;

  if (not ue_caps.has_value() || ue_caps->bands.count(band) == 0) {
    return ue_capability_summary::default_nof_srs_tx_ports;
  }

  return ue_caps->bands.at(band).nof_srs_tx_ports;
}

unsigned du_pusch_resource_manager::select_max_rank(du_cell_index_t                             cell_idx,
                                                    const std::optional<ue_capability_summary>& ue_caps) const
{
  nr_band  band           = cell_cfg_list[cell_idx].ran.ul_carrier.band;
  unsigned pusch_max_rank = cell_cfg_list[cell_idx].ran.init_bwp.pusch.max_nof_layers;

  if (test_cfg.test_ue.has_value() and test_cfg.test_ue->rnti != rnti_t::INVALID_RNTI) {
    return pusch_max_rank;
  }

  if (not ue_caps.has_value() || ue_caps->bands.count(band) == 0) {
    return std::min(pusch_max_rank, ue_capability_summary::default_pusch_max_rank);
  }

  return std::min(pusch_max_rank, ue_caps->bands.at(band).pusch_max_rank);
}

unsigned du_pusch_resource_manager::select_max_nof_harqs(du_cell_index_t                             cell_idx,
                                                         const std::optional<ue_capability_summary>& ue_caps) const
{
  const bool    is_test_ue = test_cfg.test_ue.has_value() and test_cfg.test_ue->rnti != rnti_t::INVALID_RNTI;
  const nr_band band       = cell_cfg_list[cell_idx].ran.ul_carrier.band;
  return odu::select_max_nof_harqs(cell_cfg_list[cell_idx].ran.init_bwp.pusch.max_harq_procs,
                                   is_test_ue,
                                   get_ue_reported_max_nof_harqs(ue_caps, band, harq_direction::ul));
}

harq_process_num_field_size
du_pusch_resource_manager::select_dci_harq_field_size(du_cell_index_t                             cell_idx,
                                                      const std::optional<ue_capability_summary>& ue_caps) const
{
  const bool    is_test_ue = test_cfg.test_ue.has_value() and test_cfg.test_ue->rnti != rnti_t::INVALID_RNTI;
  const nr_band band       = cell_cfg_list[cell_idx].ran.ul_carrier.band;
  return odu::select_dci_harq_field_size(cell_cfg_list[cell_idx].ran.init_bwp.pusch.max_harq_procs,
                                         is_test_ue,
                                         get_ue_reported_max_nof_harqs(ue_caps, band, harq_direction::ul));
}

harq_ul_mode_mask du_pusch_resource_manager::select_harq_mode(du_cell_index_t                             cell_idx,
                                                              const std::optional<ue_capability_summary>& ue_caps) const
{
  harq_ul_mode_mask default_mask(MAX_NOF_HARQS);
  default_mask.fill(true);

  harq_ul_mode_mask cell_mask = cell_cfg_list[cell_idx].ran.init_bwp.pusch.ul_harq_mode;

  if (test_cfg.test_ue.has_value() and test_cfg.test_ue->rnti != rnti_t::INVALID_RNTI) {
    return cell_mask;
  }

  if (not ue_caps.has_value() || not ue_caps->ntn_supported) {
    return default_mask;
  }

  return ue_caps->ul_harq_mode_b_supported ? cell_mask : default_mask;
}

unsigned
du_pusch_resource_manager::select_max_nof_repetitions(du_cell_index_t                             cell_idx,
                                                      const std::optional<ue_capability_summary>& ue_caps) const
{
  constexpr unsigned NO_REPETITIONS = 1;

  const du_cell_config& cell_cfg = cell_cfg_list[cell_idx];

  // PUSCH repetitions are disabled for the cell.
  const unsigned max_rep = cell_cfg.ran.init_bwp.pusch.max_nof_repetitions;
  if (max_rep <= NO_REPETITIONS) {
    return NO_REPETITIONS;
  }

  // The UE must support \e pusch-RepetitionTypeA-r16 with non-shared spectrum channel access and
  // \e puschTypeA-RepetitionsAvailSlot-r17 in the cell UL band.
  const nr_band band = cell_cfg.ran.ul_carrier.band;
  if (not ue_caps.has_value() or not ue_caps->pusch_rep_type_a_supported or ue_caps->bands.count(band) == 0 or
      not ue_caps->bands.at(band).pusch_rep_type_a_avail_slot_supported) {
    return NO_REPETITIONS;
  }

  return max_rep;
}

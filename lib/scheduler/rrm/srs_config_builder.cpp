// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/scheduler/rrm/srs_config_builder.h"
#include "ocudu/ran/resource_block.h"
#include "ocudu/ran/srs/srs_constants.h"
#include "ocudu/support/ocudu_assert.h"

using namespace ocudu;

/// Slot offset of the placeholder aperiodic SRS resource set. It is a dummy value: the DU never triggers this resource.
static constexpr unsigned PLACEHOLDER_SLOT_OFFSET = 7;

cell_srs_rrm_config ocudu::make_placeholder_cell_srs_rrm_config()
{
  // The placeholder is aperiodic, and it has the default values and one resource on the last symbol of the slot.
  cell_srs_rrm_config cfg;
  cfg.type                  = srs_type::aperiodic;
  cfg.aperiodic_slot_offset = PLACEHOLDER_SLOT_OFFSET;
  cell_srs_resource& res    = cfg.res.emplace_back();
  res.tx_comb_offset        = 0;
  res.symbols               = {NOF_OFDM_SYM_PER_SLOT_NORMAL_CP - 1, NOF_OFDM_SYM_PER_SLOT_NORMAL_CP};
  return cfg;
}

srs_config ocudu::make_ue_srs_config(const std::optional<cell_srs_rrm_config>& cell,
                                     const std::optional<ue_srs_rrm_config>&   ue)
{
  ocudu_assert(cell.has_value() == ue.has_value(), "The UE has an SRS resource if and only if the cell has SRS");

  // A cell without SRS has the placeholder resource.
  const cell_srs_rrm_config placeholder =
      cell.has_value() ? cell_srs_rrm_config{} : make_placeholder_cell_srs_rrm_config();
  const cell_srs_rrm_config& cell_cfg = cell.has_value() ? *cell : placeholder;
  const ue_srs_rrm_config    ue_cfg   = ue.value_or(ue_srs_rrm_config{});

  srs_config cfg{};

  // > SRS resource. The UE has only one.
  srs_resource& res           = cfg.srs_res_list.emplace_back();
  res.id                      = {0, static_cast<srs_res_id>(0)};
  res.nof_ports               = ue_cfg.nof_ports;
  res.tx_comb.size            = cell_cfg.tx_comb;
  res.res_mapping.rept_factor = srs_nof_symbols::n1;
  res.freq_domain_shift       = cell_cfg.freq_domain_shift;
  // NOTE: The SRS frequency hopping is disabled and the SRS occupies all the RBs of its bandwidth. See TS 38.211,
  // Section 6.4.1.4.3.
  res.freq_hop.c_srs = cell_cfg.c_srs;
  res.freq_hop.b_srs = 0;
  res.freq_hop.b_hop = 0;
  res.grp_or_seq_hop = srs_group_or_sequence_hopping::neither;
  ocudu_assert(ue_cfg.cell_res_id < cell_cfg.res.size(), "Invalid SRS cell resource ID={}", ue_cfg.cell_res_id);
  const cell_srs_resource& cell_res = cell_cfg.res[ue_cfg.cell_res_id];
  res.id.cell_res_id                = ue_cfg.cell_res_id;
  res.tx_comb.tx_comb_offset        = cell_res.tx_comb_offset.value();
  res.tx_comb.tx_comb_cyclic_shift  = cell_res.cs;
  res.freq_domain_pos               = cell_res.freq_dom_position;
  res.res_mapping.start_pos         = NOF_OFDM_SYM_PER_SLOT_NORMAL_CP - cell_res.symbols.start() - 1;
  res.res_mapping.nof_symb          = static_cast<srs_nof_symbols>(cell_res.symbols.length());
  res.sequence_id                   = cell_res.sequence_id;

  // > SRS resource set. The UE has only one, with the SRS resource.
  srs_config::srs_resource_set& res_set = cfg.srs_res_set_list.emplace_back();
  res_set.id                            = static_cast<srs_config::srs_res_set_id>(0);
  res_set.srs_res_id_list.emplace_back(static_cast<srs_res_id>(0));
  res_set.srs_res_set_usage = srs_usage::codebook;
  res_set.p0                = cell_cfg.p0;
  res_set.pathloss_ref_rs   = 0;

  if (cell_cfg.type == srs_type::periodic) {
    res.res_type = srs_resource_type::periodic;
    res.periodicity_and_offset.emplace(
        srs_periodicity_and_offset{.period = cell_cfg.period_or_prohibit_time, .offset = ue_cfg.offset});
    res_set.res_type.emplace<srs_config::srs_resource_set::periodic_resource_type>(
        srs_config::srs_resource_set::periodic_resource_type{});
  } else {
    res.res_type     = srs_resource_type::aperiodic;
    res_set.res_type = srs_config::srs_resource_set::aperiodic_resource_type{
        .aperiodic_srs_res_trigger = srs_constants::APERIODIC_SRS_RES_TRIGGER,
        .slot_offset               = cell_cfg.aperiodic_slot_offset};
  }

  return cfg;
}

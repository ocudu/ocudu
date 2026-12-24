// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/scheduler/rrm/srs_resource_builder.h"
#include "ocudu/ran/resource_block.h"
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

srs_resource ocudu::make_ue_srs_resource(const cell_srs_rrm_config& cell, const ue_srs_rrm_config& ue)
{
  ocudu_assert(ue.cell_res_id < cell.res.size(), "Invalid SRS cell resource ID={}", ue.cell_res_id);
  const cell_srs_resource& cell_res = cell.res[ue.cell_res_id];

  srs_resource res{};
  res.id                           = static_cast<srs_res_id>(0);
  res.nof_ports                    = ue.nof_ports;
  res.tx_comb.size                 = cell.tx_comb;
  res.tx_comb.tx_comb_offset       = cell_res.tx_comb_offset.value();
  res.tx_comb.tx_comb_cyclic_shift = cell_res.cs;
  res.res_mapping.start_pos        = NOF_OFDM_SYM_PER_SLOT_NORMAL_CP - cell_res.symbols.start() - 1;
  res.res_mapping.nof_symb         = static_cast<srs_nof_symbols>(cell_res.symbols.length());
  res.res_mapping.rept_factor      = srs_nof_symbols::n1;
  res.freq_domain_pos              = cell_res.freq_dom_position;
  res.freq_domain_shift            = cell.freq_domain_shift;
  res.freq_hop                     = {.c_srs = cell.c_srs, .b_srs = 0, .b_hop = 0};
  res.grp_or_seq_hop               = srs_group_or_sequence_hopping::neither;
  res.sequence_id                  = cell_res.sequence_id;
  if (cell.type == srs_type::periodic) {
    res.res_type = srs_resource_type::periodic;
    res.periodicity_and_offset.emplace(
        srs_periodicity_and_offset{.period = cell.period_or_prohibit_time, .offset = ue.offset});
  } else {
    res.res_type = srs_resource_type::aperiodic;
  }
  return res;
}

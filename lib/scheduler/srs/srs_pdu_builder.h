// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/srs/srs_configuration_helpers.h"
#include "ocudu/scheduler/config/bwp_configuration.h"
#include "ocudu/scheduler/config/cell_bwp_res_config.h"
#include "ocudu/scheduler/config/ue_bwp_config.h"
#include "ocudu/scheduler/result/srs_info.h"

namespace ocudu {

/// Builds the SRS PDU of the SRS resource of a UE, from the SRS configuration of the cell and the resource that the UE
/// has.
inline srs_info make_srs_pdu(rnti_t                     rnti,
                             const bwp_configuration&   ul_bwp_cfg,
                             const cell_srs_res_config& cell,
                             const ue_srs_config&       ue,
                             bool                       pos_meas_requested)
{
  const cell_srs_resource& res = cell.res[ue.cell_res_id];

  srs_info pdu{};
  pdu.crnti             = rnti;
  pdu.bwp_cfg           = &ul_bwp_cfg;
  pdu.nof_antenna_ports = static_cast<uint8_t>(ue.nof_ports);
  pdu.symbols           = res.symbols;
  // NOTE: The SRS frequency hopping is disabled, and the SRS has no repetitions. See TS 38.211, Section 6.4.1.4.3.
  pdu.nof_repetitions = srs_nof_symbols::n1;

  pdu.config_index         = cell.c_srs;
  pdu.sequence_id          = res.sequence_id;
  pdu.bw_index             = 0;
  pdu.tx_comb              = cell.tx_comb;
  pdu.comb_offset          = res.tx_comb_offset.value();
  pdu.cyclic_shift         = res.cs;
  pdu.freq_position        = res.freq_dom_position;
  pdu.freq_shift           = cell.freq_domain_shift;
  pdu.freq_hopping         = 0;
  pdu.group_or_seq_hopping = srs_group_or_sequence_hopping::neither;
  if (cell.type == srs_type::periodic) {
    pdu.resource_type = srs_resource_type::periodic;
    pdu.t_srs_period  = cell.period;
    pdu.t_offset      = ue.offset;
  } else {
    pdu.resource_type = srs_resource_type::aperiodic;
  }

  pdu.normalized_channel_iq_matrix_requested = true;
  pdu.positioning_report_requested           = pos_meas_requested;

  return pdu;
}

/// Builds the SRS PDU of an SRS resource of a positioning measurement request. Unlike the overload above, the resource
/// comes complete from the request, and not from the SRS configuration of the cell and the UE.
inline srs_info
make_srs_pdu(rnti_t rnti, const bwp_configuration& ul_bwp_cfg, const srs_resource& res, bool pos_meas_requested)
{
  srs_info pdu{};
  pdu.crnti             = rnti;
  pdu.bwp_cfg           = &ul_bwp_cfg;
  pdu.nof_antenna_ports = static_cast<uint8_t>(res.nof_ports);
  pdu.symbols           = get_srs_symbol_range(res, ul_bwp_cfg.cp);
  pdu.nof_repetitions   = res.res_mapping.rept_factor;

  pdu.config_index         = res.freq_hop.c_srs;
  pdu.sequence_id          = res.sequence_id;
  pdu.bw_index             = res.freq_hop.b_srs;
  pdu.tx_comb              = res.tx_comb.size;
  pdu.comb_offset          = res.tx_comb.tx_comb_offset;
  pdu.cyclic_shift         = res.tx_comb.tx_comb_cyclic_shift;
  pdu.freq_position        = res.freq_domain_pos;
  pdu.freq_shift           = res.freq_domain_shift;
  pdu.freq_hopping         = res.freq_hop.b_hop;
  pdu.group_or_seq_hopping = res.grp_or_seq_hop;
  pdu.resource_type        = res.res_type;
  if (res.periodicity_and_offset.has_value()) {
    pdu.t_srs_period = res.periodicity_and_offset->period;
    pdu.t_offset     = res.periodicity_and_offset->offset;
  }

  pdu.normalized_channel_iq_matrix_requested = true;
  pdu.positioning_report_requested           = pos_meas_requested;

  return pdu;
}

} // namespace ocudu

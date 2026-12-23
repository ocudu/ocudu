// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "du_ue_positioning_info_procedure.h"
#include "du_positioning_srs_config.h"
#include "ocudu/adt/format.h"

using namespace ocudu;
using namespace odu;

du_ue_positioning_info_procedure::du_ue_positioning_info_procedure(const du_positioning_info_request& req_,
                                                                   du_cell_manager&                   du_cells_,
                                                                   du_ue_manager_repository&          ue_mng_) :
  req(req_), du_cells(du_cells_), ue_mng(ue_mng_), ue(*ue_mng.find_ue(req.ue_index))
{
}

void du_ue_positioning_info_procedure::operator()(coro_context<async_task<du_positioning_info_response>>& ctx)
{
  CORO_BEGIN(ctx);

  // Initiate UE configuration to transmit SRS signals for positioning.
  // TODO

  // Prepare SRS configuration.
  CORO_RETURN(create_response(true));
}

du_positioning_info_response du_ue_positioning_info_procedure::create_response(bool success)
{
  du_positioning_info_response resp;

  if (not success) {
    return resp;
  }

  auto pcell_it = ue.resources->cell_group.cells.find(SERVING_PCELL_IDX);
  if (pcell_it == ue.resources->cell_group.cells.end()) {
    // UE without PCell resources.
    return resp;
  }

  const ue_cell_config& pcell_cfg = pcell_it->second;
  du_cell_index_t       cell_idx  = pcell_cfg.serv_cell_cfg.cell_index;
  const du_cell_config& cell_cmn  = du_cells.get_cell_cfg(cell_idx);

  const std::optional<cell_srs_rrm_config> cell_srs = make_cell_srs_rrm_config(cell_cmn.ran);
  if (not cell_srs.has_value()) {
    // A cell without SRS has no SRS resource for the UE to transmit, so there is no SRS carrier to report.
    return resp;
  }

  // Fill PCell params.
  resp.srs_carriers.resize(1);
  // pointA
  resp.srs_carriers[0].point_a = cell_cmn.ran.ul_cfg_common.freq_info_ul.absolute_freq_point_a;
  // freq shift 7.5kHz
  resp.srs_carriers[0].freq_shift_7p5khz_present = cell_cmn.ran.ul_cfg_common.freq_info_ul.freq_shift_7p5khz_present;
  // uplink ChannelBW per SCS list
  resp.srs_carriers[0].ul_ch_bw_per_scs_list = cell_cmn.ran.ul_cfg_common.freq_info_ul.scs_carrier_list;
  // active UL BWP.
  resp.srs_carriers[0].ul_bwp_cfg = cell_cmn.ran.ul_cfg_common.init_ul_bwp.generic_params;
  // srsConfig.
  ocudu_assert(pcell_cfg.rrm.srs.has_value(), "The UE of a cell with SRS has an SRS resource");
  resp.srs_carriers[0].srs_cfg = make_ue_srs_config_t(*cell_srs, *pcell_cfg.rrm.srs);
  // PCI
  resp.srs_carriers[0].pci = cell_cmn.ran.pci;

  return resp;
}

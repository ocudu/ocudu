// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/scheduler/config/cell_bwp_res_config.h"
#include "ocudu/adt/format.h"
#include "ocudu/ran/csi_report/csi_report_config_helpers.h"
#include "ocudu/scheduler/config/bwp_builder_params.h"
#include "ocudu/scheduler/config/csi_helper.h"
#include "ocudu/scheduler/config/pucch_default_resource.h"
#include "ocudu/scheduler/config/pucch_resource_generator.h"
#include "ocudu/scheduler/config/ran_cell_config.h"
#include "ocudu/scheduler/config/ran_cell_config_helper.h"

using namespace ocudu;

static std::optional<cell_bwp_csi_config> make_cell_bwp_csi_config(const ran_cell_config& cell_cfg)
{
  if (not cell_cfg.init_bwp.csi.has_value()) {
    return std::nullopt;
  }

  // The UE resources of the CSI-MeasConfig do not change the cell parameters.
  csi_helper::csi_meas_config_builder_params params = config_helpers::make_csi_meas_config_builder_params(cell_cfg);
  const auto&           pusch_td_alloc_list = cell_cfg.ul_cfg_common.init_ul_bwp.pusch_cfg_common->pusch_td_alloc_list;
  const csi_meas_config csi_meas            = csi_helper::make_csi_meas_config(params, pusch_td_alloc_list);

  cell_bwp_csi_config csi{
      .report_type     = is_pusch_configured(csi_meas) ? csi_report_type::aperiodic : csi_report_type::periodic,
      .type1_report    = {},
      .type2_report    = std::nullopt,
      .nzp_csi_rs_list = csi_meas.nzp_csi_rs_res_list,
      .zp_csi_rs_list  = csi_helper::make_periodic_zp_csi_rs_resource_list(params),
  };
  if (params.csi_params.type2_codebook.has_value()) {
    csi.type2_report = create_csi_report_configuration(csi_meas);
    params.csi_params.type2_codebook.reset();
    csi.type1_report = create_csi_report_configuration(csi_helper::make_csi_meas_config(params, pusch_td_alloc_list));
  } else {
    csi.type1_report = create_csi_report_configuration(csi_meas);
  }
  return csi;
}

static cell_dl_bwp_res_config make_cell_dl_bwp_res_config(const ran_cell_config& cell_cfg)
{
  cell_dl_bwp_res_config res;
  if (cell_cfg.init_bwp.pdcch_cfg.has_value()) {
    res.ded_pdcchs.push_back(*cell_cfg.init_bwp.pdcch_cfg);
  }
  res.csi = make_cell_bwp_csi_config(cell_cfg);
  return res;
}

/// Makes the configured grant of the cell from the one that the RRM allocates.
static std::optional<cell_cg_res_config> make_cell_cg_res_config(const std::optional<cell_cg_rrm_config>& cg)
{
  if (not cg.has_value()) {
    return std::nullopt;
  }
  cell_cg_res_config cfg{.periodicity        = cg->periodicity,
                         .nof_harq_processes = cg->nof_harq_processes,
                         .uci_beta_offsets   = cg->uci_beta_offsets,
                         .nof_rbs_per_ue     = cg->nof_rbs_per_ue};
  if (cg->type1.has_value()) {
    cfg.type1 = cell_cg_res_config::type1_grant{.time_domain_allocation = cg->type1->time_domain_allocation,
                                                .mcs                    = cg->type1->mcs,
                                                .bwp_nof_rbs            = cg->type1->bwp_nof_rbs};
  }
  return cfg;
}

static std::optional<cell_srs_res_config> make_cell_srs_res_config(const std::optional<cell_srs_rrm_config>& srs)
{
  if (not srs.has_value()) {
    return std::nullopt;
  }

  cell_srs_res_config cfg;
  cfg.type                  = srs->type;
  cfg.period                = srs->period_or_prohibit_time;
  cfg.tx_comb               = srs->tx_comb;
  cfg.c_srs                 = srs->c_srs;
  cfg.freq_domain_shift     = srs->freq_domain_shift;
  cfg.aperiodic_slot_offset = srs->aperiodic_slot_offset;
  cfg.res                   = srs->res;
  return cfg;
}

cell_bwp_res_config ocudu::make_cell_bwp_res_config(const ran_cell_config& cell_cfg, const cell_rrm_config& rrm_cfg)
{
  const unsigned bwp_size_rbs     = cell_cfg.ul_cfg_common.init_ul_bwp.generic_params.crbs.length();
  const unsigned pucch_res_common = cell_cfg.ul_cfg_common.init_ul_bwp.pucch_cfg_common.value().pucch_resource_common;
  cell_bwp_res_config res{
      .dl = make_cell_dl_bwp_res_config(cell_cfg),
      .ul = {.pucch =
                 {
                     .common    = config_helpers::generate_cell_common_pucch_res_list(pucch_res_common, bwp_size_rbs),
                     .dedicated = rrm_cfg.pucch.res,
                 },
             .pusch = {.x_ov_head                   = rrm_cfg.pusch.x_ov_head,
                       .transform_precoding_enabled = rrm_cfg.pusch.transform_precoding_enabled,
                       .dmrs_add_pos                = rrm_cfg.pusch.dmrs_add_pos,
                       .dmrs_max_len                = rrm_cfg.pusch.dmrs_max_len,
                       .uci_beta_offsets            = rrm_cfg.pusch.uci_beta_offsets,
                       .rep_td_alloc_list           = rrm_cfg.pusch.rep_td_alloc_list},
             .cg    = make_cell_cg_res_config(rrm_cfg.cg),
             .srs   = make_cell_srs_res_config(rrm_cfg.srs)}};
  res.dl.pdsch = {.x_ov_head         = rrm_cfg.pdsch.x_ov_head,
                  .dmrs_add_pos      = rrm_cfg.pdsch.dmrs_add_pos,
                  .dmrs_max_len      = rrm_cfg.pdsch.dmrs_max_len,
                  .rbg_sz            = rrm_cfg.pdsch.rbg_sz,
                  .rep_td_alloc_list = rrm_cfg.pdsch.rep_td_alloc_list};

  return res;
}

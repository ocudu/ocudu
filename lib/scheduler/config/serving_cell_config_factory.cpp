// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/scheduler/config/serving_cell_config_factory.h"
#include "ocudu/adt/format.h"
#include "ocudu/ran/du_types.h"
#include "ocudu/ran/pusch/pusch_antenna_ports_mapping.h"
#include "ocudu/ran/ssb/ssb_mapping.h"
#include "ocudu/scheduler/config/bwp_builder_params.h"
#include "ocudu/scheduler/config/cell_bwp_res_config.h"
#include "ocudu/scheduler/config/csi_helper.h"
#include "ocudu/scheduler/config/pucch_resource_builder_params.h"
#include "ocudu/scheduler/config/pucch_resource_generator.h"
#include "ocudu/scheduler/config/ran_cell_config.h"
#include "ocudu/scheduler/config/ran_cell_config_helper.h"
#include "ocudu/scheduler/config/rlm_helper.h"
#include "ocudu/scheduler/config/sched_cell_config_helpers.h"
#include "ocudu/scheduler/config/serving_cell_config_builder.h"
#include "ocudu/scheduler/config/ue_bwp_config.h"
#include <vector>

using namespace ocudu;
using namespace ocudu::config_helpers;

static std::optional<radio_link_monitoring_config> make_default_rlm_config(const ran_cell_config& cell_cfg)
{
  const rlm_resource_type rlm_type = cell_cfg.init_bwp.rlm.type;
  if (rlm_type == rlm_resource_type::default_type) {
    return std::nullopt;
  }

  const uint8_t l_max = ssb_get_L_max(cell_cfg.ssb_cfg.scs, cell_cfg.dl_carrier.arfcn_f_ref, cell_cfg.dl_carrier.band);

  rlm_helper::rlm_builder_params rlm_params;
  if (rlm_type == rlm_resource_type::ssb || rlm_type == rlm_resource_type::ssb_and_csi_rs) {
    rlm_params = rlm_helper::rlm_builder_params(rlm_type, l_max, cell_cfg.ssb_cfg.ssb_beams.get_ssb_bitmap());
  } else {
    rlm_params = rlm_helper::rlm_builder_params(rlm_type, l_max);
  }

  std::vector<nzp_csi_rs_resource> csi_rs_resources;
  if (cell_cfg.init_bwp.csi.has_value()) {
    csi_helper::csi_meas_config_builder_params csi_params =
        config_helpers::make_csi_meas_config_builder_params(cell_cfg);

    csi_rs_resources = csi_helper::make_nzp_csi_rs_resource_list(csi_params);
  }

  radio_link_monitoring_config rlm_cfg = rlm_helper::make_radio_link_monitoring_config(rlm_params, csi_rs_resources);
  if (rlm_cfg.rlm_resources.empty()) {
    return std::nullopt;
  }
  return rlm_cfg;
}

static pusch_config make_default_pusch_config(const ran_cell_config& cell_cfg)
{
  pusch_config cfg{};
  const auto&  cell_pusch_cfg = cell_cfg.init_bwp.pusch;

  // > PUSCH power control config.
  cfg.pusch_pwr_ctrl =
      pusch_config::pusch_power_control{.msg3_alpha               = alpha::alpha1,
                                        .p0_nominal_without_grant = cell_pusch_cfg.p0_nominal_without_grant,
                                        .p0_alphasets             = {},
                                        .pathloss_ref_rs          = {},
                                        .sri_pusch_mapping        = {}};
  cfg.pusch_pwr_ctrl->p0_alphasets.emplace_back(pusch_config::pusch_power_control::p0_pusch_alphaset{
      .id = static_cast<p0_pusch_alphaset_id>(0), .p0 = 0, .p0_pusch_alpha = alpha::alpha1});
  cfg.pusch_pwr_ctrl->pathloss_ref_rs.emplace_back(pusch_config::pusch_power_control::pusch_pathloss_ref_rs{
      .id = static_cast<pusch_config::pusch_power_control::pusch_pathloss_ref_rs_id>(0), .rs = 0});
  cfg.pusch_pwr_ctrl->sri_pusch_mapping.emplace_back(pusch_config::pusch_power_control::sri_pusch_pwr_ctrl{
      .id                           = static_cast<pusch_config::pusch_power_control::sri_pusch_pwr_ctrl_id>(0),
      .sri_pusch_pathloss_ref_rs_id = static_cast<pusch_config::pusch_power_control::pusch_pathloss_ref_rs_id>(0),
      .sri_p0_pusch_alphaset_id     = static_cast<p0_pusch_alphaset_id>(0),
      .closed_loop_idx = pusch_config::pusch_power_control::sri_pusch_pwr_ctrl::sri_pusch_closed_loop_index::i0});
  if (cell_pusch_cfg.p0_pusch_alpha.has_value()) {
    cfg.pusch_pwr_ctrl->p0_alphasets.front().p0_pusch_alpha = *cell_pusch_cfg.p0_pusch_alpha;
  }

  return cfg;
}

static srs_config make_default_srs_config(const ran_cell_config& cell_cfg, const ue_bwp_config& ue_bwp_cfg)
{
  srs_config cfg{};

  // A cell without SRS gets the placeholder resource of the default parameters.
  const srs_builder_params cell_srs_cfg = cell_cfg.init_bwp.srs_cfg.value_or(srs_builder_params{});

  cfg.srs_res_list.emplace_back();
  // TODO: Verify correctness of the config based on what we support.
  srs_config::srs_resource& res    = cfg.srs_res_list.back();
  res.id                           = {0, static_cast<srs_config::srs_res_id>(0)};
  res.nof_ports                    = ue_bwp_cfg.ul.srs.nof_ports;
  res.tx_comb.size                 = cell_srs_cfg.tx_comb;
  res.tx_comb.tx_comb_offset       = 0;
  res.tx_comb.tx_comb_cyclic_shift = 0;
  res.res_mapping.start_pos        = static_cast<uint8_t>(cell_srs_cfg.nof_symbols) - 1U;
  res.res_mapping.nof_symb         = cell_srs_cfg.nof_symbols;
  res.res_mapping.rept_factor      = srs_nof_symbols::n1;
  res.freq_domain_pos              = 0;
  res.freq_domain_shift            = cell_srs_cfg.c_srs.has_value() ? cell_srs_cfg.freq_domain_shift.value() : 0;
  // NOTE: C_SRS, B_SRS and B_hop are chosen to disable SRS frequency hopping and to monitor SRS over smallest
  // possible BW i.e. 4 RBs. See TS 38.211, Table 6.4.1.4.3-1.
  // This is done to cater to setups of all BWs until SRS is supported in scheduler.
  // TODO: Support SRS in scheduler.
  res.freq_hop.c_srs = cell_srs_cfg.c_srs.value_or(0);
  // We assume that the frequency hopping is disabled and that the SRS occupies all possible RBs within the BWP. Refer
  // to Section 6.4.1.4.3, TS 38.211.
  res.freq_hop.b_srs = 0;
  res.freq_hop.b_hop = 0;
  res.grp_or_seq_hop = srs_group_or_sequence_hopping::neither;
  res.sequence_id    = cell_cfg.pci;

  srs_config::srs_resource_set& res_set = cfg.srs_res_set_list.emplace_back();
  // Set the SRS resource set ID to 0, as there is only 1 SRS resource set per UE.
  res_set.id = static_cast<srs_config::srs_res_set_id>(0);
  res_set.srs_res_id_list.emplace_back(static_cast<srs_config::srs_res_id>(0));
  res_set.res_type =
      srs_config::srs_resource_set::aperiodic_resource_type{.aperiodic_srs_res_trigger = 1, .slot_offset = 7};

  res_set.srs_res_set_usage = srs_usage::codebook;
  res_set.p0                = cell_srs_cfg.p0;
  res_set.pathloss_ref_rs   = 0;

  if (cell_cfg.init_bwp.srs_cfg.has_value() and cell_srs_cfg.srs_type_enabled == srs_type::periodic) {
    res.res_type = srs_resource_type::periodic;
    // Set offset to 0. The offset will be updated later on, when the UE is allocated the SRS resources.
    res.periodicity_and_offset.emplace(
        srs_config::srs_periodicity_and_offset{.period = cell_srs_cfg.srs_period_prohib_time, .offset = 0});
    res_set.res_type.emplace<srs_config::srs_resource_set::periodic_resource_type>(
        srs_config::srs_resource_set::periodic_resource_type{});
  } else {
    // In case of aperiodic or disabled, we create an aperiodic SRS resource.
    res.res_type = srs_resource_type::aperiodic;
    res_set.res_type =
        srs_config::srs_resource_set::aperiodic_resource_type{.aperiodic_srs_res_trigger = 1, .slot_offset = 7};
  }

  return cfg;
}

static uplink_config make_default_ue_uplink_config(const ran_cell_config& cell_cfg, const ue_bwp_config& ue_bwp_cfg)
{
  // > UL Config.
  uplink_config ul_config{};

  // > PUSCH config.
  ul_config.init_ul_bwp.pusch_cfg.emplace(make_default_pusch_config(cell_cfg));

  // > SRS config.
  ul_config.init_ul_bwp.srs_cfg.emplace(make_default_srs_config(cell_cfg, ue_bwp_cfg));

  return ul_config;
}

static serving_cell_config make_default_serving_cell_config(const ran_cell_config& cell_cfg,
                                                            du_cell_index_t        cell_idx,
                                                            const ue_rrm_config&   ue_rrm_cfg,
                                                            const ue_bwp_config&   ue_bwp_cfg)
{
  serving_cell_config serv_cell;
  serv_cell.cell_index = cell_idx;

  // > PDCCH-Config.
  serv_cell.init_dl_bwp.pdcch_cfg = cell_cfg.init_bwp.pdcch_cfg;

  // > PDSCH-Config.

  // > RadioLinkMonitoringConfig.
  serv_cell.init_dl_bwp.rlm_cfg = make_default_rlm_config(cell_cfg);

  // > UL Config.
  serv_cell.ul_config.emplace(make_default_ue_uplink_config(cell_cfg, ue_bwp_cfg));

  // > CSI-MeasConfig.
  serv_cell.csi_meas_cfg = build_csi_meas_config(cell_cfg, generate_cell_pucch_res_list(cell_cfg), ue_rrm_cfg);

  return serv_cell;
}

static ue_rrm_config make_default_ue_rrm_cfg(const ran_cell_config& cell_cfg)
{
  ue_rrm_config cfg{
      .pucch =
          {
              .res_set_cfg_id = pucch_resource_set_config_id(0),
              .sr_res_id      = pucch_sr_resource_id(0),
              .sr_offset = cell_cfg.tdd_cfg.has_value() ? find_next_tdd_full_ul_slot(*cell_cfg.tdd_cfg).value() : 0U,
          },
      .pdsch =
          {
              .nof_harqs              = cell_cfg.init_bwp.pdsch.max_harq_procs,
              .harq_feedback_disabled = cell_cfg.init_bwp.pdsch.dl_harq_feedback_disabled,
              .max_nof_layers         = static_cast<uint8_t>(cell_cfg.init_bwp.pdsch.max_nof_layers),
              .mcs_table              = cell_cfg.init_bwp.pdsch.mcs_table,
              .interleaving           = cell_cfg.init_bwp.pdsch.interleaving_bundle_size,
          },
      .pusch =
          {
              .nof_harqs = cell_cfg.init_bwp.pusch.max_harq_procs,
              .harq_mode = cell_cfg.init_bwp.pusch.ul_harq_mode,
              .mcs_table = cell_cfg.init_bwp.pusch.mcs_table,
              .tx_cfg = tx_scheme_codebook{.max_rank = 1, .codebook_subset = tx_scheme_codebook_subset::non_coherent},
          },
  };
  if (cell_cfg.init_bwp.cg_cfg.has_value()) {
    cfg.cg.emplace();
    if (not cell_cfg.init_bwp.cg_cfg->is_type2()) {
      // Default grant of a Type 1 CG. The CG RRM replaces it when it allocates the grant of the UE.
      constexpr unsigned default_start_vrb = 10U;
      constexpr unsigned default_nof_rbs   = 10U;
      cfg.cg->vrbs                         = vrb_interval::start_and_len(default_start_vrb, default_nof_rbs);
    }
  }
  if (cell_cfg.init_bwp.csi.has_value() and cell_cfg.init_bwp.csi->csi_report_slot_offset.has_value()) {
    cfg.csi.periodic_report.emplace(ue_periodic_csi_rrm_config{
        .res_id = pucch_csi_resource_id(0), .offset = *cell_cfg.init_bwp.csi->csi_report_slot_offset});
  }
  return cfg;
}

static ue_bwp_config make_default_ue_bwp_cfg(const ran_cell_config& cell_cfg)
{
  return ue_bwp_config{
      .dl =
          {
              .pdsch =
                  {
                      .max_nof_layers = cell_cfg.init_bwp.pdsch.max_nof_layers,
                  },
          },
      .ul =
          {
              .srs =
                  {
                      .nof_ports = srs_config::srs_resource::nof_srs_ports::port1,
                  },
          },
  };
}

ue_cell_config ocudu::config_helpers::make_default_ue_cell_config(const ran_cell_config& cell_cfg,
                                                                  du_cell_index_t        cell_idx)
{
  ue_cell_config cfg{};
  cfg.rrm = make_default_ue_rrm_cfg(cell_cfg);
  cfg.bwps.emplace_back(make_default_ue_bwp_cfg(cell_cfg));
  cfg.serv_cell_cfg = make_default_serving_cell_config(cell_cfg, cell_idx, cfg.rrm, cfg.bwps.front());
  return cfg;
}

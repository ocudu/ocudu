// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "du_high_config_yaml_writer.h"
#include "apps/helpers/metrics/metrics_config_yaml_writer.h"
#include "apps/helpers/ntn/ntn_config_yaml_writer.h"
#include "du_high_config.h"
#include "ntn/du_high_ntn_config_yaml_writer.h"
#include "ocudu/adt/format.h"
#include "ocudu/adt/span.h"
#include "ocudu/adt/static_vector.h"

using namespace ocudu;

static void fill_du_high_metrics_layers_section(YAML::Node node, const du_high_unit_metrics_layer_config& config)
{
  node["enable_sched"]    = config.enable_scheduler;
  node["enable_sched_ue"] = config.enable_scheduler_ue;
  node["enable_rlc"]      = config.enable_rlc;
  node["enable_mac"]      = config.enable_mac;
  node["enable_du_proc"]  = config.enable_du_proc;
  node["enable_udp_f1u"]  = config.enable_udp_f1u;
}

static void fill_du_high_metrics_section(YAML::Node node, const du_high_unit_metrics_config& config)
{
  auto perdiodicity_node                = node["periodicity"];
  perdiodicity_node["du_report_period"] = config.du_report_period;

  fill_du_high_metrics_layers_section(node["layers"], config.layers_cfg);
}

static void fill_du_high_pcap_section(YAML::Node node, const du_high_unit_pcap_config& config)
{
  node["f1ap_filename"] = config.f1ap.filename;
  node["f1ap_enable"]   = config.f1ap.enabled;
  node["f1u_filename"]  = config.f1u.filename;
  node["f1u_enable"]    = config.f1u.enabled;
  node["rlc_filename"]  = config.rlc.filename;
  node["rlc_rb_type"]   = config.rlc.rb_type;
  node["rlc_enable"]    = config.rlc.enabled;
  node["mac_filename"]  = config.mac.filename;
  node["mac_type"]      = config.mac.type;
  node["mac_enable"]    = config.mac.enabled;
}

static void fill_du_high_log_section(YAML::Node node, const du_high_unit_logger_config& config)
{
  node["mac_level"]                        = ocudulog::basic_level_to_string(config.mac_level);
  node["rlc_level"]                        = ocudulog::basic_level_to_string(config.rlc_level);
  node["f1ap_level"]                       = ocudulog::basic_level_to_string(config.f1ap_level);
  node["f1u_level"]                        = ocudulog::basic_level_to_string(config.f1u_level);
  node["gtpu_level"]                       = ocudulog::basic_level_to_string(config.gtpu_level);
  node["ntn_level"]                        = ocudulog::basic_level_to_string(config.ntn_level);
  node["du_level"]                         = ocudulog::basic_level_to_string(config.du_level);
  node["hex_max_size"]                     = config.hex_max_size;
  node["broadcast_enabled"]                = config.broadcast_enabled;
  node["high_latency_diagnostics_enabled"] = config.high_latency_diagnostics_enabled;
  node["f1ap_json_enabled"]                = config.f1ap_json_enabled;
}

static void fill_schedtrace_section(YAML::Node node, const du_high_schedtrace_config& config)
{
  node["enabled"]         = config.enabled;
  node["path"]            = config.path;
  node["flush_period_ms"] = config.flush_period_ms;
}

static void fill_du_high_tracer_layers_section(YAML::Node node, const du_high_unit_tracer_config& config)
{
  node["du_high_enable"] = config.executor_tracing_enabled;
}

static void fill_du_high_trace_section(YAML::Node node, const du_high_unit_tracer_config& config)
{
  fill_du_high_tracer_layers_section(node["layers"], config);
  fill_schedtrace_section(node["schedtrace"], config.schedtrace);
}

static YAML::Node build_du_section(const du_high_unit_config& config)
{
  YAML::Node node;

  node["warn_on_drop"] = config.warn_on_drop;

  YAML::Node rlc_node;
  rlc_node["drb_rx_window_seg_size"]      = config.rlc_cfg.drb_rx_window_seg_size;
  rlc_node["drb_rx_window_seg_pool_size"] = config.rlc_cfg.drb_rx_window_seg_pool_size;
  rlc_node["drb_tx_window_seg_size"]      = config.rlc_cfg.drb_tx_window_seg_size;
  rlc_node["drb_tx_window_seg_pool_size"] = config.rlc_cfg.drb_tx_window_seg_pool_size;
  rlc_node["srb_rx_window_seg_size"]      = config.rlc_cfg.srb_rx_window_seg_size;
  rlc_node["srb_rx_window_seg_pool_size"] = config.rlc_cfg.srb_rx_window_seg_pool_size;
  rlc_node["srb_tx_window_seg_size"]      = config.rlc_cfg.srb_tx_window_seg_size;
  rlc_node["srb_tx_window_seg_pool_size"] = config.rlc_cfg.srb_tx_window_seg_pool_size;
  rlc_node["pdu_recycler_size"]           = config.rlc_cfg.pdu_recycler_size;
  node["rlc"]                             = rlc_node;

  return node;
}

static YAML::Node build_du_high_mac_cell_group_section(const du_high_unit_mac_cell_group_config& config)
{
  YAML::Node node;

  {
    YAML::Node bsr_node;
    bsr_node["periodic_bsr_timer"] = config.bsr_cfg.periodic_bsr_timer;
    bsr_node["retx_bsr_timer"]     = config.bsr_cfg.retx_bsr_timer;
    if (config.bsr_cfg.lc_sr_delay_timer.has_value()) {
      bsr_node["lc_sr_delay_timer"] = config.bsr_cfg.lc_sr_delay_timer.value();
    }

    node["bsr_cfg"] = bsr_node;
  }
  {
    YAML::Node phr_node;
    phr_node["phr_prohibit_timer"] = config.phr_cfg.phr_prohib_timer;

    node["phr_cfg"] = phr_node;
  }
  {
    YAML::Node sr_node;
    sr_node["sr_trans_max"] = config.sr_cfg.sr_trans_max;

    if (config.sr_cfg.sr_prohibit_timer.has_value()) {
      sr_node["sr_prohibit_timer"] = config.sr_cfg.sr_prohibit_timer.value();
    }

    node["sr_cfg"] = sr_node;
  }

  return node;
}

static YAML::Node build_du_high_ssb_section(const du_high_unit_ssb_config& config)
{
  YAML::Node node;

  for (const auto& ssb_beam : config.beams) {
    YAML::Node beam_node;
    beam_node["ssb_index"] = ssb_beam.ssb_index;
    if (ssb_beam.ref_beam_id.has_value()) {
      beam_node["ref_beam_id"] = ssb_beam.ref_beam_id.value();
    }
    node["beams"].push_back(beam_node);
  }
  node["ssb_period"]          = config.ssb_period_msec;
  node["ssb_block_power_dbm"] = config.ssb_block_power;
  node["pss_to_sss_epre_db"]  = config.pss_to_sss_epre == ssb_pss_to_sss_epre::dB_0 ? "0" : "3";

  return node;
}

static YAML::Node build_du_high_etws_section(const du_high_unit_sib_config::etws_config& config)
{
  YAML::Node node;

  node["si_period"] = config.si_period_rf;

  if (config.test.has_value()) {
    YAML::Node test_node;
    test_node["message_id"]         = config.test->message_id;
    test_node["serial_num"]         = config.test->serial_num;
    test_node["warning_type"]       = config.test->warning_type;
    test_node["data_coding_scheme"] = config.test->data_coding_scheme;
    test_node["warning_message"]    = config.test->warning_message;
    node["test"]                    = test_node;
  }

  return node;
}

static YAML::Node build_du_high_cmas_section(const du_high_unit_sib_config::cmas_config& config)
{
  YAML::Node node;

  node["si_period"] = config.si_period_rf;

  if (config.test.has_value()) {
    YAML::Node test_node;
    test_node["message_id"]         = config.test->message_id;
    test_node["serial_num"]         = config.test->serial_num;
    test_node["data_coding_scheme"] = config.test->data_coding_scheme;
    test_node["warning_message"]    = config.test->warning_message;
    node["test"]                    = test_node;
  }

  return node;
}

static YAML::Node build_du_high_pci_range_list(span<const pci_range_config> ranges)
{
  YAML::Node node;
  for (const auto& range : ranges) {
    YAML::Node range_node;
    range_node["start"] = range.start;
    range_node["size"]  = range.size;
    node.push_back(range_node);
  }
  return node;
}

static YAML::Node build_du_high_sib2_section(const du_high_unit_sib_config::sib2_config& config)
{
  YAML::Node node;

  node["q_hyst"]                    = config.q_hyst;
  node["thresh_serving_low_p"]      = config.thresh_serving_low_p;
  node["cell_reselection_priority"] = config.cell_reselection_priority;
  node["q_rx_lev_min"]              = config.q_rx_lev_min;
  node["s_intra_search_p"]          = config.s_intra_search_p;
  node["t_reselection_nr"]          = config.t_reselection_nr;

  return node;
}

static YAML::Node build_du_high_sib3_section(const du_high_unit_sib_config::sib3_config& config)
{
  YAML::Node node;

  for (const auto& neigh : config.intra_freq_neigh_cell_list) {
    YAML::Node neigh_node;
    neigh_node["pci"] = neigh.pci;
    // The offset is an int8_t, which the emitter would write as a character.
    neigh_node["q_offset_cell"] = static_cast<int>(neigh.q_offset_cell);
    node["intra_freq_neigh_cell_list"].push_back(neigh_node);
  }
  if (!config.intra_freq_excluded_cell_list.empty()) {
    node["intra_freq_excluded_cell_list"] = build_du_high_pci_range_list(config.intra_freq_excluded_cell_list);
  }

  return node;
}

static YAML::Node build_du_high_sib4_section(const du_high_unit_sib_config::sib4_config& config)
{
  YAML::Node node;

  for (const auto& carrier : config.inter_freq_carrier_freq_list) {
    YAML::Node carrier_node;
    carrier_node["arfcn"]                      = carrier.arfcn;
    carrier_node["ssb_scs"]                    = scs_to_khz(carrier.ssb_scs);
    carrier_node["derive_ssb_index_from_cell"] = carrier.derive_ssb_index_from_cell;
    carrier_node["q_rx_lev_min"]               = carrier.q_rx_lev_min;
    carrier_node["thresh_x_high_p"]            = carrier.thresh_x_high_p;
    carrier_node["thresh_x_low_p"]             = carrier.thresh_x_low_p;
    carrier_node["q_offset_freq"]              = carrier.q_offset_freq;
    node["inter_freq_carrier_freq_list"].push_back(carrier_node);
  }

  return node;
}

static YAML::Node build_du_high_sib5_section(const du_high_unit_sib_config::sib5_config& config)
{
  YAML::Node node;

  node["t_reselection_eutra"] = config.t_reselection_eutra;
  for (const auto& carrier : config.carrier_freq_list_eutra) {
    YAML::Node carrier_node;
    carrier_node["earfcn"]                 = carrier.earfcn;
    carrier_node["allowed_meas_bandwidth"] = carrier.allowed_meas_bandwidth;
    carrier_node["presence_antenna_port1"] = carrier.presence_antenna_port1;
    if (carrier.cell_reselection_priority.has_value()) {
      carrier_node["cell_reselection_priority"] = carrier.cell_reselection_priority.value();
    }
    carrier_node["thresh_x_high"] = carrier.thresh_x_high;
    carrier_node["thresh_x_low"]  = carrier.thresh_x_low;
    carrier_node["q_rx_lev_min"]  = carrier.q_rx_lev_min;
    carrier_node["q_qual_min"]    = carrier.q_qual_min;
    carrier_node["p_max_eutra"]   = carrier.p_max_eutra;
    node["carrier_freq_list_eutra"].push_back(carrier_node);
  }

  return node;
}

static YAML::Node build_du_high_sib16_section(const du_high_unit_sib_config::sib16_config& config)
{
  YAML::Node node;

  for (const auto& freq : config.freq_prio_list_slicing) {
    YAML::Node freq_node;
    freq_node["dl_implicit_carrier_freq"] = freq.dl_implicit_carrier_freq;
    for (const auto& slice : freq.slice_info_list) {
      YAML::Node slice_node;
      slice_node["nsag_id"]              = slice.nsag_id;
      slice_node["allowed"]              = slice.allowed;
      slice_node["reselection_priority"] = slice.reselection_priority;
      if (!slice.cells.empty()) {
        slice_node["cells_allowed"] = build_du_high_pci_range_list(slice.cells);
      }
      freq_node["slice_info_list"].push_back(slice_node);
    }
    node["freq_prio_list_slicing"].push_back(freq_node);
  }

  return node;
}

static YAML::Node build_du_high_sib_section(const du_high_unit_sib_config& config)
{
  YAML::Node node;

  node["si_window_length"] = config.si_window_len_slots;
  node["t300"]             = config.ue_timers_and_constants.t300;
  node["t301"]             = config.ue_timers_and_constants.t301;
  node["t310"]             = config.ue_timers_and_constants.t310;
  node["t311"]             = config.ue_timers_and_constants.t311;
  node["t319"]             = config.ue_timers_and_constants.t319;
  node["t304"]             = config.ue_timers_and_constants.t304;
  node["n310"]             = config.ue_timers_and_constants.n310;
  node["n311"]             = config.ue_timers_and_constants.n311;

  for (const auto& cell : config.si_sched_info) {
    YAML::Node si_node;
    si_node["si_period"] = cell.si_period_rf;

    YAML::Node sib_mapping;
    for (uint8_t sib_id : cell.sib_mapping_info) {
      sib_mapping.push_back(static_cast<unsigned>(sib_id));
    }
    si_node["sib_mapping"] = sib_mapping;

    if (cell.si_window_position.has_value()) {
      si_node["si_window_position"] = cell.si_window_position.value();
    }

    node["si_sched_info"].push_back(si_node);
  }

  // A SIB listed in si_sched_info needs its block to be accepted on parsing.
  if (config.sib2_cfg.has_value()) {
    node["sib2"] = build_du_high_sib2_section(config.sib2_cfg.value());
  }
  if (config.sib3_cfg.has_value()) {
    node["sib3"] = build_du_high_sib3_section(config.sib3_cfg.value());
  }
  if (config.sib4_cfg.has_value()) {
    node["sib4"] = build_du_high_sib4_section(config.sib4_cfg.value());
  }
  if (config.sib5_cfg.has_value()) {
    node["sib5"] = build_du_high_sib5_section(config.sib5_cfg.value());
  }
  if (config.sib16_cfg.has_value()) {
    node["sib16"] = build_du_high_sib16_section(config.sib16_cfg.value());
  }

  if (config.etws_cfg.has_value()) {
    node["etws"] = build_du_high_etws_section(config.etws_cfg.value());
  }
  if (config.cmas_cfg.has_value()) {
    node["cmas"] = build_du_high_cmas_section(config.cmas_cfg.value());
  }

  return node;
}

static YAML::Node build_du_high_ul_common_section(const du_high_unit_ul_common_config& config)
{
  YAML::Node node;

  if (config.p_max.has_value()) {
    node["p_max"] = config.p_max.value();
  }

  node["max_pucchs_per_slot"]    = config.max_pucchs_per_slot;
  node["max_ul_grants_per_slot"] = config.max_ul_grants_per_slot;

  return node;
}

static YAML::Node build_du_high_pdcch_section(const du_high_unit_pdcch_config& config)
{
  YAML::Node node;

  {
    YAML::Node common_node;
    common_node["ss0_index"] = config.common.ss0_index;
    for (auto ss1 : config.common.ss1_n_candidates) {
      common_node["ss1_n_candidates"].push_back(static_cast<unsigned>(ss1));
    }
    common_node["ss1_n_candidates"].SetStyle(YAML::EmitterStyle::Flow);

    if (config.common.max_coreset0_duration.has_value()) {
      common_node["max_coreset0_duration"] = static_cast<unsigned>(config.common.max_coreset0_duration.value());
    }
    if (config.common.coreset0_index.has_value()) {
      common_node["coreset0_index"] = config.common.coreset0_index.value();
    }

    node["common"] = common_node;
  }
  {
    YAML::Node dedicated_node;

    dedicated_node["dci_format_0_1_and_1_1"] = config.dedicated.dci_format_0_1_and_1_1;
    dedicated_node["ss2_type"] = config.dedicated.ss2_type == search_space_type::common ? "common" : "ue_dedicated";
    if (config.dedicated.coreset1_duration.has_value()) {
      dedicated_node["coreset1_duration"] = config.dedicated.coreset1_duration.value();
    }
    if (config.dedicated.coreset1_rb_start.has_value()) {
      dedicated_node["coreset1_rb_start"] = config.dedicated.coreset1_rb_start.value();
    }
    if (config.dedicated.coreset1_l_crb.has_value()) {
      dedicated_node["coreset1_l_crb"] = config.dedicated.coreset1_l_crb.value();
    }
    for (auto ss2 : config.dedicated.ss2_n_candidates) {
      dedicated_node["ss2_n_candidates"].push_back(static_cast<unsigned>(ss2));
    }
    dedicated_node["ss2_n_candidates"].SetStyle(YAML::EmitterStyle::Flow);
    dedicated_node["al_cqi_offset"] = config.dedicated.al_cqi_offset;

    node["dedicated"] = dedicated_node;
  }

  return node;
}

static std::string to_string(resource_allocation res_alloc)
{
  switch (res_alloc) {
    case resource_allocation::type_0:
      return "type0";
    case resource_allocation::type_1:
      return "type1";
    case resource_allocation::dynamic_switch:
      return "dynamic_switch";
  }
  return "";
}

static std::string to_string(dc_offset_t dc_offset)
{
  switch (dc_offset) {
    case dc_offset_t::center:
      return "center";
    case dc_offset_t::max:
    case dc_offset_t::min:
      return std::to_string(static_cast<int>(dc_offset));
    case dc_offset_t::outside:
      return "outside";
    case dc_offset_t::undetermined:
      return "undetermined";
    default:
      ocudu_assert(0, "Invalid PDSCH MCS table");
      break;
  }
  return {};
}

static YAML::Node build_du_high_pdsch_section(const du_high_unit_pdsch_config& config)
{
  YAML::Node node;

  node["min_ue_mcs"]                       = config.min_ue_mcs;
  node["max_ue_mcs"]                       = config.max_ue_mcs;
  node["fixed_rar_mcs"]                    = config.fixed_rar_mcs;
  node["fixed_sib1_mcs"]                   = config.fixed_sib1_mcs;
  node["nof_harqs"]                        = config.nof_harqs;
  node["harq_feedback_disabled"]           = !config.harq_feedback_disabled.empty()
                                                 ? fmt::format("0x{:08x}", config.harq_feedback_disabled.to_uint64())
                                                 : "false";
  node["max_nof_harq_retxs"]               = config.max_nof_harq_retxs;
  node["max_consecutive_kos"]              = config.max_consecutive_kos;
  node["mcs_table"]                        = to_string(config.mcs_table);
  node["max_nof_rep"]                      = config.max_nof_rep;
  node["cqi_rep_threshold"]                = config.cqi_rep_threshold;
  node["min_rb_size"]                      = config.min_rb_size;
  node["max_rb_size"]                      = config.max_rb_size;
  node["start_rb"]                         = config.start_rb;
  node["end_rb"]                           = config.end_rb;
  node["max_pdschs_per_slot"]              = config.max_pdschs_per_slot;
  node["olla_cqi_inc_step"]                = config.olla_cqi_inc;
  node["olla_target_bler"]                 = config.olla_target_bler;
  node["olla_max_cqi_offset"]              = config.olla_max_cqi_offset;
  node["dc_offset"]                        = to_string(config.dc_offset);
  node["harq_la_cqi_drop_threshold"]       = static_cast<unsigned>(config.harq_la_cqi_drop_threshold);
  node["harq_la_ri_drop_threshold"]        = static_cast<unsigned>(config.harq_la_ri_drop_threshold);
  node["dmrs_additional_position"]         = config.dmrs_add_pos;
  node["interleaving_bundle_size"]         = static_cast<unsigned>(config.interleaving_bundle_size);
  node["resource_allocation"]              = to_string(config.res_alloc);
  node["rbg_size"]                         = config.rbg_sz == rbg_size::config1 ? "config1" : "config2";
  node["enable_csi_rs_pdsch_multiplexing"] = config.enable_csi_rs_pdsch_multiplexing;

  if (config.max_rank.has_value()) {
    node["max_rank"] = *config.max_rank;
  }

  for (auto rv : config.rv_sequence) {
    node["rv_sequence"].push_back(rv);
  }
  node["rv_sequence"].SetStyle(YAML::EmitterStyle::Flow);

  return node;
}

static std::string to_string(pusch_mcs_table table)
{
  switch (table) {
    case pusch_mcs_table::qam64:
      return "qam64";
    case pusch_mcs_table::qam256:
      return "qam256";
    default:
      ocudu_assert(0, "Invalid PDSCH MCS table");
      break;
  }
  return {};
}

static YAML::Node build_du_high_pusch_section(const du_high_unit_pusch_config& config)
{
  YAML::Node node;

  node["min_ue_mcs"]  = config.min_ue_mcs;
  node["max_ue_mcs"]  = config.max_ue_mcs;
  node["harq_mode_b"] = !config.harq_mode_b.empty() ? fmt::format("0x{:08x}", config.harq_mode_b.to_uint64()) : "false";
  node["nof_harqs"]   = config.nof_harqs;
  node["max_nof_harq_retxs"]  = config.max_nof_harq_retxs;
  node["harq_retx_timeout"]   = config.harq_retx_timeout;
  node["max_consecutive_kos"] = config.max_consecutive_kos;
  node["mcs_table"]           = to_string(config.mcs_table);
  node["max_rank"]            = config.max_rank;
  node["max_nof_rep"]         = config.max_nof_rep;
  if (config.sinr_rep_threshold.has_value()) {
    node["sinr_rep_threshold"] = config.sinr_rep_threshold.value();
  }
  node["force_rep"]                    = config.force_rep;
  node["msg3_delta_preamble"]          = config.msg3_delta_preamble;
  node["p0_nominal_with_grant"]        = config.p0_nominal_with_grant;
  node["p0_nominal_without_grant"]     = config.p0_nominal_without_grant;
  node["max_puschs_per_slot"]          = config.max_puschs_per_slot;
  node["beta_offset_ack_idx_1"]        = config.beta_offset_ack_idx_1;
  node["beta_offset_ack_idx_2"]        = config.beta_offset_ack_idx_2;
  node["beta_offset_ack_idx_3"]        = config.beta_offset_ack_idx_3;
  node["beta_offset_csi_p1_idx_1"]     = config.beta_offset_csi_p1_idx_1;
  node["beta_offset_csi_p1_idx_2"]     = config.beta_offset_csi_p1_idx_2;
  node["beta_offset_csi_p2_idx_1"]     = config.beta_offset_csi_p2_idx_1;
  node["beta_offset_csi_p2_idx_2"]     = config.beta_offset_csi_p2_idx_2;
  node["min_k2"]                       = config.min_k2;
  node["dc_offset"]                    = to_string(config.dc_offset);
  node["olla_snr_inc_step"]            = config.olla_snr_inc;
  node["olla_target_bler"]             = config.olla_target_bler;
  node["olla_max_snr_offset"]          = config.olla_max_snr_offset;
  node["olla_min_pusch_snr"]           = config.olla_min_pusch_snr;
  node["dmrs_additional_position"]     = config.dmrs_add_pos;
  node["min_rb_size"]                  = config.min_rb_size;
  node["max_rb_size"]                  = config.max_rb_size;
  node["start_rb"]                     = config.start_rb;
  node["end_rb"]                       = config.end_rb;
  node["enable_cl_loop_pw_control"]    = config.enable_closed_loop_pw_control;
  node["enable_phr_bw_adaptation"]     = config.enable_phr_bw_adaptation;
  node["target_sinr"]                  = config.target_pusch_sinr;
  node["ref_path_loss"]                = config.path_loss_for_target_pusch_sinr;
  node["pl_compensation_factor"]       = config.path_loss_compensation_factor;
  node["enable_transform_precoding"]   = config.enable_transform_precoding;
  node["ema_alpha_cl_pw_control_sinr"] = config.ema_alpha_cl_pw_control_sinr;

  for (auto rv : config.rv_sequence) {
    node["rv_sequence"].push_back(rv);
  }
  node["rv_sequence"].SetStyle(YAML::EmitterStyle::Flow);

  return node;
}

static std::string to_string(max_pucch_code_rate code_rate)
{
  switch (code_rate) {
    case max_pucch_code_rate::dot_08:
      return "dot08";
    case max_pucch_code_rate::dot_15:
      return "dot15";
    case max_pucch_code_rate::dot_25:
      return "dot25";
    case max_pucch_code_rate::dot_35:
      return "dot35";
    case max_pucch_code_rate::dot_45:
      return "dot45";
    case max_pucch_code_rate::dot_60:
      return "dot60";
    case max_pucch_code_rate::dot_80:
      return "dot80";
    default:
      ocudu_assert(0, "Invalid PUCCH code rate");
      break;
  }
  return {};
}

static YAML::Node build_du_high_pucch_section(const du_high_unit_pucch_config& config)
{
  YAML::Node node;

  node["p0_nominal"] = config.p0_nominal;
  if (config.pucch_resource_common.has_value()) {
    node["pucch_resource_common"] = config.pucch_resource_common.value();
  }
  node["formats"]                  = to_string(config.formats);
  node["sr_period_ms"]             = config.sr_period_msec;
  node["resource_set_size"]        = config.res_set_size;
  node["nof_cell_res_set_configs"] = config.nof_cell_res_set_configs;
  node["nof_cell_sr_res"]          = config.nof_cell_sr_resources;
  node["nof_cell_csi_res"]         = config.nof_cell_csi_resources;
  if (config.nof_edge_prbs.has_value()) {
    node["nof_edge_prbs"] = config.nof_edge_prbs.value();
  }
  node["f0_intraslot_freq_hop"] = config.f0_intraslot_freq_hopping;
  node["f1_enable_occ"]         = config.f1_enable_occ;
  node["f1_nof_cyclic_shifts"]  = config.f1_nof_cyclic_shifts;
  node["f1_intraslot_freq_hop"] = config.f1_intraslot_freq_hopping;
  node["f2_max_nof_rbs"]        = config.f2_max_nof_rbs;
  node["f2_max_code_rate"]      = to_string(config.f2_max_code_rate);
  node["f2_intraslot_freq_hop"] = config.f2_intraslot_freq_hopping;
  node["f3_max_nof_rbs"]        = config.f3_max_nof_rbs;
  node["f3_max_code_rate"]      = to_string(config.f3_max_code_rate);
  node["f3_intraslot_freq_hop"] = config.f3_intraslot_freq_hopping;
  node["f3_additional_dmrs"]    = config.f3_additional_dmrs;
  node["f3_pi2_bpsk"]           = config.f3_pi2_bpsk;
  node["f4_intraslot_freq_hop"] = config.f4_intraslot_freq_hopping;
  node["f4_max_code_rate"]      = to_string(config.f4_max_code_rate);
  node["f4_additional_dmrs"]    = config.f4_additional_dmrs;
  node["f4_pi2_bpsk"]           = config.f4_pi2_bpsk;
  node["f4_occ_length"]         = config.f4_occ_length;
  node["min_k1"]                = config.min_k1;
  node["max_consecutive_kos"]   = config.max_consecutive_kos;
  if (config.sinr_threshold_dB.has_value()) {
    node["sinr_threshold"] = config.sinr_threshold_dB.value();
  }
  node["enable_cl_loop_pw_control"]    = config.enable_closed_loop_pw_control;
  node["target_sinr_f0"]               = config.pucch_f0_sinr_target_dB;
  node["target_sinr_f2"]               = config.pucch_f2_sinr_target_dB;
  node["target_sinr_f3"]               = config.pucch_f3_sinr_target_dB;
  node["ema_alpha_cl_pw_control_sinr"] = config.ema_alpha_cl_pw_control_sinr;
  if (config.f2_max_payload_bits.has_value()) {
    node["f2_max_payload"] = config.f2_max_payload_bits.value();
  }
  if (config.f3_max_payload_bits.has_value()) {
    node["f3_max_payload"] = config.f3_max_payload_bits.value();
  }
  {
    YAML::Node thresholds_node(YAML::NodeType::Sequence);
    for (float v : config.repetition_sinr_thresholds) {
      thresholds_node.push_back(v);
    }
    node["repetition_sinr_thresholds"] = thresholds_node;
  }
  if (!config.repetition_factors.empty()) {
    YAML::Node factors_node(YAML::NodeType::Sequence);
    for (unsigned v : config.repetition_factors) {
      factors_node.push_back(v);
    }
    node["repetition_factors"] = factors_node;
  }

  return node;
}

static YAML::Node build_du_high_prach_section(const du_high_unit_rach_config& config)
{
  YAML::Node node;

  if (config.prach_config_index.has_value()) {
    node["prach_config_index"] = config.prach_config_index.value();
  }
  node["total_nof_ra_preambles"]           = config.total_nof_ra_preambles;
  node["cfra_enabled"]                     = config.cfra_enabled;
  node["multiplex_uci_on_cf_rar_ul_grant"] = config.multiplex_uci_on_cf_rar_ul_grant;
  if (config.prach_frequency_start.has_value()) {
    node["prach_frequency_start"] = config.prach_frequency_start.value();
  }

  node["prach_root_sequence_index"] = config.prach_root_sequence_index;
  node["zero_correlation_zone"]     = config.zero_correlation_zone;
  node["fixed_msg3_mcs"]            = config.fixed_msg3_mcs;
  node["max_msg3_harq_retx"]        = config.max_msg3_harq_retx;
  node["msg3_dtx_sinr_threshold"]   = config.msg3_dtx_sinr_threshold;
  if (config.backoff_indicator_snr_threshold.has_value()) {
    node["backoff_indicator_snr_threshold"] = config.backoff_indicator_snr_threshold.value();
  }
  node["backoff_indicator_max_preambles"] = config.backoff_indicator_max_preambles;
  node["backoff_indicator_duration_ms"]   = config.backoff_indicator_duration_ms;
  node["preamble_rx_target_pw"]           = config.preamble_rx_target_pw;
  node["preamble_trans_max"]              = static_cast<unsigned>(config.preamble_trans_max);
  node["power_ramping_step_db"]           = static_cast<unsigned>(config.power_ramping_step_db);
  node["nof_ssb_per_ro"]                  = to_string(config.nof_ssb_per_ro);
  node["nof_cb_preambles_per_ssb"]        = static_cast<unsigned>(config.nof_cb_preambles_per_ssb);
  node["nof_prach_guardbands_rbs"]        = config.nof_prach_guardbands_rbs;
  for (auto id : config.ports) {
    node["ports"].push_back(static_cast<unsigned>(id));
  }
  node["ports"].SetStyle(YAML::EmitterStyle::Flow);
  if (config.ra_resp_window.has_value()) {
    node["ra_resp_window"] = config.ra_resp_window.value();
  }

  if (config.two_step.has_value()) {
    const auto& ts = *config.two_step;
    YAML::Node  two_step_node;
    two_step_node["cb_preambles_per_ssb_per_shared_ro"] = static_cast<unsigned>(ts.cb_preambles_per_ssb_per_shared_ro);
    two_step_node["msgA_rsrp_thres_dbm"]                = ts.msga_rsrp_thres_dbm;
    two_step_node["msgB_response_window_slots"]         = ts.msgb_response_window_slots;
    two_step_node["td_offset"]                          = static_cast<unsigned>(ts.td_offset);
    two_step_node["pusch_td_res_index"]                 = static_cast<unsigned>(ts.pusch_td_res_index);
    two_step_node["mcs"]                                = static_cast<unsigned>(ts.mcs);
    two_step_node["nof_prbs_per_msgA_po"]               = static_cast<unsigned>(ts.nof_prbs_per_msga_po);
    two_step_node["prb_start"]                          = ts.prb_start;
    two_step_node["po_fdm"]                             = static_cast<unsigned>(ts.po_fdm);
    node["two_step_rach"]                               = two_step_node;
  }

  return node;
}

static void fill_du_high_tdd_section(YAML::Node& node, const tdd_ul_dl_pattern_unit_config& config)
{
  node["dl_ul_tx_period"] = config.dl_ul_period_slots;
  node["nof_dl_slots"]    = config.nof_dl_slots;
  node["nof_dl_symbols"]  = config.nof_dl_symbols;
  node["nof_ul_slots"]    = config.nof_ul_slots;
  node["nof_ul_symbols"]  = config.nof_ul_symbols;
}

static YAML::Node build_du_high_tdd_section(const du_high_unit_tdd_ul_dl_config& config)
{
  YAML::Node node;

  fill_du_high_tdd_section(node, config.pattern1);

  if (config.pattern2.has_value()) {
    YAML::Node p2_node;
    fill_du_high_tdd_section(p2_node, config.pattern2.value());

    node["pattern2"] = p2_node;
  }

  return node;
}

static std::string to_string(pcch_config::nof_pf_per_drx_cycle cycle)
{
  switch (cycle) {
    case pcch_config::nof_pf_per_drx_cycle::halfT:
      return "halfT";
    case pcch_config::nof_pf_per_drx_cycle::oneT:
      return "oneT";
    case pcch_config::nof_pf_per_drx_cycle::quarterT:
      return "quarterT";
    case pcch_config::nof_pf_per_drx_cycle::oneEighthT:
      return "oneEighthT";
    case pcch_config::nof_pf_per_drx_cycle::oneSixteenthT:
      return "oneSixteenthT";
    default:
      ocudu_assert(0, "Invalid PCCH config");
      break;
  }
  return {};
}

static YAML::Node build_du_high_paging_section(const du_high_unit_paging_config& config)
{
  YAML::Node node;

  node["pg_search_space_id"]      = config.paging_search_space_id;
  node["default_pg_cycle_in_rf"]  = config.default_paging_cycle;
  node["nof_pf_per_paging_cycle"] = to_string(config.nof_pf);
  node["pf_offset"]               = config.pf_offset;
  node["nof_po_per_pf"]           = config.nof_po_per_pf;
  node["edrx_enabled"]            = config.edrx_enabled;

  return node;
}

static YAML::Node build_du_high_csi_section(const du_high_unit_csi_config& config)
{
  YAML::Node node;

  node["csi_rs_enabled"]         = config.csi_rs_enabled;
  node["csi_rs_period"]          = config.csi_rs_period_msec;
  node["pwr_ctrl_offset"]        = config.pwr_ctrl_offset;
  node["type2_codebook_enabled"] = config.type2_codebook_enabled;
  switch (config.report_type) {
    case csi_report_type::aperiodic:
      node["report_type"] = "aperiodic";
      break;
    case csi_report_type::periodic:
      node["report_type"] = "periodic";
      break;
    default:
      ocudu_assertion_failure("Invalid CSI report type");
      break;
  }
  if (config.meas_csi_slot_offset.has_value()) {
    node["meas_csi_slot_offset"] = config.meas_csi_slot_offset.value();
  }
  if (config.tracking_csi_slot_offset.has_value()) {
    node["tracking_csi_rs_slot_offset"] = config.tracking_csi_slot_offset.value();
  }
  if (config.zp_csi_slot_offset.has_value()) {
    node["zp_csi_rs_slot_offset"] = config.zp_csi_slot_offset.value();
  }

  return node;
}

static YAML::Node build_du_high_prs_section(const du_high_unit_prs_config& config)
{
  YAML::Node node;

  for (const auto& res_set : config.resource_sets) {
    YAML::Node res_set_node;
    res_set_node["comb_size"]         = static_cast<unsigned>(res_set.comb_size);
    res_set_node["nof_symbols"]       = static_cast<unsigned>(res_set.nof_symbols);
    res_set_node["periodicity_slots"] = res_set.periodicity_slots;
    res_set_node["slot_offset"]       = res_set.slot_offset;
    res_set_node["repetition_factor"] = res_set.repetition_factor;
    res_set_node["time_gap"]          = res_set.time_gap;
    if (res_set.bandwidth_prbs.has_value()) {
      res_set_node["bandwidth_prbs"] = res_set.bandwidth_prbs.value();
    }
    res_set_node["start_prb"]       = res_set.start_prb;
    res_set_node["power_offset_db"] = res_set.power_offset_db;

    for (const auto& res : res_set.resources) {
      YAML::Node res_node;
      res_node["sequence_id"]   = res.sequence_id;
      res_node["re_offset"]     = res.re_offset;
      res_node["slot_offset"]   = res.slot_offset;
      res_node["symbol_offset"] = res.symbol_offset;
      res_set_node["resources"].push_back(res_node);
    }

    node["resource_sets"].push_back(res_set_node);
  }

  return node;
}

static void fill_du_high_sched_expert_section(YAML::Node& node, const du_high_unit_scheduler_config& config)
{
  YAML::Node sched_node;
  sched_node["nof_preselected_newtx_ues"] = config.nof_preselected_newtx_ues;
  sched_node["paging_mcs_index"]          = config.paging_mcs_index;
  sched_node["paging_dci_aggr_lev"]       = config.paging_dci_aggr_lev;
  sched_node["max_paging_retries"]        = config.max_paging_retries;

  if (config.policy_cfg.has_value() and std::holds_alternative<time_qos_scheduler_config>(*config.policy_cfg)) {
    YAML::Node policy_node;
    YAML::Node policy_pf_node;
    policy_pf_node["pf_fairness_coeff"] = std::get<time_qos_scheduler_config>(*config.policy_cfg).pf_fairness_coeff;
    policy_pf_node["prio_enabled"]      = std::get<time_qos_scheduler_config>(*config.policy_cfg).priority_enabled;

    policy_node["qos_sched"] = policy_pf_node;
    sched_node["policy"]     = policy_node;
  }
  node["scheduler"] = sched_node;
}

static YAML::Node build_du_high_srs_section(const du_high_unit_srs_config& config)
{
  YAML::Node node;

  node["type_enabled"]         = config.srs_type_enabled;
  node["period_ms"]            = config.srs_period_prohibit_time_ms;
  node["max_nof_sym_per_slot"] = config.max_nof_symbols_per_slot;
  if (config.c_srs.has_value()) {
    node["c_srs"] = config.c_srs.value();
  }
  node["nof_sym_per_resource"] = config.nof_symbols;
  node["tx_comb"]              = config.tx_comb;
  node["cyclic_shift_reuse"]   = config.cyclic_shift_reuse_factor;
  node["sequence_id_reuse"]    = config.sequence_id_reuse_factor;
  node["p0"]                   = config.p0;

  return node;
}

static YAML::Node build_du_high_drx_section(const du_high_unit_drx_config& config)
{
  YAML::Node node;

  node["on_duration_timer"] = config.on_duration_timer;
  node["inactivity_timer"]  = config.inactivity_timer;
  node["retx_timer_dl"]     = config.retx_timer_dl;
  node["retx_timer_ul"]     = config.retx_timer_ul;
  node["long_cycle"]        = config.long_cycle;

  return node;
}

static YAML::Node build_du_high_cg_section(const du_high_configured_grants& config)
{
  YAML::Node node;

  if (config.periodicity_slots.has_value()) {
    node["periodicity_slots"] = config.periodicity_slots.value();
  }
  node["type2"]              = config.type2;
  node["mcs"]                = config.mcs;
  node["nof_harq_processes"] = config.nof_harq_processes;
  node["max_nof_cg_rbs"]     = config.max_nof_cell_cg_rbs;
  node["grant_size"]         = config.grant_size;
  if (config.requested_bitrate.has_value()) {
    node["requested_bitrate"] = config.requested_bitrate.value();
  }
  node["sinr_threshold"] = config.sinr_threshold_dB;

  return node;
}

static YAML::Node build_du_high_slice(const du_high_unit_cell_slice_config& config)
{
  YAML::Node node;

  node["sst"] = config.sst;
  node["sd"]  = config.sd;

  YAML::Node sched_cfg_node;
  sched_cfg_node["min_prb_policy_ratio"] = config.sched_cfg.min_prb_policy_ratio;
  sched_cfg_node["max_prb_policy_ratio"] = config.sched_cfg.max_prb_policy_ratio;
  sched_cfg_node["ded_prb_policy_ratio"] = config.sched_cfg.ded_prb_policy_ratio;
  sched_cfg_node["priority"]             = config.sched_cfg.priority;
  node["sched_cfg"]                      = sched_cfg_node;

  return node;
}

static YAML::Node build_cell_entry(const du_high_unit_base_cell_config& config)
{
  YAML::Node node;

  node["pci"] = config.pci;
  if (config.sector_id.has_value()) {
    node["sector_id"] = config.sector_id.value();
  }
  node["dl_arfcn"]              = config.dl_f_ref_arfcn.value();
  node["common_scs"]            = scs_to_khz(config.common_scs);
  node["channel_bandwidth_MHz"] = bs_channel_bandwidth_to_MHz(config.channel_bw_mhz);
  node["nof_antennas_ul"]       = config.nof_antennas_ul;
  node["nof_antennas_dl"]       = config.nof_antennas_dl;
  if (config.tx_ant_topology.has_value()) {
    node["tx_ant_topology"] = to_string(*config.tx_ant_topology);
  }
  node["plmn"] = config.plmn;
  if (!config.additional_plmns.empty()) {
    node["additional_plmns"] = config.additional_plmns;
  }
  node["tac"] = config.tac;
  if (!config.additional_tacs.empty()) {
    YAML::Node additional_tacs_node(YAML::NodeType::Sequence);
    for (tac_t tac : config.additional_tacs) {
      additional_tacs_node.push_back(tac);
    }
    node["additional_tacs"] = additional_tacs_node;
  }
  node["q_rx_lev_min"] = config.q_rx_lev_min;
  node["q_qual_min"]   = config.q_qual_min;
  if (config.pcg_cfg.p_nr_fr1.has_value()) {
    node["pcg_p_nr_fr1"] = config.pcg_cfg.p_nr_fr1.value();
  }
  if (config.geo_coordinates_cfg.has_value()) {
    const auto& geo_cfg              = config.geo_coordinates_cfg.value();
    YAML::Node  geo_coordinates_node = node["geo_coordinates"];
    if (const auto* cfg = std::get_if<du_high_unit_cell_geo_coordinates_normal_config>(&geo_cfg)) {
      YAML::Node normal_node                   = geo_coordinates_node["normal"];
      normal_node["latitude"]                  = cfg->latitude;
      normal_node["longitude"]                 = cfg->longitude;
      normal_node["altitude"]                  = cfg->altitude;
      normal_node["uncertainty_semi_major"]    = static_cast<unsigned>(cfg->uncertainty_semi_major);
      normal_node["uncertainty_semi_minor"]    = static_cast<unsigned>(cfg->uncertainty_semi_minor);
      normal_node["orientation_of_major_axis"] = static_cast<unsigned>(cfg->orientation_of_major_axis);
      normal_node["uncertainty_altitude"]      = static_cast<unsigned>(cfg->uncertainty_altitude);
      normal_node["confidence"]                = static_cast<unsigned>(cfg->confidence);
    } else if (const auto* ha_cfg = std::get_if<du_high_unit_cell_geo_coordinates_ha_config>(&geo_cfg)) {
      YAML::Node ha_node                   = geo_coordinates_node["high_accuracy"];
      ha_node["latitude"]                  = ha_cfg->latitude;
      ha_node["longitude"]                 = ha_cfg->longitude;
      ha_node["altitude"]                  = ha_cfg->altitude;
      ha_node["uncertainty_semi_major"]    = ha_cfg->uncertainty_semi_major;
      ha_node["uncertainty_semi_minor"]    = ha_cfg->uncertainty_semi_minor;
      ha_node["orientation_of_major_axis"] = static_cast<unsigned>(ha_cfg->orientation_of_major_axis);
      ha_node["horizontal_confidence"]     = static_cast<unsigned>(ha_cfg->horizontal_confidence);
      ha_node["uncertainty_altitude"]      = ha_cfg->uncertainty_altitude;
      ha_node["vertical_confidence"]       = static_cast<unsigned>(ha_cfg->vertical_confidence);
    }
  }
  if (config.antenna_orientation_cfg.has_value()) {
    YAML::Node orientation_node           = node["antenna_orientation"];
    orientation_node["bearing"]           = config.antenna_orientation_cfg->bearing;
    orientation_node["downtilt"]          = config.antenna_orientation_cfg->downtilt;
    orientation_node["slant"]             = config.antenna_orientation_cfg->slant;
    orientation_node["report_zenith_aoa"] = config.antenna_orientation_cfg->report_zenith_aoa;
  }
  if (config.band.has_value()) {
    node["band"] = static_cast<unsigned>(config.band.value());
  }
  node["mac_cell_group"] = build_du_high_mac_cell_group_section(config.mcg_cfg);
  node["ssb"]            = build_du_high_ssb_section(config.ssb_cfg);

  for (const auto& beam : config.ref_beams) {
    YAML::Node beam_node;
    beam_node["ref_beam_id"] = beam.ref_beam_id;
    beam_node["i_panel"]     = beam.i_panel;
    beam_node["i_pol"]       = beam.i_pol;
    beam_node["i_beam_dim1"] = beam.i_beam_dim1;
    beam_node["i_beam_dim2"] = beam.i_beam_dim2;
    node["ref_beams"].push_back(beam_node);
  }
  node["sib"]       = build_du_high_sib_section(config.sib_cfg);
  node["ul_common"] = build_du_high_ul_common_section(config.ul_common_cfg);
  node["pdcch"]     = build_du_high_pdcch_section(config.pdcch_cfg);
  node["pdsch"]     = build_du_high_pdsch_section(config.pdsch_cfg);
  node["pusch"]     = build_du_high_pusch_section(config.pusch_cfg);
  node["pucch"]     = build_du_high_pucch_section(config.pucch_cfg);
  node["prach"]     = build_du_high_prach_section(config.prach_cfg);
  if (config.tdd_ul_dl_cfg) {
    node["tdd_ul_dl_cfg"] = build_du_high_tdd_section(config.tdd_ul_dl_cfg.value());
  }

  node["paging"] = build_du_high_paging_section(config.paging_cfg);
  node["csi"]    = build_du_high_csi_section(config.csi_cfg);
  if (not config.prs_cfg.resource_sets.empty()) {
    node["prs"] = build_du_high_prs_section(config.prs_cfg);
  }
  node["srs"] = build_du_high_srs_section(config.srs_cfg);
  if (config.drx_cfg.long_cycle != 0) {
    node["drx"] = build_du_high_drx_section(config.drx_cfg);
  }
  if (config.cg_cfg.periodicity_slots.has_value()) {
    node["cg"] = build_du_high_cg_section(config.cg_cfg);
  }
  fill_du_high_sched_expert_section(node, config.scheduler_cfg);

  if (config.ntn_cfg) {
    fill_ntn_config_in_yaml_schema(node, config.ntn_cfg.value());
  }

  for (auto& slice : config.slice_cfg) {
    node["slicing"].push_back(build_du_high_slice(slice));
  }

  switch (config.rlm_cfg.resource_type) {
    case rlm_resource_type::default_type:
      node["rlm"]["rlm_resource_type"] = "default_type";
      break;
    case rlm_resource_type::ssb:
      node["rlm"]["rlm_resource_type"] = "ssb";
      break;
    case rlm_resource_type::csi_rs:
      node["rlm"]["rlm_resource_type"] = "csi_rs";
      break;
    case rlm_resource_type::ssb_and_csi_rs:
      node["rlm"]["rlm_resource_type"] = "ssb_and_csi_rs";
      break;
  }
  node["redcap"]["enabled"]                = config.redcap_cfg.enabled;
  node["redcap"]["intra_freq_reselection"] = config.redcap_cfg.intra_freq_reselection;
  node["redcap"]["cell_barred"]            = config.redcap_cfg.cell_barred;

  return node;
}

static void build_du_high_cells_section(YAML::Node& node, span<const du_high_unit_cell_config> cells)
{
  for (const auto& cell : cells) {
    node["cells"].push_back(build_cell_entry(cell.cell));
  }
}

static void fill_du_high_am_section(YAML::Node node, const du_high_unit_rlc_am_config& config)
{
  {
    YAML::Node tx_node            = node["tx"];
    tx_node["sn"]                 = config.tx.sn_field_length;
    tx_node["t-poll-retransmit"]  = config.tx.t_poll_retx;
    tx_node["max-retx-threshold"] = config.tx.max_retx_thresh;
    tx_node["poll-pdu"]           = config.tx.poll_pdu;
    tx_node["poll-byte"]          = config.tx.poll_byte;
    tx_node["max_window"]         = config.tx.max_window;
    tx_node["queue-size"]         = config.tx.queue_size;
  }
  {
    YAML::Node rx_node                 = node["rx"];
    rx_node["sn"]                      = config.rx.sn_field_length;
    rx_node["t-reassembly"]            = config.rx.t_reassembly;
    rx_node["t-status-prohibit"]       = config.rx.t_status_prohibit;
    rx_node["max_sn_per_status"]       = config.rx.max_sn_per_status;
    rx_node["max_nof_stored_segments"] = config.rx.max_nof_stored_segments;
  }
}

static void fill_du_high_um_bidir_section(YAML::Node node, const du_high_unit_rlc_um_config& config)
{
  {
    YAML::Node tx_node    = node["tx"];
    tx_node["sn"]         = config.tx.sn_field_length;
    tx_node["queue-size"] = config.tx.queue_size;
  }
  {
    YAML::Node rx_node                 = node["rx"];
    rx_node["sn"]                      = config.rx.sn_field_length;
    rx_node["t-reassembly"]            = config.rx.t_reassembly;
    rx_node["max_nof_stored_segments"] = config.rx.max_nof_stored_segments;
  }
}

static void fill_du_high_rlc_qos_section(YAML::Node node, const du_high_unit_rlc_bearer_config& config)
{
  node["mode"] = config.mode;
  if (config.mode == "am") {
    fill_du_high_am_section(node["am"], config.am);
  }
  if (config.mode == "um-bidir") {
    fill_du_high_um_bidir_section(node["um-bidir"], config.um);
  }
}

static void fill_du_high_f1u_qos_section(YAML::Node node, const du_high_unit_f1u_du_config& config)
{
  node["backoff_timer"] = config.t_notify;
}

static void fill_du_high_mac_qos_section(YAML::Node node, const du_high_unit_mac_config& config)
{
  if (config.triggered_ul_grant.has_value()) {
    YAML::Node trig_node    = node["triggered_ul_grant"];
    trig_node["delay"]      = static_cast<unsigned>(config.triggered_ul_grant->delay.count());
    trig_node["grant_size"] = static_cast<unsigned>(config.triggered_ul_grant->grant_size.value());
  }
  if (config.allowed_harq_mode.has_value()) {
    node["allowed_harq_mode"] = *config.allowed_harq_mode;
  }
  if (config.dl_harq_feedback.has_value()) {
    node["dl_harq_feedback"] = *config.dl_harq_feedback;
  }
}

static void fill_du_high_qos_entry(YAML::Node node, const du_high_unit_qos_config& config)
{
  node["five_qi"] = to_underlying(config.five_qi);
  fill_du_high_rlc_qos_section(node["rlc"], config.rlc);
  fill_du_high_f1u_qos_section(node["f1u_du"], config.f1u_du);
  // The MAC section is only emitted when it carries non-default values.
  if (config.mac.triggered_ul_grant.has_value() or config.mac.allowed_harq_mode.has_value() or
      config.mac.dl_harq_feedback.has_value()) {
    fill_du_high_mac_qos_section(node["mac"], config.mac);
  }
}

static YAML::Node get_last_entry(YAML::Node node)
{
  auto it = node.begin();
  for (unsigned i = 1; i != node.size(); ++i) {
    ++it;
  }
  return *it;
}

static void fill_qos_section(YAML::Node node, span<const du_high_unit_qos_config> qos_cfg)
{
  auto qos_node = node["qos"];
  for (const auto& qos : qos_cfg) {
    auto node_entry = std::find_if(qos_node.begin(), qos_node.end(), [five = qos.five_qi](const YAML::Node& tmp) {
      return static_cast<uint16_t>(five) == tmp["five_qi"].as<uint16_t>();
    });
    if (node_entry != qos_node.end()) {
      YAML::Node node_five = *node_entry;
      fill_du_high_qos_entry(node_five, qos);
    } else {
      qos_node.push_back(YAML::Node());
      fill_du_high_qos_entry(get_last_entry(qos_node), qos);
    }
  }
}

static void fill_custom_freq_bands_section(YAML::Node& node, const std::vector<du_high_unit_custom_band_config>& bands)
{
  for (const auto& cb : bands) {
    YAML::Node entry;
    entry["band_nr"]     = cb.band_nr;
    entry["dl_freq_min"] = cb.dl_freq_min;
    entry["dl_freq_max"] = cb.dl_freq_max;
    if (cb.ul_freq_min.has_value()) {
      entry["ul_freq_min"] = *cb.ul_freq_min;
      entry["ul_freq_max"] = *cb.ul_freq_max;
    }
    entry["f_raster"]     = band_helper::delta_freq_raster_to_khz(cb.f_raster);
    entry["ssb_scs"]      = scs_to_khz(cb.ssb_scs);
    entry["ssb_case_c"]   = cb.ssb_case_c;
    entry["min_40mhz_bw"] = cb.min_40mhz_bw;
    entry["delta_gscn"]   = static_cast<unsigned>(cb.delta_gscn);
    entry["ntn"]          = cb.ntn;
    node["custom_freq_bands"].push_back(entry);
  }
}

static void build_du_high_srb_section(YAML::Node& node, const std::vector<du_high_unit_srb_config>& srbs)
{
  for (const auto& srb : srbs) {
    YAML::Node entry;
    entry["srb_id"] = srb.srb_id;
    fill_du_high_am_section(entry["rlc"], srb.rlc);
    if (srb.mac.triggered_ul_grant.has_value()) {
      entry["mac"]["triggered_ul_grant"]["delay"] = srb.mac.triggered_ul_grant->delay.count();
    }
    node["srbs"].push_back(entry);
  }
}

static YAML::Node build_du_high_testmode_section(const du_high_unit_test_mode_config& config)
{
  YAML::Node node;
  {
    YAML::Node ue_node;

    ue_node["rnti"]                      = to_underlying(config.test_ue.rnti);
    ue_node["nof_ues"]                   = config.test_ue.nof_ues;
    ue_node["ue_creation_stagger_slots"] = config.test_ue.ue_creation_stagger_slots;
    if (config.test_ue.auto_ack_indication_delay.has_value()) {
      ue_node["auto_ack_indication_delay"] = config.test_ue.auto_ack_indication_delay.value();
    }
    if (config.test_ue.attach_detach_duration_ms.has_value()) {
      ue_node["attach_detach_duration_ms"] = config.test_ue.attach_detach_duration_ms.value();
    }
    ue_node["attach_detach_guard_duration_ms"] = config.test_ue.attach_detach_guard_duration_ms;
    ue_node["pdsch_active"]                    = config.test_ue.pdsch_active;
    ue_node["pusch_active"]                    = config.test_ue.pusch_active;
    ue_node["cqi"]                             = config.test_ue.cqi;
    ue_node["ri"]                              = config.test_ue.ri;
    ue_node["pmi"]                             = config.test_ue.pmi;
    ue_node["i_1_1"]                           = config.test_ue.i_1_1;
    ue_node["i_1_3"]                           = config.test_ue.i_1_3;
    ue_node["i_2"]                             = config.test_ue.i_2;

    node["test_ue"] = ue_node;
  }

  return node;
}

void ocudu::fill_du_high_config_in_yaml_schema(YAML::Node& node, const du_high_parsed_config& parsed_cfg)
{
  const du_high_unit_config& config = parsed_cfg.config;
  node["gnb_id"]                    = config.gnb_id.id;
  node["gnb_id_bit_length"]         = static_cast<unsigned>(config.gnb_id.bit_length);
  node["gnb_du_id"]                 = static_cast<uint64_t>(config.gnb_du_id);

  app_helpers::fill_metrics_appconfig_in_yaml_schema(node, config.metrics.common_metrics_cfg);
  fill_du_high_log_section(node["log"], config.loggers);
  fill_du_high_trace_section(node["trace"], config.tracer);
  fill_du_high_metrics_section(node["metrics"], config.metrics);
  fill_du_high_pcap_section(node["pcap"], config.pcaps);
  node["du"] = build_du_section(config);
  if (config.test_mode_cfg.test_ue.rnti != rnti_t::INVALID_RNTI) {
    node["test_mode"] = build_du_high_testmode_section(config.test_mode_cfg);
  }

  fill_custom_freq_bands_section(node, config.custom_freq_bands);
  fill_qos_section(node, config.qos_cfg);
  // Emit a 'cell_cfg' section from the original common base cell config (the CLI schema treats it as
  // the template propagated to every cell during parsing, so per-cell overrides applied later don't
  // appear here). Only do so when at least one cell is configured.
  if (!config.cells_cfg.empty()) {
    node["cell_cfg"] = build_cell_entry(parsed_cfg.common_cell_cfg);
  }
  build_du_high_cells_section(node, config.cells_cfg);
  build_du_high_srb_section(node, config.srb_cfg);
  fill_ntn_satellites_in_yaml_schema(node, config.ntn_satellites);
}

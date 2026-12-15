// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "pdu_session_routine_helpers.h"
#include "ocudu/asn1/rrc_nr/cell_group_config.h"
#include "ocudu/support/async/coroutine.h"

using namespace ocudu;
using namespace ocudu::ocucp;

void ocudu::ocucp::fill_e1ap_drb_pdcp_config(e1ap_pdcp_config& e1ap_pdcp_cfg, const pdcp_config& cu_cp_pdcp_cfg)
{
  e1ap_pdcp_cfg.pdcp_sn_size_ul = cu_cp_pdcp_cfg.tx.sn_size;
  e1ap_pdcp_cfg.pdcp_sn_size_dl = cu_cp_pdcp_cfg.rx.sn_size;
  e1ap_pdcp_cfg.rlc_mod         = cu_cp_pdcp_cfg.rlc_mode;

  // ROHC
  if (cu_cp_pdcp_cfg.header_compression.has_value()) {
    const auto&      rohc_cfg_in  = *cu_cp_pdcp_cfg.header_compression;
    e1ap_rohc_config rohc_cfg_out = {};
    switch (rohc_cfg_in.rohc_type) {
      case rohc_type_t::rohc:
        rohc_cfg_out.rohc_type = e1ap_rohc_type::rohc;
        break;
      case rohc_type_t::uplink_only_rohc:
        rohc_cfg_out.rohc_type = e1ap_rohc_type::uplink_only_rohc;
        break;
    }
    rohc_cfg_out.rohc_params.max_cid       = rohc_cfg_in.max_cid;
    rohc_cfg_out.rohc_params.rohc_profiles = rohc_cfg_in.profiles.get_profile_bitmap();
    rohc_cfg_out.rohc_params.continue_rohc = rohc_cfg_in.continue_rohc;
    e1ap_pdcp_cfg.rohc_config              = rohc_cfg_out;
  }

  e1ap_pdcp_cfg.discard_timer = cu_cp_pdcp_cfg.tx.discard_timer;
  if (cu_cp_pdcp_cfg.rx.t_reordering != pdcp_t_reordering::infinity) {
    e1ap_pdcp_cfg.t_reordering_timer = cu_cp_pdcp_cfg.rx.t_reordering;
  }
}

void ocudu::ocucp::fill_e1ap_qos_flow_param_item(e1ap_qos_flow_qos_param_item&      e1ap_qos_item,
                                                 const ocudulog::basic_logger&      logger,
                                                 const qos_flow_setup_request_item& request_item)
{
  e1ap_qos_item.qos_flow_id = request_item.qos_flow_id;

  e1ap_qos_item.qos_flow_level_qos_params.qos_desc = request_item.qos_flow_level_qos_params.qos_desc;

  e1ap_qos_item.qos_flow_level_qos_params.ng_ran_alloc_retention =
      request_item.qos_flow_level_qos_params.alloc_retention_prio;

  e1ap_qos_item.qos_flow_level_qos_params.gbr_qos_flow_info = request_item.qos_flow_level_qos_params.gbr_qos_info;
}

bool ocudu::ocucp::verify_and_log_cell_group_config(const byte_buffer&            packed_cell_group_cfg,
                                                    const ocudulog::basic_logger& logger)
{
  // Unpack DU to CU container.
  asn1::rrc_nr::cell_group_cfg_s cell_group_cfg;
  asn1::cbit_ref                 bref_cell({packed_cell_group_cfg.begin(), packed_cell_group_cfg.end()});
  if (asn1::unpack(cell_group_cfg, bref_cell) != asn1::OCUDUASN_SUCCESS) {
    logger.warning("Failed to unpack cellGroupConfig");
    return false;
  }

  if (logger.debug.enabled()) {
    asn1::json_writer js;
    asn1::to_json(js, cell_group_cfg);
    logger.debug("Containerized cellGroupCfg: {}", js.to_string());
  }

  return true;
}

bool ocudu::ocucp::fill_rrc_reconfig_args(rrc_reconfiguration_procedure_request& rrc_reconfig_args,
                                          const std::vector<f1ap_srb_to_setup>&  srbs_to_be_setup_mod_list,
                                          const std::map<pdu_session_id_t, up_pdu_session_context_update>& pdu_sessions,
                                          const std::vector<drb_id_t>&                drb_to_remove,
                                          const f1ap_du_to_cu_rrc_info&               du_to_cu_rrc_info,
                                          const std::vector<byte_buffer>&             nas_pdus,
                                          const std::optional<rrc_meas_cfg>&          rrc_meas_cfg,
                                          bool                                        reestablish_srbs,
                                          bool                                        reestablish_drbs,
                                          std::optional<uint8_t>                      ncc,
                                          byte_buffer                                 sib1,
                                          std::optional<security::sec_selected_algos> selected_algos,
                                          const ocudulog::basic_logger&               logger)
{
  rrc_radio_bearer_config radio_bearer_config;
  // If default DRB is being setup, SRB2 needs to be setup as well.
  if (!srbs_to_be_setup_mod_list.empty()) {
    for (const f1ap_srb_to_setup& srb_to_add_mod : srbs_to_be_setup_mod_list) {
      rrc_srb_to_add_mod srb = {};
      srb.srb_id             = srb_to_add_mod.srb_id;
      if (reestablish_srbs) {
        srb.reestablish_pdcp_present = true;
      }
      radio_bearer_config.srb_to_add_mod_list.emplace(srb_to_add_mod.srb_id, srb);
    }
  }

  // Set masterCellGroupConfig as received by DU.
  rrc_recfg_v1530_ies rrc_recfg_v1530_ies;

  // Verify DU container content.
  if (!du_to_cu_rrc_info.cell_group_cfg.empty()) {
    if (!verify_and_log_cell_group_config(du_to_cu_rrc_info.cell_group_cfg, logger)) {
      logger.warning("Failed to verify cellGroupConfig");
      return false;
    }
    // Set masterCellGroupConfig as received by DU.
    rrc_recfg_v1530_ies.master_cell_group = du_to_cu_rrc_info.cell_group_cfg.copy();
  }

  for (const auto& pdu_session_to_add_mod : pdu_sessions) {
    // Fill radio bearer config.
    for (const auto& drb_to_add : pdu_session_to_add_mod.second.drb_to_add) {
      rrc_drb_to_add_mod drb_to_add_mod;
      drb_to_add_mod.drb_id = drb_to_add.first;
      if (reestablish_drbs) {
        drb_to_add_mod.reestablish_pdcp_present = true;
      } else {
        drb_to_add_mod.pdcp_cfg = drb_to_add.second.pdcp_cfg;

        // Fill CN association and SDAP config.
        rrc_cn_assoc cn_assoc;
        cn_assoc.sdap_cfg       = drb_to_add.second.sdap_cfg;
        drb_to_add_mod.cn_assoc = cn_assoc;
      }

      radio_bearer_config.drb_to_add_mod_list.emplace(drb_to_add.first, drb_to_add_mod);
    }

    for (const auto& drb_to_modify : pdu_session_to_add_mod.second.drb_to_modify) {
      rrc_drb_to_add_mod drb_to_add_mod;
      drb_to_add_mod.drb_id = drb_to_modify.first;
      if (reestablish_drbs) {
        drb_to_add_mod.reestablish_pdcp_present = true;
      } else {
        drb_to_add_mod.pdcp_cfg = drb_to_modify.second.pdcp_cfg;

        // Fill CN association and SDAP config.
        rrc_cn_assoc cn_assoc;
        cn_assoc.sdap_cfg       = drb_to_modify.second.sdap_cfg;
        drb_to_add_mod.cn_assoc = cn_assoc;
      }

      radio_bearer_config.drb_to_add_mod_list.emplace(drb_to_modify.first, drb_to_add_mod);
    }

    // Remove DRB from a PDU session (PDU session itself still exists with out DRBs).
    for (const auto& drb_id : pdu_session_to_add_mod.second.drb_to_remove) {
      radio_bearer_config.drb_to_release_list.push_back(drb_id);
    }
  }

  // Remove DRB (if not already) that are not associated with any PDU session anymore.
  for (const auto& drb_id : drb_to_remove) {
    if (std::any_of(radio_bearer_config.drb_to_release_list.begin(),
                    radio_bearer_config.drb_to_release_list.end(),
                    [drb_id](const auto& item) { return item == drb_id; })) {
      // The DRB is already set to be removed.
      continue;
    }

    radio_bearer_config.drb_to_release_list.push_back(drb_id);
  }

  // If selected security algos, fill securityConfig
  if (selected_algos) {
    radio_bearer_config.security_cfg.emplace();
    radio_bearer_config.security_cfg->security_algorithm_cfg.emplace();
    radio_bearer_config.security_cfg->security_algorithm_cfg->ciphering_algorithm      = selected_algos->cipher_algo;
    radio_bearer_config.security_cfg->security_algorithm_cfg->integrity_prot_algorithm = selected_algos->integ_algo;
  }

  // Append NAS PDUs as received by AMF.
  for (const auto& nas_pdu : nas_pdus) {
    rrc_recfg_v1530_ies.ded_nas_msg_list.push_back(nas_pdu.copy());
  }

  if (ncc.has_value()) {
    rrc_recfg_v1530_ies.master_key_upd.emplace();
    rrc_recfg_v1530_ies.master_key_upd.value().key_set_change_ind      = false;
    rrc_recfg_v1530_ies.master_key_upd.value().next_hop_chaining_count = ncc.value(); // TODO: remove hard-coded value
  }

  rrc_reconfig_args.non_crit_ext = rrc_recfg_v1530_ies;

  if (radio_bearer_config.contains_values()) {
    // Fill radio bearer config.
    rrc_reconfig_args.radio_bearer_cfg = radio_bearer_config;
  }

  rrc_reconfig_args.meas_cfg = rrc_meas_cfg;

  // Fill meas gap config.
  if (!du_to_cu_rrc_info.meas_gap_cfg.empty()) {
    rrc_reconfig_args.meas_gap_cfg = du_to_cu_rrc_info.meas_gap_cfg.copy();
  }

  if (!sib1.empty()) {
    rrc_reconfig_args.non_crit_ext.value().ded_sib1_delivery = std::move(sib1);
  }

  return true;
}

bool ocudu::ocucp::fill_f1ap_drb_setup_mod_item(
    f1ap_drb_to_setup&                                           drb_setup_mod_item, // Request to setup DRB at DU.
    slotted_id_vector<qos_flow_id_t, cu_cp_associated_qos_flow>* response_flow_list,
    pdu_session_id_t                                             psi,
    drb_id_t                                                     drb_id,
    up_drb_context&                                              next_drb_config, // DRB config (info is written back).
    const e1ap_drb_setup_item_ng_ran&                            e1ap_drb_item,   // Response from CU-UP.
    const slotted_id_vector<qos_flow_id_t, qos_flow_setup_request_item>&
                                  ngap_qos_flow_setup_items, // Initial request from AMF.
    const ocudulog::basic_logger& logger)
{
  // Catch implementation limitations.
  if (!e1ap_drb_item.flow_failed_list.empty()) {
    logger.warning("Non-empty QoS flow failed list not supported");
    return false;
  }

  // Verify only a single UL transport info item is present.
  if (e1ap_drb_item.ul_up_transport_params.size() != 1) {
    logger.warning("Multiple UL UP transport items not supported");
    return false;
  }

  // Start filling the DU request.
  drb_setup_mod_item.drb_id = drb_id;

  // Fill DRB QoS.
  drb_setup_mod_item.qos_info.drb_qos = next_drb_config.qos_params;

  // Fill S-NSSAI.
  drb_setup_mod_item.qos_info.s_nssai = next_drb_config.s_nssai;

  drb_setup_mod_item.mode        = next_drb_config.rlc_mod;
  drb_setup_mod_item.pdcp_sn_len = next_drb_config.pdcp_cfg.tx.sn_size;

  // Fill UP TNL info.
  for (const auto& ul_up_transport_param : e1ap_drb_item.ul_up_transport_params) {
    drb_setup_mod_item.uluptnl_info_list.push_back(ul_up_transport_param.up_tnl_info);
    // Store UL tunnel information in DRB context (required for mobility).
    next_drb_config.ul_up_tnl_info_to_be_setup_list.push_back(ul_up_transport_param.up_tnl_info);
  }

  // Fill QoS flows.
  for (const auto& e1ap_flow : e1ap_drb_item.flow_setup_list) {
    // Verify the QoS flow ID is present in original setup message.
    if (!ngap_qos_flow_setup_items.contains(e1ap_flow.qos_flow_id)) {
      logger.warning("PduSessionResourceSetupRequest doesn't include setup for {} in {}", e1ap_flow.qos_flow_id, psi);
      return false;
    }

    // Verify flow is present in next config as well.
    if (next_drb_config.qos_flows.find(e1ap_flow.qos_flow_id) == next_drb_config.qos_flows.end()) {
      logger.warning("UP config for {} doesn't include setup for {} in {}", drb_id, e1ap_flow.qos_flow_id, psi);
      return false;
    }

    if (response_flow_list) {
      // Fill flow to NGAP response.
      cu_cp_associated_qos_flow qos_flow;
      qos_flow.qos_flow_id = e1ap_flow.qos_flow_id;
      response_flow_list->emplace(e1ap_flow.qos_flow_id, qos_flow);
    }

    // Retrieve QoS properties from NGAP request.
    const auto& ngap_qos_flow = ngap_qos_flow_setup_items[e1ap_flow.qos_flow_id];

    // Fill flow to F1AP DRB item.
    flow_mapped_to_drb flow_map_item;
    flow_map_item.qos_flow_id               = e1ap_flow.qos_flow_id;
    flow_map_item.qos_flow_level_qos_params = ngap_qos_flow.qos_flow_level_qos_params;
    drb_setup_mod_item.qos_info.flows_mapped_to_drb_list.push_back(flow_map_item);

    // Store flow QoS params in UP config.
    auto& next_config_flow_cfg      = next_drb_config.qos_flows.at(e1ap_flow.qos_flow_id);
    next_config_flow_cfg.qos_params = ngap_qos_flow.qos_flow_level_qos_params;
  }

  return true;
}

void ocudu::ocucp::fill_drb_to_setup_list(
    slotted_id_vector<drb_id_t, e1ap_drb_to_setup_item_ng_ran>&          e1ap_drb_to_setup_list,
    const slotted_id_vector<qos_flow_id_t, qos_flow_setup_request_item>& qos_flow_list,
    const std::map<drb_id_t, up_drb_context>&                            drb_to_add_list,
    const ocudulog::basic_logger&                                        logger)
{
  for (const auto& drb_to_setup : drb_to_add_list) {
    e1ap_drb_to_setup_item_ng_ran e1ap_drb_setup_item;
    e1ap_drb_setup_item.drb_id = drb_to_setup.first;
    // TODO: set `e1ap_drb_setup_item.drb_inactivity_timer` if configured.
    e1ap_drb_setup_item.sdap_cfg = drb_to_setup.second.sdap_cfg;
    fill_e1ap_drb_pdcp_config(e1ap_drb_setup_item.pdcp_cfg, drb_to_setup.second.pdcp_cfg);

    e1ap_cell_group_info_item e1ap_cell_group_item;
    e1ap_cell_group_item.cell_group_id = 0; // TODO: Remove hardcoded value
    e1ap_drb_setup_item.cell_group_info.push_back(e1ap_cell_group_item);

    // Only iterate over the QoS flows mapped to this particular DRB.
    for (const auto& flow : drb_to_setup.second.qos_flows) {
      ocudu_assert(qos_flow_list.contains(flow.first), "Original setup request doesn't contain {}", flow.first);
      // Lookup the QoS characteristics from the original request.
      const auto&                  qos_flow_params = qos_flow_list[flow.first];
      e1ap_qos_flow_qos_param_item e1ap_qos_item;
      fill_e1ap_qos_flow_param_item(e1ap_qos_item, logger, qos_flow_params);
      e1ap_drb_setup_item.qos_flow_info_to_be_setup.emplace(e1ap_qos_item.qos_flow_id, e1ap_qos_item);
    }

    e1ap_drb_to_setup_list.emplace(e1ap_drb_setup_item.drb_id, e1ap_drb_setup_item);
  }
}

void ocudu::ocucp::fill_drb_to_modify_list(
    slotted_id_vector<drb_id_t, e1ap_drb_to_modify_item_ng_ran>&           e1ap_drb_to_modify_list,
    const slotted_id_vector<qos_flow_id_t, ngap_qos_flow_add_or_mod_item>& qos_flow_list,
    const std::map<drb_id_t, up_drb_context>&                              drb_to_modify_list,
    const ocudulog::basic_logger&                                          logger)
{
  for (const auto& drb_to_modify : drb_to_modify_list) {
    e1ap_drb_to_modify_item_ng_ran e1ap_drb_to_modify_item;
    e1ap_drb_to_modify_item.drb_id = drb_to_modify.first;
    // TODO: set `e1ap_drb_to_modify_item.drb_inactivity_timer` if configured.
    e1ap_drb_to_modify_item.sdap_cfg = drb_to_modify.second.sdap_cfg;
    e1ap_drb_to_modify_item.pdcp_cfg.emplace();
    fill_e1ap_drb_pdcp_config(e1ap_drb_to_modify_item.pdcp_cfg.value(), drb_to_modify.second.pdcp_cfg);

    // Only iterate over the QoS flows mapped to this particular DRB.
    for (const auto& flow : drb_to_modify.second.qos_flows) {
      ocudu_assert(qos_flow_list.contains(flow.first), "Original setup request doesn't contain {}", flow.first);
      // Lookup the QoS characteristics from the original request.
      const auto&                  qos_flow_params = qos_flow_list[flow.first];
      e1ap_qos_flow_qos_param_item e1ap_qos_item;
      fill_e1ap_qos_flow_param_item(e1ap_qos_item, logger, qos_flow_params);
      e1ap_drb_to_modify_item.flow_map_info.emplace(e1ap_qos_item.qos_flow_id, e1ap_qos_item);
    }

    e1ap_drb_to_modify_list.emplace(e1ap_drb_to_modify_item.drb_id, e1ap_drb_to_modify_item);
  }
}

void ocudu::ocucp::fill_drb_to_remove_list(std::vector<drb_id_t>&       e1ap_drb_to_remove_list,
                                           const std::vector<drb_id_t>& drb_to_remove_list)
{
  for (const auto& drb_to_remove : drb_to_remove_list) {
    e1ap_drb_to_remove_list.push_back(drb_to_remove);
  }
}

void ocudu::ocucp::fill_e1ap_bearer_context_list(
    slotted_id_vector<pdu_session_id_t, e1ap_pdu_session_res_to_modify_item>& e1ap_list,
    const std::vector<f1ap_drb_setupmod>&                                     drb_setup_items,
    const std::map<pdu_session_id_t, up_pdu_session_context_update>&          pdu_sessions_update_list)
{
  /// Iterate over all PDU sessions to be updated and match the containing DRBs.
  for (const auto& pdu_session : pdu_sessions_update_list) {
    // The modifications are only for this PDU session.
    e1ap_pdu_session_res_to_modify_item e1ap_mod_item;
    e1ap_mod_item.pdu_session_id = pdu_session.second.id;

    for (const auto& drb_item : drb_setup_items) {
      // Only include the DRB if it belongs to the this session.
      if (pdu_session.second.drb_to_add.find(drb_item.drb_id) != pdu_session.second.drb_to_add.end()) {
        // DRB belongs to this PDU session.
        e1ap_drb_to_modify_item_ng_ran e1ap_drb_item;
        e1ap_drb_item.drb_id = drb_item.drb_id;

        for (const auto& dl_up_tnl_info : drb_item.dluptnl_info_list) {
          e1ap_up_params_item e1ap_dl_up_param;
          e1ap_dl_up_param.up_tnl_info   = dl_up_tnl_info;
          e1ap_dl_up_param.cell_group_id = 0; // TODO: Remove hardcoded value

          e1ap_drb_item.dl_up_params.push_back(e1ap_dl_up_param);
        }
        e1ap_mod_item.drb_to_modify_list_ng_ran.emplace(drb_item.drb_id, e1ap_drb_item);
      }
    }
    e1ap_list.emplace(e1ap_mod_item.pdu_session_id, e1ap_mod_item);
  }
}

void ocudu::ocucp::fill_e1ap_pdu_session_res_to_setup_list(
    slotted_id_vector<pdu_session_id_t, e1ap_pdu_session_res_to_setup_item>&     pdu_session_res_to_setup_list,
    const ocudulog::basic_logger&                                                logger,
    const up_config_update&                                                      next_config,
    const slotted_id_vector<pdu_session_id_t, cu_cp_pdu_session_res_setup_item>& setup_items,
    const ue_configuration&                                                      ue_cfg,
    const security_indication_t&                                                 default_security_indication)
{
  for (const auto& setup_item : next_config.pdu_sessions_to_setup_list) {
    const auto& session = setup_item.second;
    ocudu_assert(setup_items.contains(session.id), "Setup request doesn't contain config for {}", session.id);
    // Obtain PDU session config from original setup request.
    const auto&                        pdu_session_cfg = setup_items[session.id];
    e1ap_pdu_session_res_to_setup_item e1ap_pdu_session_item;

    e1ap_pdu_session_item.pdu_session_id    = pdu_session_cfg.pdu_session_id;
    e1ap_pdu_session_item.pdu_session_type  = pdu_session_cfg.pdu_session_type;
    e1ap_pdu_session_item.snssai            = pdu_session_cfg.s_nssai;
    e1ap_pdu_session_item.ng_ul_up_tnl_info = pdu_session_cfg.ul_ngu_up_tnl_info;

    if (pdu_session_cfg.security_ind.has_value()) {
      // Apply security indication as signaled via NGAP.
      e1ap_pdu_session_item.security_ind = pdu_session_cfg.security_ind.value();
    } else {
      // The security indication was not signaled via NGAP - apply default setting.
      e1ap_pdu_session_item.security_ind = default_security_indication;
    }

    // TODO: set `e1ap_pdu_session_item.pdu_session_inactivity_timer` if configured.
    fill_drb_to_setup_list(e1ap_pdu_session_item.drb_to_setup_list_ng_ran,
                           pdu_session_cfg.qos_flow_setup_request_items,
                           session.drb_to_add,
                           logger);

    pdu_session_res_to_setup_list.emplace(e1ap_pdu_session_item.pdu_session_id, e1ap_pdu_session_item);
  }
}

bool ocudu::ocucp::update_setup_list_with_bearer_ctxt_setup_response(
    std::vector<f1ap_drb_to_setup>&                                              drb_setup_mod_list,
    up_config_update&                                                            next_config,
    const slotted_id_vector<pdu_session_id_t, cu_cp_pdu_session_res_setup_item>& ngap_setup_list,
    const e1ap_bearer_context_setup_response&                                    bearer_context_setup_resp,
    up_resource_manager&                                                         up_resource_mng,
    const security_indication_t&                                                 default_sec_ind,
    const ocudulog::basic_logger&                                                logger)
{
  for (const auto& e1ap_item : bearer_context_setup_resp.pdu_session_resource_setup_list) {
    const auto& psi = e1ap_item.pdu_session_id;

    // Sanity check - make sure this session ID is present in the original setup message.
    if (!ngap_setup_list.contains(e1ap_item.pdu_session_id)) {
      logger.warning("PduSessionResourceSetupRequest doesn't include setup for {}", e1ap_item.pdu_session_id);
      return false;
    }
    // Also check if PDU session is included in expected next configuration.
    if (next_config.pdu_sessions_to_setup_list.find(e1ap_item.pdu_session_id) ==
        next_config.pdu_sessions_to_setup_list.end()) {
      logger.warning("Didn't expect setup for {}", e1ap_item.pdu_session_id);
      return false;
    }

    // Determine the security settings applied to this PDU session. The Handover Request carries the Security
    // Indication in the PDU Session Resource Setup Request Transfer, so the result is derived the same way as during
    // PDU session setup.
    const security_indication_t& sec_ind =
        ngap_setup_list[psi].security_ind.has_value() ? ngap_setup_list[psi].security_ind.value() : default_sec_ind;
    bool integrity_enabled = sec_ind.integrity_protection_ind == integrity_protection_indication_t::required;
    bool ciphering_enabled =
        sec_ind.confidentiality_protection_ind == confidentiality_protection_indication_t::required;
    if (security_result_required(sec_ind)) {
      // Apply the security settings decided by the CU-UP.
      if (!e1ap_item.security_result.has_value()) {
        logger.warning("Missing security result in E1AP response for {}", psi);
        return false;
      }
      const auto& sec_res = e1ap_item.security_result.value();
      integrity_enabled   = sec_res.integrity_protection_result == integrity_protection_result_t::performed;
      ciphering_enabled   = sec_res.confidentiality_protection_result == confidentiality_protection_result_t::performed;
    }

    up_pdu_session_context_update& next_cfg_pdu_session = next_config.pdu_sessions_to_setup_list.at(psi);
    next_cfg_pdu_session.integrity_protection_result =
        integrity_enabled ? integrity_protection_result_t::performed : integrity_protection_result_t::not_performed;
    next_cfg_pdu_session.confidentiality_protection_result = ciphering_enabled
                                                                 ? confidentiality_protection_result_t::performed
                                                                 : confidentiality_protection_result_t::not_performed;

    for (const auto& e1ap_drb_item : e1ap_item.drb_setup_list_ng_ran) {
      const auto& drb_id = e1ap_drb_item.drb_id;
      if (next_cfg_pdu_session.drb_to_add.find(drb_id) == next_cfg_pdu_session.drb_to_add.end()) {
        logger.warning("{} not part of next configuration", drb_id);
        return false;
      }

      // Update security settings of each DRB.
      up_drb_context& drb_ctxt                        = next_cfg_pdu_session.drb_to_add.at(drb_id);
      drb_ctxt.pdcp_cfg.integrity_protection_required = integrity_enabled;
      drb_ctxt.pdcp_cfg.ciphering_required            = ciphering_enabled;

      // Prepare DRB item for DU.
      f1ap_drb_to_setup drb_setup_mod_item;
      if (!fill_f1ap_drb_setup_mod_item(drb_setup_mod_item,
                                        {},
                                        e1ap_item.pdu_session_id,
                                        drb_id,
                                        drb_ctxt,
                                        e1ap_drb_item,
                                        ngap_setup_list[e1ap_item.pdu_session_id].qos_flow_setup_request_items,
                                        logger)) {
        logger.warning("Couldn't populate DRB setup/mod item {}", e1ap_drb_item.drb_id);
        return false;
      }
      drb_setup_mod_list.push_back(drb_setup_mod_item);
    }

    // Fail on any DRB that fails to be setup.
    if (!e1ap_item.drb_failed_list_ng_ran.empty()) {
      logger.warning("Non-empty DRB failed list not supported");
      return false;
    }
  }

  return true;
}

bool ocudu::ocucp::fill_rrc_resume_request_response(
    rrc_resume_request_response&                                     response_msg,
    const std::vector<f1ap_srb_to_setup>&                            srbs_to_be_setup_mod_list,
    const std::map<pdu_session_id_t, up_pdu_session_context_update>& pdu_sessions,
    const std::vector<drb_id_t>&                                     drb_to_remove,
    const f1ap_du_to_cu_rrc_info&                                    du_to_cu_rrc_info,
    const std::optional<rrc_meas_cfg>&                               rrc_meas_cfg,
    bool                                                             reestablish_srbs,
    bool                                                             reestablish_drbs,
    std::optional<security::sec_selected_algos>                      selected_algos,
    const ocudulog::basic_logger&                                    logger)
{
  rrc_radio_bearer_config radio_bearer_config;
  // If default DRB is being setup, SRB2 needs to be setup as well.
  if (!srbs_to_be_setup_mod_list.empty()) {
    for (const f1ap_srb_to_setup& srb_to_add_mod : srbs_to_be_setup_mod_list) {
      rrc_srb_to_add_mod srb = {};
      srb.srb_id             = srb_to_add_mod.srb_id;
      if (reestablish_srbs) {
        srb.reestablish_pdcp_present = true;
      }
      radio_bearer_config.srb_to_add_mod_list.emplace(srb_to_add_mod.srb_id, srb);
    }
  }

  // Verify DU container content.
  if (!du_to_cu_rrc_info.cell_group_cfg.empty()) {
    if (!verify_and_log_cell_group_config(du_to_cu_rrc_info.cell_group_cfg, logger)) {
      logger.warning("Failed to verify cellGroupConfig");
      return false;
    }
    // Set masterCellGroupConfig as received by DU.
    response_msg.master_cell_group = du_to_cu_rrc_info.cell_group_cfg.copy();
  }

  for (const auto& pdu_session_to_add_mod : pdu_sessions) {
    // Fill radio bearer config.
    for (const auto& drb_to_add : pdu_session_to_add_mod.second.drb_to_add) {
      rrc_drb_to_add_mod drb_to_add_mod;
      drb_to_add_mod.drb_id = drb_to_add.first;
      if (reestablish_drbs) {
        drb_to_add_mod.reestablish_pdcp_present = true;
      } else {
        drb_to_add_mod.pdcp_cfg = drb_to_add.second.pdcp_cfg;

        // Fill CN association and SDAP config.
        rrc_cn_assoc cn_assoc;
        cn_assoc.sdap_cfg       = drb_to_add.second.sdap_cfg;
        drb_to_add_mod.cn_assoc = cn_assoc;
      }

      radio_bearer_config.drb_to_add_mod_list.emplace(drb_to_add.first, drb_to_add_mod);
    }

    for (const auto& drb_to_modify : pdu_session_to_add_mod.second.drb_to_modify) {
      rrc_drb_to_add_mod drb_to_add_mod;
      drb_to_add_mod.drb_id = drb_to_modify.first;
      if (reestablish_drbs) {
        drb_to_add_mod.reestablish_pdcp_present = true;
      } else {
        drb_to_add_mod.pdcp_cfg = drb_to_modify.second.pdcp_cfg;

        // Fill CN association and SDAP config.
        rrc_cn_assoc cn_assoc;
        cn_assoc.sdap_cfg       = drb_to_modify.second.sdap_cfg;
        drb_to_add_mod.cn_assoc = cn_assoc;
      }

      radio_bearer_config.drb_to_add_mod_list.emplace(drb_to_modify.first, drb_to_add_mod);
    }

    // Remove DRB from a PDU session (PDU session itself still exists with out DRBs).
    for (const auto& drb_id : pdu_session_to_add_mod.second.drb_to_remove) {
      radio_bearer_config.drb_to_release_list.push_back(drb_id);
    }
  }

  // Remove DRB (if not already) that are not associated with any PDU session anymore.
  for (const auto& drb_id : drb_to_remove) {
    if (std::any_of(radio_bearer_config.drb_to_release_list.begin(),
                    radio_bearer_config.drb_to_release_list.end(),
                    [drb_id](const auto& item) { return item == drb_id; })) {
      // The DRB is already set to be removed.
      continue;
    }

    radio_bearer_config.drb_to_release_list.push_back(drb_id);
  }

  // If selected security algos, fill securityConfig
  if (selected_algos) {
    radio_bearer_config.security_cfg.emplace();
    radio_bearer_config.security_cfg->security_algorithm_cfg.emplace();
    radio_bearer_config.security_cfg->security_algorithm_cfg->ciphering_algorithm      = selected_algos->cipher_algo;
    radio_bearer_config.security_cfg->security_algorithm_cfg->integrity_prot_algorithm = selected_algos->integ_algo;
  }

  if (radio_bearer_config.contains_values()) {
    // Fill radio bearer config.
    response_msg.radio_bearer_cfg = radio_bearer_config;
  }

  // Fill measurement config.
  response_msg.meas_cfg = rrc_meas_cfg;

  // Fill meas gap config.
  if (!du_to_cu_rrc_info.meas_gap_cfg.empty()) {
    response_msg.meas_gap_cfg = du_to_cu_rrc_info.meas_gap_cfg.copy();
  }

  return true;
}

bool ocudu::ocucp::update_setup_list_with_ue_ctxt_setup_response(
    e1ap_bearer_context_modification_request& bearer_ctxt_mod_request,
    const std::vector<f1ap_drb_setupmod>&     drb_setup_mod_list,
    const up_config_update&                   next_config,
    const ocudulog::basic_logger&             logger)
{
  // Start with empty message.
  e1ap_ng_ran_bearer_context_mod_request& e1ap_bearer_context_mod =
      bearer_ctxt_mod_request.ng_ran_bearer_context_mod_request.emplace();

  fill_e1ap_bearer_context_list(e1ap_bearer_context_mod.pdu_session_res_to_modify_list,
                                drb_setup_mod_list,
                                next_config.pdu_sessions_to_setup_list);

  return true;
}

/// Checks that every PDU session of a failed list of a Bearer Context Setup/Modification Response is in the
/// corresponding list of the request, and not in the corresponding success list of the response.
template <typename RequestItem, typename SuccessItem>
static bool
validate_failed_list(const slotted_id_vector<pdu_session_id_t, RequestItem>&                           requested_list,
                     const slotted_id_vector<pdu_session_id_t, SuccessItem>&                           success_list,
                     const slotted_id_vector<pdu_session_id_t, e1ap_pdu_session_resource_failed_item>& failed_list,
                     std::string_view                                                                  list_name,
                     const ocudulog::basic_logger&                                                     logger)
{
  for (const auto& failed_item : failed_list) {
    if (!requested_list.contains(failed_item.pdu_session_id)) {
      logger.warning("CU-UP lists {} as {}, but it was not requested", failed_item.pdu_session_id, list_name);
      return false;
    }
    if (success_list.contains(failed_item.pdu_session_id)) {
      logger.warning("CU-UP lists {} as {}, but also as successful", failed_item.pdu_session_id, list_name);
      return false;
    }
  }
  return true;
}

bool ocudu::ocucp::validate_failed_lists(const e1ap_bearer_context_setup_request&  request,
                                         const e1ap_bearer_context_setup_response& response,
                                         const ocudulog::basic_logger&             logger)
{
  return validate_failed_list(request.pdu_session_res_to_setup_list,
                              response.pdu_session_resource_setup_list,
                              response.pdu_session_resource_failed_list,
                              "failed",
                              logger);
}

bool ocudu::ocucp::validate_failed_lists(const e1ap_bearer_context_modification_request&  request,
                                         const e1ap_bearer_context_modification_response& response,
                                         const ocudulog::basic_logger&                    logger)
{
  // A request without the NG-RAN part asks the CU-UP to set up or modify no PDU session.
  static const e1ap_ng_ran_bearer_context_mod_request no_ng_ran_request;
  const e1ap_ng_ran_bearer_context_mod_request& ng_ran_request = request.ng_ran_bearer_context_mod_request.has_value()
                                                                     ? *request.ng_ran_bearer_context_mod_request
                                                                     : no_ng_ran_request;

  return validate_failed_list(ng_ran_request.pdu_session_res_to_setup_mod_list,
                              response.pdu_session_resource_setup_list,
                              response.pdu_session_resource_failed_list,
                              "failed",
                              logger) &&
         validate_failed_list(ng_ran_request.pdu_session_res_to_modify_list,
                              response.pdu_session_resource_modified_list,
                              response.pdu_session_resource_failed_to_modify_list,
                              "failed to modify",
                              logger);
}

async_task<bool>
ocudu::ocucp::remove_bearers_at_cu_up_and_du(e1ap_bearer_context_manager&             e1ap_bearer_ctxt_mng,
                                             f1ap_ue_context_manager&                 f1ap_ue_ctxt_mng,
                                             e1ap_bearer_context_modification_request bearer_ctxt_mod_request,
                                             f1ap_ue_context_modification_request     ue_ctxt_mod_request)
{
  return launch_async(
      [&e1ap_bearer_ctxt_mng,
       &f1ap_ue_ctxt_mng,
       bearer_ctxt_mod_request  = std::move(bearer_ctxt_mod_request),
       ue_ctxt_mod_request      = std::move(ue_ctxt_mod_request),
       bearer_ctxt_mod_response = e1ap_bearer_context_modification_response{},
       ue_ctxt_mod_response = f1ap_ue_context_modification_response{}](coro_context<async_task<bool>>& ctx) mutable {
        CORO_BEGIN(ctx);

        CORO_AWAIT_VALUE(bearer_ctxt_mod_response,
                         e1ap_bearer_ctxt_mng.handle_bearer_context_modification_request(bearer_ctxt_mod_request));
        if (not bearer_ctxt_mod_response.success) {
          CORO_EARLY_RETURN(false);
        }

        CORO_AWAIT_VALUE(ue_ctxt_mod_response,
                         f1ap_ue_ctxt_mng.handle_ue_context_modification_request(ue_ctxt_mod_request));

        CORO_RETURN(ue_ctxt_mod_response.success);
      });
}

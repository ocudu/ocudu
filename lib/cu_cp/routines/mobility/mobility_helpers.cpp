// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "mobility_helpers.h"
#include "../pdu_session_routine_helpers.h"
#include "ocudu/adt/format.h"
#include "ocudu/asn1/rrc_nr/rrc_nr.h"

using namespace ocudu;
using namespace ocudu::ocucp;

/// Decodes the RRCReconfiguration of the source's AS-Config, embedded in the RRC HandoverPreparationInformation.
static bool unpack_as_config_rrc_reconfiguration(asn1::rrc_nr::rrc_recfg_s&    source_recfg,
                                                 const byte_buffer&            rrc_handover_preparation_information,
                                                 const ocudulog::basic_logger& logger);

void ocudu::ocucp::merge_old_drb_association_from_as_config(up_old_drb_association& old_drb_association,
                                                            const byte_buffer& rrc_handover_preparation_information,
                                                            const ocudulog::basic_logger& logger)
{
  asn1::rrc_nr::rrc_recfg_s source_recfg;
  if (not unpack_as_config_rrc_reconfiguration(source_recfg, rrc_handover_preparation_information, logger)) {
    return;
  }

  const auto& recfg_ies = source_recfg.crit_exts.rrc_recfg();
  if (!recfg_ies.radio_bearer_cfg_present) {
    logger.debug("No radio bearer configuration in AS-Config");
    return;
  }

  for (const auto& drb : recfg_ies.radio_bearer_cfg.drb_to_add_mod_list) {
    const drb_id_t drb_id = uint_to_drb_id(drb.drb_id);
    if (drb.cn_assoc_present and
        drb.cn_assoc.type() == asn1::rrc_nr::drb_to_add_mod_s::cn_assoc_c_::types_opts::sdap_cfg) {
      const auto& sdap_cfg = drb.cn_assoc.sdap_cfg();
      auto&       flows    = old_drb_association[uint_to_pdu_session_id(sdap_cfg.pdu_session)];
      for (uint8_t qfi : sdap_cfg.mapped_qos_flows_to_add) {
        flows[uint_to_qos_flow_id(qfi)] = {drb_id};
      }
    }
    if (not drb.pdcp_cfg_present or not drb.pdcp_cfg.drb_present) {
      continue;
    }
    // The flow mapping may already have arrived through the native handover IE.
    for (auto& session : old_drb_association) {
      for (auto& flow : session.second) {
        auto& source = flow.second;
        if (source.drb_id != drb_id) {
          continue;
        }
        if (drb.pdcp_cfg.drb.pdcp_sn_size_dl_present) {
          source.pdcp_sn_size_dl =
              drb.pdcp_cfg.drb.pdcp_sn_size_dl.to_number() == 12 ? pdcp_sn_size::size12bits : pdcp_sn_size::size18bits;
        }
        if (drb.pdcp_cfg.drb.pdcp_sn_size_ul_present) {
          source.pdcp_sn_size_ul =
              drb.pdcp_cfg.drb.pdcp_sn_size_ul.to_number() == 12 ? pdcp_sn_size::size12bits : pdcp_sn_size::size18bits;
        }
      }
    }
  }
}

static std::optional<asn1::rrc_nr::ho_prep_info_s> unpack_handover_preparation(const byte_buffer& container)
{
  asn1::rrc_nr::ho_prep_info_s info;
  asn1::cbit_ref               reader{container};
  if (asn1::unpack(info, reader) != asn1::OCUDUASN_SUCCESS or
      info.crit_exts.type() != asn1::rrc_nr::ho_prep_info_s::crit_exts_c_::types::c1 or
      info.crit_exts.c1().type() != asn1::rrc_nr::ho_prep_info_s::crit_exts_c_::c1_c_::types::ho_prep_info) {
    return std::nullopt;
  }
  return info;
}

std::optional<rrc_ue_capabilities_t> ocudu::ocucp::decode_handover_capabilities(const byte_buffer& container)
{
  if (container.empty()) {
    return rrc_ue_capabilities_t{};
  }
  auto info = unpack_handover_preparation(container);
  if (not info.has_value()) {
    return std::nullopt;
  }
  bool invalid_nr_container = false;
  for (const auto& rat : info->crit_exts.c1().ho_prep_info().ue_cap_rat_list) {
    if (rat.rat_type == asn1::rrc_nr::rat_type_opts::nr) {
      auto capabilities = decode_ue_nr_capabilities(rat.ue_cap_rat_container);
      if (capabilities.has_value()) {
        return capabilities;
      }
      invalid_nr_container = true;
    }
  }
  if (invalid_nr_container) {
    return std::nullopt;
  }
  return rrc_ue_capabilities_t{};
}

byte_buffer ocudu::ocucp::get_master_cell_group_from_as_config(const byte_buffer& rrc_handover_preparation_information,
                                                               const ocudulog::basic_logger& logger)
{
  asn1::rrc_nr::rrc_recfg_s source_recfg;
  if (not unpack_as_config_rrc_reconfiguration(source_recfg, rrc_handover_preparation_information, logger)) {
    return {};
  }

  const auto& recfg_ies = source_recfg.crit_exts.rrc_recfg();
  if (not recfg_ies.non_crit_ext_present or recfg_ies.non_crit_ext.master_cell_group.empty()) {
    logger.debug("No masterCellGroup in AS-Config");
    return {};
  }
  return recfg_ies.non_crit_ext.master_cell_group.copy();
}

std::optional<rrc_meas_cfg>
ocudu::ocucp::get_meas_config_from_as_config(const byte_buffer&            rrc_handover_preparation_information,
                                             const ocudulog::basic_logger& logger)
{
  asn1::rrc_nr::rrc_recfg_s source_recfg;
  if (not unpack_as_config_rrc_reconfiguration(source_recfg, rrc_handover_preparation_information, logger)) {
    return std::nullopt;
  }

  const auto& recfg_ies = source_recfg.crit_exts.rrc_recfg();
  if (not recfg_ies.meas_cfg_present) {
    logger.debug("No measConfig in AS-Config");
    return std::nullopt;
  }
  const asn1::rrc_nr::meas_cfg_s& asn1_meas_cfg = recfg_ies.meas_cfg;

  rrc_meas_cfg meas_cfg;
  for (const auto& asn1_meas_obj : asn1_meas_cfg.meas_obj_to_add_mod_list) {
    rrc_meas_obj_to_add_mod& meas_obj = meas_cfg.meas_obj_to_add_mod_list.emplace_back();
    meas_obj.meas_obj_id              = uint_to_meas_obj_id(asn1_meas_obj.meas_obj_id);
    if (asn1_meas_obj.meas_obj.type().value != asn1::rrc_nr::meas_obj_to_add_mod_s::meas_obj_c_::types::meas_obj_nr) {
      continue;
    }
    const asn1::rrc_nr::meas_obj_nr_s& asn1_meas_obj_nr = asn1_meas_obj.meas_obj.meas_obj_nr();
    rrc_meas_obj_nr&                   meas_obj_nr      = meas_obj.meas_obj_nr.emplace();
    if (asn1_meas_obj_nr.ssb_freq_present) {
      meas_obj_nr.ssb_freq = asn1_meas_obj_nr.ssb_freq;
    }
    for (const auto& asn1_cell : asn1_meas_obj_nr.cells_to_add_mod_list) {
      rrc_cells_to_add_mod& cell = meas_obj_nr.cells_to_add_mod_list.emplace_back();
      cell.pci                   = asn1_cell.pci;
    }
  }

  for (const auto& asn1_report_cfg : asn1_meas_cfg.report_cfg_to_add_mod_list) {
    rrc_report_cfg_to_add_mod& report_cfg = meas_cfg.report_cfg_to_add_mod_list.emplace_back();
    report_cfg.report_cfg_id              = uint_to_report_cfg_id(asn1_report_cfg.report_cfg_id);
  }

  for (const auto& asn1_meas_id : asn1_meas_cfg.meas_id_to_add_mod_list) {
    meas_cfg.meas_id_to_add_mod_list.push_back(
        rrc_meas_id_to_add_mod{.meas_id       = uint_to_meas_id(asn1_meas_id.meas_id),
                               .meas_obj_id   = uint_to_meas_obj_id(asn1_meas_id.meas_obj_id),
                               .report_cfg_id = uint_to_report_cfg_id(asn1_meas_id.report_cfg_id)});
  }

  return meas_cfg;
}

bool ocudu::ocucp::handle_context_setup_response(
    cu_cp_intra_cu_handover_response&         response_msg,
    e1ap_bearer_context_modification_request& bearer_context_modification_request,
    const f1ap_ue_context_setup_response&     target_ue_context_setup_response,
    up_config_update&                         next_config,
    const ocudulog::basic_logger&             logger,
    bool                                      reestablish_pdcp)
{
  // Sanity checks.
  if (target_ue_context_setup_response.ue_index == cu_cp_ue_index_t::invalid) {
    logger.warning("Failed to create UE at the target DU");
    return false;
  }

  if (!target_ue_context_setup_response.srbs_failed_to_be_setup_list.empty()) {
    logger.warning("Couldn't setup {} SRBs at target DU",
                   target_ue_context_setup_response.srbs_failed_to_be_setup_list.size());
    return false;
  }

  if (!target_ue_context_setup_response.drbs_failed_to_be_setup_list.empty()) {
    logger.warning("Couldn't setup {} DRBs at target DU",
                   target_ue_context_setup_response.drbs_failed_to_be_setup_list.size());
    return false;
  }

  if (!target_ue_context_setup_response.c_rnti.has_value()) {
    logger.warning("No C-RNTI present in UE context setup");
    return false;
  }

  // Create bearer context mod request.
  if (!target_ue_context_setup_response.drbs_setup_list.empty()) {
    auto& context_mod_request = bearer_context_modification_request.ng_ran_bearer_context_mod_request.emplace();

    // Extract new DL tunnel information for CU-UP.
    for (const auto& pdu_session : next_config.pdu_sessions_to_setup_list) {
      // The modifications are only for this PDU session.
      e1ap_pdu_session_res_to_modify_item e1ap_mod_item;
      e1ap_mod_item.pdu_session_id = pdu_session.first;

      for (const auto& drb_item : pdu_session.second.drb_to_add) {
        auto drb_it = std::find_if(target_ue_context_setup_response.drbs_setup_list.begin(),
                                   target_ue_context_setup_response.drbs_setup_list.end(),
                                   [&drb_item](const auto& drb) { return drb.drb_id == drb_item.first; });
        ocudu_assert(drb_it != target_ue_context_setup_response.drbs_setup_list.end(),
                     "Couldn't find {} in UE context setup response",
                     drb_item.first);
        const auto& context_setup_drb_item = *drb_it;

        e1ap_drb_to_modify_item_ng_ran e1ap_drb_item;
        e1ap_drb_item.drb_id = drb_item.first;

        for (const auto& dl_up_tnl_info : context_setup_drb_item.dluptnl_info_list) {
          e1ap_up_params_item e1ap_dl_up_param;
          e1ap_dl_up_param.up_tnl_info   = dl_up_tnl_info;
          e1ap_dl_up_param.cell_group_id = 0; // TODO: Remove hardcoded value

          e1ap_drb_item.dl_up_params.push_back(e1ap_dl_up_param);
        }

        if (reestablish_pdcp) {
          // Reestablish PDCP.
          e1ap_drb_item.pdcp_cfg.emplace();
          fill_e1ap_drb_pdcp_config(e1ap_drb_item.pdcp_cfg.value(), drb_item.second.pdcp_cfg);
          e1ap_drb_item.pdcp_cfg->pdcp_reest = true;
        }

        // With full configuration, the UE sets the DRB up anew, so the PDCP COUNT restarts from 0 (TS 38.300 section
        // 9.2.3.2.2).
        e1ap_drb_item.pdcp_count_reset = target_ue_context_setup_response.full_cfg.value_or(false);

        e1ap_mod_item.drb_to_modify_list_ng_ran.emplace(e1ap_drb_item.drb_id, e1ap_drb_item);
      }

      context_mod_request.pdu_session_res_to_modify_list.emplace(e1ap_mod_item.pdu_session_id, e1ap_mod_item);
    }
  }

  return target_ue_context_setup_response.success;
}

bool ocudu::ocucp::handle_bearer_context_modification_response(
    cu_cp_intra_cu_handover_response&                response_msg,
    f1ap_ue_context_modification_request&            source_ue_context_mod_request,
    const e1ap_bearer_context_modification_response& bearer_context_modification_response,
    up_config_update&                                next_config,
    const ocudulog::basic_logger&                    logger)

{
  // TOOD: Add proper handling.
  return bearer_context_modification_response.success;
}

std::optional<std::chrono::milliseconds> ocudu::ocucp::get_t304_from_cho_rrc_recfg(const byte_buffer& packed_rrc_recfg)
{
  asn1::rrc_nr::rrc_recfg_s rrc_recfg;
  asn1::cbit_ref            bref(packed_rrc_recfg);
  if (asn1::unpack(rrc_recfg, bref) != asn1::OCUDUASN_SUCCESS or
      rrc_recfg.crit_exts.type() != asn1::rrc_nr::rrc_recfg_s::crit_exts_c_::types_opts::rrc_recfg or
      not rrc_recfg.crit_exts.rrc_recfg().non_crit_ext_present) {
    return std::nullopt;
  }

  asn1::rrc_nr::cell_group_cfg_s cell_group_cfg;
  asn1::cbit_ref                 bref2(rrc_recfg.crit_exts.rrc_recfg().non_crit_ext.master_cell_group);
  if (asn1::unpack(cell_group_cfg, bref2) != asn1::OCUDUASN_SUCCESS or not cell_group_cfg.sp_cell_cfg_present or
      not cell_group_cfg.sp_cell_cfg.recfg_with_sync_present) {
    return std::nullopt;
  }
  return std::chrono::milliseconds{cell_group_cfg.sp_cell_cfg.recfg_with_sync.t304.to_number()};
}

unsigned ocudu::ocucp::cancel_cho_candidates(cu_cp_ue&                          source_ue,
                                             ue_manager&                        ue_mng,
                                             xnap_repository*                   xnap_db,
                                             cu_cp_ue_index_t                   winner_ue_index,
                                             std::optional<nr_cell_global_id_t> winner_cgi)
{
  unsigned cancelled = 0;
  auto&    cho_ctx   = source_ue.get_cho_context();
  if (!cho_ctx.has_value()) {
    return 0;
  }
  const cu_cp_ue_index_t source_ue_index = source_ue.get_ue_index();

  // TS 38.423 Section 8.2.8.2: a Handover Success implicitly cancels every other CHO preparation accepted for this UE
  // on the same UE-associated signalling connection, and Sections 8.2.3.2 and 8.2.9.2 identify such a connection by
  // the Source *and* Target NG-RAN node UE XnAP IDs. Candidates on the winner's connection are therefore skipped
  // below, while every other one is cancelled explicitly - the winning node alone is not the criterion, since a peer
  // that answers each candidate with a Target NG-RAN node UE XnAP ID of its own puts them on separate connections.
  std::optional<xnc_peer_index_t> winner_xnc_index;
  peer_xnap_ue_id_t               winner_peer_xnap_ue_id = peer_xnap_ue_id_t::invalid;
  if (winner_cgi.has_value()) {
    for (const auto& candidate : cho_ctx->candidates) {
      if (candidate.target_cgi == *winner_cgi) {
        winner_xnc_index       = candidate.xnc_index;
        winner_peer_xnap_ue_id = candidate.peer_xnap_ue_id;
        break;
      }
    }
  }

  for (const auto& candidate : cho_ctx->candidates) {
    if (candidate.is_inter_cu()) {
      if (winner_cgi.has_value() && candidate.target_cgi == *winner_cgi) {
        continue;
      }
      if (winner_peer_xnap_ue_id != peer_xnap_ue_id_t::invalid && candidate.xnc_index == winner_xnc_index &&
          candidate.peer_xnap_ue_id == winner_peer_xnap_ue_id) {
        continue;
      }
      if (xnap_db != nullptr && candidate.xnc_index.has_value()) {
        xnap_interface* xnap = xnap_db->find_xnap(*candidate.xnc_index);
        if (xnap != nullptr) {
          xnap->handle_cho_cancel_required(source_ue_index, candidate.target_cgi);
          ++cancelled;
        }
      }
    } else {
      if (candidate.target_ue_index == cu_cp_ue_index_t::invalid || candidate.target_ue_index == source_ue_index ||
          candidate.target_ue_index == winner_ue_index) {
        continue;
      }
      auto* cand_ue = ue_mng.find_du_ue(candidate.target_ue_index);
      if (cand_ue == nullptr) {
        continue;
      }
      cand_ue->get_rrc_ue()->cancel_handover_reconfiguration_transaction(
          static_cast<uint8_t>(candidate.rrc_reconfig_transaction_id));
      ++cancelled;
    }
  }
  return cancelled;
}

static bool unpack_as_config_rrc_reconfiguration(asn1::rrc_nr::rrc_recfg_s&    source_recfg,
                                                 const byte_buffer&            rrc_handover_preparation_information,
                                                 const ocudulog::basic_logger& logger)
{
  if (rrc_handover_preparation_information.empty()) {
    logger.debug("No RRC container received. Cannot decode the AS-Config of the source");
    return false;
  }

  asn1::rrc_nr::ho_prep_info_s ho_prep_info;
  asn1::cbit_ref bref({rrc_handover_preparation_information.begin(), rrc_handover_preparation_information.end()});
  if (asn1::unpack(ho_prep_info, bref) != asn1::OCUDUASN_SUCCESS) {
    logger.warning("Couldn't unpack HandoverPreparationInformation");
    return false;
  }
  if (ho_prep_info.crit_exts.type() != asn1::rrc_nr::ho_prep_info_s::crit_exts_c_::types::c1 or
      ho_prep_info.crit_exts.c1().type() != asn1::rrc_nr::ho_prep_info_s::crit_exts_c_::c1_c_::types::ho_prep_info) {
    logger.warning("Unsupported HandoverPreparationInformation critical extension");
    return false;
  }

  const auto& ies = ho_prep_info.crit_exts.c1().ho_prep_info();
  if (!ies.source_cfg_present) {
    // This is not an error. For example, the source can report the DRB-to-QoS-flow mapping through the XnAP-native
    // IE instead.
    logger.debug("AS-Config not present in HandoverPreparationInformation");
    return false;
  }

  asn1::cbit_ref recfg_bref({ies.source_cfg.rrc_recfg.begin(), ies.source_cfg.rrc_recfg.end()});
  if (asn1::unpack(source_recfg, recfg_bref) != asn1::OCUDUASN_SUCCESS) {
    logger.warning("Couldn't unpack RRCReconfiguration in AS-Config");
    return false;
  }
  if (source_recfg.crit_exts.type() != asn1::rrc_nr::rrc_recfg_s::crit_exts_c_::types::rrc_recfg) {
    logger.warning("Unsupported RRCReconfiguration critical extension in AS-Config");
    return false;
  }

  return true;
}

e1ap_bearer_context_modification_request ocudu::ocucp::fill_source_bearer_context_modification_request(
    cu_cp_ue_index_t           ue_index,
    const up_resource_manager& up_mng,
    const std::map<pdu_session_id_t, cu_cp_data_forwarding_info_from_target_ng_ran_node>&
                            data_forwarding_info_from_target,
    ocudulog::basic_logger& logger)
{
  e1ap_bearer_context_modification_request bearer_mod_req;
  bearer_mod_req.ue_index = ue_index;
  bearer_mod_req.ng_ran_bearer_context_mod_request.emplace();
  const std::vector<pdu_session_id_t> pdu_sessions = up_mng.get_pdu_sessions();
  for (const auto& pdu_session_id : pdu_sessions) {
    e1ap_pdu_session_res_to_modify_item e1ap_pdu_session_item;
    e1ap_pdu_session_item.pdu_session_id = pdu_session_id;

    // The forwarding tunnels accepted for this PDU session, if any.
    const auto forwarding_info     = data_forwarding_info_from_target.find(pdu_session_id);
    const bool has_forwarding_info = forwarding_info != data_forwarding_info_from_target.end();

    // Give the CU-UP the PDU session level forwarding tunnel, together with the QoS flows to be forwarded over it.
    bool forwarding_tunnel_programmed = false;
    if (has_forwarding_info and forwarding_info->second.pdu_session_level_dl_data_forwarding_info.has_value()) {
      e1ap_data_forwarding_info session_forwarding_info;
      session_forwarding_info.dl_data_forwarding = forwarding_info->second.pdu_session_level_dl_data_forwarding_info;
      session_forwarding_info.data_forwarding_to_ng_ran_qos_flow_info_list =
          forwarding_info->second.qos_flows_accepted_for_data_forwarding_list;
      logger.info("ue={}: Forwarding {} over the PDU session level tunnel. tnl_info={}",
                  ue_index,
                  pdu_session_id,
                  session_forwarding_info.dl_data_forwarding.value());
      e1ap_pdu_session_item.pdu_session_data_forwarding_info = std::move(session_forwarding_info);
      forwarding_tunnel_programmed                           = true;
    }

    const up_pdu_session_context& pdu_session = up_mng.get_pdu_session_context(pdu_session_id);
    for (const std::pair<const drb_id_t, up_drb_context>& drb : pdu_session.drbs) {
      e1ap_drb_to_modify_item_ng_ran drb_to_mod;
      drb_to_mod.drb_id                 = drb.first;
      drb_to_mod.pdcp_sn_status_request = true;

      // Give the CU-UP the DRB level forwarding tunnel, so that it forwards the PDCP SDUs of this DRB with their
      // sequence numbers preserved (TS 38.300 section 9.2.3.2.3).
      if (has_forwarding_info) {
        for (const cu_cp_data_forwarding_resp_drb_item& drb_item :
             forwarding_info->second.data_forwarding_resp_drb_item_list) {
          if (drb_item.drb_id != drb.first or not drb_item.dl_forwarding_up_tnl.has_value()) {
            continue;
          }
          e1ap_data_forwarding_info drb_forwarding_info;
          drb_forwarding_info.dl_data_forwarding = drb_item.dl_forwarding_up_tnl;
          drb_to_mod.drb_data_forwarding_info    = drb_forwarding_info;
          forwarding_tunnel_programmed           = true;
          logger.info("ue={}: Forwarding {} over its own tunnel. tnl_info={}",
                      ue_index,
                      drb.first,
                      drb_item.dl_forwarding_up_tnl.value());
          break;
        }
      }

      e1ap_pdu_session_item.drb_to_modify_list_ng_ran.emplace(drb.first, drb_to_mod);
    }

    // This node proposes DL forwarding for every QoS flow it hands over, so a PDU session left without any tunnel
    // means the data still held for the UE is lost. The 5GC may report QoS flows as accepted for forwarding and
    // still provide no endpoint to send them to.
    if (not forwarding_tunnel_programmed) {
      logger.info(
          "ue={}: Not forwarding the data of {}. Cause: no forwarding tunnel was provided", ue_index, pdu_session_id);
    }

    bearer_mod_req.ng_ran_bearer_context_mod_request->pdu_session_res_to_modify_list.emplace(pdu_session_id,
                                                                                             e1ap_pdu_session_item);
  }

  return bearer_mod_req;
}

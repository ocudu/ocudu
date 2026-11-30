// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "inter_cu_handover_target_routine.h"
#include "../../cell_meas_manager/cell_meas_manager_impl.h"
#include "../pdu_session_routine_helpers.h"
#include "mobility_helpers.h"
#include "ocudu/adt/format.h"
#include "ocudu/asn1/rrc_nr/rrc_nr.h"
#include "ocudu/f1ap/cu_cp/f1ap_cu_ue_context_update.h"
#include "ocudu/ran/cause/e1ap_cause_converters.h"
#include <algorithm>
#include <set>

using namespace ocudu;
using namespace ocucp;

// This free function takes the E1AP Bearer Setup Response and pre-fills the subsequent F1AP UE Context Setup Request to
// be send to the DU.
static bool handle_bearer_context_setup_response(
    f1ap_ue_context_setup_request&                                               ue_context_setup_req,
    up_config_update&                                                            next_config,
    const slotted_id_vector<pdu_session_id_t, cu_cp_pdu_session_res_setup_item>& setup_list,
    const e1ap_bearer_context_setup_response&                                    bearer_context_setup_resp,
    up_resource_manager&                                                         up_resource_mng,
    const security_indication_t&                                                 default_sec_ind,
    ocudulog::basic_logger&                                                      logger);

// This free function takes the F1AP UE Context Setup Response and pre-fills the subsequent E1AP Bearer Context
// Modification to be send to the CU-UP.
static bool handle_ue_context_setup_response(e1ap_bearer_context_modification_request& bearer_ctxt_mod_request,
                                             const f1ap_ue_context_setup_response&     ue_context_setup_response,
                                             const up_config_update&                   next_config,
                                             const ocudulog::basic_logger&             logger);

// Builds the source's DRB-to-QoS-flow mapping, when known, so DRB allocation at this target can prefer reusing the
// same DRB ID for the same QoS flow, keeping DRB numbering consistent with the source where possible (DRB IDs are
// otherwise allocated independently by each RAN node; see TS 38.300 Section 9.2.3.2.3).
static up_old_drb_association build_old_drb_association(
    const slotted_id_vector<pdu_session_id_t, cu_cp_pdu_session_res_setup_item>& pdu_session_res_setup_list)
{
  up_old_drb_association old_drb_association;
  for (const auto& pdu_session : pdu_session_res_setup_list) {
    if (not pdu_session.data_forwarding_info_from_source.has_value()) {
      continue;
    }
    for (const auto& drb_item : pdu_session.data_forwarding_info_from_source->drbs_to_qos_flows_map_list) {
      for (const auto& assoc_flow : drb_item.associated_qos_flow_list) {
        old_drb_association[pdu_session.pdu_session_id][assoc_flow.qos_flow_id] = {drb_item.drb_id};
      }
    }
  }
  return old_drb_association;
}

inter_cu_handover_target_routine::inter_cu_handover_target_routine(
    const cu_cp_inter_cu_handover_request& request_,
    e1ap_bearer_context_manager&           e1ap_bearer_ctxt_mng_,
    du_processor&                          du_proc_,
    cu_cp_ue_removal_handler&              ue_removal_handler_,
    ue_manager&                            ue_mng_,
    cell_meas_manager&                     cell_meas_mng_,
    ngap_location_reporting_handler&       ngap_loc_report_handler_,
    const security_indication_t&           default_security_indication_,
    ocudulog::basic_logger&                logger_) :
  request(request_),
  e1ap_bearer_ctxt_mng(e1ap_bearer_ctxt_mng_),
  du_proc(du_proc_),
  ue_removal_handler(ue_removal_handler_),
  ue_mng(ue_mng_),
  cell_meas_mng(cell_meas_mng_),
  ngap_loc_report_handler(ngap_loc_report_handler_),
  logger(logger_),
  default_security_indication(default_security_indication_)
{
  // Fill input for RRC UE creation.
  rrc_context.is_inter_cu_handover = true;
  rrc_context.sec_context          = request.security_context;
}

void inter_cu_handover_target_routine::operator()(
    coro_context<async_task<cu_cp_handover_resource_allocation_response>>& ctx)
{
  CORO_BEGIN(ctx);

  logger.debug("ue={}: \"{}\" started...", request.ue_index, name());

  ue = ue_mng.find_du_ue(request.ue_index);

  // Perform initial sanity checks on incoming message.
  if (!ue->get_up_resource_manager().validate_request(request.pdu_session_res_setup_list)) {
    logger.warning("ue={}: \"{}\" failed. Cause: Invalid PduSessionResourceSetupRequest during Handover",
                   request.ue_index,
                   name());
    CORO_EARLY_RETURN(generate_handover_resource_allocation_response(false));
  }

  {
    // Calculate next user-plane configuration based on incoming setup message.
    up_old_drb_association old_drb_association = build_old_drb_association(request.pdu_session_res_setup_list);
    merge_old_drb_association_from_as_config(old_drb_association, request.rrc_handover_preparation_information, logger);
    // The UE keeps the measurement configuration of the source, so the target configures its own as a delta to it.
    source_meas_cfg = get_meas_config_from_as_config(request.rrc_handover_preparation_information, logger);
    std::optional<rrc_ue_capabilities_t> capabilities =
        decode_handover_capabilities(request.rrc_handover_preparation_information);
    if (not capabilities.has_value()) {
      logger.warning("ue={}: \"{}\" failed. Cause: Invalid forwarded UE capabilities", request.ue_index, name());
      CORO_EARLY_RETURN(generate_handover_resource_allocation_response(false));
    }
    next_config = ue->get_up_resource_manager().calculate_update(
        request.pdu_session_res_setup_list, *capabilities, old_drb_association);
    if (next_config.pdu_sessions_to_setup_list.empty()) {
      logger.warning("ue={}: \"{}\" failed. Cause: No PDU sessions admitted", request.ue_index, name());
      CORO_EARLY_RETURN(generate_handover_resource_allocation_response(false));
    }
  }

  // Prepare E1AP Bearer Context Setup Request and call E1AP notifier.
  {
    if (!ue->get_security_manager().is_security_context_initialized()) {
      logger.warning("ue={}: \"{}\" failed. Cause: Security context not initialized", request.ue_index, name());
      CORO_EARLY_RETURN(generate_handover_resource_allocation_response(false));
    }

    // On Xn the source already derived K_NG-RAN* for this cell (TS 33.501 Section 6.9.2.3.2); on N2 the AMF supplies
    // the {NH, NCC} pair and the target derives from it (Section 6.9.2.3.3).
    if (!is_xn_handover()) {
      std::optional<cell_meas_config> cell_cfg = cell_meas_mng.get_cell_config(request.target_cell_id.nci);
      if (!cell_cfg.has_value() || !cell_cfg->serving_cell_cfg.pci.has_value() ||
          !cell_cfg->serving_cell_cfg.ssb_arfcn.has_value()) {
        logger.warning("ue={}: \"{}\" failed. Cause: Could not find PCI and SSB-ARFCN", request.ue_index, name());
        CORO_EARLY_RETURN(generate_handover_resource_allocation_response(false));
      }
      ue->get_security_manager().perform_horizontal_key_derivation(
          cell_cfg->serving_cell_cfg.pci.value(), cell_cfg->serving_cell_cfg.ssb_arfcn.value().value());
    }

    if (!fill_e1ap_bearer_context_setup_request(ue->get_security_manager().get_up_as_config())) {
      logger.warning("ue={}: \"{}\" failed. Cause: Could not fill context at CU-UP", request.ue_index, name());
      CORO_EARLY_RETURN(generate_handover_resource_allocation_response(false));
    }

    // Call E1AP procedure.
    CORO_AWAIT_VALUE(bearer_context_setup_response,
                     e1ap_bearer_ctxt_mng.handle_bearer_context_setup_request(bearer_context_setup_request));

    // Handle Bearer Context Setup Response.
    if (!handle_bearer_context_setup_response(ue_context_setup_request,
                                              next_config,
                                              request.pdu_session_res_setup_list,
                                              bearer_context_setup_response,
                                              ue->get_up_resource_manager(),
                                              default_security_indication,
                                              logger)) {
      logger.warning("ue={}: \"{}\" failed. Cause: Could not setup bearer at CU-UP", request.ue_index, name());
      CORO_EARLY_RETURN(generate_handover_resource_allocation_response(false));
    }
  }

  // Prepare F1AP UE Context Setup Request and call F1AP notifier.
  {
    // Add remaining fields to UE Context Setup Request.
    ue_context_setup_request.ue_index      = request.ue_index;
    ue_context_setup_request.sp_cell_id    = request.target_cell_id;
    ue_context_setup_request.serv_cell_idx = 0;
    ue_context_setup_request.cu_to_du_rrc_info.ie_exts.emplace();
    ue_context_setup_request.cu_to_du_rrc_info.ie_exts.value().ho_prep_info =
        request.rrc_handover_preparation_information.copy();
    // Add the cell group configuration of the source, so that the target DU generates a delta configuration to it
    // (TS 38.473 section 8.3.1.2).
    ue_context_setup_request.cu_to_du_rrc_info.ie_exts.value().cell_group_cfg =
        get_master_cell_group_from_as_config(request.rrc_handover_preparation_information, logger);
    if (ue_context_setup_request.cu_to_du_rrc_info.ie_exts.value().cell_group_cfg->empty()) {
      ue_context_setup_request.cu_to_du_rrc_info.ie_exts.value().cell_group_cfg.reset();
    }
    ue_context_setup_request.cu_to_du_rrc_info.ue_cap_rat_container_list = rrc_context.ue_cap_rat_container_list.copy();

    // For CHO, notify the DU to expect a conditional access (C-RNTI CE) from this UE.
    if (request.is_conditional_handover) {
      ue_context_setup_request.conditional_inter_du_mobility_info.emplace();
      ue_context_setup_request.conditional_inter_du_mobility_info->cho_trigger = f1ap_cho_trigger::cho_initiation;
    }

    // Generate and add Measurement Configuration to set ServingCellMO. Note that the RRC UE doesn't exist yet.
    meas_cfg = cell_meas_mng.get_measurement_config(request.ue_index, request.target_cell_id.nci, source_meas_cfg);
    if (meas_cfg.has_value()) {
      if (ue_mng.get_measurement_context(request.ue_index).nci_to_meas_obj_id.find(request.target_cell_id.nci) !=
          ue_mng.get_measurement_context(request.ue_index).nci_to_meas_obj_id.end()) {
        ue_context_setup_request.serving_cell_mo = to_underlying(
            ue_mng.get_measurement_context(request.ue_index).nci_to_meas_obj_id.at(request.target_cell_id.nci));
      }
      // Forward the MeasConfig to the target DU so it can derive the measurement gap. The RRC UE doesn't exist yet on
      // this CU, so the packing is delegated to the RRC DU instead of the RRC UE.
      ue_context_setup_request.cu_to_du_rrc_info.meas_cfg =
          du_proc.get_rrc_du_handler().pack_meas_config(meas_cfg.value());
    }

    // Call F1AP procedure.
    CORO_AWAIT_VALUE(ue_context_setup_response,
                     du_proc.get_f1ap_handler().handle_ue_context_setup_request(ue_context_setup_request, rrc_context));
    // Handle UE Context Setup Response.
    if (!handle_ue_context_setup_response(
            bearer_context_modification_request, ue_context_setup_response, next_config, logger)) {
      logger.warning("ue={}: \"{}\" failed. Cause: Could not setup UE context at DU", request.ue_index, name());
      CORO_AWAIT(ue_removal_handler.handle_ue_removal_request(ue_context_setup_response.ue_index));
      // Note: From this point the UE is removed and only the stored context can be accessed.
      CORO_EARLY_RETURN(generate_handover_resource_allocation_response(false));
    }
  }

  // Target UE object exists from this point on.

  // The DU generates a full configuration when the source sent no cell group configuration (TS 38.473 section
  // 8.3.1.2).
  ue->get_ue_context().inter_gnb_handover_full_config = ue_context_setup_response.full_cfg.value_or(false);

  // Store updated cell group config.
  {
    ue_mng.find_du_ue(request.ue_index)
        ->get_rrc_ue()
        ->update_cell_group_config(ue_context_setup_response.du_to_cu_rrc_info.cell_group_cfg.copy());
  }

  // Forward HandoverPreparationInformation to RRC.
  {
    if (!ue_mng.find_du_ue(request.ue_index)
             ->get_rrc_ue()
             ->handle_rrc_handover_preparation_info(request.rrc_handover_preparation_information.copy())) {
      logger.warning("ue={}: \"{}\" failed handle HandoverPreparationInfo at RRC", request.ue_index, name());
      CORO_AWAIT(ue_removal_handler.handle_ue_removal_request(ue_context_setup_response.ue_index));
      // Note: From this point the UE is removed and only the stored context can be accessed.
      CORO_EARLY_RETURN(generate_handover_resource_allocation_response(false));
    }
  }

  // Setup SRBs and initialize security context in RRC.
  {
    for (const auto& srb : ue_context_setup_request.srbs_to_be_setup_list) {
      create_srb(srb.srb_id);
    }
  }

  // Prepare Bearer Context Modification Request and call E1AP notifier.
  {
    // Add remaining fields to Bearer Context Modification Request.
    bearer_context_modification_request.ue_index = request.ue_index;

    // Call E1AP procedure.
    CORO_AWAIT_VALUE(
        bearer_context_modification_response,
        e1ap_bearer_ctxt_mng.handle_bearer_context_modification_request(bearer_context_modification_request));

    // Handle BearerContextModificationResponse.
    if (!bearer_context_modification_response.success) {
      logger.warning("ue={}: \"{}\" failed to modify bearer at CU-UP", request.ue_index, name());
      CORO_EARLY_RETURN(generate_handover_resource_allocation_response(false));
    }
  }

  // Prepare RRC Reconfiguration and call RRC UE notifier.
  // If default DRB is being setup, SRB2 needs to be setup as well.
  {
    if (!fill_rrc_reconfig_args(rrc_reconfig_args,
                                ue_context_setup_request.srbs_to_be_setup_list,
                                next_config.pdu_sessions_to_setup_list,
                                {} /* No DRB to be removed */,
                                ue_context_setup_response.du_to_cu_rrc_info,
                                {} /* No NAS PDUs required */,
                                ue->get_rrc_ue()->generate_meas_config(source_meas_cfg),
                                true,
                                not ue->get_ue_context().inter_gnb_handover_full_config /* Reestablish DRBs */,
                                ue->get_security_manager().get_ncc(), /* Update keys */
                                {},
                                ue->get_security_manager().get_security_algos(),
                                logger)) {
      logger.warning("ue={}: \"{}\" failed to fill RRC Reconfiguration", request.ue_index, name());
      CORO_EARLY_RETURN(generate_handover_resource_allocation_response(false));
    }
    // With full configuration, the UE releases its dedicated configuration before it applies the new one (TS 38.331
    // section 5.3.5.11).
    if (ue->get_ue_context().inter_gnb_handover_full_config) {
      rrc_reconfig_args.non_crit_ext.value().full_cfg_present = true;
    }

    // Define transaction ID.
    // We set this to zero, as only in the inter CU Handover case, the first RRC transaction of the target UE is an RRC
    // Reconfiguration. When the RRC Reconfig Complete with a transaction ID = 0 is received, we will notify the NGAP to
    // trigger a HandoverNotify message.
    unsigned transaction_id = 0;

    if (request.is_conditional_handover) {
      // CHO: produce a plain RRCReconfiguration (no HandoverCommand wrapper) to be embedded
      // in condRRCReconfig-r16 at the source. The target UE is freshly created, so the first
      // allocated transaction ID will be 0, matching inter_cu_cho_target_execution_routine.
      rrc_reconfig_args.is_cho_preparation = true;
      auto ho_ctxt         = ue->get_rrc_ue()->get_rrc_ue_handover_reconfiguration_context(rrc_reconfig_args);
      handover_command_pdu = std::move(ho_ctxt.rrc_ue_handover_reconfiguration_pdu);
    } else {
      // Regular inter-CU HO: get packed RRC Handover Command container.
      handover_command_pdu = ue->get_rrc_ue()->get_rrc_handover_command(rrc_reconfig_args, transaction_id);
    }
  }

  // Configure location reporting and/or send immediate report if requested in the handover request.
  if (request.location_report_request_type.has_value()) {
    const auto& loc_req = request.location_report_request_type.value();

    // Configure location reporting, only if required.
    using event_type = location_report_request::event_type;
    if (loc_req.location_reporting_type != event_type::direct &&
        loc_req.location_reporting_type != event_type::nulltype) {
      ue->get_location_manager().configure_location_reporting(loc_req);
    }

    if (loc_req.location_reporting_type == event_type::direct ||
        loc_req.location_reporting_type == event_type::change_of_serve_cell ||
        loc_req.location_reporting_type == event_type::change_of_serving_cell_and_ue_presence_in_the_area_of_interest) {
      const auto* du_ctx      = du_proc.get_context();
      const auto* target_cell = du_ctx != nullptr ? du_ctx->find_cell(request.target_cell_id) : nullptr;
      if (target_cell == nullptr) {
        logger.warning("ue={}: \"{}\" cannot send immediate location report, target cell not found. cell_id={}",
                       request.ue_index,
                       name(),
                       request.target_cell_id);
      } else {
        cu_cp_user_location_info_nr user_location_info;
        user_location_info.nr_cgi   = {request.guami.plmn, target_cell->cgi.nci};
        user_location_info.tai      = {request.guami.plmn, target_cell->tac};
        user_location_info.tac_list = target_cell->tac_list;
        ue->get_rrc_ue()->fill_ue_derived_location(user_location_info);
        auto report =
            ue->get_location_manager().get_direct_location_report(request.ue_index, user_location_info, loc_req);
        ngap_loc_report_handler.handle_location_report_transmission(report);
      }
    }
  }

  CORO_RETURN(generate_handover_resource_allocation_response(true));
}

// Same as above but taking the result from E1AP Bearer Context Setup message.
bool handle_bearer_context_setup_response(
    f1ap_ue_context_setup_request&                                               ue_context_setup_req,
    up_config_update&                                                            next_config,
    const slotted_id_vector<pdu_session_id_t, cu_cp_pdu_session_res_setup_item>& setup_list,
    const e1ap_bearer_context_setup_response&                                    bearer_context_setup_resp,
    up_resource_manager&                                                         up_resource_mng,
    const security_indication_t&                                                 default_sec_ind,
    ocudulog::basic_logger&                                                      logger)
{
  // Set up SRB1 and SRB2 (this is for inter CU handover, so no SRBs are setup yet).
  for (unsigned srb_id = 1; srb_id < 3; ++srb_id) {
    f1ap_srb_to_setup srb_item;
    srb_item.srb_id = int_to_srb_id(srb_id);
    ue_context_setup_req.srbs_to_be_setup_list.push_back(srb_item);
  }

  // Traverse setup list.
  if (!update_setup_list_with_bearer_ctxt_setup_response(ue_context_setup_req.drbs_to_be_setup_list,
                                                         next_config,
                                                         setup_list,
                                                         bearer_context_setup_resp,
                                                         up_resource_mng,
                                                         default_sec_ind,
                                                         logger)) {
    return false;
  }

  return bearer_context_setup_resp.success;
}

bool handle_ue_context_setup_response(e1ap_bearer_context_modification_request& bearer_ctxt_mod_request,
                                      const f1ap_ue_context_setup_response&     ue_context_setup_resp,
                                      const up_config_update&                   next_config,
                                      const ocudulog::basic_logger&             logger)
{
  // Fail procedure if (single) DRB couldn't be setup.
  if (!ue_context_setup_resp.drbs_failed_to_be_setup_list.empty()) {
    logger.warning("Couldn't setup {} DRBs at DU", ue_context_setup_resp.drbs_failed_to_be_setup_list.size());
    return false;
  }

  if (!update_setup_list_with_ue_ctxt_setup_response(
          bearer_ctxt_mod_request, ue_context_setup_resp.drbs_setup_list, next_config, logger)) {
    return false;
  }

  // TODO: Traverse other fields.

  return ue_context_setup_resp.success;
}

bool inter_cu_handover_target_routine::fill_e1ap_bearer_context_setup_request(const security::sec_as_config& sec_info)
{
  bearer_context_setup_request.ue_index = request.ue_index;

  // Fill security info.
  bearer_context_setup_request.security_info.security_algorithm.ciphering_algo                 = sec_info.cipher_algo;
  bearer_context_setup_request.security_info.security_algorithm.integrity_protection_algorithm = sec_info.integ_algo;
  auto k_enc_buffer = byte_buffer::create(sec_info.k_enc);
  if (not k_enc_buffer.has_value()) {
    logger.warning("Unable to allocate byte_buffer");
    return false;
  }
  bearer_context_setup_request.security_info.up_security_key.encryption_key = std::move(k_enc_buffer.value());
  if (sec_info.k_int.has_value()) {
    auto k_int_buffer = byte_buffer::create(sec_info.k_int.value());
    if (not k_int_buffer.has_value()) {
      logger.warning("Unable to allocate byte_buffer");
      return false;
    }
    bearer_context_setup_request.security_info.up_security_key.integrity_protection_key =
        std::move(k_int_buffer.value());
  }

  bearer_context_setup_request.ue_dl_aggregate_maximum_bit_rate = request.ue_ambr.dl;
  bearer_context_setup_request.serving_plmn                     = request.target_cell_id.plmn_id;
  bearer_context_setup_request.activity_notif_level             = "ue"; // TODO: Remove hardcoded value
  if (bearer_context_setup_request.activity_notif_level == "ue") {
    bearer_context_setup_request.ue_inactivity_timer = ue_mng.get_ue_config().inactivity_timer;
  }

  // Fill new PDU sessions.
  fill_e1ap_pdu_session_res_to_setup_list(bearer_context_setup_request.pdu_session_res_to_setup_list,
                                          logger,
                                          next_config,
                                          request.pdu_session_res_setup_list,
                                          ue_mng.get_ue_config(),
                                          default_security_indication);

  // Tell the CU-UP when the source forwards over a direct path, so that it takes the endpoints of the data
  // forwarding tunnels from the address space of that path (TS 37.483 section 8.3.1.2). The IE covers the whole
  // bearer context, so it is set once any PDU session has a direct path.
  bearer_context_setup_request.direct_forwarding_path_available =
      std::any_of(request.pdu_session_res_setup_list.begin(),
                  request.pdu_session_res_setup_list.end(),
                  [](const cu_cp_pdu_session_res_setup_item& pdu_session_res_setup_item) {
                    return pdu_session_res_setup_item.direct_forwarding_path_available.value_or(false);
                  });

  fill_e1ap_data_forwarding_info_requests();

  return true;
}

void inter_cu_handover_target_routine::fill_e1ap_data_forwarding_info_requests()
{
  for (auto& pdu_session : bearer_context_setup_request.pdu_session_res_to_setup_list) {
    const pdu_session_id_t psi = pdu_session.pdu_session_id;

    // The 5GC may rule out data forwarding for a PDU session (TS 38.413 section 9.3.1.63).
    if (request.pdu_session_res_setup_list[psi].data_forwarding_not_possible.value_or(false)) {
      logger.debug(
          "ue={}: Skipping data forwarding for {}. Cause: data forwarding not possible", request.ue_index, psi);
      continue;
    }

    // The target reports a DRB level tunnel on Xn-U, which only the source reaches, so it offers one only over a
    // direct path (TS 38.413 section 9.3.1.64).
    const bool direct_data_forwarding_path =
        request.pdu_session_res_setup_list[psi].direct_forwarding_path_available.value_or(false);

    // Collect the QoS flows the source proposed for DL forwarding (TS 38.413 section 9.3.1.33).
    std::set<qos_flow_id_t> proposed_flows;
    if (request.pdu_session_res_setup_list[psi].data_forwarding_info_from_source.has_value()) {
      for (const cu_cp_qos_flow_to_be_forwarded_item& flow_info :
           request.pdu_session_res_setup_list[psi].data_forwarding_info_from_source->qos_flows_to_be_forwarded) {
        if (flow_info.dl_forwarding.value_or(false)) {
          proposed_flows.insert(flow_info.qos_flow_id);
        }
      }
    }
    if (proposed_flows.empty()) {
      continue;
    }

    // Request a DRB level forwarding tunnel for every admitted DRB that carries the same QoS flows as at the source,
    // so that the forwarded PDCP SDUs keep their sequence numbers. Flows on any other DRB are forwarded over a single
    // PDU session level tunnel as SDAP SDUs instead (TS 38.300 section 9.2.3.2.3). The target reports a DRB level
    // tunnel on Xn-U, which only the source reaches, so it asks for one only over a direct path.
    slotted_id_vector<qos_flow_id_t, e1ap_qos_flow_map_item> flows_on_pdu_session_tunnel;
    const auto& next_session = next_config.pdu_sessions_to_setup_list.at(psi);
    for (const auto& [drb_id, drb_ctx] : next_session.drb_to_add) {
      const bool all_flows_proposed =
          std::all_of(drb_ctx.qos_flows.begin(), drb_ctx.qos_flows.end(), [&proposed_flows](const auto& flow) {
            return proposed_flows.count(flow.first) != 0;
          });

      if (direct_data_forwarding_path and drb_ctx.source_drb_id_confirmed and all_flows_proposed) {
        e1ap_data_forwarding_info_request drb_request;
        drb_request.data_forwarding_request = e1ap_data_forwarding_request::dl;
        pdu_session.drb_to_setup_list_ng_ran[drb_id].drb_data_forwarding_info_request = drb_request;
        continue;
      }

      for (const auto& [qfi, flow_ctx] : drb_ctx.qos_flows) {
        if (proposed_flows.count(qfi) != 0) {
          flows_on_pdu_session_tunnel.emplace(qfi, e1ap_qos_flow_map_item{qfi, std::nullopt});
        }
      }
    }

    if (not flows_on_pdu_session_tunnel.empty()) {
      e1ap_data_forwarding_info_request session_request;
      session_request.data_forwarding_request              = e1ap_data_forwarding_request::dl;
      session_request.qos_flows_forwarded_on_fwd_tunnels   = std::move(flows_on_pdu_session_tunnel);
      pdu_session.pdu_session_data_forwarding_info_request = session_request;
    }
  }
}

void inter_cu_handover_target_routine::create_srb(srb_id_t srb_id)
{
  // Create SRB1.
  srb_creation_message srb_msg{};
  srb_msg.ue_index        = request.ue_index;
  srb_msg.srb_id          = srb_id;
  srb_msg.pdcp_cfg        = {};
  srb_msg.enable_security = true;
  ue_mng.find_du_ue(request.ue_index)->get_rrc_ue()->create_srb(srb_msg);
}

// The DL forwarding tunnels the CU-UP established for a PDU session, together with the QoS flows this target accepts
// for forwarding over them. A session can hold both levels at once: a tunnel of its own for each DRB that keeps the
// DRB of the source, and one session level tunnel for the flows of every other DRB.
struct pdu_session_dl_data_forwarding {
  std::optional<up_transport_layer_info>           tnl_info;
  std::vector<cu_cp_data_forwarding_resp_drb_item> drb_items;
  std::set<qos_flow_id_t>                          accepted_flows;
};

// Determines what this target accepts for data forwarding:
// - Each DRB the CU-UP gave a tunnel to accepts all of its QoS flows.
// - The PDU session level tunnel accepts the requested flows that were set up on a DRB without a tunnel of its own.
// The PDU session level tunnel is left out when no such flow remains, since a tunnel must not be advertised unless
// forwarding is accepted for at least one QoS flow (TS 38.413 section 8.4.2.2).
static pdu_session_dl_data_forwarding
get_pdu_session_dl_data_forwarding(const e1ap_pdu_session_res_to_setup_item&                requested_session,
                                   const e1ap_pdu_session_resource_setup_modification_item& response_session,
                                   ocudulog::basic_logger&                                  logger)
{
  pdu_session_dl_data_forwarding forwarding;

  // Every DRB a tunnel was requested and given for forwards all of its QoS flows over it.
  for (const auto& drb_setup_item : response_session.drb_setup_list_ng_ran) {
    if (not drb_setup_item.drb_data_forwarding_info_resp.has_value() or
        not drb_setup_item.drb_data_forwarding_info_resp->dl_data_forwarding.has_value()) {
      continue;
    }
    if (not requested_session.drb_to_setup_list_ng_ran.contains(drb_setup_item.drb_id) or
        not requested_session.drb_to_setup_list_ng_ran[drb_setup_item.drb_id]
                .drb_data_forwarding_info_request.has_value()) {
      continue;
    }
    cu_cp_data_forwarding_resp_drb_item drb_item;
    drb_item.drb_id               = drb_setup_item.drb_id;
    drb_item.dl_forwarding_up_tnl = drb_setup_item.drb_data_forwarding_info_resp->dl_data_forwarding;
    forwarding.drb_items.push_back(drb_item);
    for (const auto& flow_setup_item : drb_setup_item.flow_setup_list) {
      forwarding.accepted_flows.insert(flow_setup_item.qos_flow_id);
    }
  }

  if (not response_session.pdu_session_data_forwarding_info_resp.has_value() or
      not response_session.pdu_session_data_forwarding_info_resp->dl_data_forwarding.has_value() or
      not requested_session.pdu_session_data_forwarding_info_request.has_value()) {
    return forwarding;
  }

  std::set<qos_flow_id_t> flows_on_pdu_session_tunnel;
  for (const e1ap_qos_flow_map_item& requested_flow :
       requested_session.pdu_session_data_forwarding_info_request->qos_flows_forwarded_on_fwd_tunnels) {
    for (const auto& drb_setup_item : response_session.drb_setup_list_ng_ran) {
      if (drb_setup_item.flow_setup_list.contains(requested_flow.qos_flow_id)) {
        flows_on_pdu_session_tunnel.insert(requested_flow.qos_flow_id);
        break;
      }
    }
  }

  if (flows_on_pdu_session_tunnel.empty()) {
    // The CU-UP built the tunnel, but none of the requested flows was set up on a DRB. The tunnel stays unused until
    // the target removes the PDU session.
    logger.warning(
        "Not advertising the data forwarding tunnel of {}. Cause: none of the requested QoS flows was set up",
        response_session.pdu_session_id);
    return forwarding;
  }

  forwarding.tnl_info = response_session.pdu_session_data_forwarding_info_resp->dl_data_forwarding;
  forwarding.accepted_flows.insert(flows_on_pdu_session_tunnel.begin(), flows_on_pdu_session_tunnel.end());
  return forwarding;
}

// Fills the parts of an admitted PDU session item that NG and Xn report alike, marking every QoS flow accepted for
// data forwarding (TS 38.413 section 9.3.2.13).
template <typename admitted_item_type>
static void fill_admitted_item_common(admitted_item_type&                                      admitted_item,
                                      const e1ap_pdu_session_resource_setup_modification_item& response_session,
                                      const std::set<qos_flow_id_t>&                           accepted_flows)
{
  admitted_item.pdu_session_id     = response_session.pdu_session_id;
  admitted_item.dl_ngu_up_tnl_info = response_session.ng_dl_up_tnl_info;

  for (const auto& drb_setup_item : response_session.drb_setup_list_ng_ran) {
    // Fill QoS flow setup resp list.
    for (const auto& flow_setup_item : drb_setup_item.flow_setup_list) {
      cu_cp_qos_flow_with_data_forwarding_item qos_flow_item;
      qos_flow_item.qos_flow_id = flow_setup_item.qos_flow_id;
      if (accepted_flows.count(flow_setup_item.qos_flow_id) != 0) {
        qos_flow_item.data_forwarding_accepted = true;
      }
      admitted_item.qos_flows_setup_list.push_back(qos_flow_item);
    }

    // Fill QoS flow failed to setup list.
    for (const auto& flow_failed_item : drb_setup_item.flow_failed_list) {
      cu_cp_qos_flow_with_cause_item qos_flow_item;
      qos_flow_item.qos_flow_id = flow_failed_item.qos_flow_id;
      qos_flow_item.cause       = e1ap_to_ngap_cause(flow_failed_item.cause);

      admitted_item.qos_flows_failed_to_setup_list.push_back(qos_flow_item);
    }
  }
}

// Fills the PDU sessions admitted for an NG handover, reporting the DL forwarding tunnel the CU-UP allocated
// (TS 38.413 section 9.3.4.11).
static inline void fill_ng_pdu_session_res_admitted_list(
    std::vector<cu_cp_pdu_session_res_admitted_item>&                              pdu_session_res_admitted_list,
    const slotted_id_vector<pdu_session_id_t, e1ap_pdu_session_res_to_setup_item>& pdu_session_res_to_setup_list,
    const slotted_id_vector<pdu_session_id_t, e1ap_pdu_session_resource_setup_modification_item>&
                            pdu_session_resource_setup_list,
    ocudulog::basic_logger& logger)
{
  for (const auto& pdu_session : pdu_session_resource_setup_list) {
    // Sanity check - make sure this session ID is present in the original setup message.
    if (not pdu_session_res_to_setup_list.contains(pdu_session.pdu_session_id)) {
      logger.warning("Ignoring {} of the Bearer Context Setup Response. Cause: it was not requested",
                     pdu_session.pdu_session_id);
      continue;
    }

    const pdu_session_dl_data_forwarding forwarding = get_pdu_session_dl_data_forwarding(
        pdu_session_res_to_setup_list[pdu_session.pdu_session_id], pdu_session, logger);

    cu_cp_ng_pdu_session_res_admitted_item admitted_item;
    fill_admitted_item_common(admitted_item, pdu_session, forwarding.accepted_flows);
    admitted_item.dl_forwarding_up_tnl_info                                           = forwarding.tnl_info;
    admitted_item.data_forwarding_info_from_target.data_forwarding_resp_drb_item_list = forwarding.drb_items;

    pdu_session_res_admitted_list.push_back(admitted_item);
  }
}

// Fills the PDU sessions admitted for an Xn handover, reporting the DL forwarding tunnel the CU-UP allocated
// (TS 38.423 section 9.2.1.19).
static inline void fill_xn_pdu_session_res_admitted_list(
    std::vector<cu_cp_pdu_session_res_admitted_item>&                              pdu_session_res_admitted_list,
    const slotted_id_vector<pdu_session_id_t, e1ap_pdu_session_res_to_setup_item>& pdu_session_res_to_setup_list,
    const slotted_id_vector<pdu_session_id_t, e1ap_pdu_session_resource_setup_modification_item>&
                            pdu_session_resource_setup_list,
    ocudulog::basic_logger& logger)
{
  for (const auto& pdu_session : pdu_session_resource_setup_list) {
    // Sanity check - make sure this session ID is present in the original setup message.
    if (not pdu_session_res_to_setup_list.contains(pdu_session.pdu_session_id)) {
      logger.warning("Ignoring {} of the Bearer Context Setup Response. Cause: it was not requested",
                     pdu_session.pdu_session_id);
      continue;
    }

    const pdu_session_dl_data_forwarding forwarding = get_pdu_session_dl_data_forwarding(
        pdu_session_res_to_setup_list[pdu_session.pdu_session_id], pdu_session, logger);

    cu_cp_xn_pdu_session_res_admitted_item admitted_item;
    fill_admitted_item_common(admitted_item, pdu_session, forwarding.accepted_flows);

    admitted_item.data_forwarding_info_from_target.emplace();
    admitted_item.data_forwarding_info_from_target->pdu_session_level_dl_data_forwarding_info = forwarding.tnl_info;
    admitted_item.data_forwarding_info_from_target->data_forwarding_resp_drb_item_list        = forwarding.drb_items;
    admitted_item.data_forwarding_info_from_target->qos_flows_accepted_for_data_forwarding_list.assign(
        forwarding.accepted_flows.begin(), forwarding.accepted_flows.end());

    pdu_session_res_admitted_list.push_back(admitted_item);
  }
}

cu_cp_handover_resource_allocation_response
inter_cu_handover_target_routine::generate_handover_resource_allocation_response(bool success)
{
  if (success) {
    cu_cp_handover_request_ack ho_request_ack;

    ho_request_ack.ue_index = ue->get_ue_index();

    // Prepare update for UP resource manager.
    up_config_update_result result;
    for (const auto& pdu_session_to_add : next_config.pdu_sessions_to_setup_list) {
      result.pdu_sessions_added_list.push_back(pdu_session_to_add.second);
    }
    ue->get_up_resource_manager().apply_config_update(result);

    // Fill handover request ACK.
    // > Fill PDU session res admitted list.
    if (is_xn_handover()) {
      fill_xn_pdu_session_res_admitted_list(ho_request_ack.pdu_session_res_admitted_list,
                                            bearer_context_setup_request.pdu_session_res_to_setup_list,
                                            bearer_context_setup_response.pdu_session_resource_setup_list,
                                            logger);
    } else {
      fill_ng_pdu_session_res_admitted_list(ho_request_ack.pdu_session_res_admitted_list,
                                            bearer_context_setup_request.pdu_session_res_to_setup_list,
                                            bearer_context_setup_response.pdu_session_resource_setup_list,
                                            logger);
    }

    // > Fill PDU session res failed to setup list HO ack.
    for (const auto& pdu_session : bearer_context_setup_response.pdu_session_resource_failed_list) {
      cu_cp_pdu_session_with_cause_item failed_item;

      // >> Fill PDU session ID.
      failed_item.pdu_session_id = pdu_session.pdu_session_id;

      // >> Fill NGAP HO res alloc unsuccessful transfer.
      // >> Fill Cause.
      failed_item.cause = ngap_cause_t{cause_protocol_t::unspecified};

      ho_request_ack.pdu_session_failed_to_setup_list.push_back(failed_item);
    }
    // > Fill Target to source transparent container.
    ho_request_ack.rrc_handover_command = handover_command_pdu.copy();

    return ho_request_ack;
  }

  cu_cp_handover_request_failure ho_request_failure;
  ho_request_failure.ue_index = request.ue_index;

  if (is_xn_handover()) {
    ho_request_failure.cause = xnap_cause_t{xnap_cause_misc_t::unspecified};
  } else {
    ho_request_failure.cause = ngap_cause_t{ngap_cause_misc_t::unspecified};
  }

  return ho_request_failure;
}

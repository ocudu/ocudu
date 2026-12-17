// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "f1ap_du_ue_context_setup_procedure.h"
#include "../../asn1_helpers.h"
#include "../ue_context/f1ap_du_ue_manager.h"
#include "proc_logger.h"
#include "ocudu/adt/format.h"
#include "ocudu/asn1/f1ap/common.h"
#include "ocudu/f1ap/f1ap_message.h"
#include "ocudu/support/async/async_no_op_task.h"

using namespace ocudu;
using namespace odu;
using namespace asn1::f1ap;

/// Time waiting for RRC container delivery.
static constexpr std::chrono::milliseconds rrc_container_delivery_timeout{120};

static bool requires_ue_ran_config_update(const ue_context_setup_request_s& msg)
{
  return msg->srbs_to_be_setup_list_present or msg->drbs_to_be_setup_list_present or
         msg->scell_to_be_setup_list_present;
}

static expected<default_success_t, asn1::f1ap::cause_c>
validate_drb_to_be_setup_item(const asn1::f1ap::drbs_to_be_setup_item_s& drb_to_be_setup_item)
{
  asn1::f1ap::cause_c cause;
  cause.set_protocol().value = asn1::f1ap::cause_protocol_opts::semantic_error;

  // Check DL PDCP SN length information present.
  // DL PDCP SN information is mandatory in the IE extension field.
  if (not drb_to_be_setup_item.ie_exts_present) {
    return make_unexpected(cause);
  }
  // Check that every UL UP TNL Information is an IPv4 or IPv6 GTP tunnel.
  if (not make_drb_to_setup(drb_to_be_setup_item).has_value()) {
    return make_unexpected(cause);
  }
  return default_success_t{};
}

f1ap_du_ue_context_setup_procedure::f1ap_du_ue_context_setup_procedure(
    const asn1::f1ap::ue_context_setup_request_s& msg_,
    f1ap_du_ue_manager&                           ue_mng_,
    f1ap_du_configurator&                         du_mng_,
    du_ue_index_t                                 ue_index_,
    const f1ap_du_context&                        ctxt_,
    f1ap_message_notifier&                        tx_pdu_notifier_,
    f1ap_ue_context_manager&                      f1ap_ue_ctxt_mng_) :
  msg(msg_),
  ue_mng(ue_mng_),
  du_mng(du_mng_),
  tx_pdu_notifier(tx_pdu_notifier_),
  f1ap_ue_ctxt_mng(f1ap_ue_ctxt_mng_),
  ue_index(ue_index_),
  logger(ocudulog::fetch_basic_logger("DU-F1")),
  du_ctxt(ctxt_),
  initial_cu_cp_assoc_gen(ctxt_.cu_cp_assoc_gen)
{
}

/// Validates the SpCell and establishes the UE context while the CU-CP association remains valid.
void f1ap_du_ue_context_setup_procedure::operator()(coro_context<async_task<void>>& ctx)
{
  CORO_BEGIN(ctx);

  if (not is_cu_cp_association_valid()) {
    CORO_EARLY_RETURN();
  }

  // Find the cell index from the NR-CGI.
  {
    auto plmn = plmn_identity::from_bytes(msg->sp_cell_id.plmn_id.to_bytes());
    auto nci  = nr_cell_identity::create(msg->sp_cell_id.nr_cell_id.to_number());
    if (not plmn.has_value() or not nci.has_value()) {
      logger.warning("{}: Invalid SpCell ID in UE Context Setup Request",
                     f1ap_log_prefix{int_to_gnb_cu_ue_f1ap_id(msg->gnb_cu_ue_f1ap_id), name()});
      send_ue_context_setup_failure(asn1::f1ap::cause_radio_network_opts::cell_not_available);
      CORO_EARLY_RETURN();
    }
    sp_cell_index = get_cell_index_from_nr_cgi({plmn.value(), nci.value()});
    if (not sp_cell_index.has_value()) {
      logger.warning("{}: Failed to find spCell with PLMN '{}' and NCI '{}' in DU.",
                     f1ap_log_prefix{int_to_gnb_cu_ue_f1ap_id(msg->gnb_cu_ue_f1ap_id), name()},
                     plmn.value(),
                     nci.value());
      send_ue_context_setup_failure(asn1::f1ap::cause_radio_network_opts::cell_not_available);
      CORO_EARLY_RETURN();
    }
  }

  if (msg->gnb_du_ue_f1ap_id_present) {
    const gnb_cu_ue_f1ap_id_t gnb_cu_ue_f1ap_id = int_to_gnb_cu_ue_f1ap_id(msg->gnb_cu_ue_f1ap_id);
    const gnb_du_ue_f1ap_id_t gnb_du_ue_f1ap_id = int_to_gnb_du_ue_f1ap_id(msg->gnb_du_ue_f1ap_id);

    logger.debug("{}: Starting procedure...", f1ap_log_prefix{gnb_du_ue_f1ap_id, gnb_cu_ue_f1ap_id, name()});

    ue = ue_mng.find(gnb_du_ue_f1ap_id);
    if (ue == nullptr) {
      logger.warning("{}: Discarding UeContextSetupRequest. Cause: Unrecognized GNB-DU-UE-F1AP-ID.",
                     f1ap_log_prefix{gnb_du_ue_f1ap_id, gnb_cu_ue_f1ap_id, name()});
      send_ue_context_setup_failure();
      CORO_EARLY_RETURN();
    }

    if (requires_ue_ran_config_update(msg)) {
      // Set that the UE has a pending configuration.
      ue->context.set_rrc_state(f1ap_ue_context::ue_rrc_state::config_pending);
    }

  } else {
    // [TS 38.473, 8.3.1.2] If no UE-associated logical F1-connection exists, the UE-associated logical F1-connection
    // shall be established as part of the procedure.
    // Request the creation of a new UE context in the DU.
    CORO_AWAIT_VALUE(du_ue_create_response,
                     du_mng.request_ue_creation(f1ap_ue_context_creation_request{ue_index, sp_cell_index.value()}));
    if (not is_cu_cp_association_valid()) {
      CORO_EARLY_RETURN();
    }
    if (not du_ue_create_response->result) {
      // Failed to create UE context in the DU.
      logger.warning("{}: Failed to allocate new UE context in DU.",
                     f1ap_log_prefix{int_to_gnb_cu_ue_f1ap_id(msg->gnb_cu_ue_f1ap_id), name()});
      send_ue_context_setup_failure();
      CORO_EARLY_RETURN();
    }

    // Fetch created UE context.
    ue = ue_mng.find(ue_index);
    ocudu_assert(ue != nullptr, "UE context was not correctly created");

    // Save allocated C-RNTI for created UE.
    ue->context.rnti = du_ue_create_response->crnti;

    // Set that the UE has a pending configuration (provided by the ReconfigWithSync).
    ue->context.set_rrc_state(f1ap_ue_context::ue_rrc_state::config_pending);
  }

  if (ue->context.gnb_cu_ue_f1ap_id == gnb_cu_ue_f1ap_id_t::invalid) {
    // If this is the first message with a GNB-CU-UE-F1AP-ID, update the UE context.
    ue->context.gnb_cu_ue_f1ap_id = int_to_gnb_cu_ue_f1ap_id(msg->gnb_cu_ue_f1ap_id);
  }

  // Conditional inter DU mobility info.
  if (msg->conditional_inter_du_mob_info_present &&
      msg->conditional_inter_du_mob_info.cho_trigger == asn1::f1ap::ch_otrigger_inter_du_opts::options::cho_replace &&
      !msg->conditional_inter_du_mob_info.target_gnb_du_ue_f1ap_id_present) {
    logger.warning("{}: UE Context Setup rejected. Cause: Missing Target gNB-DU UE F1AP ID for CHO replace",
                   f1ap_log_prefix{ue->context, name()});
    CORO_AWAIT(handle_procedure_failure());
    CORO_EARLY_RETURN();
  }

  // Setup new UE configuration in DU.
  CORO_AWAIT_VALUE(du_ue_cfg_response, request_du_ue_config());
  if (not is_cu_cp_association_valid()) {
    CORO_EARLY_RETURN();
  }
  if (not du_ue_cfg_response.result) {
    CORO_AWAIT(handle_procedure_failure());
    CORO_EARLY_RETURN();
  }

  // > If the UE CONTEXT SETUP REQUEST message contains the RRC-Container IE, the gNB-DU shall send the corresponding
  // RRC message to the UE via SRB1.
  if (msg->rrc_container_present and not msg->rrc_container.empty()) {
    if (not msg->gnb_du_ue_f1ap_id_present) {
      // Awaiting the transmission of a RRC container in a UEContextSetupRequest for a newly created UE will likely
      // fail, because the UE only becomes active in the scheduler after the reception of a C-RNTI CE.
      logger.warning("{}: Unexpected presence of RRC container in a UEContextSetupRequest for a newly created UE",
                     f1ap_log_prefix{ue->context, name()});
    }
    CORO_AWAIT_VALUE(rrc_container_delivered, handle_rrc_container());
    if (not is_cu_cp_association_valid()) {
      CORO_EARLY_RETURN();
    }
    if (rrc_container_delivered) {
      logger.debug("{}: RRC container sent successfully.", f1ap_log_prefix{ue->context, name()});
    } else {
      {
        const f1ap_du_cell_context& cell_ctx = du_ctxt.served_cells[sp_cell_index.value()];
        std::chrono::milliseconds   timeout  = rrc_container_delivery_timeout + cell_ctx.ntn_link_rtt;
        logger.error("{}: Failed to send RRC container after timeout of {}msec",
                     f1ap_log_prefix{ue->context, name()},
                     timeout.count());
      }
      CORO_AWAIT(handle_procedure_failure());
      CORO_EARLY_RETURN();
    }
  }

  // Respond back to CU-CP with success.
  send_ue_context_setup_response();

  CORO_RETURN();
}

/// Returns whether the CU-CP association that received the request is still active.
bool f1ap_du_ue_context_setup_procedure::is_cu_cp_association_valid() const
{
  return du_ctxt.f1c_setup and du_ctxt.cu_cp_assoc_gen == initial_cu_cp_assoc_gen;
}

async_task<void> f1ap_du_ue_context_setup_procedure::handle_procedure_failure()
{
  // Send the failure before any UE removal, as the removal deletes the F1AP UE context used to reach the CU.
  send_ue_context_setup_failure();

  if (not du_ue_create_response.has_value() or not du_ue_create_response->result) {
    if (du_ue_cfg_response.ue_release_required) {
      // The existing UE was partly reconfigured, so the gNB-DU requests its release (UE Context Release Request,
      // TS 38.473 section 8.3.2).
      f1ap_ue_ctxt_mng.handle_ue_context_release_request(
          f1ap_ue_context_release_request{ue_index, f1ap_ue_context_release_request::cause_type::ue_config_failure});
    }
    return launch_no_op_task();
  }

  // The UE was created by this procedure and must not outlive its failure.
  ue = nullptr;
  return du_mng.request_ue_removal(f1ap_ue_delete_request{ue_index});
}

async_task<bool> f1ap_du_ue_context_setup_procedure::handle_rrc_container()
{
  f1c_bearer* srb1 = ue->bearers.find_srb(srb_id_t::srb1);
  if (srb1 == nullptr) {
    logger.error("{}: Failed to find SRB1 bearer to send RRC container.", f1ap_log_prefix{ue->context, name()});
    return launch_no_op_task(false);
  }
  const f1ap_du_cell_context& cell_ctx = du_ctxt.served_cells[sp_cell_index.value()];
  std::chrono::milliseconds   timeout  = rrc_container_delivery_timeout + cell_ctx.ntn_link_rtt;
  return srb1->handle_pdu_and_await_transmission(
      msg->rrc_container.copy(), msg->rrc_delivery_status_request_present, timeout);
}

expected<du_cell_index_t>
f1ap_du_ue_context_setup_procedure::get_cell_index_from_nr_cgi(nr_cell_global_id_t nr_cgi) const
{
  // Find the spCell index in the F1AP DU context.
  const auto* cell = du_ctxt.find_cell(nr_cgi);
  if (cell != nullptr) {
    return cell->cell_index;
  }

  return make_unexpected(default_error_t());
}

async_task<f1ap_ue_context_update_response> f1ap_du_ue_context_setup_procedure::request_du_ue_config()
{
  // Construct DU request.
  f1ap_ue_context_update_request du_request = {};
  du_request.ue_index                       = ue->context.ue_index;

  auto plmn = plmn_identity::from_bytes(msg->sp_cell_id.plmn_id.to_bytes());
  auto nci  = nr_cell_identity::create(msg->sp_cell_id.nr_cell_id.to_number());
  du_request.spcell_id.emplace(plmn.value(), nci.value());

  // > Set whether full configuration is required.
  // [TS 38.473, section 8.3.1.1] If the received CU to DU RRC Information IE does not include source cell group
  // configuration, the gNB-DU shall generate the cell group configuration using full configuration. Otherwise,
  // delta configuration is allowed.
  du_request.full_config_required =
      not msg->cu_to_du_rrc_info.ie_exts_present or not msg->cu_to_du_rrc_info.ie_exts.cell_group_cfg_present;

  // > Pass SRBs to setup.
  for (const auto& srb : msg->srbs_to_be_setup_list) {
    const uint8_t srb_id = srb.value().srbs_to_be_setup_item().srb_id;
    // SRB0 is never setup over F1AP, and the SRB ID IE is extensible, so it can carry values beyond SRB3.
    if (srb_id == 0 or srb_id >= MAX_NOF_SRBS) {
      logger.warning("{}: Failed to setup SRB{}. Cause: Invalid SRB ID", f1ap_log_prefix{ue->context, name()}, srb_id);
      failed_srbs.push_back(srb_id);
      continue;
    }
    du_request.srbs_to_setup.push_back(int_to_srb_id(srb_id));
  }

  // > Pass DRBs to setup.
  for (const auto& drb : msg->drbs_to_be_setup_list) {
    expected<default_success_t, asn1::f1ap::cause_c> drb_valid =
        validate_drb_to_be_setup_item(drb->drbs_to_be_setup_item());
    if (drb_valid.has_value()) {
      du_request.drbs_to_setup.push_back(make_drb_to_setup(drb.value().drbs_to_be_setup_item()).value());
    } else {
      f1ap_drb_failed_to_setupmod failed_drb = {uint_to_drb_id(drb->drbs_to_be_setup_item().drb_id),
                                                asn1_to_cause(drb_valid.error())};
      failed_drbs.push_back(failed_drb);
    }
  }

  // > measConfig IE.
  // [TS 38.473, 8.3.1.2] If the MeasConfig IE is included in the CU to DU RRC Information IE in the UE CONTEXT SETUP
  // REQUEST message, the gNB-DU shall deduce that changes to the measurements configuration need to be applied.
  du_request.meas_cfg = msg->cu_to_du_rrc_info.meas_cfg.copy();

  if (msg->cu_to_du_rrc_info.ie_exts_present) {
    // > Add HO preparation information in case of Handover.
    if (msg->cu_to_du_rrc_info.ie_exts.ho_prep_info_present) {
      du_request.ho_prep_info = msg->cu_to_du_rrc_info.ie_exts.ho_prep_info.copy();
    }

    // > Add source cell group config for delta configuration.
    if (msg->cu_to_du_rrc_info.ie_exts.cell_group_cfg_present) {
      du_request.source_cell_group_cfg = msg->cu_to_du_rrc_info.ie_exts.cell_group_cfg.copy();
    }

    // > Location Measurement Information IE.
    if (msg->cu_to_du_rrc_info.ie_exts.location_meas_info_present) {
      du_request.location_meas_info = msg->cu_to_du_rrc_info.ie_exts.location_meas_info.copy();
    }
  }

  // > Add UE capabilities information.
  if (not msg->cu_to_du_rrc_info.ue_cap_rat_container_list.empty()) {
    du_request.ue_cap_rat_list = msg->cu_to_du_rrc_info.ue_cap_rat_container_list.copy();
  }

  // > servingCellMO IE.
  // [TS 38.473, 8.3.1.2] If the servingCellMO IE is included in the UE CONTEXT SETUP REQUEST message, the gNB-DU shall
  // configure the servingCellMO for the indicated SpCell accordingly.
  if (msg->serving_cell_mo_present) {
    du_request.serving_cell_mo.emplace(msg->serving_cell_mo);
  }

  // > servingCellMO List IE.
  // [TS 38.473, 8.3.1.2] If the servingCellMO List IE is included in the UE CONTEXT SETUP REQUEST message, the gNB-DU
  // shall, if supported, select servingCellMO after determining the list of BWPs for the UE and include the list of
  // servingCellMOs that have been encoded in CellGroupConfig IE as ServingCellMO-encoded-in-CGC List IE in the UE
  // CONTEXT SETUP RESPONSE message.
  if (msg->serving_cell_mo_list_present) {
    auto& list = du_request.serving_cell_mo_list.emplace();
    for (const auto& item : msg->serving_cell_mo_list) {
      list.emplace_back(
          f1ap_serving_cell_mo_list_item{static_cast<uint8_t>(item->serving_cell_mo_list_item().serving_cell_mo),
                                         item->serving_cell_mo_list_item().ssb_freq});
    }
  }

  // > ConditionalInterDUMobilityInformation IE.
  // [TS 38.473, 8.3.1.2] If the ConditionalInterDUMobilityInformation IE is included in the UE CONTEXT SETUP REQUEST
  // message, the gNB-DU shall handle the conditional handover procedure accordingly.
  if (msg->conditional_inter_du_mob_info_present) {
    const auto& cho_info   = msg->conditional_inter_du_mob_info;
    du_request.cho_trigger = asn1_to_cho_trigger_inter_du(cho_info.cho_trigger);
    // Target GNB-DU-UE-F1AP-ID is conditional on trigger == cho-replace (TS 38.473 Section 9.3.1.x).
    if (du_request.cho_trigger == f1ap_cho_trigger::cho_replace and cho_info.target_gnb_du_ue_f1ap_id_present) {
      du_request.cho_target_gnb_du_ue_f1ap_id = int_to_gnb_du_ue_f1ap_id(cho_info.target_gnb_du_ue_f1ap_id);
    }
  }

  return ue->du_handler.request_ue_context_update(du_request);
}

void f1ap_du_ue_context_setup_procedure::send_ue_context_setup_response()
{
  // Prepare UE CONTEXT SETUP RESPONSE message.
  f1ap_message f1ap_msg;
  f1ap_msg.pdu.set_successful_outcome().load_info_obj(ASN1_F1AP_ID_UE_CONTEXT_SETUP);
  ue_context_setup_resp_s& resp = f1ap_msg.pdu.successful_outcome().value.ue_context_setup_resp();

  resp->gnb_du_ue_f1ap_id = to_underlying(ue->context.gnb_du_ue_f1ap_id);
  resp->gnb_cu_ue_f1ap_id = to_underlying(ue->context.gnb_cu_ue_f1ap_id);

  // Prepare DU to CU RRC Container.
  // > cellGroupConfig
  resp->du_to_cu_rrc_info.cell_group_cfg = du_ue_cfg_response.cell_group_cfg.copy();
  // > measGapConfig
  resp->du_to_cu_rrc_info.meas_gap_cfg = du_ue_cfg_response.meas_gap_cfg.copy();

  // > Check if DU-to-CU RRC Container is a full cellGroupConfig or a delta.
  if (du_ue_cfg_response.full_config_present) {
    resp->full_cfg_present = true;
    resp->full_cfg.value   = asn1::f1ap::full_cfg_opts::full;
  }

  // > If the C-RNTI IE is included in the UE CONTEXT SETUP RESPONSE, the gNB-CU shall consider that the C-RNTI has
  // been allocated by the gNB-DU for this UE context.
  if (du_ue_create_response.has_value()) {
    resp->c_rnti_present = true;
    resp->c_rnti         = to_underlying(du_ue_create_response->crnti);
  }

  // > SRBs setup list.
  for (const auto& srb_req : msg->srbs_to_be_setup_list) {
    const uint8_t srb_id = srb_req->srbs_to_be_setup_item().srb_id;
    if (srb_id == 0 or srb_id >= MAX_NOF_SRBS) {
      continue;
    }
    resp->srbs_setup_list.push_back({});
    resp->srbs_setup_list.back().load_info_obj(ASN1_F1AP_ID_SRBS_SETUP_ITEM);
    srbs_setup_item_s& srb_item = resp->srbs_setup_list.back().value().srbs_setup_item();
    srb_item.srb_id             = srb_id;
    srb_item.lcid               = srb_id_to_lcid(int_to_srb_id(srb_id));
  }
  resp->srbs_setup_list_present = resp->srbs_setup_list.size() > 0;

  // > SRBs-FailedToBeSetup-List.
  for (uint8_t srb_id : failed_srbs) {
    resp->srbs_failed_to_be_setup_list.push_back({});
    resp->srbs_failed_to_be_setup_list.back().load_info_obj(ASN1_F1AP_ID_SRBS_FAILED_TO_BE_SETUP_ITEM);
    srbs_failed_to_be_setup_item_s& item =
        resp->srbs_failed_to_be_setup_list.back().value().srbs_failed_to_be_setup_item();
    item.srb_id                     = srb_id;
    item.cause_present              = true;
    item.cause.set_protocol().value = cause_protocol_opts::semantic_error;
  }
  resp->srbs_failed_to_be_setup_list_present = resp->srbs_failed_to_be_setup_list.size() > 0;

  // > DRBs setup List.
  resp->drbs_setup_list         = make_drbs_setup_list(du_ue_cfg_response.drbs_setup);
  resp->drbs_setup_list_present = resp->drbs_setup_list.size() > 0;
  // > DRBs-FailedToBeSetup-List.
  failed_drbs.insert(
      failed_drbs.end(), du_ue_cfg_response.failed_drbs_setups.begin(), du_ue_cfg_response.failed_drbs_setups.end());
  resp->drbs_failed_to_be_setup_list         = make_drbs_failed_to_be_setup_list(failed_drbs);
  resp->drbs_failed_to_be_setup_list_present = resp->drbs_failed_to_be_setup_list.size() > 0;

  if (msg->serving_cell_mo_list_present) {
    // > ServingCellMO-encoded-in-CGC List.
    resp->serving_cell_mo_encoded_in_cgc_list_present = true;
    resp->serving_cell_mo_encoded_in_cgc_list =
        make_serving_cell_mo_encoded_in_cgc_list(du_ue_cfg_response.serving_cell_mo_encoded_in_cgc_list);
  }

  // > RequestedTargetCellGlobalID IE.
  // If the request contained a ConditionalInterDUMobilityInformation IE, include the SpCell ID of this cell as the
  // RequestedTargetCellGlobalID so the CU-CP can identify the target cell that was selected.
  if (msg->conditional_inter_du_mob_info_present) {
    resp->requested_target_cell_global_id_present = true;
    resp->requested_target_cell_global_id         = msg->sp_cell_id;
  }

  // Send Response to CU-CP.
  ue->f1ap_msg_notifier.on_new_message(f1ap_msg);

  logger.debug("{}: Procedure finished successfully.", f1ap_log_prefix{ue->context, name()});
}

/// Sends a setup failure with the supplied radio-network cause, including when no UE context exists.
void f1ap_du_ue_context_setup_procedure::send_ue_context_setup_failure(
    asn1::f1ap::cause_radio_network_opts::options cause)
{
  // Prepare UE CONTEXT SETUP FAILURE message.
  f1ap_message f1ap_msg;
  f1ap_msg.pdu.set_unsuccessful_outcome().load_info_obj(ASN1_F1AP_ID_UE_CONTEXT_SETUP);
  ue_context_setup_fail_s& resp = f1ap_msg.pdu.unsuccessful_outcome().value.ue_context_setup_fail();

  resp->gnb_cu_ue_f1ap_id = msg->gnb_cu_ue_f1ap_id;
  if (ue != nullptr) {
    resp->gnb_du_ue_f1ap_id_present = true;
    resp->gnb_du_ue_f1ap_id         = to_underlying(ue->context.gnb_du_ue_f1ap_id);
  }

  resp->cause.set_radio_network().value = cause;

  // > RequestedTargetCellGlobalID IE.
  // [TS 38.473, 8.3.1] When a CHO-related setup fails, report the SpCell ID as the target cell so
  // the CU-CP can correlate the failure with the correct CHO candidate.
  if (msg->conditional_inter_du_mob_info_present) {
    resp->requested_target_cell_global_id_present = true;
    resp->requested_target_cell_global_id         = msg->sp_cell_id;
  }

  // Send UE CONTEXT SETUP FAILURE to CU-CP.
  tx_pdu_notifier.on_new_message(f1ap_msg);

  logger.debug("{}: Procedure finished with failure.",
               ue == nullptr ? f1ap_log_prefix{int_to_gnb_cu_ue_f1ap_id(resp->gnb_cu_ue_f1ap_id), name()}
                             : f1ap_log_prefix{ue->context, name()});
}

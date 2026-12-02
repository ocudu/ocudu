// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ngap_pdu_session_resource_modify_procedure.h"
#include "../ngap_asn1_converters.h"
#include "ocudu/asn1/ngap/common.h"
#include "ocudu/ngap/ngap_message.h"

using namespace ocudu;
using namespace ocudu::ocucp;
using namespace asn1::ngap;

ngap_pdu_session_resource_modify_procedure::ngap_pdu_session_resource_modify_procedure(
    const ngap_pdu_session_resource_modify_request&     request_,
    const asn1::ngap::pdu_session_res_modify_request_s& asn1_request_,
    const ngap_ue_ids&                                  ue_ids_,
    ngap_cu_cp_notifier&                                cu_cp_notifier_,
    ngap_message_notifier&                              amf_notifier_,
    ngap_control_message_handler&                       ngap_ctrl_handler_,
    ngap_ue_logger&                                     logger_) :

  request(request_),
  asn1_request(asn1_request_),
  ue_ids(ue_ids_),
  cu_cp_notifier(cu_cp_notifier_),
  amf_notifier(amf_notifier_),
  ngap_ctrl_handler(ngap_ctrl_handler_),
  logger(logger_)
{
}

void ngap_pdu_session_resource_modify_procedure::operator()(coro_context<async_task<void>>& ctx)
{
  CORO_BEGIN(ctx);

  logger.log_info("\"{}\" started...", name());

  // Verify PDU Session Resource Modify Request.
  verification_outcome = verify_pdu_session_resource_modify_request(request, asn1_request, logger);

  if (verification_outcome.request.pdu_session_res_modify_items.empty()) {
    logger.log_info("Validation of PDUSessionResourceModifyRequest failed");
    response = verification_outcome.response;
  } else {
    // Handle mandatory IEs.
    CORO_AWAIT_VALUE(response, cu_cp_notifier.on_new_pdu_session_resource_modify_request(verification_outcome.request));

    // TODO: Handle optional IEs.

    // Combine validation response with DU processor response.
    combine_pdu_session_resource_modify_response();
  }

  if (!response.pdu_session_res_failed_to_modify_list.empty()) {
    logger.log_info("Some or all PDUSessionResourceModifyItems failed to setup");
  }

  if (send_pdu_session_resource_modify_response()) {
    // Request UE release in case of a failure to cleanup CU-CP. The UE release for the EPS fallback follows a response
    // with an EPS fallback rejection. The CU-CP decides about the UE release after a cancelled modification.
    if (!response.pdu_session_res_failed_to_modify_list.empty() and !has_eps_fallback_rejection() and
        !has_only_cancellation_failures()) {
      ue_context_release_request = {
          ue_ids.ue_index, {}, ngap_cause_radio_network_t::release_due_to_ngran_generated_reason};
      CORO_AWAIT(ngap_ctrl_handler.handle_ue_context_release_request(ue_context_release_request));
    }

    logger.log_info("\"{}\" finished successfully", name());
  } else {
    logger.log_warning("\"{}\" failed", name());
  }

  CORO_RETURN();
}

bool ngap_pdu_session_resource_modify_procedure::has_eps_fallback_rejection() const
{
  const ngap_cause_t eps_fallback_cause = ngap_cause_radio_network_t::ims_voice_eps_fallback_or_rat_fallback_triggered;
  for (const auto& failed_item : response.pdu_session_res_failed_to_modify_list) {
    if (failed_item.unsuccessful_transfer.cause == eps_fallback_cause) {
      return true;
    }
  }
  for (const auto& modify_item : response.pdu_session_res_modify_list) {
    for (const auto& failed_qos_flow : modify_item.transfer.qos_flow_failed_to_add_or_modify_list) {
      if (failed_qos_flow.cause == eps_fallback_cause) {
        return true;
      }
    }
  }
  return false;
}

bool ngap_pdu_session_resource_modify_procedure::has_only_cancellation_failures() const
{
  const ngap_cause_t cancellation_cause = ngap_cause_radio_network_t::interaction_with_other_proc;
  for (const auto& failed_item : response.pdu_session_res_failed_to_modify_list) {
    if (failed_item.unsuccessful_transfer.cause != cancellation_cause) {
      return false;
    }
  }
  return true;
}

void ngap_pdu_session_resource_modify_procedure::combine_pdu_session_resource_modify_response()
{
  for (const auto& modify_item : verification_outcome.response.pdu_session_res_modify_list) {
    if (not response.pdu_session_res_modify_list.contains(modify_item.pdu_session_id)) {
      response.pdu_session_res_modify_list.emplace(modify_item.pdu_session_id, modify_item);
      continue;
    }
    // Report the QoS flows that failed the verification next to the QoS flows that were added or modified.
    auto& transfer = response.pdu_session_res_modify_list[modify_item.pdu_session_id].transfer;
    for (const auto& failed_qos_flow : modify_item.transfer.qos_flow_failed_to_add_or_modify_list) {
      transfer.qos_flow_failed_to_add_or_modify_list.emplace(failed_qos_flow.qos_flow_id, failed_qos_flow);
    }
  }
  for (const auto& failed_item : verification_outcome.response.pdu_session_res_failed_to_modify_list) {
    response.pdu_session_res_failed_to_modify_list.emplace(failed_item.pdu_session_id, failed_item);
  }
}

/// \brief Convert common type PDU Session Resource Modify Response message to NGAP PDU Session Resource Modify
/// Response message.
/// \param[out] resp The ASN1 NGAP PDU Session Resource Modify Response message.
/// \param[in]  cu_cp_resp The CU-CP PDU Session Resource Modify Response message.
/// \return True on success, otherwise false.
static bool fill_asn1_pdu_session_res_modify_response(asn1::ngap::pdu_session_res_modify_resp_s&       resp,
                                                      const ngap_pdu_session_resource_modify_response& cu_cp_resp)
{
  // Fill PDU Session Resource Modify Response List
  if (!cu_cp_resp.pdu_session_res_modify_list.empty()) {
    resp->pdu_session_res_modify_list_mod_res_present = true;

    for (const auto& cu_cp_resp_item : cu_cp_resp.pdu_session_res_modify_list) {
      asn1::ngap::pdu_session_res_modify_item_mod_res_s resp_item;
      if (!pdu_session_res_modify_response_item_to_asn1(resp_item, cu_cp_resp_item)) {
        return false;
      }
      resp->pdu_session_res_modify_list_mod_res.push_back(resp_item);
    }
  }

  // Fill PDU Session Resource failed to modify list
  if (!cu_cp_resp.pdu_session_res_failed_to_modify_list.empty()) {
    resp->pdu_session_res_failed_to_modify_list_mod_res_present = true;
    for (const auto& cu_cp_resp_item : cu_cp_resp.pdu_session_res_failed_to_modify_list) {
      asn1::ngap::pdu_session_res_failed_to_modify_item_mod_res_s resp_item;
      if (!pdu_session_res_failed_to_modify_item_to_asn1(resp_item, cu_cp_resp_item)) {
        return false;
      }
      resp->pdu_session_res_failed_to_modify_list_mod_res.push_back(resp_item);
    }
  }

  return true;
}

bool ngap_pdu_session_resource_modify_procedure::send_pdu_session_resource_modify_response()
{
  ngap_message ngap_msg = {};

  ngap_msg.pdu.set_successful_outcome();
  ngap_msg.pdu.successful_outcome().load_info_obj(ASN1_NGAP_ID_PDU_SESSION_RES_MODIFY);

  auto& pdu_session_res_modify_resp           = ngap_msg.pdu.successful_outcome().value.pdu_session_res_modify_resp();
  pdu_session_res_modify_resp->amf_ue_ngap_id = to_underlying(ue_ids.amf_ue_id);
  pdu_session_res_modify_resp->ran_ue_ngap_id = to_underlying(ue_ids.ran_ue_id);

  // TODO: needs more handling in the coro above?
  if (not fill_asn1_pdu_session_res_modify_response(pdu_session_res_modify_resp, response)) {
    logger.log_warning("Unable to fill ASN1 contents of PDUSessionResourceModifyResponse", name());
    return false;
  }

  // Forward message to AMF.
  if (!amf_notifier.on_new_message(ngap_msg)) {
    logger.log_warning("Cannot send PDUSessionResourceModifyResponse");
    return false;
  }

  return true;
}

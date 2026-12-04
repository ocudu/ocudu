// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ngap_pdu_session_resource_setup_procedure.h"
#include "../ngap_asn1_helpers.h"
#include "ocudu/asn1/ngap/common.h"
#include "ocudu/ngap/ngap.h"
#include "ocudu/ngap/ngap_message.h"

using namespace ocudu;
using namespace ocudu::ocucp;
using namespace asn1::ngap;

ngap_pdu_session_resource_setup_procedure::ngap_pdu_session_resource_setup_procedure(
    const ngap_pdu_session_resource_setup_request&     request_,
    const asn1::ngap::pdu_session_res_setup_request_s& asn1_request_,
    const ngap_ue_ids&                                 ue_ids_,
    ngap_cu_cp_notifier&                               cu_cp_notifier_,
    ngap_metrics_aggregator&                           metrics_handler_,
    ngap_message_notifier&                             amf_notifier_,
    ngap_ue_logger&                                    logger_) :
  request(request_),
  asn1_request(asn1_request_),
  cu_cp_notifier(cu_cp_notifier_),
  metrics_handler(metrics_handler_),
  amf_notifier(amf_notifier_),
  ue_ids(ue_ids_),
  logger(logger_)
{
  // Map PDU session ID to S-NSSAI for metrics.
  for (const auto& pdu_session : request.pdu_session_res_setup_items) {
    pdu_session_id_to_snssai[pdu_session.pdu_session_id] = pdu_session.s_nssai;
  }
}

void ngap_pdu_session_resource_setup_procedure::operator()(coro_context<async_task<void>>& ctx)
{
  CORO_BEGIN(ctx);

  logger.log_info("\"{}\" started...", name());

  // Verify PDU Session Resource Setup Request.
  verification_outcome = verify_pdu_session_resource_setup_request(request, asn1_request, logger);

  if (verification_outcome.request.pdu_session_res_setup_items.empty()) {
    logger.log_info("Validation of PDUSessionResourceSetupRequest failed");
    response = verification_outcome.response;
  } else {
    // Add NAS PDU to PDU Session Resource Setup Request.
    if (asn1_request->nas_pdu_present) {
      verification_outcome.request.nas_pdu = asn1_request->nas_pdu.copy();
    }

    // Handle mandatory IEs.
    CORO_AWAIT_VALUE(response, cu_cp_notifier.on_new_pdu_session_resource_setup_request(verification_outcome.request));

    // Combine validation response with DU processor response.
    combine_pdu_session_resource_setup_response();
  }

  if (!response.pdu_session_res_failed_to_setup_items.empty()) {
    if (has_only_eps_fallback_failures()) {
      logger.log_info("PDUSessionResourceSetupItems rejected for the EPS fallback for IMS voice");
    } else if (has_only_cancellation_failures()) {
      logger.log_info("PDUSessionResourceSetupItems cancelled by another procedure");
    } else {
      logger.log_warning("Some or all PDUSessionResourceSetupItems failed to setup");
    }
  }

  if (send_pdu_session_resource_setup_response()) {
    logger.log_info("\"{}\" finished successfully", name());
  } else {
    logger.log_warning("\"{}\" failed", name());
  }

  CORO_RETURN();
}

bool ngap_pdu_session_resource_setup_procedure::has_only_eps_fallback_failures() const
{
  const ngap_cause_t eps_fallback_cause = ngap_cause_radio_network_t::ims_voice_eps_fallback_or_rat_fallback_triggered;
  for (const auto& failed_item : response.pdu_session_res_failed_to_setup_items) {
    if (failed_item.unsuccessful_transfer.cause != eps_fallback_cause) {
      return false;
    }
  }
  return true;
}

bool ngap_pdu_session_resource_setup_procedure::has_only_cancellation_failures() const
{
  const ngap_cause_t cancellation_cause = ngap_cause_radio_network_t::interaction_with_other_proc;
  for (const auto& failed_item : response.pdu_session_res_failed_to_setup_items) {
    if (failed_item.unsuccessful_transfer.cause != cancellation_cause) {
      return false;
    }
  }
  return true;
}

void ngap_pdu_session_resource_setup_procedure::combine_pdu_session_resource_setup_response()
{
  for (const auto& setup_item : verification_outcome.response.pdu_session_res_setup_response_items) {
    if (not response.pdu_session_res_setup_response_items.contains(setup_item.pdu_session_id)) {
      response.pdu_session_res_setup_response_items.emplace(setup_item.pdu_session_id, setup_item);
      continue;
    }
    // Report the QoS flows that failed the verification next to the QoS flows that were set up.
    auto& transfer = response.pdu_session_res_setup_response_items[setup_item.pdu_session_id]
                         .pdu_session_resource_setup_response_transfer;
    for (const auto& failed_qos_flow :
         setup_item.pdu_session_resource_setup_response_transfer.qos_flow_failed_to_setup_list) {
      transfer.qos_flow_failed_to_setup_list.emplace(failed_qos_flow.qos_flow_id, failed_qos_flow);
    }
  }
  for (const auto& failed_item : verification_outcome.response.pdu_session_res_failed_to_setup_items) {
    response.pdu_session_res_failed_to_setup_items.emplace(failed_item.pdu_session_id, failed_item);
  }
  if (!response.crit_diagnostics.has_value()) {
    response.crit_diagnostics = verification_outcome.response.crit_diagnostics;
  }
}

bool ngap_pdu_session_resource_setup_procedure::send_pdu_session_resource_setup_response()
{
  ngap_message ngap_msg = {};

  ngap_msg.pdu.set_successful_outcome();
  ngap_msg.pdu.successful_outcome().load_info_obj(ASN1_NGAP_ID_PDU_SESSION_RES_SETUP);

  fill_asn1_pdu_session_res_setup_response(ngap_msg.pdu.successful_outcome().value.pdu_session_res_setup_resp(),
                                           response);

  auto& pdu_session_res_setup_resp           = ngap_msg.pdu.successful_outcome().value.pdu_session_res_setup_resp();
  pdu_session_res_setup_resp->amf_ue_ngap_id = to_underlying(ue_ids.amf_ue_id);
  pdu_session_res_setup_resp->ran_ue_ngap_id = to_underlying(ue_ids.ran_ue_id);

  // Notify metrics handler about successful PDU sessions.
  for (const auto& pdu_session : response.pdu_session_res_setup_response_items) {
    auto snssai_it = pdu_session_id_to_snssai.find(pdu_session.pdu_session_id);
    if (snssai_it != pdu_session_id_to_snssai.end()) {
      metrics_handler.aggregate_successful_pdu_session_setup(snssai_it->second);
    }
  }
  // Notify metrics handler about failed PDU sessions.
  for (const auto& pdu_session : response.pdu_session_res_failed_to_setup_items) {
    auto snssai_it = pdu_session_id_to_snssai.find(pdu_session.pdu_session_id);
    if (snssai_it != pdu_session_id_to_snssai.end()) {
      metrics_handler.aggregate_failed_pdu_session_setup(snssai_it->second, pdu_session.unsuccessful_transfer.cause);
    }
  }

  // Forward message to AMF.
  if (!amf_notifier.on_new_message(ngap_msg)) {
    logger.log_warning("Cannot send PDUSessionResourceSetupResponse");
    return false;
  }

  return true;
}

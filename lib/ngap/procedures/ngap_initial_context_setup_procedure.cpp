// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ngap_initial_context_setup_procedure.h"
#include "../ngap_asn1_helpers.h"
#include "ocudu/asn1/ngap/common.h"
#include "ocudu/ngap/ngap_message.h"
#include "ocudu/support/async/coroutine.h"

using namespace ocudu;
using namespace ocudu::ocucp;
using namespace asn1::ngap;

ngap_initial_context_setup_procedure::ngap_initial_context_setup_procedure(
    const ngap_init_context_setup_request& request_,
    const ngap_ue_ids&                     ue_ids_,
    ngap_cu_cp_notifier&                   cu_cp_notifier_,
    ngap_metrics_aggregator&               metrics_handler_,
    ngap_message_notifier&                 amf_notifier_,
    ngap_ue_logger&                        logger_) :
  request(request_),
  ue_ids(ue_ids_),
  cu_cp_notifier(cu_cp_notifier_),
  metrics_handler(metrics_handler_),
  amf_notifier(amf_notifier_),
  logger(logger_)
{
  // Map PDU session ID to S-NSSAI for metrics.
  if (request.pdu_session_res_setup_list_cxt_req.has_value()) {
    for (const auto& pdu_session : request.pdu_session_res_setup_list_cxt_req->pdu_session_res_setup_items) {
      pdu_session_id_to_snssai[pdu_session.pdu_session_id] = pdu_session.s_nssai;
    }
  }
}

void ngap_initial_context_setup_procedure::operator()(coro_context<async_task<void>>& ctx)
{
  CORO_BEGIN(ctx);

  logger.log_info("\"{}\" started...", name());

  CORO_AWAIT_VALUE(init_ctxt_setup_routine_outcome, cu_cp_notifier.on_new_initial_context_setup_request(request));

  if (not init_ctxt_setup_routine_outcome.has_value()) {
    send_initial_context_setup_failure(init_ctxt_setup_routine_outcome.error(), ue_ids.amf_ue_id, ue_ids.ran_ue_id);
    logger.log_warning("\"{}\" failed", name());
  } else {
    send_initial_context_setup_response(init_ctxt_setup_routine_outcome.value(), ue_ids.amf_ue_id, ue_ids.ran_ue_id);
    logger.log_info("\"{}\" finished successfully", name());
  }

  CORO_RETURN();
}

void ngap_initial_context_setup_procedure::send_initial_context_setup_response(
    const ngap_init_context_setup_response& msg,
    const amf_ue_id_t&                      amf_ue_id,
    const ran_ue_id_t&                      ran_ue_id)
{
  ngap_message ngap_msg = {};

  ngap_msg.pdu.set_successful_outcome();
  ngap_msg.pdu.successful_outcome().load_info_obj(ASN1_NGAP_ID_INIT_CONTEXT_SETUP);
  auto& init_ctxt_setup_resp           = ngap_msg.pdu.successful_outcome().value.init_context_setup_resp();
  init_ctxt_setup_resp->amf_ue_ngap_id = to_underlying(amf_ue_id);
  init_ctxt_setup_resp->ran_ue_ngap_id = to_underlying(ran_ue_id);

  if (!fill_asn1_initial_context_setup_response(init_ctxt_setup_resp, msg)) {
    logger.log_warning("Unable to fill ASN1 contents for InitialContextSetupResponse");
    return;
  }

  // Notify metrics handler about successful PDU sessions.
  for (const auto& pdu_session : msg.pdu_session_res_setup_response_items) {
    auto snssai_it = pdu_session_id_to_snssai.find(pdu_session.pdu_session_id);
    if (snssai_it != pdu_session_id_to_snssai.end()) {
      metrics_handler.aggregate_successful_pdu_session_setup(snssai_it->second);
    }
  }
  // Notify metrics handler about failed PDU sessions.
  for (const auto& pdu_session : msg.pdu_session_res_failed_to_setup_items) {
    auto snssai_it = pdu_session_id_to_snssai.find(pdu_session.pdu_session_id);
    if (snssai_it != pdu_session_id_to_snssai.end()) {
      metrics_handler.aggregate_failed_pdu_session_setup(snssai_it->second, pdu_session.unsuccessful_transfer.cause);
    }
  }

  // Forward message to AMF.
  if (!amf_notifier.on_new_message(ngap_msg)) {
    logger.log_warning("Cannot send InitialContextSetupResponse");
    return;
  }
}

void ngap_initial_context_setup_procedure::send_initial_context_setup_failure(
    const ngap_init_context_setup_failure& msg,
    const amf_ue_id_t&                     amf_ue_id,
    const ran_ue_id_t&                     ran_ue_id)
{
  ngap_message ngap_msg = {};

  ngap_msg.pdu.set_unsuccessful_outcome();
  ngap_msg.pdu.unsuccessful_outcome().load_info_obj(ASN1_NGAP_ID_INIT_CONTEXT_SETUP);
  auto& init_ctxt_setup_fail           = ngap_msg.pdu.unsuccessful_outcome().value.init_context_setup_fail();
  init_ctxt_setup_fail->amf_ue_ngap_id = to_underlying(amf_ue_id);
  init_ctxt_setup_fail->ran_ue_ngap_id = to_underlying(ran_ue_id);

  // Fill PDU Session Resource Failed to Setup List.
  fill_asn1_initial_context_setup_failure(init_ctxt_setup_fail, msg);

  // Notify metrics handler about failed PDU sessions.
  for (const auto& pdu_session : msg.pdu_session_res_failed_to_setup_items) {
    auto snssai_it = pdu_session_id_to_snssai.find(pdu_session.pdu_session_id);
    if (snssai_it != pdu_session_id_to_snssai.end()) {
      metrics_handler.aggregate_failed_pdu_session_setup(snssai_it->second, pdu_session.unsuccessful_transfer.cause);
    }
  }

  // Forward message to AMF.
  if (!amf_notifier.on_new_message(ngap_msg)) {
    logger.log_warning("Cannot send InitialContextSetupFailure");
    return;
  }
}

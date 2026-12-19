// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "e1_release_procedure.h"
#include "../ue_context/e1ap_cu_cp_ue_context.h"
#include "ocudu/asn1/e1ap/common.h"
#include "ocudu/e1ap/common/e1ap_message.h"
#include "ocudu/e1ap/cu_cp/e1ap_cu_cp.h"
#include "ocudu/ran/cause/ngap_cause.h"
#include "ocudu/support/async/async_timer.h"

using namespace ocudu;
using namespace ocucp;

e1_release_procedure::e1_release_procedure(const asn1::e1ap::e1_release_request_s& request_,
                                           cu_cp_cu_up_index_t                     cu_up_index_,
                                           e1ap_message_notifier&                  pdu_notifier_,
                                           e1ap_cu_cp_notifier&                    cu_cp_notifier_,
                                           e1ap_ue_context_list&                   ue_list_,
                                           timer_factory                           timers_,
                                           ocudulog::basic_logger&                 logger_) :
  request(request_),
  cu_up_index(cu_up_index_),
  pdu_notifier(pdu_notifier_),
  cu_cp_notifier(cu_cp_notifier_),
  ue_list(ue_list_),
  logger(logger_),
  ue_release_wait_timer(timers_.create_timer())
{
}

void e1_release_procedure::operator()(coro_context<async_task<void>>& ctx)
{
  CORO_BEGIN(ctx);

  logger.info("\"{}\" started...", name());

  // If there are still active UEs, release them. A release can remove UEs from the list or change their UE index, so
  // iterate over a copy of their E1AP IDs, skip the UEs that are already gone and read the current UE index.
  for (const auto& [e1ap_id, ue_ctxt] : ue_list) {
    ue_e1ap_ids.push_back(e1ap_id);
  }
  for (ue_e1ap_id_it = ue_e1ap_ids.begin(); ue_e1ap_id_it != ue_e1ap_ids.end(); ++ue_e1ap_id_it) {
    if (not ue_list.contains(*ue_e1ap_id_it)) {
      continue;
    }
    release_request.ue_index = ue_list[*ue_e1ap_id_it].ue_ids.ue_index;
    release_request.cause    = ngap_cause_radio_network_t::release_due_to_ngran_generated_reason;
    CORO_AWAIT(cu_cp_notifier.on_ue_release_required(release_request));
  }

  // Wait until all UEs are released.
  while (ue_list.size() > 0) {
    logger.debug("Waiting for all UEs to be released ({} remaining)...", ue_list.size());
    CORO_AWAIT(async_wait_for(ue_release_wait_timer, std::chrono::milliseconds{10}));
  }

  // Notify CU-CP about the E1 Release Request.
  cu_cp_notifier.on_e1_release_request_received(cu_up_index);

  // Send E1 Release Response
  send_e1_release_response();

  logger.info("\"{}\" finished successfully", name());

  CORO_RETURN();
}

void e1_release_procedure::send_e1_release_response()
{
  e1ap_message resp;
  resp.pdu.set_successful_outcome().load_info_obj(ASN1_E1AP_ID_E1_RELEASE);
  asn1::e1ap::e1_release_resp_s& rel_resp = resp.pdu.successful_outcome().value.e1_release_resp();
  rel_resp->transaction_id                = request->transaction_id;
  pdu_notifier.on_new_message(resp);
}

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "inter_cu_conditional_handover_source_completion_routine.h"
#include "mobility_helpers.h"
#include "ocudu/adt/format.h"
#include "ocudu/ran/cause/ngap_cause.h"

using namespace ocudu;
using namespace ocucp;

inter_cu_conditional_handover_source_completion_routine::inter_cu_conditional_handover_source_completion_routine(
    cu_cp_ue_index_t                       source_ue_index_,
    const nr_cell_global_id_t&             winner_cgi_,
    ue_manager&                            ue_mng_,
    cu_up_processor_repository&            cu_up_db_,
    f1ap_ue_context_manager&               source_f1ap_ue_ctxt_mng_,
    xnap_interface*                        winner_xnap_,
    xnap_repository*                       xnap_db_,
    cu_cp_ue_context_manipulation_handler& cu_cp_handler_,
    ocudulog::basic_logger&                logger_) :
  source_ue_index(source_ue_index_),
  winner_cgi(winner_cgi_),
  ue_mng(ue_mng_),
  cu_up_db(cu_up_db_),
  source_f1ap_ue_ctxt_mng(source_f1ap_ue_ctxt_mng_),
  winner_xnap(winner_xnap_),
  xnap_db(xnap_db_),
  cu_cp_handler(cu_cp_handler_),
  logger(logger_)
{
}

void inter_cu_conditional_handover_source_completion_routine::operator()(coro_context<async_task<void>>& ctx)
{
  CORO_BEGIN(ctx);

  {
    cu_cp_ue* source_ue = ue_mng.find_du_ue(source_ue_index);
    if (source_ue == nullptr || !source_ue->get_cho_context().has_value()) {
      logger.warning("ue={}: \"{}\" aborted: source UE or CHO context missing", source_ue_index, name());
      CORO_EARLY_RETURN();
    }

    // Keep the forwarding tunnels of the winner: late data forwarding goes to the target the UE accessed (TS 38.423
    // section 8.2.8.2).
    for (const cu_cp_cho_candidate& candidate : source_ue->get_cho_context()->candidates) {
      if (candidate.is_inter_cu() and candidate.target_cgi == winner_cgi) {
        winner_forwarding_info = candidate.data_forwarding_info_from_target;
        break;
      }
    }

    cancel_cho_candidates(*source_ue, ue_mng, xnap_db, cu_cp_ue_index_t::invalid, winner_cgi);

    // Clear CHO context now to prevent stale callbacks.
    source_ue->get_cho_context()->clear();
  }

  // The target triggers the release of the source with UE Context Release (TS 38.300 section 9.2.3.4.2). The timer
  // releases the source UE if that never arrives (TS 38.423 section 8.2.7.4).
  initialize_source_release_timer();

  // The UE left the source cell, so the source DU stops its data transmission (TS 38.401 section 8.9.4, step 12b).
  ue_context_mod_req.ue_index      = source_ue_index;
  ue_context_mod_req.tx_action_ind = f1ap_tx_action_ind::stop;
  CORO_AWAIT_VALUE(ue_context_mod_resp,
                   source_f1ap_ue_ctxt_mng.handle_ue_context_modification_request(ue_context_mod_req));
  if (not ue_context_mod_resp.success) {
    logger.warning("ue={}: \"{}\" could not stop the data transmission at the source DU", source_ue_index, name());
  }

  // Step 2: Query the CU-UP for the PDCP SN status and start forwarding to the winner. The SN Status Transfer follows
  // the Handover Success (TS 38.300 section 9.2.3.4.4).
  if (ue_mng.find_du_ue(source_ue_index) == nullptr) {
    logger.warning("ue={}: \"{}\" source UE gone before CU-UP query", source_ue_index, name());
    CORO_EARLY_RETURN();
  }
  bearer_mod_req = fill_source_bearer_context_modification_request(
      source_ue_index, ue_mng.find_du_ue(source_ue_index)->get_up_resource_manager(), winner_forwarding_info, logger);

  // Without CU-UP, e.g. after the CU-UP was removed, the query fails.
  if (cu_up_db.find_cu_up_processor(ue_mng.find_du_ue(source_ue_index)->get_cu_up_index()) != nullptr) {
    CORO_AWAIT_VALUE(bearer_mod_resp,
                     cu_up_db.find_cu_up_processor(ue_mng.find_du_ue(source_ue_index)->get_cu_up_index())
                         ->get_e1ap_bearer_context_manager()
                         .handle_bearer_context_modification_request(bearer_mod_req));
  } else {
    logger.warning("ue={}: Could not find the CU-UP of the UE", source_ue_index);
  }
  if (!bearer_mod_resp.success) {
    logger.warning("ue={}: \"{}\" failed: CU-UP PDCP SN query failed", source_ue_index, name());
    CORO_EARLY_RETURN();
  }

  if (!fill_status_transfer()) {
    logger.warning("ue={}: \"{}\" failed: could not build SN Status Transfer payload", source_ue_index, name());
    CORO_EARLY_RETURN();
  }

  // Step 3: Send SN Status Transfer to the winning target CU-CP via Xn.
  winner_xnap->handle_sn_status_transfer_required(status_transfer);

  logger.info("ue={}: \"{}\" completed successfully", source_ue_index, name());

  CORO_RETURN();
}

void inter_cu_conditional_handover_source_completion_routine::initialize_source_release_timer()
{
  // TXnRELOCoverall does not run for a CHO (TS 38.423 section 8.2.1.2). This timer takes its role, so on expiry the
  // source asks the AMF to release the UE with the TXnRELOCoverall expiry cause (TS 38.423 section 8.2.7.4).
  static constexpr std::chrono::milliseconds timeout{10000};

  if (ue_mng.find_du_ue(source_ue_index) == nullptr) {
    return;
  }
  // The UE reached a candidate, so a release held for a radio link failure during the CHO execution no longer applies.
  ue_mng.find_du_ue(source_ue_index)->get_handover_ue_release_timer().stop();
  cu_cp_handler.initialize_handover_ue_release_timer(
      source_ue_index,
      timeout,
      cu_cp_ue_context_release_request{source_ue_index,
                                       ue_mng.find_du_ue(source_ue_index)->get_up_resource_manager().get_pdu_sessions(),
                                       ngap_cause_radio_network_t::txnrelocoverall_expiry});
}

bool inter_cu_conditional_handover_source_completion_routine::fill_status_transfer()
{
  status_transfer.ue_index = source_ue_index;

  cu_cp_ue* source_ue = ue_mng.find_du_ue(source_ue_index);
  if (source_ue == nullptr) {
    return false;
  }

  for (const auto& pdu_session_modified : bearer_mod_resp.pdu_session_resource_modified_list) {
    const up_pdu_session_context& pdu_session_ctx =
        source_ue->get_up_resource_manager().get_pdu_session_context(pdu_session_modified.pdu_session_id);
    for (const e1ap_drb_modified_item_ng_ran& drb_modified : pdu_session_modified.drb_modified_list_ng_ran) {
      if (!drb_modified.pdcp_sn_status_info.has_value()) {
        continue;
      }
      auto drb_ctx = pdu_session_ctx.drbs.find(drb_modified.drb_id);
      if (drb_ctx == pdu_session_ctx.drbs.end()) {
        return false;
      }
      cu_cp_drbs_subject_to_status_transfer_item drb_item;
      drb_item.drb_id                     = drb_modified.drb_id;
      drb_item.drb_status_dl.sn_size      = drb_ctx->second.pdcp_cfg.tx.sn_size;
      drb_item.drb_status_dl.dl_count.hfn = drb_ctx->second.pdcp_cfg.rlc_mode == pdcp_rlc_mode::am
                                                ? drb_modified.pdcp_sn_status_info->pdcp_status_transfer_dl.hfn
                                                : 0;
      drb_item.drb_status_dl.dl_count.sn  = drb_ctx->second.pdcp_cfg.rlc_mode == pdcp_rlc_mode::am
                                                ? drb_modified.pdcp_sn_status_info->pdcp_status_transfer_dl.pdcp_sn
                                                : 0;
      drb_item.drb_status_ul.sn_size      = drb_ctx->second.pdcp_cfg.rx.sn_size;
      drb_item.drb_status_ul.ul_count.hfn =
          drb_ctx->second.pdcp_cfg.rlc_mode == pdcp_rlc_mode::am
              ? drb_modified.pdcp_sn_status_info->pdcp_status_transfer_ul.count_value.hfn
              : 0;
      drb_item.drb_status_ul.ul_count.sn =
          drb_ctx->second.pdcp_cfg.rlc_mode == pdcp_rlc_mode::am
              ? drb_modified.pdcp_sn_status_info->pdcp_status_transfer_ul.count_value.pdcp_sn
              : 0;
      status_transfer.drbs_subject_to_status_transfer_list.emplace(drb_modified.drb_id, drb_item);
    }
  }
  return true;
}

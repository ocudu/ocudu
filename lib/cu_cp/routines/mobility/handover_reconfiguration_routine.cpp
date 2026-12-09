// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "handover_reconfiguration_routine.h"
#include "../../up_resource_manager/up_resource_manager_impl.h"
#include "ocudu/adt/format.h"
#include "ocudu/asn1/rrc_nr/cell_group_config.h"
#include "ocudu/e1ap/cu_cp/e1ap_cu_cp_bearer_context_update.h"

using namespace ocudu;
using namespace ocudu::ocucp;
using namespace asn1::rrc_nr;

handover_reconfiguration_routine::handover_reconfiguration_routine(
    const rrc_reconfiguration_procedure_request&    request_,
    const e1ap_bearer_context_modification_request& target_bearer_context_modification_request_,
    const cu_cp_ue_index_t&                         target_ue_index_,
    cu_cp_ue&                                       source_ue_,
    f1ap_ue_context_manager&                        source_f1ap_ue_ctxt_mng_,
    cu_cp_ue_context_manipulation_handler&          cu_cp_handler_,
    ocudulog::basic_logger&                         logger_) :
  request(request_),
  target_bearer_context_modification_request(target_bearer_context_modification_request_),
  target_ue_index(target_ue_index_),
  source_ue(source_ue_),
  source_f1ap_ue_ctxt_mng(source_f1ap_ue_ctxt_mng_),
  cu_cp_handler(cu_cp_handler_),
  logger(logger_)
{
  ocudu_assert(
      source_ue.get_ue_index() != cu_cp_ue_index_t::invalid, "Invalid source UE index {}", source_ue.get_ue_index());

  // Unpack MasterCellGroup to extract T304.
  asn1::rrc_nr::cell_group_cfg_s cell_group_cfg;
  asn1::cbit_ref                 bref(request.non_crit_ext->master_cell_group);
  if (asn1::unpack(cell_group_cfg, bref) != asn1::OCUDUASN_SUCCESS) {
    report_fatal_error("Failed to unpack MasterCellGroupCfg");
  }
  unsigned t304_ms = cell_group_cfg.sp_cell_cfg.recfg_with_sync.t304.to_number();
  target_ue_release_timeout =
      std::chrono::milliseconds{t304_ms + /*We add 1s of extra time for the UE to reestablish*/ 1000};

  // Unpack SIB1 to extract T311.
  asn1::rrc_nr::sib1_s sib1_msg;
  asn1::cbit_ref       bref2(request.non_crit_ext->ded_sib1_delivery);
  if (asn1::unpack(sib1_msg, bref2) != asn1::OCUDUASN_SUCCESS) {
    report_fatal_error("Failed to unpack SIB1");
  }
  unsigned t301_ms = sib1_msg.ue_timers_and_consts.t301.to_number();
  unsigned t311_ms = sib1_msg.ue_timers_and_consts.t311.to_number();

  handover_ue_release_timeout = std::chrono::milliseconds{t301_ms + t304_ms + t311_ms};
}

void handover_reconfiguration_routine::operator()(coro_context<async_task<bool>>& ctx)
{
  CORO_BEGIN(ctx);

  logger.debug("source_ue={} target_ue={}: \"{}\" started...", source_ue.get_ue_index(), target_ue_index, name());

  // Get RRC handover reconfiguration context.
  ho_reconf_ctxt = source_ue.get_rrc_ue()->get_rrc_ue_handover_reconfiguration_context(request);

  generate_ue_context_modification_request();

  // Store handover context in case of a reestablishment. The target routine clears it when the handover ends.
  source_ue.get_ho_context() = cu_cp_ue_handover_context{
      .target_ue_index = target_ue_index, .rrc_reconfig_transaction_id = (uint8_t)ho_reconf_ctxt.transaction_id};

  // Notify CU-CP to prepare for RRC Reconfig Complete on target DU.
  cu_cp_handler.handle_handover_reconfiguration_sent({target_ue_index,
                                                      source_ue.get_ue_index(),
                                                      (uint8_t)ho_reconf_ctxt.transaction_id,
                                                      target_ue_release_timeout,
                                                      target_bearer_context_modification_request});

  // Call F1AP procedure to send RRC reconfiguration to source UE via UE context modification request.
  CORO_AWAIT_VALUE(ue_context_mod_response,
                   source_f1ap_ue_ctxt_mng.handle_ue_context_modification_request(ue_context_mod_request));

  // The source DU reports a failure only when it performed none of the requested modifications (TS 38.473 section
  // 8.3.4.3), so it still serves the UE. Without an answer, the UE may have got the handover command.
  if (ue_context_mod_response.success or not ue_context_mod_response.cause.has_value()) {
    initialize_handover_ue_release_timer(source_ue.get_ue_index());
  }

  if (!ue_context_mod_response.success) {
    source_ue.get_ho_context().reset();
    logger.debug(
        "source_ue={} target_ue={}: UE context modification failed", source_ue.get_ue_index(), target_ue_index);
    logger.debug("source_ue={} target_ue={}: \"{}\" failed", source_ue.get_ue_index(), target_ue_index, name());
    CORO_EARLY_RETURN(false);
  }

  // Store updated cell group config.
  source_ue.get_rrc_ue()->update_cell_group_config(ue_context_mod_response.du_to_cu_rrc_info.cell_group_cfg.copy());

  logger.debug(
      "source_ue={} target_ue={}: \"{}\" finished successfully", source_ue.get_ue_index(), target_ue_index, name());

  CORO_RETURN(true);
}

void handover_reconfiguration_routine::generate_ue_context_modification_request()
{
  ue_context_mod_request.ue_index      = source_ue.get_ue_index();
  ue_context_mod_request.rrc_container = ho_reconf_ctxt.rrc_ue_handover_reconfiguration_pdu.copy();

  // Stop data transmission for the UE on the source DU (see TS 38.473 section 8.3.4.2).
  ue_context_mod_request.tx_action_ind = f1ap_tx_action_ind::stop;
}

void handover_reconfiguration_routine::initialize_handover_ue_release_timer(cu_cp_ue_index_t ue_index)
{
  cu_cp_handler.initialize_handover_ue_release_timer(
      ue_index,
      handover_ue_release_timeout +
          std::chrono::milliseconds{1000} /*We add 1s of extra time for the UE to reestablish*/,
      cu_cp_ue_context_release_request{ue_index,
                                       source_ue.get_up_resource_manager().get_pdu_sessions(),
                                       ngap_cause_radio_network_t::ho_fail_in_target_5_gc_ngran_node_or_target_sys});
}

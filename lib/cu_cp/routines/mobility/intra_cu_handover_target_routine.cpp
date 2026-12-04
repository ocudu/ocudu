// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "intra_cu_handover_target_routine.h"
#include "../../cu_up_processor/cu_up_processor_repository.h"
#include "ocudu/adt/format.h"
#include "ocudu/ran/cu_cp_types.h"

using namespace ocudu;
using namespace ocudu::ocucp;
using namespace asn1::rrc_nr;

intra_cu_handover_target_routine::intra_cu_handover_target_routine(
    const cu_cp_intra_cu_handover_target_request& request_,
    cu_up_processor_repository&                   cu_up_db_,
    f1ap_ue_context_manager&                      target_du_f1ap_ue_ctxt_mng_,
    cu_cp_ue_context_release_handler&             ue_context_release_handler_,
    cu_cp_ue_removal_handler&                     ue_removal_handler_,
    cu_cp_ue_context_manipulation_handler&        cu_cp_handler_,
    cu_cp_location_manager_handler&               loc_mng_handler_,
    ue_manager&                                   ue_mng_,
    mobility_manager&                             mobility_mng_,
    ocudulog::basic_logger&                       logger_) :
  request(request_),
  cu_up_db(cu_up_db_),
  target_du_f1ap_ue_ctxt_mng(target_du_f1ap_ue_ctxt_mng_),
  ue_context_release_handler(ue_context_release_handler_),
  ue_removal_handler(ue_removal_handler_),
  cu_cp_handler(cu_cp_handler_),
  loc_mng_handler(loc_mng_handler_),
  ue_mng(ue_mng_),
  mobility_mng(mobility_mng_),
  logger(logger_)
{
  bearer_context_modification_request = request.bearer_context_modification_request;
}

void intra_cu_handover_target_routine::operator()(coro_context<async_task<void>>& ctx)
{
  CORO_BEGIN(ctx);

  if (ue_mng.find_du_ue(request.target_ue_index) == nullptr) {
    logger.warning("Target UE={} got removed", request.target_ue_index);
    clear_source_handover_context();
    CORO_EARLY_RETURN();
  }
  target_ue = ue_mng.find_du_ue(request.target_ue_index);

  logger.info("ue={}: \"{}\" started...", request.target_ue_index, name());

  // Notify RRC UE to await ReconfigurationComplete. A failure releases the target UE below.
  CORO_AWAIT_VALUE(reconf_result,
                   target_ue->get_rrc_ue()->handle_handover_reconfiguration_complete_expected(
                       request.transaction_id, request.timeout, /*release_on_failure=*/false));

  // The handover execution ended, so a reestablishment of the source UE has no target transaction to cancel.
  clear_source_handover_context();

  if (!reconf_result) {
    if (reconf_result.error() == protocol_transaction_failure::timeout) {
      logger.warning("ue={}: \"{}\" failed. Cause: RRC Reconfiguration Complete not received within {}ms",
                     request.target_ue_index,
                     name(),
                     request.timeout.count());
    } else {
      logger.info("ue={}: \"{}\" cancelled", request.target_ue_index, name());
    }

    // The UE did not reach the target cell, so release the target without an RRC Release.
    ue_context_release_command.ue_index = request.target_ue_index;
    ue_context_release_command.cause    = ngap_cause_radio_network_t::ho_fail_in_target_5_gc_ngran_node_or_target_sys;
    ue_context_release_command.requires_rrc_message = false;
    CORO_AWAIT(ue_context_release_handler.handle_ue_context_release_command(ue_context_release_command));
    CORO_EARLY_RETURN();
  }
  // Notify mobility manager about successful handover execution.
  mobility_mng.get_metrics_handler().aggregate_successful_handover_execution();
  mobility_mng.get_metrics_handler().aggregate_intra_gnb_handover_execution_time(
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start_time));

  {
    // Transfer old UE context (NGAP, E1AP, location manager) to new UE context and remove old UE context.
    CORO_AWAIT_VALUE(ue_context_moved,
                     cu_cp_handler.handle_handover_ue_context_push(request.source_ue_index, request.target_ue_index));
    if (not ue_context_moved) {
      logger.warning("ue={}: \"{}\" failed to transfer the UE context of source ue={}",
                     request.target_ue_index,
                     name(),
                     request.source_ue_index);
      ue_context_release_command.ue_index = request.target_ue_index;
      ue_context_release_command.cause    = ngap_cause_radio_network_t::unspecified;
      CORO_AWAIT(ue_context_release_handler.handle_ue_context_release_command(ue_context_release_command));
      CORO_EARLY_RETURN();
    }
  }

  // Inform CU-UP about new DL tunnels. The context push gave the target UE a CU-UP only if it transferred an E1AP UE
  // context, which a UE without PDU sessions doesn't have.
  if (target_ue->get_cu_up_index() != cu_cp_cu_up_index_t::invalid) {
    // Get security context of target UE.
    if (!target_ue->get_security_manager().is_security_context_initialized()) {
      logger.warning(
          "ue={}: \"{}\" failed. Cause: Security context not initialized", target_ue->get_ue_index(), name());
      CORO_EARLY_RETURN();
    }

    if (!add_security_context_to_bearer_context_modification(target_ue->get_security_manager().get_up_as_config())) {
      logger.warning("ue={}: \"{}\" failed to create UE context at target DU", request.target_ue_index, name());
      CORO_AWAIT(ue_removal_handler.handle_ue_removal_request(request.target_ue_index));
      // Note: From this point the UE is removed and only the stored context can be accessed.
      CORO_EARLY_RETURN();
    }

    // Prepare Bearer Context Modification Request and call E1AP notifier.
    bearer_context_modification_request.ue_index = request.target_ue_index;

    // Call E1AP procedure and wait for BearerContextModificationResponse. Without CU-UP, e.g. after the CU-UP was
    // removed, the modification fails.
    if (cu_up_db.find_cu_up_processor(target_ue->get_cu_up_index()) != nullptr) {
      CORO_AWAIT_VALUE(bearer_context_modification_response,
                       cu_up_db.find_cu_up_processor(target_ue->get_cu_up_index())
                           ->get_e1ap_bearer_context_manager()
                           .handle_bearer_context_modification_request(bearer_context_modification_request));
    } else {
      logger.warning("ue={}: Could not find the CU-UP of the UE", request.target_ue_index);
    }

    // Handle Bearer Context Modification Response.
    if (!bearer_context_modification_response.success) {
      logger.warning("ue={}: \"{}\" failed to modify bearer context at target CU-UP", request.target_ue_index, name());
      {
        // Remove target UE context if Bearer Context Modification failed.
        {
          ue_context_release_command.ue_index = request.target_ue_index;
          ue_context_release_command.cause    = ngap_cause_radio_network_t::unspecified;
          CORO_AWAIT(ue_context_release_handler.handle_ue_context_release_command(ue_context_release_command));
        }

        logger.debug("ue={}: \"{}\" removed target UE context", request.target_ue_index, name());
      }

      CORO_EARLY_RETURN();
    }
  }

  {
    // Notify DU that the handover was successful and traffic can be activated. The response doesn't contain any values,
    // so it can be ignored.
    target_ue_context_modification_request.ue_index               = target_ue->get_ue_index();
    target_ue_context_modification_request.rrc_recfg_complete_ind = f1ap_rrc_recfg_complete_ind::true_value;
    CORO_AWAIT(
        target_du_f1ap_ue_ctxt_mng.handle_ue_context_modification_request(target_ue_context_modification_request));
  }

  // Send a location report if needed.
  loc_mng_handler.handle_location_update(request.target_ue_index);

  schedule_source_release_on_source_task_sched(request.source_ue_index);

  logger.info("ue={}: \"{}\" finished successfully", request.target_ue_index, name());

  CORO_RETURN();
}

void intra_cu_handover_target_routine::clear_source_handover_context()
{
  cu_cp_ue* src_ue = ue_mng.find_du_ue(request.source_ue_index);
  if (src_ue != nullptr and src_ue->get_ho_context().has_value() and
      src_ue->get_ho_context()->target_ue_index == request.target_ue_index) {
    src_ue->get_ho_context().reset();
  }
}

bool intra_cu_handover_target_routine::add_security_context_to_bearer_context_modification(
    const ocudu::security::sec_as_config& security_cfg)
{
  // Fill security info.
  bearer_context_modification_request.security_info.emplace();
  bearer_context_modification_request.security_info->security_algorithm.ciphering_algo = security_cfg.cipher_algo;
  bearer_context_modification_request.security_info->security_algorithm.integrity_protection_algorithm =
      security_cfg.integ_algo;
  auto k_enc_buffer = byte_buffer::create(security_cfg.k_enc);
  if (not k_enc_buffer.has_value()) {
    logger.warning("Unable to allocate byte_buffer");
    return false;
  }
  bearer_context_modification_request.security_info->up_security_key.encryption_key = std::move(k_enc_buffer.value());
  if (security_cfg.k_int.has_value()) {
    auto k_int_buffer = byte_buffer::create(security_cfg.k_int.value());
    if (not k_int_buffer.has_value()) {
      logger.warning("Unable to allocate byte_buffer");
      return false;
    }
    bearer_context_modification_request.security_info->up_security_key.integrity_protection_key =
        std::move(k_int_buffer.value());
  }

  return true;
}

void intra_cu_handover_target_routine::schedule_source_release_on_source_task_sched(cu_cp_ue_index_t source_ue_index)
{
  auto* src_ue = ue_mng.find_du_ue(source_ue_index);
  if (src_ue == nullptr) {
    logger.warning("target_ue={}: source_ue={} already removed", request.target_ue_index, source_ue_index);
    return;
  }
  // Note: Cannot capture [this] as routine may be destroyed before the lambda runs on the source UE's scheduler.
  cu_cp_ue_context_release_command cmd = {};
  cmd.ue_index                         = source_ue_index;
  cmd.cause                            = ngap_cause_radio_network_t::unspecified;
  cmd.requires_rrc_message             = false;
  src_ue->get_task_sched().schedule_async_task(
      launch_async([&handler = ue_context_release_handler, cmd](coro_context<async_task<void>>& ctx) {
        CORO_BEGIN(ctx);
        CORO_AWAIT(handler.handle_ue_context_release_command(cmd));
        CORO_RETURN();
      }));
  logger.debug("target_ue={}: scheduled source_ue={} context release", request.target_ue_index, source_ue_index);
}

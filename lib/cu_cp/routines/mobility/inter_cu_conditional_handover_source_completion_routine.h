// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "../../cu_up_processor/cu_up_processor_repository.h"
#include "../../ue_manager/ue_manager_impl.h"
#include "../../xnap_repository.h"
#include "ocudu/cu_cp/cu_cp_types.h"
#include "ocudu/f1ap/cu_cp/f1ap_cu.h"
#include "ocudu/ocudulog/logger.h"
#include "ocudu/support/async/async_task.h"
#include "ocudu/xnap/xnap.h"
#include "ocudu/xnap/xnap_types.h"

namespace ocudu::ocucp {

/// \brief Source-side completion routine for inter-CU CHO via Xn (TS 38.423 section 8.2.4).
///
/// Triggered when HandoverSuccess is received from the winning target CU-CP.
/// Per spec, the SN Status Transfer MUST be sent AFTER HandoverSuccess, not before.
///
/// Flow:
/// 1. Cancel non-winning candidates (intra-CU via RRC transaction cancel, inter-CU via Xn).
/// 2. Stop the data transmission for the UE at the source DU.
/// 3. Query CU-UP for PDCP SN status.
/// 4. Send SN Status Transfer to the winning target CU-CP via Xn.
/// 5. Release source UE context.
class inter_cu_conditional_handover_source_completion_routine
{
public:
  inter_cu_conditional_handover_source_completion_routine(cu_cp_ue_index_t            source_ue_index_,
                                                          const nr_cell_global_id_t&  winner_cgi_,
                                                          ue_manager&                 ue_mng_,
                                                          cu_up_processor_repository& cu_up_db_,
                                                          f1ap_ue_context_manager&    source_f1ap_ue_ctxt_mng_,
                                                          xnap_interface*             winner_xnap_,
                                                          xnap_repository*            xnap_db_,
                                                          cu_cp_ue_context_manipulation_handler& cu_cp_handler_,
                                                          ocudulog::basic_logger&                logger_);

  void operator()(coro_context<async_task<void>>& ctx);

  static const char* name() { return "Inter-CU CHO Source Completion Routine"; }

private:
  bool fill_status_transfer();
  void initialize_source_release_timer();

  const cu_cp_ue_index_t                 source_ue_index;
  const nr_cell_global_id_t              winner_cgi;
  ue_manager&                            ue_mng;
  cu_up_processor_repository&            cu_up_db;
  f1ap_ue_context_manager&               source_f1ap_ue_ctxt_mng;
  xnap_interface*                        winner_xnap = nullptr;
  xnap_repository*                       xnap_db     = nullptr;
  cu_cp_ue_context_manipulation_handler& cu_cp_handler;
  ocudulog::basic_logger&                logger;

  /// Forwarding tunnels of the winning target, per PDU session.
  std::map<pdu_session_id_t, cu_cp_data_forwarding_info_from_target_ng_ran_node> winner_forwarding_info;

  f1ap_ue_context_modification_request      ue_context_mod_req  = {};
  f1ap_ue_context_modification_response     ue_context_mod_resp = {};
  e1ap_bearer_context_modification_request  bearer_mod_req      = {};
  e1ap_bearer_context_modification_response bearer_mod_resp     = {};
  cu_cp_status_transfer                     status_transfer     = {};
};

} // namespace ocudu::ocucp

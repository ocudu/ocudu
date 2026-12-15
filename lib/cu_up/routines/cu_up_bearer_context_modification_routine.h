// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "../ue_context.h"

namespace ocudu::ocuup {

class cu_up_bearer_context_modification_routine
{
public:
  cu_up_bearer_context_modification_routine(ue_context& ue_ctxt, const e1ap_bearer_context_modification_request& msg);

  void operator()(coro_context<async_task<e1ap_bearer_context_modification_response>>& ctx);

  static const char* name() { return "CU-UP bearer context modification routine"; }

private:
  bool requests_pdcp_count_reset() const;
  void make_drb_id_to_rem_map(
      const slotted_id_vector<pdu_session_id_t, e1ap_pdu_session_res_to_modify_item>& pdu_sessions_to_mod);

  ue_context&                                     ue_ctxt;
  const e1ap_bearer_context_modification_request& msg;
  ocudulog::basic_logger&                         logger;

  /// Helper variables.
  e1ap_bearer_context_modification_response         response      = {};
  security::sec_as_config                           security_info = {};
  std::map<pdu_session_id_t, std::vector<drb_id_t>> drbs_to_rem;
};

} // namespace ocudu::ocuup

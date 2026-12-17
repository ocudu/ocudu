// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "../ue_context/f1ap_du_ue.h"
#include "ocudu/asn1/f1ap/f1ap.h"
#include "ocudu/asn1/f1ap/f1ap_pdu_contents_ue.h"
#include "ocudu/f1ap/du/f1ap_du.h"

namespace ocudu {
namespace odu {

struct f1ap_du_context;

class f1ap_du_ue_context_modification_procedure
{
public:
  f1ap_du_ue_context_modification_procedure(const asn1::f1ap::ue_context_mod_request_s& msg,
                                            f1ap_du_ue&                                 ue_,
                                            const f1ap_du_context&                      ctxt_,
                                            f1ap_ue_context_manager&                    f1ap_ue_ctxt_mng_);

  /// Applies a UE context modification or reports a failure when the request is invalid.
  void operator()(coro_context<async_task<void>>& ctx);

private:
  const char* name() const { return "UE Context Modification"; }

  /// Builds the DU request and returns false if the SpCell identity is invalid.
  bool create_du_request(const asn1::f1ap::ue_context_mod_request_s& msg);
  void send_ue_context_modification_response();
  /// Sends a modification failure with the supplied radio-network cause.
  void send_ue_context_modification_failure(
      asn1::f1ap::cause_radio_network_opts::options cause = asn1::f1ap::cause_radio_network_opts::unspecified);

  async_task<bool> handle_rrc_container();
  /// Marks the pending UE configuration as applied.
  void             handle_rrc_recfg_complete_ind();
  async_task<void> handle_tx_action_indicator();

  const asn1::f1ap::ue_context_mod_request_s req;
  f1ap_du_ue&                                ue;
  const f1ap_du_context&                     du_ctxt;
  f1ap_ue_context_manager&                   f1ap_ue_ctxt_mng;
  f1ap_ue_context_update_request             du_request;
  /// SRB IDs of the request that the DU cannot set up.
  std::vector<uint8_t> failed_srbs;
  /// DRBs of the request that the DU cannot set up or modify.
  std::vector<f1ap_drb_failed_to_setupmod> failed_drb_setups;
  std::vector<f1ap_drb_failed_to_setupmod> failed_drb_mods;

  f1ap_ue_context_update_response du_response;

  ocudulog::basic_logger& logger;
};

} // namespace odu
} // namespace ocudu

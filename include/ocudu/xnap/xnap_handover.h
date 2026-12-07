// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/aggregate_maximum_bit_rate.h"
#include "ocudu/ran/cause/xnap_cause.h"
#include "ocudu/ran/cu_cp_location_reporting_types.h"
#include "ocudu/ran/cu_cp_pdu_session.h"
#include "ocudu/ran/cu_cp_types.h"
#include "ocudu/ran/cu_types.h"
#include "ocudu/ran/guami.h"
#include "ocudu/ran/inter_cu_handover_messages.h"
#include "ocudu/ran/nr_cgi.h"
#include "ocudu/security/security.h"
#include "ocudu/support/io/transport_layer_address.h"
#include "ocudu/xnap/xnap_types.h"
#include <chrono>

namespace ocudu::ocucp {

/// Related to common type XNAP handover request, defined in TS 38.423 section 9.1.1.1.
struct xnap_ue_context_info_ho_request {
  unsigned amf_ue_id;
  /// Address of the SCTP association the source uses towards the AMF serving the UE.
  transport_layer_address                                               amf_addr;
  security::security_context                                            security_context;
  aggregate_maximum_bit_rate_t                                          ue_ambr;
  slotted_id_vector<pdu_session_id_t, cu_cp_pdu_session_res_setup_item> pdu_session_res_to_be_setup_list;
  byte_buffer                                                           rrc_handover_preparation_information;
  std::optional<location_report_request>                                location_report_info;
};

/// Common type XNAP handover request, defined in TS 38.423 section 9.1.1.1.
struct xnap_handover_request {
  cu_cp_ue_index_t                ue_index;
  xnap_cause_t                    cause;
  nr_cell_global_id_t             nr_cgi;
  guami_t                         guami;
  xnap_ue_context_info_ho_request ue_context_info_ho_request;
  /// When true, signals a Conditional HO preparation (cho_info_req IE is included in HandoverRequest).
  /// The target allocates resources but defers execution until the UE arrives.
  bool is_conditional_handover = false;
  /// Timeout for the CHO preparation at the target (used to populate cho_time_based_info). Only
  /// relevant when is_conditional_handover is true.
  std::chrono::milliseconds cho_timeout = std::chrono::milliseconds{0};
  // TODO: add optional fields.
};

struct xnap_handover_preparation_response {
  bool success = false;
  /// CHO-specific fields; populated only when is_conditional_handover is true.
  unsigned rrc_transaction_id = 0;
  /// RRC Reconfig message extracted from HO Request Ack.
  byte_buffer packed_rrc_recfg;
  /// Target XNAP UE ID.
  peer_xnap_ue_id_t peer_xnap_ue_id = peer_xnap_ue_id_t::invalid;
  /// Forwarding tunnels the target allocated, per PDU session (TS 38.423 section 9.2.1.16).
  std::map<pdu_session_id_t, cu_cp_data_forwarding_info_from_target_ng_ran_node> data_forwarding_info_from_target;
};

struct xnap_handover_target_execution_context {
  xnc_peer_index_t xnc_index;
  cu_cp_ue_index_t ue_index;
  unsigned         amf_ue_id;
  /// GUAMI of the AMF that serves the UE, as the source NG-RAN node reported it.
  guami_t                                             guami;
  std::vector<cu_cp_xn_pdu_session_res_admitted_item> pdu_session_res_admitted_list;
  std::vector<cu_cp_pdu_session_with_cause_item>      pdu_session_failed_to_setup_list;
  /// When true, the UE arrived via Conditional HO (source sent no explicit HO Command);
  /// the target execution follows the CHO sequence (TS 38.423 Section 8.2.4).
  bool is_conditional_handover = false;
  /// How long the target should retain the prepared UE context waiting for the UE to arrive.
  /// Populated from CHOTimeBasedInformation::cHO-HOWindowDuration in the XNAP HandoverRequest.
  /// Zero means not signalled by the source (fall back to T304-based timeout).
  std::chrono::milliseconds cho_timeout = std::chrono::milliseconds{0};
};

} // namespace ocudu::ocucp

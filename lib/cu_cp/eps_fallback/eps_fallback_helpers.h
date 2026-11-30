// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "../up_resource_manager/up_resource_manager_impl.h"
#include "ocudu/cu_cp/cu_cp_configuration.h"
#include "ocudu/ngap/ngap_pdu_session.h"
#include "ocudu/ran/cu_cp_ue_context_release.h"
#include "ocudu/rrc/rrc_ue.h"
#include <vector>

namespace ocudu::ocucp {

/// IMS voice QoS flows that the CU-CP rejects for the EPS fallback (TS 38.413 sections 8.2.1.2 and 8.2.3.2).
struct eps_fallback_rejections {
  /// PDU sessions whose request contains only IMS voice QoS flows.
  std::vector<pdu_session_id_t> pdu_sessions;
  /// IMS voice QoS flows of the other PDU sessions.
  std::vector<std::pair<pdu_session_id_t, qos_flow_id_t>> qos_flows;
};

/// \brief Selects the E-UTRA carrier for the EPS fallback of a UE (TS 23.502 section 4.13.6.1).
/// \param[in] cfg EPS fallback configuration.
/// \param[in] serving_nci NR Cell Identity of the serving cell of the UE.
/// \param[in] redirection_voice_fallback Last Redirection for Voice EPS Fallback from the AMF.
/// \param[in] ue_caps Capabilities of the UE.
/// \return The redirection to the first E-UTRA neighbor cell of the serving cell in a band that the UE supports, or
/// std::nullopt if the CU-CP does not perform the EPS fallback.
std::optional<cu_cp_release_redirect_info>
select_eps_fallback_redirection(const eps_fallback_configuration&               cfg,
                                nr_cell_identity                                serving_nci,
                                std::optional<cu_cp_redirection_voice_fallback> redirection_voice_fallback,
                                const rrc_ue_capability_handler&                ue_caps);

/// Returns true if the setup request contains an IMS voice QoS flow (5QI 1) in a PDU session that the UE does not have.
bool has_new_ims_voice_qos_flow(const ngap_pdu_session_resource_setup_request& request,
                                const up_resource_manager&                     up_resource_mng);

/// Returns true if the modify request adds an IMS voice QoS flow (5QI 1) that the UE does not have to a PDU session
/// that the UE has.
bool has_new_ims_voice_qos_flow(const ngap_pdu_session_resource_modify_request& request,
                                const up_resource_manager&                      up_resource_mng);

/// Removes the IMS voice QoS flows of the PDU sessions that the UE does not have from a setup request and returns them.
eps_fallback_rejections remove_new_ims_voice_qos_flows(ngap_pdu_session_resource_setup_request& request,
                                                       const up_resource_manager&               up_resource_mng);

/// Removes the new IMS voice QoS flows of the PDU sessions that the UE has from a modify request and returns them.
eps_fallback_rejections remove_new_ims_voice_qos_flows(ngap_pdu_session_resource_modify_request& request,
                                                       const up_resource_manager&                up_resource_mng);

/// \brief Adds the rejected IMS voice QoS flows to a setup response with the cause "IMS voice EPS fallback or RAT
/// fallback triggered".
/// \return True if at least one rejection is added to the response.
bool add_eps_fallback_rejections(ngap_pdu_session_resource_setup_response& response,
                                 const eps_fallback_rejections&            rejections);

/// \brief Adds the rejected IMS voice QoS flows to a modify response with the cause "IMS voice EPS fallback or RAT
/// fallback triggered".
/// \return True if at least one rejection is added to the response.
bool add_eps_fallback_rejections(ngap_pdu_session_resource_modify_response& response,
                                 const eps_fallback_rejections&             rejections);

} // namespace ocudu::ocucp

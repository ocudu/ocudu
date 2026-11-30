// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "eps_fallback_helpers.h"
#include <algorithm>

using namespace ocudu;
using namespace ocucp;

/// 5QI of the QoS flow for IMS voice (TS 23.501 section 5.7.4, conversational voice).
static constexpr five_qi_t ims_voice_five_qi = uint_to_five_qi(1);

static bool is_ims_voice_qos_flow(const qos_flow_setup_request_item& qos_flow);

std::optional<cu_cp_release_redirect_info> ocudu::ocucp::select_eps_fallback_redirection(
    const eps_fallback_configuration&               cfg,
    nr_cell_identity                                serving_nci,
    std::optional<cu_cp_redirection_voice_fallback> redirection_voice_fallback,
    const rrc_ue_capability_handler&                ue_caps)
{
  // The AMF can mark the EPS fallback for IMS voice as not possible for the UE (TS 23.502 section 4.13.6.1, step 3).
  if (redirection_voice_fallback == cu_cp_redirection_voice_fallback::not_possible) {
    return std::nullopt;
  }

  auto ncells_it = cfg.eutra_ncells.find(serving_nci);
  if (ncells_it == cfg.eutra_ncells.end()) {
    return std::nullopt;
  }
  for (const eutra_neighbor_cell_configuration& eutra_ncell : ncells_it->second) {
    if (ue_caps.is_eutra_band_supported(eutra_ncell.band)) {
      return cu_cp_release_redirect_info{
          cu_cp_release_redirect_eutra_info{eutra_ncell.dl_earfcn, cu_cp_eutra_cn_type::epc}, true};
    }
  }
  return std::nullopt;
}

bool ocudu::ocucp::has_new_ims_voice_qos_flow(const ngap_pdu_session_resource_setup_request& request,
                                              const up_resource_manager&                     up_resource_mng)
{
  return std::any_of(request.pdu_session_res_setup_items.begin(),
                     request.pdu_session_res_setup_items.end(),
                     [&up_resource_mng](const auto& item) {
                       return !up_resource_mng.has_pdu_session(item.pdu_session_id) and
                              std::any_of(item.qos_flow_setup_request_items.begin(),
                                          item.qos_flow_setup_request_items.end(),
                                          is_ims_voice_qos_flow);
                     });
}

bool ocudu::ocucp::has_new_ims_voice_qos_flow(const ngap_pdu_session_resource_modify_request& request,
                                              const up_resource_manager&                      up_resource_mng)
{
  for (const auto& item : request.pdu_session_res_modify_items) {
    if (!up_resource_mng.has_pdu_session(item.pdu_session_id)) {
      continue;
    }
    for (const auto& qos_flow : item.transfer.qos_flow_add_or_modify_request_list) {
      if (is_ims_voice_qos_flow(qos_flow) and
          !up_resource_mng.has_qos_flow(item.pdu_session_id, qos_flow.qos_flow_id)) {
        return true;
      }
    }
  }
  return false;
}

eps_fallback_rejections ocudu::ocucp::remove_new_ims_voice_qos_flows(ngap_pdu_session_resource_setup_request& request,
                                                                     const up_resource_manager& up_resource_mng)
{
  eps_fallback_rejections rejections;
  for (auto& item : request.pdu_session_res_setup_items) {
    // The setup routine rejects a PDU session that the UE already has (TS 38.413 section 8.2.1.4).
    if (up_resource_mng.has_pdu_session(item.pdu_session_id)) {
      continue;
    }
    std::vector<qos_flow_id_t> voice_qfis;
    for (const auto& qos_flow : item.qos_flow_setup_request_items) {
      if (is_ims_voice_qos_flow(qos_flow)) {
        voice_qfis.push_back(qos_flow.qos_flow_id);
      }
    }
    if (voice_qfis.empty()) {
      continue;
    }
    if (voice_qfis.size() == item.qos_flow_setup_request_items.size()) {
      rejections.pdu_sessions.push_back(item.pdu_session_id);
      continue;
    }
    for (qos_flow_id_t qfi : voice_qfis) {
      item.qos_flow_setup_request_items.erase(qfi);
      rejections.qos_flows.emplace_back(item.pdu_session_id, qfi);
    }
  }
  for (pdu_session_id_t psi : rejections.pdu_sessions) {
    request.pdu_session_res_setup_items.erase(psi);
  }
  return rejections;
}

eps_fallback_rejections ocudu::ocucp::remove_new_ims_voice_qos_flows(ngap_pdu_session_resource_modify_request& request,
                                                                     const up_resource_manager& up_resource_mng)
{
  eps_fallback_rejections rejections;
  for (auto& item : request.pdu_session_res_modify_items) {
    if (!up_resource_mng.has_pdu_session(item.pdu_session_id)) {
      continue;
    }
    auto&                      qos_flows = item.transfer.qos_flow_add_or_modify_request_list;
    std::vector<qos_flow_id_t> voice_qfis;
    for (const auto& qos_flow : qos_flows) {
      if (is_ims_voice_qos_flow(qos_flow) and
          !up_resource_mng.has_qos_flow(item.pdu_session_id, qos_flow.qos_flow_id)) {
        voice_qfis.push_back(qos_flow.qos_flow_id);
      }
    }
    if (voice_qfis.empty()) {
      continue;
    }
    if (voice_qfis.size() == qos_flows.size() and item.transfer.qos_flow_to_release_list.empty()) {
      rejections.pdu_sessions.push_back(item.pdu_session_id);
      continue;
    }
    for (qos_flow_id_t qfi : voice_qfis) {
      qos_flows.erase(qfi);
      rejections.qos_flows.emplace_back(item.pdu_session_id, qfi);
    }
  }
  for (pdu_session_id_t psi : rejections.pdu_sessions) {
    request.pdu_session_res_modify_items.erase(psi);
  }
  return rejections;
}

bool ocudu::ocucp::add_eps_fallback_rejections(ngap_pdu_session_resource_setup_response& response,
                                               const eps_fallback_rejections&            rejections)
{
  bool               added = !rejections.pdu_sessions.empty();
  const ngap_cause_t cause = ngap_cause_radio_network_t::ims_voice_eps_fallback_or_rat_fallback_triggered;

  for (pdu_session_id_t psi : rejections.pdu_sessions) {
    ngap_pdu_session_res_setup_failed_item failed_item;
    failed_item.pdu_session_id              = psi;
    failed_item.unsuccessful_transfer.cause = cause;
    response.pdu_session_res_failed_to_setup_items.emplace(psi, failed_item);
  }
  for (const auto& [psi, qfi] : rejections.qos_flows) {
    if (!response.pdu_session_res_setup_response_items.contains(psi)) {
      // The setup of the PDU session failed for another cause.
      continue;
    }
    response.pdu_session_res_setup_response_items[psi]
        .pdu_session_resource_setup_response_transfer.qos_flow_failed_to_setup_list.emplace(
            qfi, ngap_qos_flow_failed_to_setup_item{qfi, cause});
    added = true;
  }
  return added;
}

bool ocudu::ocucp::add_eps_fallback_rejections(ngap_pdu_session_resource_modify_response& response,
                                               const eps_fallback_rejections&             rejections)
{
  bool               added = !rejections.pdu_sessions.empty();
  const ngap_cause_t cause = ngap_cause_radio_network_t::ims_voice_eps_fallback_or_rat_fallback_triggered;

  for (pdu_session_id_t psi : rejections.pdu_sessions) {
    ngap_pdu_session_resource_failed_to_modify_item failed_item;
    failed_item.pdu_session_id              = psi;
    failed_item.unsuccessful_transfer.cause = cause;
    response.pdu_session_res_failed_to_modify_list.emplace(psi, failed_item);
  }
  for (const auto& [psi, qfi] : rejections.qos_flows) {
    if (!response.pdu_session_res_modify_list.contains(psi)) {
      // The modification of the PDU session failed for another cause.
      continue;
    }
    response.pdu_session_res_modify_list[psi].transfer.qos_flow_failed_to_add_or_modify_list.emplace(
        qfi, ngap_qos_flow_failed_to_setup_item{qfi, cause});
    added = true;
  }
  return added;
}

static bool is_ims_voice_qos_flow(const qos_flow_setup_request_item& qos_flow)
{
  return qos_flow.qos_flow_level_qos_params.qos_desc.get_5qi() == ims_voice_five_qi;
}

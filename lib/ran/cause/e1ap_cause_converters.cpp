// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/ran/cause/e1ap_cause_converters.h"
#include "ocudu/support/error_handling.h"

using namespace ocudu;

static constexpr uint8_t e1ap_to_ngap_cause_transport[] = {
    (uint8_t)ngap_cause_transport_t::transport_res_unavailable, // transport_res_unavailable
    (uint8_t)ngap_cause_transport_t::unspecified,               // unspecified
    (uint8_t)ngap_cause_transport_t::unspecified                // unknown_tnl_address_for_iab
};

static constexpr uint8_t e1ap_to_ngap_cause_misc[] = {
    (uint8_t)ngap_cause_misc_t::ctrl_processing_overload,             // ctrl_processing_overload
    (uint8_t)ngap_cause_misc_t::not_enough_user_plane_processing_res, // not_enough_user_plane_processing_res
    (uint8_t)ngap_cause_misc_t::hardware_fail,                        // hardware_fail
    (uint8_t)ngap_cause_misc_t::om_intervention,                      // om_intervention
    (uint8_t)ngap_cause_misc_t::unspecified,                          // unspecified
};

static ngap_cause_radio_network_t to_ngap(e1ap_cause_radio_network_t cause)
{
  using e1ap = e1ap_cause_radio_network_t;
  using ngap = ngap_cause_radio_network_t;

  switch (cause) {
    case e1ap::interaction_with_other_proc:
      return ngap::interaction_with_other_proc;
    case e1ap::not_supported_5qi_value:
      return ngap::not_supported_5qi_value;
    case e1ap::encryption_algorithms_not_supported:
    case e1ap::integrity_protection_algorithms_not_supported:
      return ngap::encryption_and_or_integrity_protection_algorithms_not_supported;
    case e1ap::up_integrity_protection_not_possible:
      return ngap::up_integrity_protection_not_possible;
    case e1ap::up_confidentiality_protection_not_possible:
      return ngap::up_confidentiality_protection_not_possible;
    case e1ap::multiple_pdu_session_id_instances:
      return ngap::multiple_pdu_session_id_instances;
    case e1ap::unknown_pdu_session_id:
      return ngap::unknown_pdu_session_id;
    case e1ap::multiple_qos_flow_id_instances:
      return ngap::multiple_qos_flow_id_instances;
    case e1ap::invalid_qos_combination:
      return ngap::invalid_qos_combination;
    case e1ap::res_not_available_for_the_slice:
      return ngap::res_not_available_for_the_slice;
    default:
      return ngap::unspecified;
  }
}

ngap_cause_t ocudu::e1ap_to_ngap_cause(e1ap_cause_t e1ap_cause)
{
  if (const auto* result = std::get_if<e1ap_cause_radio_network_t>(&e1ap_cause)) {
    return to_ngap(*result);
  }
  if (const auto* result = std::get_if<e1ap_cause_transport_t>(&e1ap_cause)) {
    return ngap_cause_transport_t(e1ap_to_ngap_cause_transport[uint8_t(*result)]);
  }
  if (const auto* result = std::get_if<cause_protocol_t>(&e1ap_cause)) {
    return *result;
  }
  if (const auto* result = std::get_if<cause_misc_t>(&e1ap_cause)) {
    return ngap_cause_misc_t(e1ap_to_ngap_cause_misc[uint8_t(*result)]);
  }

  report_fatal_error("Cannot convert cause to NGAP type: {}", e1ap_cause);
  return {};
}

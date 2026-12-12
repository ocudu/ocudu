// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/ran/cause/ngap_cause_converters.h"
#include "ocudu/support/error_handling.h"

using namespace ocudu;

static constexpr uint8_t ngap_to_f1ap_cause_transport[] = {
    (uint8_t)f1ap_cause_transport_t::transport_res_unavailable, // transport_res_unavailable
    (uint8_t)f1ap_cause_transport_t::unspecified                // unspecified
};

static constexpr uint8_t ngap_to_f1ap_cause_misc[] = {
    (uint8_t)cause_misc_t::unspecified, // ctrl_processing_overload
    (uint8_t)cause_misc_t::unspecified, // not_enough_user_plane_processing_res
    (uint8_t)cause_misc_t::unspecified, // hardware_fail
    (uint8_t)cause_misc_t::unspecified, // om_intervention
    (uint8_t)cause_misc_t::unspecified, // unknown_plmn_or_sn_pn
    (uint8_t)cause_misc_t::unspecified, // unspecified
};

static bool maps_to_normal_release(cause_nas_t cause)
{
  return cause == cause_nas_t::normal_release || cause == cause_nas_t::deregister;
}

f1ap_cause_t ocudu::ngap_to_f1ap_cause(ngap_cause_t ngap_cause)
{
  if (const auto* result = std::get_if<ngap_cause_radio_network_t>(&ngap_cause)) {
    if (*result == ngap_cause_radio_network_t::inconsistent_remote_ue_ngap_id) {
      return f1ap_cause_radio_network_t::amf_initiated_abnormal_release;
    }
    return f1ap_cause_radio_network_t::unspecified;
  }
  if (const auto* result = std::get_if<ngap_cause_transport_t>(&ngap_cause)) {
    return f1ap_cause_transport_t(ngap_to_f1ap_cause_transport[uint8_t(*result)]);
  }
  if (const auto* result = std::get_if<cause_nas_t>(&ngap_cause)) {
    if (maps_to_normal_release(*result)) {
      return f1ap_cause_radio_network_t::normal_release;
    }
    return f1ap_cause_radio_network_t::unspecified;
  }
  if (const auto* result = std::get_if<cause_protocol_t>(&ngap_cause)) {
    return *result;
  }
  if (const auto* result = std::get_if<ngap_cause_misc_t>(&ngap_cause)) {
    return cause_misc_t(ngap_to_f1ap_cause_misc[uint8_t(*result)]);
  }

  report_fatal_error("Cannot convert cause to F1AP type: {}", ngap_cause);
  return {};
}

static constexpr uint8_t ngap_to_e1ap_cause_transport[] = {
    (uint8_t)e1ap_cause_transport_t::transport_res_unavailable, // transport_res_unavailable
    (uint8_t)e1ap_cause_transport_t::unspecified                // unspecified
};

static constexpr uint8_t ngap_to_e1ap_cause_misc[] = {
    (uint8_t)cause_misc_t::unspecified, // ctrl_processing_overload
    (uint8_t)cause_misc_t::unspecified, // not_enough_user_plane_processing_res
    (uint8_t)cause_misc_t::unspecified, // hardware_fail
    (uint8_t)cause_misc_t::unspecified, // om_intervention
    (uint8_t)cause_misc_t::unspecified, // unknown_plmn_or_sn_pn
    (uint8_t)cause_misc_t::unspecified  // unspecified
};

e1ap_cause_t ocudu::ngap_to_e1ap_cause(ngap_cause_t ngap_cause)
{
  if (std::holds_alternative<ngap_cause_radio_network_t>(ngap_cause)) {
    return e1ap_cause_radio_network_t::unspecified;
  }
  if (const auto* result = std::get_if<ngap_cause_transport_t>(&ngap_cause)) {
    return e1ap_cause_transport_t(ngap_to_e1ap_cause_transport[uint8_t(*result)]);
  }
  if (const auto* result = std::get_if<cause_nas_t>(&ngap_cause)) {
    if (maps_to_normal_release(*result)) {
      return e1ap_cause_radio_network_t::normal_release;
    }
    return e1ap_cause_radio_network_t::unspecified;
  }
  if (const auto* result = std::get_if<cause_protocol_t>(&ngap_cause)) {
    return *result;
  }
  if (const auto* result = std::get_if<ngap_cause_misc_t>(&ngap_cause)) {
    return cause_misc_t(ngap_to_e1ap_cause_misc[uint8_t(*result)]);
  }

  report_fatal_error("Cannot convert cause to E1AP type: {}", ngap_cause);
  return {};
}

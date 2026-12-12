// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/ran/cause/f1ap_cause_converters.h"
#include "ocudu/support/error_handling.h"
#include <variant>

using namespace ocudu;

static constexpr uint8_t f1ap_to_ngap_cause_transport[] = {
    (uint8_t)ngap_cause_transport_t::transport_res_unavailable, // transport_res_unavailable
    (uint8_t)ngap_cause_transport_t::unspecified,               // unspecified
    (uint8_t)ngap_cause_transport_t::unspecified,               // unknown_tnl_address_for_iab
    (uint8_t)ngap_cause_transport_t::unspecified,               // unknown_up_tnl_info_for_iab
};

static constexpr uint8_t f1ap_to_ngap_cause_misc[] = {
    (uint8_t)ngap_cause_misc_t::ctrl_processing_overload,             // ctrl_processing_overload
    (uint8_t)ngap_cause_misc_t::not_enough_user_plane_processing_res, // not_enough_user_plane_processing_res
    (uint8_t)ngap_cause_misc_t::hardware_fail,                        // hardware_fail
    (uint8_t)ngap_cause_misc_t::om_intervention,                      // om_intervention
    (uint8_t)ngap_cause_misc_t::unspecified                           // unspecified
};

static ngap_cause_radio_network_t to_ngap(f1ap_cause_radio_network_t cause)
{
  using f1ap = f1ap_cause_radio_network_t;
  using ngap = ngap_cause_radio_network_t;

  switch (cause) {
    case f1ap::rl_fail_rlc:
    case f1ap::rl_fail_others:
      return ngap::radio_conn_with_ue_lost;
    case f1ap::interaction_with_other_proc:
      return ngap::interaction_with_other_proc;
    case f1ap::no_radio_res_available:
      return ngap::no_radio_res_available_in_target_cell;
    case f1ap::cell_not_available:
      return ngap::cell_not_available;
    case f1ap::res_not_available_for_the_slice:
      return ngap::res_not_available_for_the_slice;
    default:
      return ngap::unspecified;
  }
}

ngap_cause_t ocudu::f1ap_to_ngap_cause(f1ap_cause_t f1ap_cause)
{
  ngap_cause_t ngap_cause;

  if (const auto* result = std::get_if<f1ap_cause_radio_network_t>(&f1ap_cause)) {
    return to_ngap(*result);
  }
  if (const auto* result = std::get_if<f1ap_cause_transport_t>(&f1ap_cause)) {
    ngap_cause = ngap_cause_transport_t(f1ap_to_ngap_cause_transport[uint8_t(*result)]);
    return ngap_cause;
  }
  if (const auto* result = std::get_if<cause_protocol_t>(&f1ap_cause)) {
    ngap_cause = *result;
    return ngap_cause;
  }
  if (const auto* result = std::get_if<cause_misc_t>(&f1ap_cause)) {
    ngap_cause = ngap_cause_misc_t(f1ap_to_ngap_cause_misc[uint8_t(*result)]);
    return ngap_cause;
  }

  report_fatal_error("Cannot convert cause to F1AP type: {}", f1ap_cause);
  return ngap_cause;
}

static constexpr uint8_t f1ap_to_nrppa_cause_protocol[] = {
    (uint8_t)nrppa_cause_protocol_t::transfer_syntax_error,                   // transfer_syntax_error
    (uint8_t)nrppa_cause_protocol_t::abstract_syntax_error_reject,            // abstract_syntax_error_reject
    (uint8_t)nrppa_cause_protocol_t::abstract_syntax_error_ignore_and_notify, // abstract_syntax_error_ignore_and_notify
    (uint8_t)nrppa_cause_protocol_t::msg_not_compatible_with_receiver_state,  // msg_not_compatible_with_receiver_state
    (uint8_t)nrppa_cause_protocol_t::semantic_error,                          // semantic_error
    (uint8_t)nrppa_cause_protocol_t::
        abstract_syntax_error_falsely_constructed_msg, // abstract_syntax_error_falsely_constructed_msg
    (uint8_t)nrppa_cause_protocol_t::unspecified,      // unspecified
};

nrppa_cause_t ocudu::f1ap_to_nrppa_cause(f1ap_cause_t f1ap_cause)
{
  nrppa_cause_t nrppa_cause;

  if (std::holds_alternative<f1ap_cause_radio_network_t>(f1ap_cause)) {
    nrppa_cause = nrppa_cause_radio_network_t::unspecified;
    return nrppa_cause;
  }
  if (std::holds_alternative<f1ap_cause_transport_t>(f1ap_cause)) {
    nrppa_cause = nrppa_cause_misc_t::unspecified;
    return nrppa_cause;
  }
  if (const auto* result = std::get_if<cause_protocol_t>(&f1ap_cause)) {
    nrppa_cause = nrppa_cause_protocol_t(f1ap_to_nrppa_cause_protocol[uint8_t(*result)]);
    return nrppa_cause;
  }
  if (std::holds_alternative<cause_misc_t>(f1ap_cause)) {
    nrppa_cause = nrppa_cause_misc_t::unspecified;
    return nrppa_cause;
  }

  report_fatal_error("Cannot convert cause to F1AP type: {}", f1ap_cause);
  return nrppa_cause;
}

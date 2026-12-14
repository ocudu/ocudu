// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "rrc_ue_helpers.h"
#include "ocudu/asn1/rrc_nr/dl_ccch_msg.h"
#include "ocudu/asn1/rrc_nr/dl_dcch_msg.h"
#include "ocudu/asn1/rrc_nr/ul_ccch1_msg.h"
#include "ocudu/asn1/rrc_nr/ul_ccch_msg.h"
#include "ocudu/asn1/rrc_nr/ul_ccch_msg_ies.h"
#include "ocudu/asn1/rrc_nr/ul_dcch_msg.h"
#include "ocudu/asn1/rrc_nr/ul_dcch_msg_ies.h"
#include "ocudu/lpp/reference_location.h"
#include "ocudu/rrc/rrc_ue.h"
#include "ocudu/rrc/ue_cap_utils.h"

using namespace ocudu;
using namespace ocucp;

template <class T>
void ocudu::ocucp::log_rrc_message(rrc_ue_logger&    logger,
                                   const direction_t dir,
                                   byte_buffer_view  pdu,
                                   const T&          msg,
                                   srb_id_t          srb_id,
                                   const char*       msg_type)
{
  if (logger.get_basic_logger().debug.enabled()) {
    asn1::json_writer js;
    asn1::to_json(js, msg);
    logger.log_debug(pdu.begin(),
                     pdu.end(),
                     "{} {} {} {} ({} B)",
                     (dir == Rx) ? "Rx" : "Tx",
                     srb_id,
                     msg_type,
                     get_rrc_message_name(msg),
                     pdu.length());
    logger.log_debug("Containerized {}: {}", get_rrc_message_name(msg), js.to_string());
  } else if (logger.get_basic_logger().info.enabled()) {
    std::vector<uint8_t> bytes{pdu.begin(), pdu.end()};
    logger.log_info(pdu.begin(), pdu.end(), "{} {}", msg_type, get_rrc_message_name(msg));
  }
}

template void ocudu::ocucp::log_rrc_message<asn1::rrc_nr::ul_ccch_msg_s>(rrc_ue_logger&                     logger,
                                                                         const direction_t                  dir,
                                                                         byte_buffer_view                   pdu,
                                                                         const asn1::rrc_nr::ul_ccch_msg_s& msg,
                                                                         srb_id_t                           srb_id,
                                                                         const char*                        msg_type);

template void ocudu::ocucp::log_rrc_message<asn1::rrc_nr::ul_ccch1_msg_s>(rrc_ue_logger&                      logger,
                                                                          const direction_t                   dir,
                                                                          byte_buffer_view                    pdu,
                                                                          const asn1::rrc_nr::ul_ccch1_msg_s& msg,
                                                                          srb_id_t                            srb_id,
                                                                          const char*                         msg_type);

template void ocudu::ocucp::log_rrc_message<asn1::rrc_nr::ul_dcch_msg_s>(rrc_ue_logger&                     logger,
                                                                         const direction_t                  dir,
                                                                         byte_buffer_view                   pdu,
                                                                         const asn1::rrc_nr::ul_dcch_msg_s& msg,
                                                                         srb_id_t                           srb_id,
                                                                         const char*                        msg_type);

template void ocudu::ocucp::log_rrc_message<asn1::rrc_nr::dl_ccch_msg_s>(rrc_ue_logger&                     logger,
                                                                         const direction_t                  dir,
                                                                         byte_buffer_view                   pdu,
                                                                         const asn1::rrc_nr::dl_ccch_msg_s& msg,
                                                                         srb_id_t                           srb_id,
                                                                         const char*                        msg_type);

template void ocudu::ocucp::log_rrc_message<asn1::rrc_nr::dl_dcch_msg_s>(rrc_ue_logger&                     logger,
                                                                         const direction_t                  dir,
                                                                         byte_buffer_view                   pdu,
                                                                         const asn1::rrc_nr::dl_dcch_msg_s& msg,
                                                                         srb_id_t                           srb_id,
                                                                         const char*                        msg_type);

static void decode_redcap_capabilities(rrc_ue_capabilities_t& capabilities, const asn1::rrc_nr::ue_nr_cap_s& ue_cap)
{
  const auto* v1700 = asn1::rrc_nr::get_ue_nr_cap_v1700(ue_cap);
  if (v1700 == nullptr or not v1700->red_cap_params_r17_present or
      not v1700->red_cap_params_r17.support_of_red_cap_r17_present) {
    return;
  }
  auto& redcap                  = capabilities.redcap.emplace();
  redcap.support_of_16_drb      = v1700->red_cap_params_r17.support_of16_drb_red_cap_r17_present;
  redcap.pdcp_long_sn_supported = ue_cap.pdcp_params.long_sn_red_cap_r17_present;
}

static rrc_ue_capabilities_t decode_capabilities(const asn1::rrc_nr::ue_nr_cap_s& ue_capabilities)
{
  rrc_ue_capabilities_t capabilities{};

  // Set RRC Inactive support.
  if (ue_capabilities.non_crit_ext_present and ue_capabilities.non_crit_ext.inactive_state_present) {
    capabilities.rrc_inactive_supported = true;
  }

  // Set the supported E-UTRA bands.
  if (ue_capabilities.non_crit_ext_present and ue_capabilities.non_crit_ext.inter_rat_params_present and
      ue_capabilities.non_crit_ext.inter_rat_params.eutra_present) {
    const auto& eutra_bands = ue_capabilities.non_crit_ext.inter_rat_params.eutra.supported_band_list_eutra;
    capabilities.supported_eutra_bands.assign(eutra_bands.begin(), eutra_bands.end());
  }

  // Set CHO support flags. Per TS 38.306 Section 4.2.7.2 each capability must be set consistently
  // across all bands in the same band group, so a single OR across all bands is sufficient.
  for (const auto& band : ue_capabilities.rf_params.supported_band_list_nr) {
    if (band.cond_ho_r16_present) {
      capabilities.conditional_handover_supported = true;
    }
    // TODO: parse condHandoverFailure-r16 (band.cond_ho_fail_r16_present)
    if (band.cond_ho_two_trigger_events_r16_present) {
      capabilities.conditional_handover_two_trigger_events_supported = true;
    }
    if (band.event_a4_based_cond_ho_r17_present) {
      capabilities.conditional_handover_event_a4_supported = true;
    }
    if (band.location_based_cond_ho_r17_present) {
      capabilities.conditional_handover_location_based_supported = true;
    }
    if (band.time_based_cond_ho_r17_present) {
      capabilities.conditional_handover_time_based_supported = true;
    }
  }
  // TODO: parse condHandoverFDD-TDD-r16 and condHandoverFR1-FR2-r16
  decode_redcap_capabilities(capabilities, ue_capabilities);

  return capabilities;
}

rrc_ue_capabilities_t ocudu::ocucp::get_capabilities(asn1::rrc_nr::ue_nr_cap_s& capabilities, rrc_ue_logger& logger)
{
  if (logger.get_basic_logger().debug.enabled()) {
    asn1::json_writer json_writer;
    asn1::to_json(json_writer, capabilities);
    logger.log_debug("UE Capabilities:\n{}", json_writer.to_string().c_str());
  }
  auto decoded = decode_capabilities(capabilities);
  if (decoded.rrc_inactive_supported) {
    logger.log_debug("RRC Inactive supported by UE");
  }
  if (decoded.conditional_handover_supported) {
    logger.log_debug("CHO (Rel-16) supported by UE");
  }
  if (decoded.conditional_handover_two_trigger_events_supported) {
    logger.log_debug("CHO two-trigger-events (Rel-16) supported by UE");
  }
  if (decoded.conditional_handover_event_a4_supported) {
    logger.log_debug("CHO event-A4-based (Rel-17) supported by UE");
  }
  if (decoded.conditional_handover_location_based_supported) {
    logger.log_debug("CHO location-based (Rel-17) supported by UE");
  }
  if (decoded.conditional_handover_time_based_supported) {
    logger.log_debug("CHO time-based (Rel-17) supported by UE");
  }
  if (not decoded.supported_eutra_bands.empty()) {
    logger.log_debug("E-UTRA bands supported by UE: {}", fmt::join(decoded.supported_eutra_bands, ", "));
  }

  return decoded;
}

std::optional<rrc_ue_capabilities_t> ocudu::ocucp::decode_ue_nr_capabilities(const byte_buffer& container)
{
  asn1::rrc_nr::ue_nr_cap_s decoded;
  asn1::cbit_ref            reader{container};
  if (asn1::unpack(decoded, reader) != asn1::OCUDUASN_SUCCESS) {
    return std::nullopt;
  }
  return decode_capabilities(decoded);
}

std::optional<rrc_ue_capabilities_t>
ocudu::ocucp::get_capabilities(const asn1::rrc_nr::ue_cap_rat_container_list_l& capabilities_list,
                               rrc_ue_logger&                                   logger)
{
  bool invalid_nr_container = false;
  // Parse UE capabilities list.
  for (const auto& asn1_ue_capability_rat_container : capabilities_list) {
    if (asn1_ue_capability_rat_container.rat_type != asn1::rrc_nr::rat_type_opts::options::nr) {
      logger.log_debug("Skipping non-NR RAT type in UE capabilities");
      continue;
    }

    asn1::rrc_nr::ue_nr_cap_s asn1_ue_nr_cap;
    {
      asn1::cbit_ref bref(asn1_ue_capability_rat_container.ue_cap_rat_container);
      if (asn1::unpack(asn1_ue_nr_cap, bref) != asn1::OCUDUASN_SUCCESS) {
        logger.log_error(asn1_ue_capability_rat_container.ue_cap_rat_container.begin(),
                         asn1_ue_capability_rat_container.ue_cap_rat_container.end(),
                         "Failed to unpack UE Capabilitiy RAT container PDU");
        invalid_nr_container = true;
        continue;
      }
    }

    return get_capabilities(asn1_ue_nr_cap, logger);
  }

  if (invalid_nr_container) {
    return std::nullopt;
  }
  return rrc_ue_capabilities_t{};
}

void ocudu::ocucp::store_coarse_ue_location(std::optional<coarse_ue_location>& coarse_location,
                                            const asn1::dyn_octstring&         coarse_location_info,
                                            rrc_ue_context_update_notifier&    cu_cp_notifier,
                                            rrc_ue_logger&                     logger)
{
  // coarseLocationInfo has no presence flag of its own, so an empty octet string means "not available".
  if (coarse_location_info.size() == 0) {
    logger.log_debug("No coarse UE location reported. Cause: the UE does not have one available");
    return;
  }

  std::optional<reference_location> position = lpp::unpack_reference_location(coarse_location_info);
  if (not position.has_value()) {
    logger.log_warning("Failed to decode the reported coarse UE location");
    return;
  }

  // Only a position that moved can derive a new TAC.
  const bool moved = not coarse_location.has_value() or coarse_location->position.latitude != position->latitude or
                     coarse_location->position.longitude != position->longitude;

  coarse_location = coarse_ue_location{position.value(), std::chrono::steady_clock::now()};
  logger.log_debug("Stored coarse UE location lat={:.4f} lon={:.4f}", position->latitude, position->longitude);

  if (moved) {
    // A new position may mean a new derived TAC, so report it now rather than wait for the next message carrying one.
    cu_cp_notifier.on_ue_location_update();
  }
}

bool ocudu::ocucp::has_rlf_info_available(const asn1::rrc_nr::rrc_setup_complete_s& msg)
{
  using namespace asn1::rrc_nr;
  if (msg.crit_exts.type().value != rrc_setup_complete_s::crit_exts_c_::types_opts::rrc_setup_complete) {
    return false;
  }
  const rrc_setup_complete_ies_s& ies = msg.crit_exts.rrc_setup_complete();
  return ies.non_crit_ext_present and ies.non_crit_ext.ue_meass_available_r16_present and
         ies.non_crit_ext.ue_meass_available_r16.rlf_info_available_r16_present;
}

bool ocudu::ocucp::has_rlf_info_available(const asn1::rrc_nr::rrc_reest_complete_s& msg)
{
  using namespace asn1::rrc_nr;
  if (msg.crit_exts.type().value != rrc_reest_complete_s::crit_exts_c_::types_opts::rrc_reest_complete) {
    return false;
  }
  const rrc_reest_complete_ies_s& ies = msg.crit_exts.rrc_reest_complete();
  return ies.non_crit_ext_present and ies.non_crit_ext.ue_meass_available_r16_present and
         ies.non_crit_ext.ue_meass_available_r16.rlf_info_available_r16_present;
}

bool ocudu::ocucp::has_rlf_info_available(const asn1::rrc_nr::rrc_resume_complete_s& msg)
{
  using namespace asn1::rrc_nr;
  if (msg.crit_exts.type().value != rrc_resume_complete_s::crit_exts_c_::types_opts::rrc_resume_complete) {
    return false;
  }
  const rrc_resume_complete_ies_s& ies = msg.crit_exts.rrc_resume_complete();
  return ies.non_crit_ext_present and ies.non_crit_ext.ue_meass_available_r16_present and
         ies.non_crit_ext.ue_meass_available_r16.rlf_info_available_r16_present;
}

bool ocudu::ocucp::has_rlf_info_available(const asn1::rrc_nr::rrc_recfg_complete_s& msg)
{
  using namespace asn1::rrc_nr;
  if (msg.crit_exts.type().value != rrc_recfg_complete_s::crit_exts_c_::types_opts::rrc_recfg_complete) {
    return false;
  }
  const rrc_recfg_complete_ies_s& ies = msg.crit_exts.rrc_recfg_complete();
  if (not ies.non_crit_ext_present or not ies.non_crit_ext.non_crit_ext_present or
      not ies.non_crit_ext.non_crit_ext.non_crit_ext_present) {
    return false;
  }
  const rrc_recfg_complete_v1610_ies_s& v1610 = ies.non_crit_ext.non_crit_ext.non_crit_ext;
  return v1610.ue_meass_available_r16_present and v1610.ue_meass_available_r16.rlf_info_available_r16_present;
}

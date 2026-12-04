// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include <cstdint>

namespace ocudu {

/// State tracking the UE's RRC configuration progress in the scheduler.
enum class ue_config_state : uint8_t {
  /// Awaiting confirmation that the UE applied the RRC Setup/Reestablishment/Resume.
  pending_initial_conf,
  /// Awaiting confirmation that the UE applied an RRC Reconfiguration.
  pending_reconf,
  /// Awaiting confirmation that the UE applied an RRC Reconfiguration following RRC Reestablishment.
  pending_reest_reconf,
  /// The UE configuration has been applied.
  config_applied,
};

/// How a UE is being created, determining whether it starts in fallback mode and, if so, its initial contention
/// resolution state.
enum class ue_creation_mode : uint8_t {
  /// UE does not start in fallback mode; it uses its dedicated configuration directly.
  skip_fallback,
  /// RACH-created UE (native 4-step Msg1/Msg3, or 2-step-fallback): ConRes CE MAC CE is pending.
  msg3_rach,
  /// RACH-created UE via 2-step RACH successRAR, which already resolved contention (TS 38.321, 6.2.3a).
  two_step_success_rar,
  /// F1AP-created UE undergoing a Contention-Free RA.
  cfra,
  /// F1AP-created UE, not via RACH (e.g. reestablishment/handover): already RRC connected, awaiting the C-RNTI CE.
  high_layers,
};

/// State tracking the UE's contention resolution progress in the scheduler.
enum class ue_conres_state : uint8_t {
  /// RACH-created UE: waiting for the ConRes MAC CE to be ACKed by the UE.
  pending_conres_ce,
  /// F1AP-created UE: waiting for the C-RNTI MAC CE to be received to complete contention resolution.
  pending_conres_crnti_ce,
  /// F1AP-created UE undergoing CFRA: waiting for Msg3 to be ACKed before starting normal UL scheduling.
  pending_cfra,
  /// F1AP-created UE handed over without random access (TS 38.321, Section 5.33): waiting for its first PUSCH.
  pending_rach_less,
  /// Contention resolution is complete.
  conres_completed,
};

/// Whether the UE is in fallback mode (true when either state has not reached its terminal value).
inline bool is_in_fallback(ue_config_state cfg_st, ue_conres_state conres_st)
{
  return cfg_st != ue_config_state::config_applied or conres_st != ue_conres_state::conres_completed;
}

inline const char* to_string(ue_config_state state)
{
  switch (state) {
    case ue_config_state::pending_initial_conf:
      return "pending_initial_conf";
    case ue_config_state::pending_reconf:
      return "pending_reconf";
    case ue_config_state::pending_reest_reconf:
      return "pending_reest_reconf";
    case ue_config_state::config_applied:
      return "config_applied";
  }
  return "unknown";
}

inline const char* to_string(ue_conres_state state)
{
  switch (state) {
    case ue_conres_state::pending_conres_ce:
      return "pending_conres_ce";
    case ue_conres_state::pending_conres_crnti_ce:
      return "pending_crnti_ce";
    case ue_conres_state::pending_cfra:
      return "pending_cfra";
    case ue_conres_state::pending_rach_less:
      return "pending_rach_less";
    case ue_conres_state::conres_completed:
      return "conres_completed";
  }
  return "unknown";
}

/// Type of events that trigger UE FSM updates.
enum class ue_fsm_config_event : uint8_t {
  /// Contention Resolution MAC CE has been ACKed by the UE.
  conres_ce_acked,
  /// Timed out waiting for the Contention Resolution MAC CE to be ACKed (timer has expired).
  conres_ce_timeout,
  /// C-RNTI MAC CE has been received from the UE (F1AP-created UE path).
  crnti_ce_received,
  /// ACK received for the RAR UL grant in a CFRA procedure.
  cfra_msg3_acked,
  /// NACK received for the RAR UL grant in a CFRA procedure.
  cfra_msg3_nacked,
  /// DTX, or a NACK without an SINR measurement, for the RAR UL grant in a CFRA procedure.
  cfra_msg3_dtx,
  /// SR received while a CFRA procedure is pending and the RA scheduler no longer uses the RAR UL grant HARQ process.
  cfra_sr_detected,
  /// The UE is being handed over into its PCell without random access.
  rach_less_ho_started,
  /// The first PUSCH of a UE handed over without random access has been decoded.
  rach_less_ho_first_pusch_received,
  /// An RRC Reconfiguration following an RRC Reestablishment has been initiated.
  reest_reconf_initiated,
  /// A UE Context Setup Request from the CU has been received (may trigger a reconfiguration or be a no-op).
  ue_ctx_setup_received,
  /// The UE has confirmed that the pending RRC configuration has been applied.
  config_applied
};

inline const char* to_string(ue_fsm_config_event ev)
{
  switch (ev) {
    case ue_fsm_config_event::conres_ce_acked:
      return "conres_ce_acked";
    case ue_fsm_config_event::conres_ce_timeout:
      return "conres_ce_timeout";
    case ue_fsm_config_event::crnti_ce_received:
      return "crnti_ce_received";
    case ue_fsm_config_event::cfra_msg3_acked:
      return "cfra_msg3_acked";
    case ue_fsm_config_event::cfra_msg3_nacked:
      return "cfra_msg3_nacked";
    case ue_fsm_config_event::cfra_msg3_dtx:
      return "cfra_msg3_dtx";
    case ue_fsm_config_event::cfra_sr_detected:
      return "cfra_sr_detected";
    case ue_fsm_config_event::rach_less_ho_started:
      return "rach_less_ho_started";
    case ue_fsm_config_event::rach_less_ho_first_pusch_received:
      return "rach_less_ho_first_pusch_received";
    case ue_fsm_config_event::reest_reconf_initiated:
      return "reest_reconf_initiated";
    case ue_fsm_config_event::ue_ctx_setup_received:
      return "ue_context_setup_received";
    case ue_fsm_config_event::config_applied:
      return "config_applied";
  }
  return "unknown";
}

} // namespace ocudu

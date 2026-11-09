// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/cause/ngap_cause.h"
#include "ocudu/ran/crit_diagnostics.h"
#include "ocudu/ran/cu_cp_paging.h"
#include "ocudu/ran/cu_cp_types.h"
#include "ocudu/ran/cu_types.h"
#include "ocudu/ran/subcarrier_spacing.h"
#include "fmt/format.h"
#include <chrono>
#include <variant>

namespace ocudu::ocucp {

/// NR carrier target for RRC Release with redirection (TS 38.331 Sec. 5.3.8.3).
struct cu_cp_release_redirect_nr_info {
  uint32_t           arfcn;                               ///< Target NR downlink ARFCN
  subcarrier_spacing ssb_scs = subcarrier_spacing::kHz15; ///< SSB subcarrier spacing
};

/// Core network type of an E-UTRA redirection target (TS 38.331 section 6.2.2, RedirectedCarrierInfo-EUTRA).
enum class cu_cp_eutra_cn_type : uint8_t { epc, five_gc };

/// E-UTRA carrier target for RRC Release with redirection (TS 38.331 section 6.2.2, RedirectedCarrierInfo-EUTRA).
struct cu_cp_release_redirect_eutra_info {
  /// Target E-UTRA downlink EARFCN.
  uint32_t eutra_freq;
  /// Core network type of the target.
  std::optional<cu_cp_eutra_cn_type> cn_type;
};

/// Redirection of an RRC Release (TS 38.331 section 6.2.2, RRCRelease-IEs).
struct cu_cp_release_redirect_info {
  /// Carrier that the UE selects on entry to RRC_IDLE (redirectedCarrierInfo).
  std::variant<cu_cp_release_redirect_nr_info, cu_cp_release_redirect_eutra_info> redirected_carrier_info;
  /// Whether the release is for EPS fallback for IMS voice (voiceFallbackIndication).
  bool voice_fallback_ind = false;
};

/// Command sent from the CU-CP to the lower layers to release the UE context.
struct cu_cp_ue_context_release_command {
  cu_cp_ue_index_t ue_index = cu_cp_ue_index_t::invalid;
  ngap_cause_t     cause;
  // If true, the lower layers will send an RRC message e.g. RRCReject or RRCRelease to the UE as part of the context
  // release procedure.
  bool                                       requires_rrc_message = true;
  std::optional<std::chrono::seconds>        release_wait_time    = std::nullopt;
  std::optional<cu_cp_release_redirect_info> redirect_info        = std::nullopt;
};

/// Request sent from the lower layers to the CU-CP to request the release of an UE context.
struct cu_cp_ue_context_release_request {
  cu_cp_ue_index_t                           ue_index = cu_cp_ue_index_t::invalid;
  std::vector<pdu_session_id_t>              pdu_session_res_list_cxt_rel_req;
  ngap_cause_t                               cause;
  std::optional<cu_cp_release_redirect_info> redirect_info = std::nullopt;
};

struct cu_cp_ue_context_release_complete {
  cu_cp_ue_index_t                           ue_index = cu_cp_ue_index_t::invalid;
  std::optional<cu_cp_user_location_info_nr> user_location_info;
  std::optional<cu_cp_info_on_recommended_cells_and_ran_nodes_for_paging>
                                    info_on_recommended_cells_and_ran_nodes_for_paging;
  std::vector<pdu_session_id_t>     pdu_session_res_list_cxt_rel_cpl;
  std::optional<crit_diagnostics_t> crit_diagnostics;
};

} // namespace ocudu::ocucp

namespace fmt {

/// Formatter for the redirection of an RRC Release.
template <>
struct formatter<ocudu::ocucp::cu_cp_release_redirect_info> {
  template <typename ParseContext>
  auto parse(ParseContext& ctx)
  {
    return ctx.begin();
  }

  template <typename FormatContext>
  auto format(const ocudu::ocucp::cu_cp_release_redirect_info& info, FormatContext& ctx) const
  {
    if (const auto* nr_info =
            std::get_if<ocudu::ocucp::cu_cp_release_redirect_nr_info>(&info.redirected_carrier_info)) {
      format_to(ctx.out(), "NR arfcn={} scs={}kHz", nr_info->arfcn, ocudu::scs_to_khz(nr_info->ssb_scs));
    } else {
      format_to(ctx.out(),
                "E-UTRA earfcn={}",
                std::get<ocudu::ocucp::cu_cp_release_redirect_eutra_info>(info.redirected_carrier_info).eutra_freq);
    }
    if (info.voice_fallback_ind) {
      format_to(ctx.out(), " voice_fallback_ind=true");
    }
    return ctx.out();
  }
};

} // namespace fmt

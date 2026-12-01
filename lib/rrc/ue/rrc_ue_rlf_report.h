// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/asn1/rrc_nr/ul_dcch_msg_ies.h"
#include "ocudu/ran/nr_cgi.h"
#include "ocudu/ran/pci.h"
#include "fmt/format.h"
#include <chrono>
#include <optional>
#include <variant>
#include <vector>

namespace ocudu::ocucp {

/// Cell named in an RLF report by its PCI and NR-ARFCN.
struct rlf_report_pci_arfcn {
  pci_t    pci;
  uint32_t arfcn;

  bool operator==(const rlf_report_pci_arfcn& rhs) const { return pci == rhs.pci and arfcn == rhs.arfcn; }
};

/// Cell named in an RLF report, by CGI or by PCI and NR-ARFCN.
using rlf_report_cell = std::variant<nr_cell_global_id_t, rlf_report_pci_arfcn>;

/// Largest timeUntilReconnection, which means that time or longer, TS 38.331 sec. 6.2.2.
constexpr std::chrono::seconds rlf_report_max_time_until_reconn{172800};

/// Largest timeSinceCHO-Reconfig, which means that time or longer, TS 38.331 sec. 6.2.2.
constexpr std::chrono::milliseconds rlf_report_max_time_since_cho_recfg{102300};

/// Type of connection failure an RLF report describes.
enum class rlf_report_failure_type { rlf, hof };

/// Trigger of the radio link failure, TS 38.331 sec. 5.3.10.5.
enum class rlf_report_cause {
  t310_expiry,
  random_access_problem,
  rlc_max_num_retx,
  beam_failure_recovery_failure,
  lbt_failure,
  bh_rlf_recovery_failure,
  t312_expiry
};

/// Type of the last handover before the failure.
enum class rlf_report_last_ho_type { cho, daps, ltm, cho_with_candidate_scg };

/// Fields of an NR RLF report on the failure, the reconnection and the CHO context, TS 38.331 sec. 5.3.10.5.
struct rlf_report_summary {
  /// Radio link failure or handover failure (connectionFailureType).
  rlf_report_failure_type failure_type = rlf_report_failure_type::rlf;
  /// Trigger of the radio link failure, absent for a value the ASN.1 leaves spare (rlf-Cause).
  std::optional<rlf_report_cause> rlf_cause;
  /// PCell where the RLF occurred, or target PCell of the failed handover (failedPCellId).
  std::optional<rlf_report_cell> failed_pcell;
  /// Cell where the UE attempted RRC re-establishment (reestablishmentCellId).
  std::optional<rlf_report_cell> reest_cell;
  /// Cell where the UE reconnected via RRC setup after a failed re-establishment (reconnectCellId).
  std::optional<rlf_report_cell> reconnect_cell;
  /// Time from the failure until the reconnection (timeUntilReconnection).
  std::optional<std::chrono::seconds> time_until_reconn;
  /// Type of the last handover before the failure (lastHO-Type).
  std::optional<rlf_report_last_ho_type> last_ho_type;
  /// CHO candidate the UE selected for CHO based recovery while T311 ran (choCellId).
  std::optional<rlf_report_cell> cho_cell;
  /// For a handover failure, the time from receiving the latest conditional reconfiguration to executing the
  /// handover. For an RLF, the time from receiving it to the RLF (timeSinceCHO-Reconfig).
  std::optional<std::chrono::milliseconds> time_since_cho_recfg;
  /// Other CHO candidates configured at the time of the failure (choCandidateCellList).
  std::vector<rlf_report_cell> cho_candidates;
};

/// Returns the name of an RLF trigger as reported in an RLF report.
inline const char* to_string(rlf_report_cause cause)
{
  switch (cause) {
    case rlf_report_cause::t310_expiry:
      return "t310_expiry";
    case rlf_report_cause::random_access_problem:
      return "random_access_problem";
    case rlf_report_cause::rlc_max_num_retx:
      return "rlc_max_num_retx";
    case rlf_report_cause::beam_failure_recovery_failure:
      return "beam_failure_recovery_failure";
    case rlf_report_cause::lbt_failure:
      return "lbt_failure";
    case rlf_report_cause::bh_rlf_recovery_failure:
      return "bh_rlf_recovery_failure";
    case rlf_report_cause::t312_expiry:
      return "t312_expiry";
  }
  return "invalid";
}

/// Returns the name of a handover type as reported in an RLF report.
inline const char* to_string(rlf_report_last_ho_type type)
{
  switch (type) {
    case rlf_report_last_ho_type::cho:
      return "cho";
    case rlf_report_last_ho_type::daps:
      return "daps";
    case rlf_report_last_ho_type::ltm:
      return "ltm";
    case rlf_report_last_ho_type::cho_with_candidate_scg:
      return "cho_with_candidate_scg";
  }
  return "invalid";
}

/// \brief Returns the summary of an NR RLF report, or nothing for an E-UTRA one.
/// \param[in] plmn_of_absent_mcc PLMN whose MCC a CGI without an MCC takes. TS 38.331 sec. 6.3.2 points to the
/// preceding PLMN identity, which the report does not hold, so the caller passes the PLMN of the serving cell CGI.
std::optional<rlf_report_summary> summarize_rlf_report(const asn1::rrc_nr::rlf_report_r16_c& report,
                                                       const plmn_identity&                  plmn_of_absent_mcc);

} // namespace ocudu::ocucp

namespace fmt {

template <>
struct formatter<ocudu::ocucp::rlf_report_pci_arfcn> {
  template <typename ParseContext>
  auto parse(ParseContext& ctx)
  {
    return ctx.begin();
  }

  template <typename FormatContext>
  auto format(const ocudu::ocucp::rlf_report_pci_arfcn& cell, FormatContext& ctx) const
  {
    return format_to(ctx.out(), "[pci={} arfcn={}]", cell.pci, cell.arfcn);
  }
};

template <>
struct formatter<ocudu::ocucp::rlf_report_cell> {
  template <typename ParseContext>
  auto parse(ParseContext& ctx)
  {
    return ctx.begin();
  }

  template <typename FormatContext>
  auto format(const ocudu::ocucp::rlf_report_cell& cell, FormatContext& ctx) const
  {
    if (const auto* cgi = std::get_if<ocudu::nr_cell_global_id_t>(&cell)) {
      return format_to(ctx.out(), "{}", *cgi);
    }
    return format_to(ctx.out(), "{}", std::get<ocudu::ocucp::rlf_report_pci_arfcn>(cell));
  }
};

template <>
struct formatter<ocudu::ocucp::rlf_report_summary> {
  template <typename ParseContext>
  auto parse(ParseContext& ctx)
  {
    return ctx.begin();
  }

  template <typename FormatContext>
  auto format(const ocudu::ocucp::rlf_report_summary& s, FormatContext& ctx) const
  {
    auto out = format_to(
        ctx.out(), "failure={}", s.failure_type == ocudu::ocucp::rlf_report_failure_type::rlf ? "rlf" : "hof");
    if (s.rlf_cause.has_value()) {
      out = format_to(out, " rlf_cause={}", ocudu::ocucp::to_string(*s.rlf_cause));
    }
    if (s.failed_pcell.has_value()) {
      out = format_to(out, " failed_pcell={}", *s.failed_pcell);
    }
    if (s.reest_cell.has_value()) {
      out = format_to(out, " reest_cell={}", *s.reest_cell);
    }
    if (s.reconnect_cell.has_value()) {
      out = format_to(out, " reconnect_cell={}", *s.reconnect_cell);
    }
    if (s.time_until_reconn.has_value()) {
      out = format_to(out,
                      " time_until_reconn={}{}s",
                      *s.time_until_reconn >= ocudu::ocucp::rlf_report_max_time_until_reconn ? ">=" : "",
                      s.time_until_reconn->count());
    }
    if (s.last_ho_type.has_value()) {
      out = format_to(out, " last_ho_type={}", ocudu::ocucp::to_string(*s.last_ho_type));
    }
    if (s.cho_cell.has_value()) {
      out = format_to(out, " cho_cell={}", *s.cho_cell);
    }
    if (s.time_since_cho_recfg.has_value()) {
      out = format_to(out,
                      " time_since_cho_recfg={}{}ms",
                      *s.time_since_cho_recfg >= ocudu::ocucp::rlf_report_max_time_since_cho_recfg ? ">=" : "",
                      s.time_since_cho_recfg->count());
    }
    if (not s.cho_candidates.empty()) {
      out = format_to(out, " cho_candidates=[");
      for (const ocudu::ocucp::rlf_report_cell& cell : s.cho_candidates) {
        out = format_to(out, "{}{}", &cell == &s.cho_candidates.front() ? "" : ", ", cell);
      }
      out = format_to(out, "]");
    }
    return out;
  }
};

} // namespace fmt

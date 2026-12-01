// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "rrc_ue_rlf_report.h"
#include "rrc_asn1_converters.h"

using namespace ocudu;
using namespace ocucp;
using namespace asn1::rrc_nr;

using nr_rlf_report_t = rlf_report_r16_c::nr_rlf_report_r16_s_;

static std::optional<rlf_report_cell> make_cell(const cgi_info_logging_r16_s& cgi,
                                                const plmn_identity&          plmn_of_absent_mcc)
{
  expected<plmn_identity>    plmn = asn1_to_plmn_identity(cgi.plmn_id_r16, plmn_of_absent_mcc);
  expected<nr_cell_identity> nci  = nr_cell_identity::create(cgi.cell_id_r16.to_number());
  if (not plmn.has_value() or not nci.has_value()) {
    return std::nullopt;
  }
  return nr_cell_global_id_t{plmn.value(), nci.value()};
}

static rlf_report_cell make_cell(const pci_arfcn_nr_r16_s& pci_arfcn)
{
  return rlf_report_pci_arfcn{pci_arfcn.pci_r16, pci_arfcn.carrier_freq_r16};
}

static std::optional<rlf_report_cell> make_cell(const nr_rlf_report_t::failed_pcell_id_r16_c_& failed_pcell,
                                                const plmn_identity&                           plmn_of_absent_mcc)
{
  if (failed_pcell.type().value != nr_rlf_report_t::failed_pcell_id_r16_c_::types_opts::nr_failed_pcell_id_r16) {
    return std::nullopt;
  }
  const auto& nr_pcell = failed_pcell.nr_failed_pcell_id_r16();
  switch (nr_pcell.type().value) {
    case nr_rlf_report_t::failed_pcell_id_r16_c_::nr_failed_pcell_id_r16_c_::types_opts::cell_global_id_r16:
      return make_cell(nr_pcell.cell_global_id_r16(), plmn_of_absent_mcc);
    case nr_rlf_report_t::failed_pcell_id_r16_c_::nr_failed_pcell_id_r16_c_::types_opts::pci_arfcn_r16:
      return make_cell(nr_pcell.pci_arfcn_r16());
    default:
      return std::nullopt;
  }
}

static std::optional<rlf_report_cell> make_cell(const nr_rlf_report_t::cho_cell_id_r17_c_& cho_cell,
                                                const plmn_identity&                       plmn_of_absent_mcc)
{
  switch (cho_cell.type().value) {
    case nr_rlf_report_t::cho_cell_id_r17_c_::types_opts::cell_global_id_r17:
      return make_cell(cho_cell.cell_global_id_r17(), plmn_of_absent_mcc);
    case nr_rlf_report_t::cho_cell_id_r17_c_::types_opts::pci_arfcn_r17:
      return make_cell(cho_cell.pci_arfcn_r17());
    default:
      return std::nullopt;
  }
}

static std::optional<rlf_report_cell> make_cell(const cho_candidate_cell_r17_c& candidate,
                                                const plmn_identity&            plmn_of_absent_mcc)
{
  switch (candidate.type().value) {
    case cho_candidate_cell_r17_c::types_opts::cell_global_id_r17:
      return make_cell(candidate.cell_global_id_r17(), plmn_of_absent_mcc);
    case cho_candidate_cell_r17_c::types_opts::pci_arfcn_r17:
      return make_cell(candidate.pci_arfcn_r17());
    default:
      return std::nullopt;
  }
}

static std::optional<rlf_report_cause> make_rlf_cause(nr_rlf_report_t::rlf_cause_r16_e_ cause)
{
  switch (cause.value) {
    case nr_rlf_report_t::rlf_cause_r16_opts::t310_expiry:
      return rlf_report_cause::t310_expiry;
    case nr_rlf_report_t::rlf_cause_r16_opts::random_access_problem:
      return rlf_report_cause::random_access_problem;
    case nr_rlf_report_t::rlf_cause_r16_opts::rlc_max_num_retx:
      return rlf_report_cause::rlc_max_num_retx;
    case nr_rlf_report_t::rlf_cause_r16_opts::beam_fail_recovery_fail:
      return rlf_report_cause::beam_failure_recovery_failure;
    case nr_rlf_report_t::rlf_cause_r16_opts::lbt_fail_r16:
      return rlf_report_cause::lbt_failure;
    case nr_rlf_report_t::rlf_cause_r16_opts::bh_rlf_recovery_fail:
      return rlf_report_cause::bh_rlf_recovery_failure;
    case nr_rlf_report_t::rlf_cause_r16_opts::t312_expiry_r17:
      return rlf_report_cause::t312_expiry;
    default:
      return std::nullopt;
  }
}

std::optional<rlf_report_summary> ocudu::ocucp::summarize_rlf_report(const rlf_report_r16_c& report,
                                                                     const plmn_identity&    plmn_of_absent_mcc)
{
  if (report.type().value != rlf_report_r16_c::types_opts::nr_rlf_report_r16) {
    return std::nullopt;
  }
  const nr_rlf_report_t& nr = report.nr_rlf_report_r16();

  rlf_report_summary summary;
  summary.failure_type = nr.conn_fail_type_r16.value == nr_rlf_report_t::conn_fail_type_r16_opts::hof
                             ? rlf_report_failure_type::hof
                             : rlf_report_failure_type::rlf;
  // After a handover failure the UE may set any rlf-Cause, unless the source PCell failed during a DAPS handover,
  // TS 38.331 sec. 6.2.2.
  if (summary.failure_type == rlf_report_failure_type::rlf or nr.time_conn_source_daps_fail_r17_present) {
    summary.rlf_cause = make_rlf_cause(nr.rlf_cause_r16);
  }
  summary.failed_pcell = make_cell(nr.failed_pcell_id_r16, plmn_of_absent_mcc);

  if (nr.reest_cell_id_r16_present) {
    summary.reest_cell = make_cell(nr.reest_cell_id_r16, plmn_of_absent_mcc);
  }
  if (nr.reconnect_cell_id_r16_present and
      nr.reconnect_cell_id_r16.type().value ==
          nr_rlf_report_t::reconnect_cell_id_r16_c_::types_opts::nr_reconnect_cell_id_r16) {
    summary.reconnect_cell = make_cell(nr.reconnect_cell_id_r16.nr_reconnect_cell_id_r16(), plmn_of_absent_mcc);
  }
  // TimeUntilReconnection-r16 counts in seconds, TS 38.331 sec. 6.2.2.
  if (nr.time_until_reconn_r16_present) {
    summary.time_until_reconn = std::chrono::seconds{nr.time_until_reconn_r16};
  }

  if (nr.last_ho_type_r17_present) {
    switch (nr.last_ho_type_r17.value) {
      case nr_rlf_report_t::last_ho_type_r17_opts::cho:
        summary.last_ho_type = rlf_report_last_ho_type::cho;
        break;
      case nr_rlf_report_t::last_ho_type_r17_opts::daps:
        summary.last_ho_type = rlf_report_last_ho_type::daps;
        break;
      // The generated ASN.1 predates TS 38.331 v19, which names the spare values ltm-v1900 and
      // choWithCandidateSCG-v1900.
      case nr_rlf_report_t::last_ho_type_r17_opts::spare2:
        summary.last_ho_type = rlf_report_last_ho_type::ltm;
        break;
      case nr_rlf_report_t::last_ho_type_r17_opts::spare1:
        summary.last_ho_type = rlf_report_last_ho_type::cho_with_candidate_scg;
        break;
      default:
        break;
    }
  }

  if (nr.cho_cell_id_r17.is_present()) {
    summary.cho_cell = make_cell(*nr.cho_cell_id_r17, plmn_of_absent_mcc);
  }

  // TimeSinceCHO-Reconfig-r17 counts in steps of 100 ms, TS 38.331 sec. 6.2.2.
  if (nr.time_since_cho_recfg_r17_present) {
    summary.time_since_cho_recfg = std::chrono::milliseconds{nr.time_since_cho_recfg_r17 * 100U};
  }

  if (nr.cho_candidate_cell_list_r17.is_present()) {
    for (const cho_candidate_cell_r17_c& candidate : *nr.cho_candidate_cell_list_r17) {
      if (std::optional<rlf_report_cell> cell = make_cell(candidate, plmn_of_absent_mcc)) {
        summary.cho_candidates.push_back(*cell);
      }
    }
  }

  return summary;
}

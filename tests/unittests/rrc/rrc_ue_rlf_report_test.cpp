// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "lib/rrc/ue/rrc_ue_rlf_report.h"
#include "ocudu/asn1/rrc_nr/ul_dcch_msg.h"
#include <chrono>
#include <gtest/gtest.h>

using namespace ocudu;
using namespace ocucp;
using namespace std::chrono_literals;

namespace {

using nr_rlf_report_t = asn1::rrc_nr::rlf_report_r16_c::nr_rlf_report_r16_s_;

/// Serving PLMN, whose MCC a CGI without an MCC takes.
const plmn_identity serving_plmn = plmn_identity::parse("99970").value();

void set_cgi(asn1::rrc_nr::cgi_info_logging_r16_s& cgi, uint64_t nci)
{
  cgi.plmn_id_r16.mcc_present = true;
  cgi.plmn_id_r16.mcc         = {0, 0, 1};
  cgi.plmn_id_r16.mnc.resize(2);
  cgi.plmn_id_r16.mnc[0] = 0;
  cgi.plmn_id_r16.mnc[1] = 1;
  cgi.cell_id_r16.from_number(nci);
}

rlf_report_cell make_cgi(const char* plmn, uint64_t nci)
{
  return nr_cell_global_id_t{plmn_identity::parse(plmn).value(), nr_cell_identity::create(nci).value()};
}

rlf_report_cell make_pci_arfcn(pci_t pci, uint32_t arfcn)
{
  return rlf_report_pci_arfcn{pci, arfcn};
}

/// NR RLF report of a UE that failed in cell 0x66c0 after a CHO and recovered via candidate 0x19b1.
asn1::rrc_nr::rlf_report_r16_c make_cho_recovery_report()
{
  asn1::rrc_nr::rlf_report_r16_c report;
  auto&                          nr = report.set_nr_rlf_report_r16();
  nr.conn_fail_type_r16             = nr_rlf_report_t::conn_fail_type_r16_opts::rlf;
  nr.rlf_cause_r16                  = nr_rlf_report_t::rlf_cause_r16_opts::t310_expiry;
  set_cgi(nr.failed_pcell_id_r16.set_nr_failed_pcell_id_r16().set_cell_global_id_r16(), 0x66c0);

  nr.last_ho_type_r17_present = true;
  nr.last_ho_type_r17         = nr_rlf_report_t::last_ho_type_r17_opts::cho;
  nr.cho_cell_id_r17.set_present();
  set_cgi(nr.cho_cell_id_r17->set_cell_global_id_r17(), 0x19b1);
  nr.time_since_cho_recfg_r17_present = true;
  nr.time_since_cho_recfg_r17         = 25;

  nr.cho_candidate_cell_list_r17.set_present();
  nr.cho_candidate_cell_list_r17->resize(2);
  set_cgi((*nr.cho_candidate_cell_list_r17)[0].set_cell_global_id_r17(), 0x19b1);
  auto& pci_arfcn            = (*nr.cho_candidate_cell_list_r17)[1].set_pci_arfcn_r17();
  pci_arfcn.pci_r16          = 5;
  pci_arfcn.carrier_freq_r16 = 632628;
  return report;
}

} // namespace

TEST(rlf_report_summary, cho_recovery_report)
{
  std::optional<rlf_report_summary> summary = summarize_rlf_report(make_cho_recovery_report(), serving_plmn);
  ASSERT_TRUE(summary.has_value());

  EXPECT_EQ(summary->failure_type, rlf_report_failure_type::rlf);
  EXPECT_EQ(summary->rlf_cause, rlf_report_cause::t310_expiry);
  EXPECT_EQ(summary->failed_pcell, make_cgi("00101", 0x66c0));
  EXPECT_EQ(summary->last_ho_type, rlf_report_last_ho_type::cho);
  EXPECT_EQ(summary->cho_cell, make_cgi("00101", 0x19b1));
  EXPECT_EQ(summary->time_since_cho_recfg, 2500ms);
  ASSERT_EQ(summary->cho_candidates.size(), 2U);
  EXPECT_EQ(summary->cho_candidates[0], make_cgi("00101", 0x19b1));
  EXPECT_EQ(summary->cho_candidates[1], make_pci_arfcn(5, 632628));
}

TEST(rlf_report_summary, cho_cell_by_pci_arfcn)
{
  asn1::rrc_nr::rlf_report_r16_c report    = make_cho_recovery_report();
  auto&                          pci_arfcn = report.nr_rlf_report_r16().cho_cell_id_r17->set_pci_arfcn_r17();
  pci_arfcn.pci_r16                        = 7;
  pci_arfcn.carrier_freq_r16               = 632628;

  std::optional<rlf_report_summary> summary = summarize_rlf_report(report, serving_plmn);
  ASSERT_TRUE(summary.has_value());
  EXPECT_EQ(summary->cho_cell, make_pci_arfcn(7, 632628));
}

TEST(rlf_report_summary, plain_hof_has_no_cho_fields_and_no_cause)
{
  asn1::rrc_nr::rlf_report_r16_c report;
  auto&                          nr = report.set_nr_rlf_report_r16();
  nr.conn_fail_type_r16             = nr_rlf_report_t::conn_fail_type_r16_opts::hof;
  nr.rlf_cause_r16                  = nr_rlf_report_t::rlf_cause_r16_opts::rlc_max_num_retx;
  set_cgi(nr.failed_pcell_id_r16.set_nr_failed_pcell_id_r16().set_cell_global_id_r16(), 0x66c0);

  std::optional<rlf_report_summary> summary = summarize_rlf_report(report, serving_plmn);
  ASSERT_TRUE(summary.has_value());
  EXPECT_EQ(summary->failure_type, rlf_report_failure_type::hof);
  // After a handover failure the UE may set any rlf-Cause, TS 38.331 sec. 6.2.2.
  EXPECT_EQ(summary->rlf_cause, std::nullopt);
  EXPECT_TRUE(summary->failed_pcell.has_value());
  EXPECT_EQ(summary->last_ho_type, std::nullopt);
  EXPECT_EQ(summary->cho_cell, std::nullopt);
  EXPECT_EQ(summary->time_since_cho_recfg, std::nullopt);
  EXPECT_TRUE(summary->cho_candidates.empty());
}

TEST(rlf_report_summary, daps_source_failure_keeps_the_cause)
{
  asn1::rrc_nr::rlf_report_r16_c report     = make_cho_recovery_report();
  auto&                          nr         = report.nr_rlf_report_r16();
  nr.conn_fail_type_r16                     = nr_rlf_report_t::conn_fail_type_r16_opts::hof;
  nr.last_ho_type_r17                       = nr_rlf_report_t::last_ho_type_r17_opts::daps;
  nr.rlf_cause_r16                          = nr_rlf_report_t::rlf_cause_r16_opts::beam_fail_recovery_fail;
  nr.time_conn_source_daps_fail_r17_present = true;
  nr.time_conn_source_daps_fail_r17         = 3;

  std::optional<rlf_report_summary> summary = summarize_rlf_report(report, serving_plmn);
  ASSERT_TRUE(summary.has_value());
  EXPECT_EQ(summary->rlf_cause, rlf_report_cause::beam_failure_recovery_failure);
}

TEST(rlf_report_summary, rlf_causes)
{
  using opts                            = nr_rlf_report_t::rlf_cause_r16_opts;
  asn1::rrc_nr::rlf_report_r16_c report = make_cho_recovery_report();

  report.nr_rlf_report_r16().rlf_cause_r16  = opts::t312_expiry_r17;
  std::optional<rlf_report_summary> summary = summarize_rlf_report(report, serving_plmn);
  ASSERT_TRUE(summary.has_value());
  EXPECT_EQ(summary->rlf_cause, rlf_report_cause::t312_expiry);
  EXPECT_NE(fmt::format("{}", *summary).find("failure=rlf rlf_cause=t312_expiry "), std::string::npos);

  report.nr_rlf_report_r16().rlf_cause_r16 = opts::spare1;
  summary                                  = summarize_rlf_report(report, serving_plmn);
  ASSERT_TRUE(summary.has_value());
  EXPECT_EQ(summary->rlf_cause, std::nullopt);
}

TEST(rlf_report_summary, eutra_report_yields_no_summary)
{
  asn1::rrc_nr::rlf_report_r16_c report;
  report.set_eutra_rlf_report_r16();

  EXPECT_EQ(summarize_rlf_report(report, serving_plmn), std::nullopt);
}

TEST(rlf_report_summary, formats_cho_fields)
{
  std::optional<rlf_report_summary> summary = summarize_rlf_report(make_cho_recovery_report(), serving_plmn);
  ASSERT_TRUE(summary.has_value());

  // NCIs in decimal, as nr_cell_global_id_t formats them: 0x66c0 = 26304, 0x19b1 = 6577.
  EXPECT_EQ(fmt::format("{}", *summary),
            "failure=rlf rlf_cause=t310_expiry failed_pcell=[plmn=00101 nci=26304] last_ho_type=cho "
            "cho_cell=[plmn=00101 nci=6577] time_since_cho_recfg=2500ms "
            "cho_candidates=[[plmn=00101 nci=6577], [pci=5 arfcn=632628]]");
}

TEST(rlf_report_summary, rel19_last_ho_types)
{
  // TS 38.331 v19 names the two spare values ltm-v1900 and choWithCandidateSCG-v1900.
  using opts                            = nr_rlf_report_t::last_ho_type_r17_opts;
  asn1::rrc_nr::rlf_report_r16_c report = make_cho_recovery_report();

  report.nr_rlf_report_r16().last_ho_type_r17 = opts::spare2;
  std::optional<rlf_report_summary> summary   = summarize_rlf_report(report, serving_plmn);
  ASSERT_TRUE(summary.has_value());
  EXPECT_EQ(summary->last_ho_type, rlf_report_last_ho_type::ltm);
  EXPECT_NE(fmt::format("{}", *summary).find("last_ho_type=ltm"), std::string::npos);

  report.nr_rlf_report_r16().last_ho_type_r17 = opts::spare1;
  summary                                     = summarize_rlf_report(report, serving_plmn);
  ASSERT_TRUE(summary.has_value());
  EXPECT_EQ(summary->last_ho_type, rlf_report_last_ho_type::cho_with_candidate_scg);
  EXPECT_NE(fmt::format("{}", *summary).find("last_ho_type=cho_with_candidate_scg"), std::string::npos);
}

TEST(rlf_report_summary, reconnection_fields)
{
  asn1::rrc_nr::rlf_report_r16_c report = make_cho_recovery_report();
  auto&                          nr     = report.nr_rlf_report_r16();
  nr.reest_cell_id_r16_present          = true;
  set_cgi(nr.reest_cell_id_r16, 0x1111);
  nr.reconnect_cell_id_r16_present = true;
  set_cgi(nr.reconnect_cell_id_r16.set_nr_reconnect_cell_id_r16(), 0x2222);
  nr.time_until_reconn_r16_present = true;
  nr.time_until_reconn_r16         = 42;

  std::optional<rlf_report_summary> summary = summarize_rlf_report(report, serving_plmn);
  ASSERT_TRUE(summary.has_value());
  EXPECT_EQ(summary->reest_cell, make_cgi("00101", 0x1111));
  EXPECT_EQ(summary->reconnect_cell, make_cgi("00101", 0x2222));
  EXPECT_EQ(summary->time_until_reconn, std::chrono::seconds{42});

  // 0x1111 = 4369, 0x2222 = 8738.
  const std::string text = fmt::format("{}", *summary);
  EXPECT_NE(text.find("reest_cell=[plmn=00101 nci=4369]"), std::string::npos) << text;
  EXPECT_NE(text.find("reconnect_cell=[plmn=00101 nci=8738] time_until_reconn=42s"), std::string::npos) << text;
}

TEST(rlf_report_summary, eutra_reconnect_cell_is_not_summarized)
{
  asn1::rrc_nr::rlf_report_r16_c report = make_cho_recovery_report();
  auto&                          nr     = report.nr_rlf_report_r16();
  nr.reconnect_cell_id_r16_present      = true;
  nr.reconnect_cell_id_r16.set_eutra_reconnect_cell_id_r16();

  std::optional<rlf_report_summary> summary = summarize_rlf_report(report, serving_plmn);
  ASSERT_TRUE(summary.has_value());
  EXPECT_EQ(summary->reconnect_cell, std::nullopt);
}

TEST(rlf_report_summary, cgi_keeps_plmn)
{
  asn1::rrc_nr::rlf_report_r16_c report = make_cho_recovery_report();
  auto&                          cgi    = report.nr_rlf_report_r16().cho_cell_id_r17->cell_global_id_r17();
  cgi.plmn_id_r16.mnc[1]                = 2;

  std::optional<rlf_report_summary> summary = summarize_rlf_report(report, serving_plmn);
  ASSERT_TRUE(summary.has_value());
  EXPECT_EQ(summary->failed_pcell, make_cgi("00101", 0x66c0));
  EXPECT_EQ(summary->cho_cell, make_cgi("00102", 0x19b1));
}

TEST(rlf_report_summary, cgi_without_mcc_takes_the_serving_mcc)
{
  // TS 38.331 sec. 6.3.2: an absent MCC is that of the preceding PLMN identity, which the report lacks.
  asn1::rrc_nr::rlf_report_r16_c report                                                    = make_cho_recovery_report();
  report.nr_rlf_report_r16().cho_cell_id_r17->cell_global_id_r17().plmn_id_r16.mcc_present = false;

  std::optional<rlf_report_summary> summary = summarize_rlf_report(report, serving_plmn);
  ASSERT_TRUE(summary.has_value());
  EXPECT_EQ(summary->cho_cell, make_cgi("99901", 0x19b1));
}

TEST(rlf_report_summary, saturated_timers_are_formatted_as_lower_bounds)
{
  // TS 38.331 sec. 6.2.2: the maximum values mean that time or longer.
  asn1::rrc_nr::rlf_report_r16_c report = make_cho_recovery_report();
  auto&                          nr     = report.nr_rlf_report_r16();
  nr.time_since_cho_recfg_r17           = 1023;
  nr.time_until_reconn_r16_present      = true;
  nr.time_until_reconn_r16              = 172800;

  std::optional<rlf_report_summary> summary = summarize_rlf_report(report, serving_plmn);
  ASSERT_TRUE(summary.has_value());
  const std::string text = fmt::format("{}", *summary);
  EXPECT_NE(text.find("time_since_cho_recfg=>=102300ms"), std::string::npos) << text;
  EXPECT_NE(text.find("time_until_reconn=>=172800s"), std::string::npos) << text;

  nr.time_since_cho_recfg_r17 = 1022;
  nr.time_until_reconn_r16    = 172799;
  const std::string below     = fmt::format("{}", *summarize_rlf_report(report, serving_plmn));
  EXPECT_NE(below.find("time_since_cho_recfg=102200ms"), std::string::npos) << below;
  EXPECT_NE(below.find("time_until_reconn=172799s"), std::string::npos) << below;
}

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "lib/rrc/ue/rrc_ue_helpers.h"
#include "lib/rrc/ue/rrc_ue_rlf_report.h"
#include "rrc_ue_test_helpers.h"
#include "tests/test_doubles/f1ap/f1ap_test_messages.h"
#include "ocudu/asn1/rrc_nr/dl_dcch_msg.h"
#include "ocudu/asn1/rrc_nr/ul_dcch_msg.h"
#include "ocudu/support/async/async_test_utils.h"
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

// Detection of rlf-InfoAvailable-r16 in the four Complete messages that carry ue-MeasurementsAvailable-r16.

namespace {

enum class complete_type { setup, reest, resume, recfg };

asn1::rrc_nr::ul_dcch_msg_s make_complete(complete_type type, bool with_v1610, bool rlf_info_available)
{
  asn1::rrc_nr::ul_dcch_msg_s msg;
  auto&                       c1 = msg.msg.set_c1();
  switch (type) {
    case complete_type::setup: {
      auto& ies                                       = c1.set_rrc_setup_complete().crit_exts.set_rrc_setup_complete();
      ies.sel_plmn_id                                 = 1;
      ies.non_crit_ext_present                        = with_v1610;
      ies.non_crit_ext.ue_meass_available_r16_present = true;
      ies.non_crit_ext.ue_meass_available_r16.rlf_info_available_r16_present = rlf_info_available;
      break;
    }
    case complete_type::reest: {
      auto& ies                                       = c1.set_rrc_reest_complete().crit_exts.set_rrc_reest_complete();
      ies.non_crit_ext_present                        = with_v1610;
      ies.non_crit_ext.ue_meass_available_r16_present = true;
      ies.non_crit_ext.ue_meass_available_r16.rlf_info_available_r16_present = rlf_info_available;
      break;
    }
    case complete_type::resume: {
      auto& ies                = c1.set_rrc_resume_complete().crit_exts.set_rrc_resume_complete();
      ies.non_crit_ext_present = with_v1610;
      ies.non_crit_ext.ue_meass_available_r16_present                        = true;
      ies.non_crit_ext.ue_meass_available_r16.rlf_info_available_r16_present = rlf_info_available;
      break;
    }
    case complete_type::recfg: {
      auto& ies                             = c1.set_rrc_recfg_complete().crit_exts.set_rrc_recfg_complete();
      ies.non_crit_ext_present              = with_v1610;
      ies.non_crit_ext.non_crit_ext_present = with_v1610;
      ies.non_crit_ext.non_crit_ext.non_crit_ext_present          = with_v1610;
      auto& v1610                                                 = ies.non_crit_ext.non_crit_ext.non_crit_ext;
      v1610.ue_meass_available_r16_present                        = true;
      v1610.ue_meass_available_r16.rlf_info_available_r16_present = rlf_info_available;
      break;
    }
  }
  return msg;
}

} // namespace

class rlf_info_available : public ::testing::TestWithParam<complete_type>
{
protected:
  static bool detect(complete_type type, bool with_v1610, bool rlf_info_available)
  {
    const asn1::rrc_nr::ul_dcch_msg_s msg = make_complete(type, with_v1610, rlf_info_available);
    switch (type) {
      case complete_type::setup:
        return has_rlf_info_available(msg.msg.c1().rrc_setup_complete());
      case complete_type::reest:
        return has_rlf_info_available(msg.msg.c1().rrc_reest_complete());
      case complete_type::resume:
        return has_rlf_info_available(msg.msg.c1().rrc_resume_complete());
      case complete_type::recfg:
        return has_rlf_info_available(msg.msg.c1().rrc_recfg_complete());
    }
    return false;
  }
};

TEST_P(rlf_info_available, detected_in_each_complete)
{
  EXPECT_TRUE(detect(GetParam(), true, true));
  EXPECT_FALSE(detect(GetParam(), true, false));
  EXPECT_FALSE(detect(GetParam(), false, true));
}

INSTANTIATE_TEST_SUITE_P(
    rlf_info_available,
    rlf_info_available,
    ::testing::Values(complete_type::setup, complete_type::reest, complete_type::resume, complete_type::recfg));

/// Covers the request for the RLF report a UE indicates as available, TS 38.331 sec. 5.7.10.
class rrc_ue_rlf_report : public rrc_ue_test_helper, public ::testing::Test
{
protected:
  static void SetUpTestSuite() { ocudulog::init(); }

  void TearDown() override { ocudulog::flush(); }

  /// Brings up an RRC UE that is connected with AS security on a cell of \c band.
  void init_connected(nr_band band = nr_band::n78, bool with_mapping = false)
  {
    rrc_ue_test_cell_params cell_params;
    cell_params.bands = {band};
    if (with_mapping) {
      ntn_location_area area;
      area.tac                                    = 7;
      area.lat_min                                = 50.0;
      area.lat_max                                = 54.0;
      area.lon_min                                = 14.0;
      area.lon_max                                = 17.0;
      cell_params.location_mapping.location_areas = {area};
    }
    init(cell_params);
    receive_setup_request();
    receive_setup_complete();
    ASSERT_TRUE(init_security_context());
    rrc_ue_f1ap_notifier.last_rrc_pdu.clear();
  }

  /// Unpacks the last DL-DCCH message sent on SRB1.
  asn1::rrc_nr::dl_dcch_msg_s last_dl_dcch()
  {
    byte_buffer                 pdu = test_helpers::extract_dl_dcch_msg(get_srb1_pdu());
    asn1::cbit_ref              bref{pdu};
    asn1::rrc_nr::dl_dcch_msg_s dl_dcch_msg;
    EXPECT_EQ(asn1::unpack(dl_dcch_msg, bref), asn1::OCUDUASN_SUCCESS);
    return dl_dcch_msg;
  }

  /// Whether the last message sent on SRB1 is a UEInformationRequest.
  bool ue_info_request_sent()
  {
    if (rrc_ue_f1ap_notifier.last_rrc_pdu.length() == 0) {
      return false;
    }
    asn1::rrc_nr::dl_dcch_msg_s msg = last_dl_dcch();
    return msg.msg.type().value == asn1::rrc_nr::dl_dcch_msg_type_c::types_opts::c1 and
           msg.msg.c1().type().value == asn1::rrc_nr::dl_dcch_msg_type_c::c1_c_::types::ue_info_request_r16;
  }

  /// IEs of the UEInformationRequest last sent on SRB1.
  asn1::rrc_nr::ue_info_request_r16_ies_s sent_request_ies()
  {
    asn1::rrc_nr::dl_dcch_msg_s msg = last_dl_dcch();
    last_request_transaction_id     = msg.msg.c1().ue_info_request_r16().rrc_transaction_id;
    return msg.msg.c1().ue_info_request_r16().crit_exts.ue_info_request_r16();
  }

  /// Feeds a UEInformationResponse back, with \c report as its rlf-Report-r16 when given.
  void receive_ue_information_response(const std::optional<asn1::rrc_nr::rlf_report_r16_c>& report)
  {
    asn1::rrc_nr::ul_dcch_msg_s       ul_dcch_msg;
    asn1::rrc_nr::ue_info_resp_r16_s& resp    = ul_dcch_msg.msg.set_msg_class_ext().set_c2().set_ue_info_resp_r16();
    resp.rrc_transaction_id                   = last_request_transaction_id;
    asn1::rrc_nr::ue_info_resp_r16_ies_s& ies = resp.crit_exts.set_ue_info_resp_r16();
    if (report.has_value()) {
      ies.rlf_report_r16_present = true;
      ies.rlf_report_r16         = *report;
    }
    receive_ul_dcch_msg(ul_dcch_msg);
  }

  uint8_t last_request_transaction_id = 0;
};

TEST_F(rrc_ue_rlf_report, reest_complete_flag_requests_report)
{
  init();
  add_ue_reestablishment_context(uint_to_ue_index(0));
  receive_valid_reestablishment_request(1, to_rnti(0x4601));
  const uint8_t reest_transaction_id = last_dl_dcch().msg.c1().rrc_reest().rrc_transaction_id;
  rrc_ue_f1ap_notifier.last_rrc_pdu.clear();

  // The CU-CP copies the old UE's active security context, which the test reestablishment context lacks.
  ASSERT_TRUE(init_security_context());

  asn1::rrc_nr::ul_dcch_msg_s complete                      = make_complete(complete_type::reest, true, true);
  complete.msg.c1().rrc_reest_complete().rrc_transaction_id = reest_transaction_id;
  receive_ul_dcch_msg(complete);
  ASSERT_EQ(rrc_ue->get_rrc_state(), rrc_state::connected);

  ASSERT_TRUE(ue_info_request_sent());
  asn1::rrc_nr::ue_info_request_r16_ies_s ies = sent_request_ies();
  EXPECT_TRUE(ies.rlf_report_req_r16_present);
  EXPECT_FALSE(ies.non_crit_ext_present and ies.non_crit_ext.coarse_location_request_r17_present);
}

TEST_F(rrc_ue_rlf_report, setup_complete_flag_requests_only_after_security)
{
  init();
  receive_setup_request();
  asn1::rrc_nr::ul_dcch_msg_s complete = make_complete(complete_type::setup, true, true);
  receive_ul_dcch_msg(complete, /* integrity_verified */ false);
  ASSERT_EQ(rrc_ue->get_rrc_state(), rrc_state::connected);

  // Nothing goes out on SRB1 before AS security: the last message is still the RRCSetup on SRB0.
  EXPECT_EQ(rrc_ue_f1ap_notifier.last_srb_id, srb_id_t::srb0);

  // Security Mode Command, as the CU-CP drives it on Initial Context Setup.
  ASSERT_TRUE(init_security_context());
  rrc_ue_security_mode_command_context smc_ctxt = rrc_ue->get_security_mode_command_context();
  async_task<bool>         smc_task = rrc_ue->handle_security_mode_complete_expected(smc_ctxt.transaction_id);
  lazy_task_launcher<bool> smc_launcher(smc_task);
  EXPECT_EQ(rrc_ue_f1ap_notifier.last_srb_id, srb_id_t::srb0);

  asn1::rrc_nr::ul_dcch_msg_s smc_complete;
  smc_complete.msg.set_c1().set_security_mode_complete().rrc_transaction_id = smc_ctxt.transaction_id;
  smc_complete.msg.c1().security_mode_complete().crit_exts.set_security_mode_complete();
  receive_ul_dcch_msg(smc_complete);
  ASSERT_TRUE(smc_task.ready());
  ASSERT_TRUE(smc_task.get());

  // The SMC selects NEA0, so the PDU on SRB1 decodes as is.
  ASSERT_TRUE(ue_info_request_sent());
  EXPECT_TRUE(sent_request_ies().rlf_report_req_r16_present);
}

TEST_F(rrc_ue_rlf_report, handover_target_sends_one_request_for_coarse_location_and_rlf)
{
  // A handover target on an NTN cell with a location mapping, with the security context of the source.
  static constexpr uint8_t ho_transaction_id = 1;
  rrc_ue_test_cell_params  cell_params;
  cell_params.bands = {nr_band::n256};
  ntn_location_area area;
  area.tac                                    = 7;
  area.lat_min                                = 50.0;
  area.lat_max                                = 54.0;
  area.lon_min                                = 14.0;
  area.lon_max                                = 17.0;
  cell_params.location_mapping.location_areas = {area};
  init(cell_params);
  srb_creation_message srb1_msg;
  srb1_msg.ue_index = allocated_ue_index;
  srb1_msg.srb_id   = srb_id_t::srb1;
  rrc_ue->get_rrc_ue_control_message_handler().create_srb(srb1_msg);
  ASSERT_TRUE(init_security_context());

  async_task<error_type<protocol_transaction_failure>> ho_task =
      get_rrc_ue_control_message_handler()->handle_handover_reconfiguration_complete_expected(
          ho_transaction_id, std::chrono::milliseconds{1000});
  lazy_task_launcher<error_type<protocol_transaction_failure>> ho_launcher(ho_task);

  // The Complete both connects the UE, which queues the coarse location request, and queues the RLF report request.
  asn1::rrc_nr::ul_dcch_msg_s complete                      = make_complete(complete_type::recfg, true, true);
  complete.msg.c1().rrc_recfg_complete().rrc_transaction_id = ho_transaction_id;
  receive_ul_dcch_msg(complete);
  ASSERT_TRUE(ho_task.ready());
  ASSERT_EQ(rrc_ue->get_rrc_state(), rrc_state::connected);

  ASSERT_TRUE(ue_info_request_sent());
  asn1::rrc_nr::ue_info_request_r16_ies_s ies = sent_request_ies();
  EXPECT_TRUE(ies.non_crit_ext.coarse_location_request_r17_present);
  EXPECT_TRUE(ies.rlf_report_req_r16_present);

  // The second queued run finds nothing left to request.
  rrc_ue_f1ap_notifier.last_rrc_pdu.clear();
  receive_ue_information_response(std::nullopt);
  EXPECT_FALSE(ue_info_request_sent());
}

TEST_F(rrc_ue_rlf_report, response_without_report_does_not_rerequest)
{
  init_connected();
  receive_ul_dcch_msg(make_complete(complete_type::recfg, true, true));
  ASSERT_TRUE(ue_info_request_sent());
  (void)sent_request_ies();
  receive_ue_information_response(std::nullopt);
  rrc_ue_f1ap_notifier.last_rrc_pdu.clear();

  receive_ul_dcch_msg(make_complete(complete_type::recfg, true, false));
  EXPECT_FALSE(ue_info_request_sent());
}

TEST_F(rrc_ue_rlf_report, report_is_consumed)
{
  init_connected();
  receive_ul_dcch_msg(make_complete(complete_type::recfg, true, true));
  ASSERT_TRUE(ue_info_request_sent());
  (void)sent_request_ies();

  receive_ue_information_response(make_cho_recovery_report());
  rrc_ue_f1ap_notifier.last_rrc_pdu.clear();

  // A request still waiting for its answer would hold back the next one on the UE task scheduler.
  receive_ul_dcch_msg(make_complete(complete_type::recfg, true, true));
  EXPECT_TRUE(ue_info_request_sent());
}

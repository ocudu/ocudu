// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "lib/xnap/procedures/xn_handover_asn1_helpers.h"
#include "lib/xnap/xnap_asn1_converters.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace ocudu::ocucp;

/// Verifies an invalid target PLMN fails CGI and handover-request conversion.
TEST(xnap_asn1_converters_test, handover_request_with_invalid_target_plmn_is_rejected)
{
  asn1::xnap::ho_request_s asn1_request;
  auto&                    target = asn1_request->target_cell_global_id.set_nr();
  target.plmn_id.from_number(0xffffff);
  target.nr_ci.from_number(1);

  EXPECT_FALSE(asn1_to_cgi(target).has_value());
  xnap_handover_request request;
  EXPECT_FALSE(asn1_to_handover_request(request, asn1_request));
}

/// The GUAMI must survive a round trip with a PLMN other than the test PLMN.
///
/// Note the deliberate use of a non-test PLMN: guami_t initialises its PLMN member to
/// plmn_identity::test_value(), so a conversion that fails to write the decoded PLMN still returns
/// 00101 and a round trip using the test PLMN passes either way.
TEST(xnap_asn1_converters_test, guami_round_trip_preserves_non_test_plmn)
{
  const guami_t orig{
      .plmn = plmn_identity::parse("20893").value(), .amf_set_id = 1, .amf_pointer = 1, .amf_region_id = 1};

  const expected<guami_t, std::string> decoded = asn1_to_guami(guami_to_asn1(orig));

  ASSERT_TRUE(decoded.has_value()) << decoded.error();
  EXPECT_EQ(decoded.value().plmn, orig.plmn);
  EXPECT_EQ(decoded.value().amf_region_id, orig.amf_region_id);
  EXPECT_EQ(decoded.value().amf_set_id, orig.amf_set_id);
  EXPECT_EQ(decoded.value().amf_pointer, orig.amf_pointer);
}

/// The subcarrier spacing a peer reports for one of its cells is decoded rather than left invalid.
TEST(xnap_asn1_converters_test, subcarrier_spacing_of_a_served_cell_is_decoded)
{
  asn1::xnap::nr_mode_info_c asn1_nr_mode_info;
  auto&                      asn1_tdd_info = asn1_nr_mode_info.set_tdd();
  asn1_tdd_info.nr_transmisson_bw.nr_scs   = asn1::xnap::nr_scs_opts::scs30;
  asn1_tdd_info.nr_transmisson_bw.nr_nrb   = asn1::xnap::nr_nrb_opts::nrb51;

  const std::optional<cu_cp_nr_mode_info> decoded = asn1_to_nr_mode_info(asn1_nr_mode_info);

  ASSERT_TRUE(decoded.has_value());
  ASSERT_TRUE(std::holds_alternative<cu_cp_tdd_info>(*decoded));
  EXPECT_EQ(std::get<cu_cp_tdd_info>(*decoded).tx_bw.nr_scs, subcarrier_spacing::kHz30);
}

/// The carrier a peer needs to derive keys for one of our cells must survive a round trip in TDD.
TEST(xnap_asn1_converters_test, tdd_nr_mode_info_round_trip_preserves_carrier)
{
  cu_cp_tdd_info tdd_info;
  tdd_info.nr_freq_info.nr_arfcn = 632628;
  tdd_info.nr_freq_info.freq_band_list_nr.push_back(cu_cp_freq_band_nr_item{.freq_band_ind_nr = 78});
  tdd_info.tx_bw.nr_scs = subcarrier_spacing::kHz30;
  tdd_info.tx_bw.nr_nrb = 273;

  const std::optional<cu_cp_nr_mode_info> decoded = asn1_to_nr_mode_info(nr_mode_info_to_asn1(tdd_info));

  ASSERT_TRUE(decoded.has_value());
  ASSERT_TRUE(std::holds_alternative<cu_cp_tdd_info>(*decoded));
  const auto& decoded_tdd = std::get<cu_cp_tdd_info>(*decoded);
  EXPECT_EQ(decoded_tdd.nr_freq_info.nr_arfcn, tdd_info.nr_freq_info.nr_arfcn);
  ASSERT_EQ(decoded_tdd.nr_freq_info.freq_band_list_nr.size(), 1);
  EXPECT_EQ(decoded_tdd.nr_freq_info.freq_band_list_nr[0].freq_band_ind_nr, 78);
  EXPECT_EQ(decoded_tdd.tx_bw.nr_scs, tdd_info.tx_bw.nr_scs);
  EXPECT_EQ(decoded_tdd.tx_bw.nr_nrb, tdd_info.tx_bw.nr_nrb);
}

/// A FDD cell reports a separate uplink and downlink carrier, both of which must survive a round trip.
TEST(xnap_asn1_converters_test, fdd_nr_mode_info_round_trip_preserves_both_carriers)
{
  cu_cp_fdd_info fdd_info;
  fdd_info.ul_nr_freq_info.nr_arfcn = 385000;
  fdd_info.dl_nr_freq_info.nr_arfcn = 425000;
  fdd_info.ul_tx_bw.nr_scs          = subcarrier_spacing::kHz15;
  fdd_info.ul_tx_bw.nr_nrb          = 106;
  fdd_info.dl_tx_bw.nr_scs          = subcarrier_spacing::kHz15;
  fdd_info.dl_tx_bw.nr_nrb          = 106;

  const std::optional<cu_cp_nr_mode_info> decoded = asn1_to_nr_mode_info(nr_mode_info_to_asn1(fdd_info));

  ASSERT_TRUE(decoded.has_value());
  ASSERT_TRUE(std::holds_alternative<cu_cp_fdd_info>(*decoded));
  const auto& decoded_fdd = std::get<cu_cp_fdd_info>(*decoded);
  EXPECT_EQ(decoded_fdd.ul_nr_freq_info.nr_arfcn, fdd_info.ul_nr_freq_info.nr_arfcn);
  EXPECT_EQ(decoded_fdd.dl_nr_freq_info.nr_arfcn, fdd_info.dl_nr_freq_info.nr_arfcn);
  EXPECT_EQ(decoded_fdd.ul_tx_bw.nr_nrb, fdd_info.ul_tx_bw.nr_nrb);
  EXPECT_EQ(decoded_fdd.dl_tx_bw.nr_nrb, fdd_info.dl_tx_bw.nr_nrb);
}

/// An NR mode other than FDD or TDD, e.g. of an NR-U cell, is reported as unsupported rather than aborting.
TEST(xnap_asn1_converters_test, nr_mode_info_choice_extension_is_rejected)
{
  asn1::xnap::nr_mode_info_c asn1_nr_mode_info;
  asn1_nr_mode_info.set_choice_ext();

  EXPECT_FALSE(asn1_to_nr_mode_info(asn1_nr_mode_info).has_value());
}

/// A GUAMI whose PLMN bytes are not valid BCD is reported as an error rather than silently accepted.
TEST(xnap_asn1_converters_test, guami_with_invalid_plmn_bytes_is_rejected)
{
  asn1::xnap::guami_s asn1_guami;
  asn1_guami.plmn_id.from_number(0xffffff);
  asn1_guami.amf_region_id.from_number(1);
  asn1_guami.amf_set_id.from_number(1);
  asn1_guami.amf_pointer.from_number(1);

  EXPECT_FALSE(asn1_to_guami(asn1_guami).has_value());
}

TEST(xnap_asn1_converters_test, cause_with_choice_extension_is_converted_to_unspecified_cause)
{
  asn1::xnap::cause_c asn1_cause;
  asn1_cause.set_choice_ext();

  xnap_cause_t cause = asn1_to_cause(asn1_cause);
  ASSERT_TRUE(std::holds_alternative<xnap_cause_misc_t>(cause));
  EXPECT_EQ(std::get<xnap_cause_misc_t>(cause), xnap_cause_misc_t::unspecified);
}

/// PLMN of the area of interest. It differs from the test PLMN that the common types use as default value.
static const plmn_identity aoi_plmn = plmn_identity::parse("20893").value();

/// Builds a location reporting information IE with one TAI, one NR cell and one gNB in the area of interest.
static asn1::xnap::location_report_info_s generate_asn1_location_report_info()
{
  asn1::xnap::location_report_info_s asn1_info;
  asn1_info.event_type.value = asn1::xnap::event_type_opts::report_upon_change_of_serving_cell;

  asn1::xnap::area_of_interest_item_s asn1_aoi;
  asn1::xnap::tai_sin_ao_i_item_s     asn1_tai;
  asn1_tai.plmn_id = aoi_plmn.to_bytes();
  asn1_tai.tac.from_number(7);
  asn1_aoi.list_of_tai_sin_ao_i.push_back(asn1_tai);

  asn1::xnap::cellsin_ao_i_item_s asn1_cell;
  asn1_cell.plmn_id = aoi_plmn.to_bytes();
  asn1_cell.ng_ran_cell_id.set_nr().from_number(1);
  asn1_aoi.list_of_cellsin_ao_i.push_back(asn1_cell);

  asn1::xnap::global_ng_ran_nodesin_ao_i_item_s asn1_ran_node;
  auto&                                         asn1_gnb = asn1_ran_node.global_ng_ran_node_id.set_gnb();
  asn1_gnb.plmn_id                                       = aoi_plmn.to_bytes();
  asn1_gnb.gnb_id.set_gnb_id().from_number(411, 22);
  asn1_aoi.list_of_ran_nodesin_ao_i.push_back(asn1_ran_node);

  asn1_info.area_of_interest.push_back(asn1_aoi);
  return asn1_info;
}

/// An area of interest with a valid PLMN in every list is converted.
TEST(xnap_asn1_converters_test, location_report_info_with_valid_plmns_is_converted)
{
  expected<location_report_request> req = asn1_to_location_report_info(generate_asn1_location_report_info());

  ASSERT_TRUE(req.has_value());
  ASSERT_EQ(req.value().area_of_interest_list.size(), 1);
  const area_of_interest& aoi = req.value().area_of_interest_list[0].aio;
  ASSERT_EQ(aoi.tai_list.size(), 1);
  ASSERT_EQ(aoi.cell_list.size(), 1);
  ASSERT_EQ(aoi.ran_node_list.size(), 1);
  EXPECT_EQ(aoi.tai_list[0].plmn_id, aoi_plmn);
  EXPECT_EQ(aoi.cell_list[0].plmn_id, aoi_plmn);
  EXPECT_EQ(aoi.ran_node_list[0].plmn_id, aoi_plmn);
}

/// An area of interest with an invalid PLMN in any of its lists is reported as an error.
TEST(xnap_asn1_converters_test, location_report_info_with_invalid_plmn_is_rejected)
{
  const uint32_t invalid_plmn = 0xffffff;

  asn1::xnap::location_report_info_s invalid_tai = generate_asn1_location_report_info();
  invalid_tai.area_of_interest[0].list_of_tai_sin_ao_i[0].plmn_id.from_number(invalid_plmn);
  EXPECT_FALSE(asn1_to_location_report_info(invalid_tai).has_value());

  asn1::xnap::location_report_info_s invalid_cell = generate_asn1_location_report_info();
  invalid_cell.area_of_interest[0].list_of_cellsin_ao_i[0].plmn_id.from_number(invalid_plmn);
  EXPECT_FALSE(asn1_to_location_report_info(invalid_cell).has_value());

  asn1::xnap::location_report_info_s invalid_gnb = generate_asn1_location_report_info();
  invalid_gnb.area_of_interest[0].list_of_ran_nodesin_ao_i[0].global_ng_ran_node_id.gnb().plmn_id.from_number(
      invalid_plmn);
  EXPECT_FALSE(asn1_to_location_report_info(invalid_gnb).has_value());
}

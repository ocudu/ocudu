// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/adt/format.h"
#include "ocudu/fapi/p7/builders/srs_indication_builder.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

/// RNTI of the UE that transmitted the SRS.
static constexpr rnti_t test_rnti = to_rnti(0x4601);

TEST(srs_indication_builder_test, set_slot_stores_the_slot)
{
  slot_point             slot(subcarrier_spacing::kHz30, 13, 12);
  srs_indication         msg;
  srs_indication_builder builder(msg);

  builder.set_slot(slot);

  EXPECT_EQ(slot, msg.slot);
}

TEST(srs_indication_builder_test, set_pdu_stores_the_rnti_and_no_report)
{
  srs_indication         msg;
  srs_indication_builder builder(msg);

  builder.set_pdu(test_rnti);

  EXPECT_EQ(0, msg.pdu.handle);
  EXPECT_EQ(test_rnti, msg.pdu.rnti);
  EXPECT_FALSE(msg.pdu.timing_advance_offset.has_value());
  EXPECT_FALSE(msg.pdu.matrix.has_value());
  EXPECT_FALSE(msg.pdu.positioning.has_value());
}

TEST(srs_indication_builder_test, set_metrics_parameters_stores_the_timing_advance_offset)
{
  phy_time_unit          timing_advance_offset = phy_time_unit::from_units_of_Tc(128);
  srs_indication         msg;
  srs_indication_builder builder(msg);

  builder.set_pdu(test_rnti).set_metrics_parameters(timing_advance_offset);

  EXPECT_EQ(timing_advance_offset, msg.pdu.timing_advance_offset);
}

TEST(srs_indication_builder_test, codebook_report_copies_every_matrix_coefficient)
{
  static constexpr unsigned nof_rx_ports = 2;
  static constexpr unsigned nof_tx_ports = 2;

  srs_channel_matrix     matrix({{1, 2}, {3, -4}, {-5, 6}, {7, 0}}, nof_rx_ports, nof_tx_ports);
  srs_indication         msg;
  srs_indication_builder builder(msg);

  builder.set_pdu(test_rnti).set_codebook_report_matrix(matrix);

  EXPECT_FALSE(msg.pdu.positioning.has_value());
  ASSERT_TRUE(msg.pdu.matrix.has_value());
  const srs_channel_matrix& reported = *msg.pdu.matrix;
  ASSERT_EQ(nof_rx_ports, reported.get_nof_rx_ports());
  ASSERT_EQ(nof_tx_ports, reported.get_nof_tx_ports());
  for (unsigned i_rx = 0; i_rx != nof_rx_ports; ++i_rx) {
    for (unsigned i_tx = 0; i_tx != nof_tx_ports; ++i_tx) {
      SCOPED_TRACE(fmt::format("rx_port={} tx_port={}", i_rx, i_tx));
      EXPECT_EQ(matrix.get_coefficient(i_rx, i_tx), reported.get_coefficient(i_rx, i_tx));
    }
  }
}

TEST(srs_indication_builder_test, positioning_report_stores_every_measurement)
{
  srs_positioning_report report = {.ul_relative_toa = phy_time_unit::from_units_of_Tc(28),
                                   .rsrp            = fapi_power_unit(-50.F, 0.F, 0.F),
                                   .azimuth_aoa_deg = -45.5F,
                                   .zenith_aoa_deg  = 90.25F};
  srs_indication         msg;
  srs_indication_builder builder(msg);

  builder.set_pdu(test_rnti).set_positioning_report_parameters(
      report.ul_relative_toa, report.rsrp, report.azimuth_aoa_deg, report.zenith_aoa_deg);

  EXPECT_FALSE(msg.pdu.matrix.has_value());
  ASSERT_TRUE(msg.pdu.positioning.has_value());
  EXPECT_EQ(report.ul_relative_toa, msg.pdu.positioning->ul_relative_toa);
  EXPECT_EQ(report.rsrp, msg.pdu.positioning->rsrp);
  EXPECT_EQ(report.azimuth_aoa_deg, msg.pdu.positioning->azimuth_aoa_deg);
  EXPECT_EQ(report.zenith_aoa_deg, msg.pdu.positioning->zenith_aoa_deg);
}

TEST(srs_indication_builder_test, positioning_report_without_measurements_is_present_but_empty)
{
  srs_indication         msg;
  srs_indication_builder builder(msg);

  builder.set_pdu(test_rnti).set_positioning_report_parameters(std::nullopt, std::nullopt, std::nullopt, std::nullopt);

  ASSERT_TRUE(msg.pdu.positioning.has_value());
  EXPECT_FALSE(msg.pdu.positioning->ul_relative_toa.has_value());
  EXPECT_FALSE(msg.pdu.positioning->rsrp.has_value());
  EXPECT_FALSE(msg.pdu.positioning->azimuth_aoa_deg.has_value());
  EXPECT_FALSE(msg.pdu.positioning->zenith_aoa_deg.has_value());
}

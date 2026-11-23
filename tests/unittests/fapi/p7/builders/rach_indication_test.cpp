// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/fapi/p7/builders/rach_indication_builder.h"
#include "fmt/format.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

/// OFDM symbol index of the PRACH occasion.
static constexpr uint8_t test_symbol_index = 3;
/// Slot index of the PRACH occasion.
static constexpr uint8_t test_slot_index = 9;
/// Frequency domain index of the PRACH occasion.
static constexpr uint8_t test_ra_index = 4;

TEST(rach_indication_builder_test, set_slot_stores_the_slot)
{
  slot_point              slot(subcarrier_spacing::kHz30, 13, 12);
  rach_indication         msg;
  rach_indication_builder builder(msg);

  builder.set_slot(slot);

  EXPECT_EQ(slot, msg.slot);
}

TEST(rach_indication_builder_test, set_pdu_stores_the_occasion_parameters_without_preambles)
{
  std::optional<fapi_power_unit> avg_rssi   = fapi_power_unit(-70.F, 0.F, 0.F);
  std::optional<float>           avg_snr_dB = 10.5F;
  rach_indication                msg;
  rach_indication_builder        builder(msg);

  builder.set_pdu(test_symbol_index, test_slot_index, test_ra_index, avg_rssi, avg_snr_dB);

  const rach_indication_pdu& pdu = msg.pdu;
  EXPECT_EQ(0, pdu.handle);
  EXPECT_EQ(test_symbol_index, pdu.symbol_index);
  EXPECT_EQ(test_slot_index, pdu.slot_index);
  EXPECT_EQ(test_ra_index, pdu.ra_index);
  EXPECT_EQ(avg_rssi, pdu.avg_rssi);
  EXPECT_EQ(avg_snr_dB, pdu.avg_snr_dB);
  EXPECT_TRUE(pdu.preambles.empty());
}

TEST(rach_indication_builder_test, set_pdu_without_power_metrics_leaves_them_empty)
{
  rach_indication         msg;
  rach_indication_builder builder(msg);

  builder.set_pdu(test_symbol_index, test_slot_index, test_ra_index, std::nullopt, std::nullopt);

  EXPECT_FALSE(msg.pdu.avg_rssi.has_value());
  EXPECT_FALSE(msg.pdu.avg_snr_dB.has_value());
}

TEST(rach_indication_builder_test, add_preamble_appends_preambles_in_order)
{
  rach_indication             msg;
  rach_indication_builder     builder(msg);
  rach_indication_pdu_builder pdu_builder = builder.set_pdu(test_symbol_index, test_slot_index, test_ra_index, {}, {});
  std::array<rach_indication_pdu_preamble, 2> preambles = {
      rach_indication_pdu_preamble{.preamble_index        = 7,
                                   .timing_advance_offset = phy_time_unit::from_seconds(2e-6),
                                   .preamble_pwr          = fapi_power_unit(-80.F, 0.F, 0.F),
                                   .preamble_snr_dB       = 12.F},
      rach_indication_pdu_preamble{.preamble_index        = 63,
                                   .timing_advance_offset = std::nullopt,
                                   .preamble_pwr          = std::nullopt,
                                   .preamble_snr_dB       = std::nullopt}};

  for (const auto& preamble : preambles) {
    pdu_builder.add_preamble(
        preamble.preamble_index, preamble.timing_advance_offset, preamble.preamble_pwr, preamble.preamble_snr_dB);
  }

  ASSERT_EQ(preambles.size(), msg.pdu.preambles.size());
  for (unsigned i = 0, e = preambles.size(); i != e; ++i) {
    SCOPED_TRACE(fmt::format("preamble {}", i));
    const rach_indication_pdu_preamble& expected = preambles[i];
    const rach_indication_pdu_preamble& actual   = msg.pdu.preambles[i];
    EXPECT_EQ(expected.preamble_index, actual.preamble_index);
    EXPECT_EQ(expected.timing_advance_offset, actual.timing_advance_offset);
    EXPECT_EQ(expected.preamble_pwr, actual.preamble_pwr);
    EXPECT_EQ(expected.preamble_snr_dB, actual.preamble_snr_dB);
  }
}

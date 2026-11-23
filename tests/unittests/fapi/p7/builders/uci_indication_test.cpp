// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/fapi/p7/builders/uci_indication_builder.h"
#include "fmt/chrono.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

/// RNTI of the UE that transmitted the UCI.
static constexpr rnti_t test_rnti = to_rnti(0x4601);

namespace {

/// Signal metrics that a UCI PDU reports.
struct uci_metrics {
  std::optional<float>           ul_sinr_metric_dB;
  std::optional<phy_time_unit>   timing_advance_offset;
  std::optional<fapi_power_unit> rssi;
  std::optional<fapi_power_unit> rsrp;
};

} // namespace

/// Returns metrics with every measurement present.
static uci_metrics build_metrics_with_values()
{
  return uci_metrics{.ul_sinr_metric_dB     = -3.5F,
                     .timing_advance_offset = phy_time_unit::from_units_of_Tc(256),
                     .rssi                  = fapi_power_unit(-59.25F, 0.F, 0.F),
                     .rsrp                  = fapi_power_unit(-36.5F, 0.F, 0.F)};
}

/// Returns a UCI payload of the given number of bits, with the given bits set.
static uci_payload_type build_payload(unsigned nof_bits, std::initializer_list<unsigned> set_bits)
{
  uci_payload_type payload(nof_bits);
  for (unsigned bit : set_bits) {
    payload.set(bit);
  }
  return payload;
}

/// Checks that the given PDU reports the expected metrics.
template <typename Pdu>
static void expect_metrics_eq(const uci_metrics& expected, const Pdu& pdu)
{
  EXPECT_EQ(expected.ul_sinr_metric_dB, pdu.ul_sinr_metric_dB);
  EXPECT_EQ(expected.timing_advance_offset, pdu.timing_advance_offset);
  EXPECT_EQ(expected.rssi, pdu.rssi);
  EXPECT_EQ(expected.rsrp, pdu.rsrp);
}

/// Checks that the given optional HARQ or CSI report holds the expected one.
template <typename UciPart>
static void expect_uci_part_eq(const UciPart& expected, const std::optional<UciPart>& actual)
{
  ASSERT_TRUE(actual.has_value());
  EXPECT_EQ(expected.detection_status, actual->detection_status);
  EXPECT_EQ(expected.expected_bit_length, actual->expected_bit_length);
  EXPECT_EQ(expected.payload, actual->payload);
}

TEST(uci_pusch_pdu_builder_test, metrics_with_values_are_stored)
{
  uci_metrics           metrics = build_metrics_with_values();
  uci_pusch_pdu         pdu;
  uci_pusch_pdu_builder builder(pdu);

  builder.set_metrics_parameters(metrics.ul_sinr_metric_dB, metrics.timing_advance_offset, metrics.rssi, metrics.rsrp);

  expect_metrics_eq(metrics, pdu);
}

TEST(uci_pusch_pdu_builder_test, metrics_without_values_are_empty)
{
  uci_pusch_pdu         pdu;
  uci_pusch_pdu_builder builder(pdu);

  builder.set_metrics_parameters(std::nullopt, std::nullopt, std::nullopt, std::nullopt);

  expect_metrics_eq(uci_metrics{}, pdu);
}

TEST(uci_pusch_pdu_builder_test, harq_report_is_stored)
{
  static constexpr unsigned nof_bits = 5;

  uci_harq_pdu          expected = {.detection_status    = uci_pusch_or_pucch_f2_3_4_detection_status::crc_pass,
                                    .expected_bit_length = units::bits(nof_bits),
                                    .payload             = build_payload(nof_bits, {0, 3, 4})};
  uci_pusch_pdu         pdu;
  uci_pusch_pdu_builder builder(pdu);

  builder.set_harq_parameters(expected.detection_status, expected.expected_bit_length, expected.payload);

  expect_uci_part_eq(expected, pdu.harq);
  EXPECT_FALSE(pdu.csi_part1.has_value());
  EXPECT_FALSE(pdu.csi_part2.has_value());
}

TEST(uci_pusch_pdu_builder_test, csi_part1_report_is_stored)
{
  static constexpr unsigned nof_bits = 11;

  uci_csi_part1         expected = {.detection_status    = uci_pusch_or_pucch_f2_3_4_detection_status::crc_failure,
                                    .expected_bit_length = units::bits(nof_bits),
                                    .payload             = build_payload(nof_bits, {1, 10})};
  uci_pusch_pdu         pdu;
  uci_pusch_pdu_builder builder(pdu);

  builder.set_csi_part1_parameters(expected.detection_status, expected.expected_bit_length, expected.payload);

  expect_uci_part_eq(expected, pdu.csi_part1);
  EXPECT_FALSE(pdu.harq.has_value());
  EXPECT_FALSE(pdu.csi_part2.has_value());
}

TEST(uci_pusch_pdu_builder_test, csi_part2_report_is_stored)
{
  static constexpr unsigned nof_bits = 7;

  uci_csi_part2         expected = {.detection_status    = uci_pusch_or_pucch_f2_3_4_detection_status::dtx,
                                    .expected_bit_length = units::bits(nof_bits),
                                    .payload             = build_payload(nof_bits, {2})};
  uci_pusch_pdu         pdu;
  uci_pusch_pdu_builder builder(pdu);

  builder.set_csi_part2_parameters(expected.detection_status, expected.expected_bit_length, expected.payload);

  expect_uci_part_eq(expected, pdu.csi_part2);
  EXPECT_FALSE(pdu.harq.has_value());
  EXPECT_FALSE(pdu.csi_part1.has_value());
}

TEST(uci_pucch_pdu_format_0_1_builder_test, metrics_with_values_are_stored)
{
  uci_metrics                      metrics = build_metrics_with_values();
  uci_pucch_pdu_format_0_1         pdu;
  uci_pucch_pdu_format_0_1_builder builder(pdu);

  builder.set_time_advance(metrics.timing_advance_offset)
      .set_metrics_parameters(metrics.ul_sinr_metric_dB, metrics.rssi, metrics.rsrp);

  expect_metrics_eq(metrics, pdu);
}

TEST(uci_pucch_pdu_format_0_1_builder_test, metrics_without_values_are_empty)
{
  uci_pucch_pdu_format_0_1         pdu;
  uci_pucch_pdu_format_0_1_builder builder(pdu);

  builder.set_time_advance(std::nullopt).set_metrics_parameters(std::nullopt, std::nullopt, std::nullopt);

  expect_metrics_eq(uci_metrics{}, pdu);
}

TEST(uci_pucch_pdu_format_0_1_builder_test, sr_report_stores_the_detection)
{
  for (bool detected : {false, true}) {
    SCOPED_TRACE(fmt::format("detected={}", detected));
    uci_pucch_pdu_format_0_1         pdu;
    uci_pucch_pdu_format_0_1_builder builder(pdu);

    builder.set_sr_parameters(detected);

    ASSERT_TRUE(pdu.sr.has_value());
    EXPECT_EQ(detected, pdu.sr->sr_detected);
  }
}

TEST(uci_pucch_pdu_format_0_1_builder_test, harq_report_stores_the_values_in_order)
{
  std::array<uci_pucch_f0_or_f1_harq_values, 2> values = {uci_pucch_f0_or_f1_harq_values::nack,
                                                          uci_pucch_f0_or_f1_harq_values::ack};
  uci_pucch_pdu_format_0_1                      pdu;
  uci_pucch_pdu_format_0_1_builder              builder(pdu);

  builder.set_harq_parameters(values);

  ASSERT_TRUE(pdu.harq.has_value());
  ASSERT_EQ(values.size(), pdu.harq->harq_values.size());
  EXPECT_EQ(values[0], pdu.harq->harq_values[0]);
  EXPECT_EQ(values[1], pdu.harq->harq_values[1]);
}

TEST(uci_pucch_pdu_format_2_3_4_builder_test, metrics_with_values_are_stored)
{
  uci_metrics                        metrics = build_metrics_with_values();
  uci_pucch_pdu_format_2_3_4         pdu;
  uci_pucch_pdu_format_2_3_4_builder builder(pdu);

  builder.set_metrics_parameters(metrics.ul_sinr_metric_dB, metrics.timing_advance_offset, metrics.rssi, metrics.rsrp);

  expect_metrics_eq(metrics, pdu);
}

TEST(uci_pucch_pdu_format_2_3_4_builder_test, metrics_without_values_are_empty)
{
  uci_pucch_pdu_format_2_3_4         pdu;
  uci_pucch_pdu_format_2_3_4_builder builder(pdu);

  builder.set_metrics_parameters(std::nullopt, std::nullopt, std::nullopt, std::nullopt);

  expect_metrics_eq(uci_metrics{}, pdu);
}

TEST(uci_pucch_pdu_format_2_3_4_builder_test, sr_report_stores_the_payload)
{
  bounded_bitset<sr_pdu_format_2_3_4::MAX_SR_PAYLOAD_SIZE_BITS> payload(3);
  payload.set(0);
  payload.set(2);
  uci_pucch_pdu_format_2_3_4         pdu;
  uci_pucch_pdu_format_2_3_4_builder builder(pdu);

  builder.set_sr_parameters(payload);

  ASSERT_TRUE(pdu.sr.has_value());
  EXPECT_EQ(payload, pdu.sr->sr_payload);
}

TEST(uci_pucch_pdu_format_2_3_4_builder_test, harq_report_is_stored)
{
  static constexpr unsigned nof_bits = 4;

  uci_harq_pdu               expected = {.detection_status    = uci_pusch_or_pucch_f2_3_4_detection_status::crc_pass,
                                         .expected_bit_length = units::bits(nof_bits),
                                         .payload             = build_payload(nof_bits, {0, 1})};
  uci_pucch_pdu_format_2_3_4 pdu;
  uci_pucch_pdu_format_2_3_4_builder builder(pdu);

  builder.set_harq_parameters(expected.detection_status, expected.expected_bit_length, expected.payload);

  expect_uci_part_eq(expected, pdu.harq);
  EXPECT_FALSE(pdu.csi_part1.has_value());
  EXPECT_FALSE(pdu.csi_part2.has_value());
}

TEST(uci_pucch_pdu_format_2_3_4_builder_test, csi_part1_report_is_stored)
{
  static constexpr unsigned nof_bits = 28;

  uci_csi_part1              expected = {.detection_status    = uci_pusch_or_pucch_f2_3_4_detection_status::crc_failure,
                                         .expected_bit_length = units::bits(nof_bits),
                                         .payload             = build_payload(nof_bits, {0, 13, 27})};
  uci_pucch_pdu_format_2_3_4 pdu;
  uci_pucch_pdu_format_2_3_4_builder builder(pdu);

  builder.set_csi_part1_parameters(expected.detection_status, expected.expected_bit_length, expected.payload);

  expect_uci_part_eq(expected, pdu.csi_part1);
  EXPECT_FALSE(pdu.harq.has_value());
  EXPECT_FALSE(pdu.csi_part2.has_value());
}

TEST(uci_pucch_pdu_format_2_3_4_builder_test, csi_part2_report_is_stored)
{
  static constexpr unsigned nof_bits = 15;

  uci_csi_part2                      expected = {.detection_status    = uci_pusch_or_pucch_f2_3_4_detection_status::dtx,
                                                 .expected_bit_length = units::bits(nof_bits),
                                                 .payload             = build_payload(nof_bits, {14})};
  uci_pucch_pdu_format_2_3_4         pdu;
  uci_pucch_pdu_format_2_3_4_builder builder(pdu);

  builder.set_csi_part2_parameters(expected.detection_status, expected.expected_bit_length, expected.payload);

  expect_uci_part_eq(expected, pdu.csi_part2);
  EXPECT_FALSE(pdu.harq.has_value());
  EXPECT_FALSE(pdu.csi_part1.has_value());
}

TEST(uci_indication_builder_test, set_slot_stores_the_slot)
{
  slot_point             slot(subcarrier_spacing::kHz30, 13, 14);
  uci_indication         msg;
  uci_indication_builder builder(msg);

  builder.set_slot(slot);

  EXPECT_EQ(slot, msg.slot);
  EXPECT_TRUE(std::holds_alternative<std::monostate>(msg.pdu));
}

TEST(uci_indication_builder_test, add_pusch_pdu_selects_the_pusch_pdu)
{
  uci_indication         msg;
  uci_indication_builder builder(msg);

  builder.add_pusch_pdu().set_ue_specific_parameters(test_rnti);

  const auto* pdu = std::get_if<uci_pusch_pdu>(&msg.pdu);
  ASSERT_NE(pdu, nullptr);
  EXPECT_EQ(test_rnti, pdu->rnti);
  EXPECT_EQ(0, pdu->handle);
}

namespace {

/// PUCCH format with the format type that the UCI PDU of format 0 or 1 reports for it.
struct uci_format_0_1_param {
  pucch_format                          format;
  uci_pucch_pdu_format_0_1::format_type expected;
};

/// Formatter for test params (the default raw byte dump would read the uninitialized padding bytes).
void PrintTo(const uci_format_0_1_param& param, std::ostream* os)
{
  *os << fmt::format("format {}", fmt::underlying(param.format));
}

class uci_indication_builder_format_0_1_fixture : public ::testing::TestWithParam<uci_format_0_1_param>
{};

/// PUCCH format with the format type that the UCI PDU of format 2, 3 or 4 reports for it.
struct uci_format_2_3_4_param {
  pucch_format                            format;
  uci_pucch_pdu_format_2_3_4::format_type expected;
};

/// Formatter for test params (the default raw byte dump would read the uninitialized padding bytes).
void PrintTo(const uci_format_2_3_4_param& param, std::ostream* os)
{
  *os << fmt::format("format {}", fmt::underlying(param.format));
}

class uci_indication_builder_format_2_3_4_fixture : public ::testing::TestWithParam<uci_format_2_3_4_param>
{};

} // namespace

TEST_P(uci_indication_builder_format_0_1_fixture, add_pucch_pdu_selects_the_pdu_and_stores_the_format)
{
  uci_indication         msg;
  uci_indication_builder builder(msg);

  builder.add_format_0_1_pucch_pdu().set_ue_specific_parameters(test_rnti).set_format(GetParam().format);

  const auto* pdu = std::get_if<uci_pucch_pdu_format_0_1>(&msg.pdu);
  ASSERT_NE(pdu, nullptr);
  EXPECT_EQ(test_rnti, pdu->rnti);
  EXPECT_EQ(0, pdu->handle);
  EXPECT_EQ(GetParam().expected, pdu->pucch_format);
}

INSTANTIATE_TEST_SUITE_P(
    pucch_formats,
    uci_indication_builder_format_0_1_fixture,
    ::testing::Values(uci_format_0_1_param{.format   = pucch_format::FORMAT_0,
                                           .expected = uci_pucch_pdu_format_0_1::format_type::format_0},
                      uci_format_0_1_param{.format   = pucch_format::FORMAT_1,
                                           .expected = uci_pucch_pdu_format_0_1::format_type::format_1}),
    [](const ::testing::TestParamInfo<uci_format_0_1_param>& param_info) {
      return fmt::format("format_{}", fmt::underlying(param_info.param.format));
    });

TEST_P(uci_indication_builder_format_2_3_4_fixture, add_pucch_pdu_selects_the_pdu_and_stores_the_format)
{
  uci_indication         msg;
  uci_indication_builder builder(msg);

  builder.add_format_2_3_4_pucch_pdu().set_ue_specific_parameters(test_rnti).set_format(GetParam().format);

  const auto* pdu = std::get_if<uci_pucch_pdu_format_2_3_4>(&msg.pdu);
  ASSERT_NE(pdu, nullptr);
  EXPECT_EQ(test_rnti, pdu->rnti);
  EXPECT_EQ(0, pdu->handle);
  EXPECT_EQ(GetParam().expected, pdu->pucch_format);
}

INSTANTIATE_TEST_SUITE_P(
    pucch_formats,
    uci_indication_builder_format_2_3_4_fixture,
    ::testing::Values(uci_format_2_3_4_param{.format   = pucch_format::FORMAT_2,
                                             .expected = uci_pucch_pdu_format_2_3_4::format_type::format_2},
                      uci_format_2_3_4_param{.format   = pucch_format::FORMAT_3,
                                             .expected = uci_pucch_pdu_format_2_3_4::format_type::format_3},
                      uci_format_2_3_4_param{.format   = pucch_format::FORMAT_4,
                                             .expected = uci_pucch_pdu_format_2_3_4::format_type::format_4}),
    [](const ::testing::TestParamInfo<uci_format_2_3_4_param>& param_info) {
      return fmt::format("format_{}", fmt::underlying(param_info.param.format));
    });

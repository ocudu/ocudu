// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/fapi/p7/builders/crc_indication_builder.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

namespace {

/// Inputs of the CRC.indication PDU builder.
struct crc_pdu_inputs {
  rnti_t                         rnti;
  harq_id_t                      harq_id;
  bool                           tb_crc_status_ok;
  std::optional<float>           ul_sinr_metric_dB;
  std::optional<phy_time_unit>   timing_advance_offset;
  std::optional<fapi_power_unit> rssi;
  std::optional<fapi_power_unit> rsrp;
};

} // namespace

/// RNTI of the UE that transmitted the transport block.
static constexpr rnti_t test_rnti = to_rnti(0x4601);
/// HARQ process of the transport block.
static constexpr harq_id_t test_harq_id = to_harq_id(5);

/// Returns PDU inputs of a transport block that passed the CRC, with every optional metric present.
static crc_pdu_inputs build_inputs_with_metrics()
{
  return crc_pdu_inputs{.rnti                  = test_rnti,
                        .harq_id               = test_harq_id,
                        .tb_crc_status_ok      = true,
                        .ul_sinr_metric_dB     = 18.5F,
                        .timing_advance_offset = phy_time_unit::from_seconds(1e-6),
                        .rssi                  = fapi_power_unit(-64.F, 0.F, 0.F),
                        .rsrp                  = fapi_power_unit(-100.F, 0.F, 0.F)};
}

/// Returns PDU inputs of a transport block that failed the CRC, without any optional metric.
static crc_pdu_inputs build_inputs_without_metrics()
{
  return crc_pdu_inputs{.rnti                  = test_rnti,
                        .harq_id               = test_harq_id,
                        .tb_crc_status_ok      = false,
                        .ul_sinr_metric_dB     = std::nullopt,
                        .timing_advance_offset = std::nullopt,
                        .rssi                  = std::nullopt,
                        .rsrp                  = std::nullopt};
}

/// Builds a CRC.indication message containing a PDU built from the given inputs.
static crc_indication build_crc_indication(const crc_pdu_inputs& inputs)
{
  crc_indication         msg;
  crc_indication_builder builder(msg);
  builder.set_pdu(inputs.rnti,
                  inputs.harq_id,
                  inputs.tb_crc_status_ok,
                  inputs.ul_sinr_metric_dB,
                  inputs.timing_advance_offset,
                  inputs.rssi,
                  inputs.rsrp);
  return msg;
}

TEST(crc_indication_builder_test, set_slot_stores_the_slot)
{
  slot_point             slot(subcarrier_spacing::kHz30, 100, 15);
  crc_indication         msg;
  crc_indication_builder builder(msg);

  builder.set_slot(slot);

  EXPECT_EQ(slot, msg.slot);
}

TEST(crc_indication_builder_test, pdu_with_all_metrics_stores_every_field)
{
  crc_pdu_inputs inputs = build_inputs_with_metrics();

  crc_indication msg = build_crc_indication(inputs);

  const crc_ind_pdu& pdu = msg.pdu;
  EXPECT_EQ(0, pdu.handle);
  EXPECT_EQ(inputs.rnti, pdu.rnti);
  EXPECT_EQ(inputs.harq_id, pdu.harq_id);
  EXPECT_EQ(inputs.tb_crc_status_ok, pdu.tb_crc_status_ok);
  EXPECT_EQ(inputs.ul_sinr_metric_dB, pdu.ul_sinr_metric_dB);
  EXPECT_EQ(inputs.timing_advance_offset, pdu.timing_advance_offset);
  EXPECT_EQ(inputs.rssi, pdu.rssi);
  EXPECT_EQ(inputs.rsrp, pdu.rsrp);
  EXPECT_FALSE(pdu.rapid.has_value());
}

TEST(crc_indication_builder_test, pdu_without_metrics_leaves_the_metrics_empty)
{
  crc_pdu_inputs inputs = build_inputs_without_metrics();

  crc_indication msg = build_crc_indication(inputs);

  const crc_ind_pdu& pdu = msg.pdu;
  EXPECT_EQ(inputs.rnti, pdu.rnti);
  EXPECT_EQ(inputs.harq_id, pdu.harq_id);
  EXPECT_EQ(inputs.tb_crc_status_ok, pdu.tb_crc_status_ok);
  EXPECT_FALSE(pdu.ul_sinr_metric_dB.has_value());
  EXPECT_FALSE(pdu.timing_advance_offset.has_value());
  EXPECT_FALSE(pdu.rssi.has_value());
  EXPECT_FALSE(pdu.rsrp.has_value());
}

TEST(crc_indication_builder_test, set_rapid_parameter_stores_the_rapid)
{
  static constexpr uint8_t rapid = 42;

  crc_indication         msg;
  crc_indication_builder builder(msg);

  builder.set_rapid_parameter(rapid);

  EXPECT_EQ(rapid, msg.pdu.rapid);
}

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/fapi/p7/builders/rx_data_indication_builder.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

TEST(rx_data_indication_builder_test, set_slot_stores_the_slot)
{
  slot_point                 slot(subcarrier_spacing::kHz120, 600, 40);
  rx_data_indication         msg;
  rx_data_indication_builder builder(msg);

  builder.set_slot(slot);

  EXPECT_EQ(slot, msg.slot);
}

TEST(rx_data_indication_builder_test, set_pdu_references_the_transport_block)
{
  std::array<uint8_t, 5>     transport_block = {1, 2, 3, 4, 5};
  rnti_t                     rnti            = to_rnti(0x4601);
  harq_id_t                  harq_id         = to_harq_id(14);
  rx_data_indication         msg;
  rx_data_indication_builder builder(msg);

  builder.set_pdu(rnti, harq_id, transport_block);

  const rx_data_indication_pdu& pdu = msg.pdu;
  EXPECT_EQ(0, pdu.handle);
  EXPECT_EQ(rnti, pdu.rnti);
  EXPECT_EQ(harq_id, pdu.harq_id);
  EXPECT_FALSE(pdu.rapid.has_value());
  // The PDU points to the given buffer, it does not copy it.
  EXPECT_EQ(transport_block.data(), pdu.transport_block.data());
  EXPECT_EQ(transport_block.size(), pdu.transport_block.size());
}

TEST(rx_data_indication_builder_test, set_rapid_parameter_stores_the_rapid)
{
  static constexpr uint8_t rapid = 42;

  rx_data_indication         msg;
  rx_data_indication_builder builder(msg);

  builder.set_rapid_parameter(rapid);

  EXPECT_EQ(rapid, msg.pdu.rapid);
}

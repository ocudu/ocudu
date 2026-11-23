// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/fapi/p7/builders/tx_data_request_builder.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

TEST(tx_data_request_builder_test, set_slot_stores_the_slot)
{
  slot_point              slot(subcarrier_spacing::kHz120, 100, 20);
  tx_data_request         msg;
  tx_data_request_builder builder(msg);

  builder.set_slot(slot);

  EXPECT_EQ(slot, msg.slot);
  EXPECT_TRUE(msg.pdus.empty());
}

TEST(tx_data_request_builder_test, add_pdu_shares_the_payload_with_the_message)
{
  static constexpr unsigned cw_index = 1;

  std::array<uint8_t, 4>  payload   = {5, 3, 4, 5};
  std::atomic<unsigned>   ref_count = 0;
  tx_data_request         msg;
  tx_data_request_builder builder(msg);

  {
    shared_transport_block buffer(payload, &ref_count);
    builder.add_pdu(cw_index, buffer);
    // The message keeps its own reference to the payload.
    EXPECT_EQ(2, ref_count);
  }

  ASSERT_EQ(1, msg.pdus.size());
  const tx_data_req_pdu& pdu = msg.pdus.front();
  EXPECT_EQ(cw_index, pdu.cw_index);
  EXPECT_EQ(payload.data(), pdu.pdu.get_buffer().data());
  EXPECT_EQ(payload.size(), pdu.pdu.get_buffer().size());
  EXPECT_EQ(1, ref_count);
}

TEST(tx_data_request_builder_test, add_pdu_appends_pdus_in_order)
{
  static constexpr unsigned first_cw_index  = 0;
  static constexpr unsigned second_cw_index = 1;

  std::array<uint8_t, 3>  first_payload  = {1, 2, 3};
  std::array<uint8_t, 2>  second_payload = {4, 5};
  tx_data_request         msg;
  tx_data_request_builder builder(msg);

  builder.add_pdu(first_cw_index, shared_transport_block(first_payload))
      .add_pdu(second_cw_index, shared_transport_block(second_payload));

  ASSERT_EQ(2, msg.pdus.size());
  EXPECT_EQ(first_cw_index, msg.pdus[0].cw_index);
  EXPECT_EQ(first_payload.data(), msg.pdus[0].pdu.get_buffer().data());
  EXPECT_EQ(second_cw_index, msg.pdus[1].cw_index);
  EXPECT_EQ(second_payload.data(), msg.pdus[1].pdu.get_buffer().data());
}

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/fapi/common/error_indication_builder.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

/// Slot in which the PHY reports the error.
static constexpr slot_point test_slot(subcarrier_spacing::kHz30, 198, 15);
/// Slot that the PHY expected to receive.
static constexpr slot_point test_expected_slot(subcarrier_spacing::kHz30, 178, 9);

TEST(error_indication_builder_test, generic_error_carries_the_given_parameters)
{
  error_indication msg =
      build_error_indication(test_slot, message_type_id::dl_tti_request, error_code_id::msg_invalid_state);

  EXPECT_EQ(test_slot, msg.slot);
  EXPECT_EQ(message_type_id::dl_tti_request, msg.message_id);
  EXPECT_EQ(error_code_id::msg_invalid_state, msg.error_code);
  EXPECT_FALSE(msg.expected_slot.has_value());
}

TEST(error_indication_builder_test, out_of_sync_error_carries_the_expected_slot)
{
  error_indication msg =
      build_out_of_sync_error_indication(test_slot, message_type_id::dl_tti_request, test_expected_slot);

  EXPECT_EQ(test_slot, msg.slot);
  EXPECT_EQ(message_type_id::dl_tti_request, msg.message_id);
  EXPECT_EQ(error_code_id::out_of_sync, msg.error_code);
  EXPECT_EQ(test_expected_slot, msg.expected_slot);
}

TEST(error_indication_builder_test, invalid_sfn_error_carries_the_expected_slot)
{
  error_indication msg =
      build_invalid_sfn_error_indication(test_slot, message_type_id::tx_data_request, test_expected_slot);

  EXPECT_EQ(test_slot, msg.slot);
  EXPECT_EQ(message_type_id::tx_data_request, msg.message_id);
  EXPECT_EQ(error_code_id::msg_invalid_sfn, msg.error_code);
  EXPECT_EQ(test_expected_slot, msg.expected_slot);
}

TEST(error_indication_builder_test, slot_error_carries_the_given_message_id)
{
  error_indication msg = build_msg_error_indication(test_slot, message_type_id::ul_tti_request);

  EXPECT_EQ(test_slot, msg.slot);
  EXPECT_EQ(message_type_id::ul_tti_request, msg.message_id);
  EXPECT_EQ(error_code_id::msg_slot_err, msg.error_code);
  EXPECT_FALSE(msg.expected_slot.has_value());
}

TEST(error_indication_builder_test, tx_error_refers_to_the_tx_data_request)
{
  error_indication msg = build_msg_tx_error_indication(test_slot);

  EXPECT_EQ(test_slot, msg.slot);
  EXPECT_EQ(message_type_id::tx_data_request, msg.message_id);
  EXPECT_EQ(error_code_id::msg_tx_err, msg.error_code);
  EXPECT_FALSE(msg.expected_slot.has_value());
}

TEST(error_indication_builder_test, ul_dci_error_refers_to_the_ul_dci_request)
{
  error_indication msg = build_msg_ul_dci_error_indication(test_slot);

  EXPECT_EQ(test_slot, msg.slot);
  EXPECT_EQ(message_type_id::ul_dci_request, msg.message_id);
  EXPECT_EQ(error_code_id::msg_ul_dci_err, msg.error_code);
  EXPECT_FALSE(msg.expected_slot.has_value());
}

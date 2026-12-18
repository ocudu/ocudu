// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "sdap_test.h"

using namespace ocudu;
using namespace ocuup;

/// \brief Test correct creation of SDAP entity
TEST_F(sdap_test, create_new_entity)
{
  ASSERT_NE(sdap, nullptr);
}

/// \brief Test TX without any mapping
TEST_F(sdap_test, test_tx_no_mapping)
{
  const std::array<uint8_t, 4> sdu_buf = {0x00, 0x01, 0x02, 0x03};
  byte_buffer                  sdu     = byte_buffer::create(sdu_buf).value();

  sdap->handle_sdu(sdu.deep_copy().value(), qos_flow_id_t::min);

  EXPECT_TRUE(dl_sink1->pdu_queue.empty());
  EXPECT_TRUE(dl_sink2->pdu_queue.empty());
  EXPECT_TRUE(ul_sink->sdu_queue.empty());
}

/// \brief Test TX with unknown mapping
TEST_F(sdap_test, test_tx_unknown_mapping)
{
  const std::array<uint8_t, 4> sdu_buf = {0x00, 0x01, 0x02, 0x03};
  byte_buffer                  sdu     = byte_buffer::create(sdu_buf).value();

  sdap_config sdap_cfg = {};

  // add different mapping
  sdap->add_mapping(qos_flow_id_t::min, drb_id_t::drb1, sdap_cfg, *dl_sink1);

  sdap->handle_sdu(sdu.deep_copy().value(), qos_flow_id_t::max); // different QFI

  EXPECT_TRUE(dl_sink1->pdu_queue.empty());
  EXPECT_TRUE(dl_sink2->pdu_queue.empty());
}

/// \brief Test TX with known mapping
TEST_F(sdap_test, test_tx_known_mapping)
{
  const std::array<uint8_t, 4> sdu_buf = {0x00, 0x01, 0x02, 0x03};
  byte_buffer                  sdu     = byte_buffer::create(sdu_buf).value();

  sdap_config sdap_cfg = {};

  // add mapping
  sdap->add_mapping(qos_flow_id_t::min, drb_id_t::drb1, sdap_cfg, *dl_sink1);

  sdap->handle_sdu(sdu.deep_copy().value(), qos_flow_id_t::min);

  ASSERT_FALSE(dl_sink1->pdu_queue.empty());
  EXPECT_TRUE(dl_sink2->pdu_queue.empty());
  EXPECT_EQ(dl_sink1->pdu_queue.front(), sdu);
  dl_sink1->pdu_queue.pop();
  EXPECT_TRUE(dl_sink1->pdu_queue.empty());
}

/// \brief Test TX with removed mapping
TEST_F(sdap_test, test_tx_removed_mapping)
{
  const std::array<uint8_t, 4> sdu_buf1 = {0x00, 0x01, 0x02, 0x03};
  byte_buffer                  sdu1     = byte_buffer::create(sdu_buf1).value();
  const std::array<uint8_t, 4> sdu_buf2 = {0x01, 0x02, 0x03, 0x04};
  byte_buffer                  sdu2     = byte_buffer::create(sdu_buf2).value();
  const std::array<uint8_t, 4> sdu_buf3 = {0x02, 0x03, 0x04, 0x05};
  byte_buffer                  sdu3     = byte_buffer::create(sdu_buf3).value();
  const std::array<uint8_t, 4> sdu_buf4 = {0x03, 0x04, 0x05, 0x06};
  byte_buffer                  sdu4     = byte_buffer::create(sdu_buf4).value();

  sdap_config sdap_cfg = {};

  // add mapping
  sdap->add_mapping(qos_flow_id_t::min, drb_id_t::drb1, sdap_cfg, *dl_sink1);
  sdap->add_mapping(qos_flow_id_t::max, drb_id_t::drb2, sdap_cfg, *dl_sink2);

  sdap->handle_sdu(sdu1.deep_copy().value(), qos_flow_id_t::min);
  sdap->handle_sdu(sdu2.deep_copy().value(), qos_flow_id_t::max);

  ASSERT_FALSE(dl_sink1->pdu_queue.empty());
  EXPECT_EQ(dl_sink1->pdu_queue.front(), sdu1);
  dl_sink1->pdu_queue.pop();
  EXPECT_TRUE(dl_sink1->pdu_queue.empty());

  ASSERT_FALSE(dl_sink2->pdu_queue.empty());
  EXPECT_EQ(dl_sink2->pdu_queue.front(), sdu2);
  dl_sink2->pdu_queue.pop();
  EXPECT_TRUE(dl_sink2->pdu_queue.empty());

  sdap->remove_mapping(drb_id_t::drb1);

  sdap->handle_sdu(sdu3.deep_copy().value(), qos_flow_id_t::min);
  sdap->handle_sdu(sdu4.deep_copy().value(), qos_flow_id_t::max);

  EXPECT_TRUE(dl_sink1->pdu_queue.empty());

  ASSERT_FALSE(dl_sink2->pdu_queue.empty());
  EXPECT_EQ(dl_sink2->pdu_queue.front(), sdu4);
  dl_sink2->pdu_queue.pop();
  EXPECT_TRUE(dl_sink2->pdu_queue.empty());
}

/// \brief Test TX with two distinct QFIs mapped to the same DRB
TEST_F(sdap_test, test_tx_two_qfi_same_drb)
{
  const std::array<uint8_t, 4> sdu_buf1 = {0x00, 0x01, 0x02, 0x03};
  byte_buffer                  sdu1     = byte_buffer::create(sdu_buf1).value();
  const std::array<uint8_t, 4> sdu_buf2 = {0x04, 0x05, 0x06, 0x07};
  byte_buffer                  sdu2     = byte_buffer::create(sdu_buf2).value();

  sdap_config sdap_cfg = {};

  ASSERT_TRUE(sdap->add_mapping(qos_flow_id_t::min, drb_id_t::drb1, sdap_cfg, *dl_sink1));
  ASSERT_TRUE(sdap->add_mapping(qos_flow_id_t::max, drb_id_t::drb1, sdap_cfg, *dl_sink2));

  sdap->handle_sdu(sdu1.deep_copy().value(), qos_flow_id_t::min);
  sdap->handle_sdu(sdu2.deep_copy().value(), qos_flow_id_t::max);

  ASSERT_FALSE(dl_sink1->pdu_queue.empty());
  EXPECT_EQ(dl_sink1->pdu_queue.front(), sdu1);
  dl_sink1->pdu_queue.pop();

  ASSERT_FALSE(dl_sink2->pdu_queue.empty());
  EXPECT_EQ(dl_sink2->pdu_queue.front(), sdu2);
  dl_sink2->pdu_queue.pop();

  // RX handler for the shared DRB must still be reachable
  const std::array<uint8_t, 4> pdu_buf = {0x08, 0x09, 0x0a, 0x0b};
  byte_buffer                  pdu     = byte_buffer::create(pdu_buf).value();
  sdap->get_sdap_rx_pdu_handler(drb_id_t::drb1).handle_pdu(pdu.deep_copy().value());
  ASSERT_FALSE(ul_sink->sdu_queue.empty());
  ul_sink->sdu_queue.pop();
}

#ifdef ASSERTS_ENABLED
/// \brief Test RX without any mapping
TEST_F(sdap_test, test_rx_no_mapping)
{
  (void)(::testing::GTEST_FLAG(death_test_style) = "threadsafe");
  // no prior mapping, should trigger an assertion
  ASSERT_DEATH({ sdap->get_sdap_rx_pdu_handler(drb_id_t::drb1); }, "");
}
#endif

#ifdef ASSERTS_ENABLED
/// \brief Test RX with unknown mapping
TEST_F(sdap_test, test_rx_unknown_mapping)
{
  (void)(::testing::GTEST_FLAG(death_test_style) = "threadsafe");

  sdap_config sdap_cfg = {};

  // add different mapping
  sdap->add_mapping(qos_flow_id_t::min, drb_id_t::drb1, sdap_cfg, *dl_sink1);

  // no matching mapping, should trigger an assertion
  ASSERT_DEATH({ sdap->get_sdap_rx_pdu_handler(drb_id_t::drb2); }, "");
}
#endif

/// \brief Test RX with known mapping
TEST_F(sdap_test, test_rx_known_mapping)
{
  const std::array<uint8_t, 4> pdu_buf = {0x00, 0x01, 0x02, 0x03};
  byte_buffer                  pdu     = byte_buffer::create(pdu_buf).value();

  sdap_config sdap_cfg = {};

  // add mapping
  sdap->add_mapping(qos_flow_id_t::min, drb_id_t::drb1, sdap_cfg, *dl_sink1);

  sdap->get_sdap_rx_pdu_handler(drb_id_t::drb1).handle_pdu(pdu.deep_copy().value());

  ASSERT_FALSE(ul_sink->sdu_queue.empty());
  EXPECT_EQ(ul_sink->sdu_queue.front(), pdu);
  ul_sink->sdu_queue.pop();
  EXPECT_TRUE(ul_sink->sdu_queue.empty());
}

TEST_F(sdap_test, end_marker_without_qfi_notifies_each_mapping)
{
  ASSERT_TRUE(sdap->add_mapping(qos_flow_id_t{1}, drb_id_t::drb1, {}, *dl_sink1));
  ASSERT_TRUE(sdap->add_mapping(qos_flow_id_t{2}, drb_id_t::drb1, {}, *dl_sink1));
  ASSERT_TRUE(sdap->add_mapping(qos_flow_id_t{3}, drb_id_t::drb29, {}, *dl_sink2));

  sdap->handle_end_marker_received(std::nullopt);

  EXPECT_EQ(dl_sink1->stop_count, 2U);
  EXPECT_EQ(dl_sink2->stop_count, 1U);
}

TEST_F(sdap_test, end_marker_with_qfi_notifies_only_mapped_drb)
{
  ASSERT_TRUE(sdap->add_mapping(qos_flow_id_t::min, drb_id_t::drb1, {}, *dl_sink1));
  ASSERT_TRUE(sdap->add_mapping(qos_flow_id_t::max, drb_id_t::drb2, {}, *dl_sink2));

  sdap->handle_end_marker_received(qos_flow_id_t::min);

  EXPECT_EQ(dl_sink1->stop_count, 1U);
  EXPECT_EQ(dl_sink2->stop_count, 0U);
}

int main(int argc, char** argv)
{
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

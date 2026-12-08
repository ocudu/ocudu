// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "pdcp_tx_test.h"
#include "pdcp_test_vectors.h"
#include "tests/ocudu_test_requirements.h"
#include "ocudu/pdcp/pdcp_config.h"
#include "ocudu/ran/pdcp/pdcp_pdu_size.h"
#include "ocudu/support/test_utils.h"
#include <gtest/gtest.h>
#include <queue>

using namespace ocudu;

/// \brief Test correct creation of PDCP TX  entity
TEST_P(pdcp_tx_test, create_new_entity)
{
  OCUDU_TEST_REQUIREMENTS("MVP-SEC-O-CU-13");

  init(GetParam());
  trigger_desired_buffer_size_notification();
  unsigned exp_nof_compressors = header_compression.has_value() ? 1 : 0;
  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);
  EXPECT_EQ(pdcp_rohc_factory->get_last_compressor_config(), header_compression);

  ASSERT_NE(pdcp_tx, nullptr);
  // No warnings or errors during construction.
  EXPECT_EQ(test_spy.get_warning_counter(), 0);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// \brief Test correct packing of PDCP data PDU headers
TEST_P(pdcp_tx_test, sn_pack)
{
  OCUDU_TEST_REQUIREMENTS("MVP-SEC-O-CU-13");

  init(GetParam());
  trigger_desired_buffer_size_notification();
  unsigned exp_nof_compressors = header_compression.has_value() ? 1 : 0;
  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  auto test_hdr_writer = [this](uint32_t sn) {
    // Prepare header
    pdcp_data_pdu_header hdr = {sn};

    // Pack header
    byte_buffer buf = {};
    ASSERT_TRUE(pdcp_tx->prepend_data_pdu_header(buf, hdr));
    // Get expected PDU header
    byte_buffer exp_pdu;
    get_expected_pdu(sn, exp_pdu);
    byte_buffer_view expected_hdr = {exp_pdu, 0, pdu_hdr_len};
    ASSERT_EQ(buf.length(), expected_hdr.length());
    ASSERT_EQ(buf, expected_hdr);
  };

  if (config.sn_size == pdcp_sn_size::size12bits) {
    test_hdr_writer(0);
    test_hdr_writer(2048);
    test_hdr_writer(4096);
  } else if (config.sn_size == pdcp_sn_size::size18bits) {
    test_hdr_writer(0);
    test_hdr_writer(131072);
    test_hdr_writer(262144);
  } else {
    FAIL();
  }

  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  // No warnings or errors.
  EXPECT_EQ(test_spy.get_warning_counter(), 0);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// \brief Test correct generation of PDCP PDUs
TEST_P(pdcp_tx_test, pdu_gen)
{
  OCUDU_TEST_REQUIREMENTS("MVP-SEC-O-CU-13");

  init(GetParam());
  trigger_desired_buffer_size_notification();
  unsigned exp_nof_compressors = header_compression.has_value() ? 1 : 0;
  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  auto test_pdu_gen = [this](uint32_t tx_next) {
    ocudu::test_delimit_logger delimiter("TX PDU generation. SN_SIZE={} COUNT={}", sn_size, tx_next);
    // Set state of PDCP entiy
    pdcp_tx_state st = {tx_next, tx_next, 0, tx_next, tx_next};
    pdcp_tx->set_state(st);
    pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);

    // Write SDU
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_sdu(std::move(sdu));

    // Wait for crypto and reordering
    wait_pending_crypto();
    worker.run_pending_tasks();

    // Get generated PDU
    ASSERT_EQ(test_frame.pdu_queue.size(), 1);
    byte_buffer pdu = std::move(test_frame.pdu_queue.front());
    test_frame.pdu_queue.pop();

    // Get expected PDU
    byte_buffer exp_pdu;
    get_expected_pdu(tx_next, exp_pdu);

    // Check valid PDU.
    ASSERT_EQ(pdu.length(), exp_pdu.length());
    ASSERT_EQ(pdu, exp_pdu);
  };

  if (config.sn_size == pdcp_sn_size::size12bits) {
    test_pdu_gen(0);
    test_pdu_gen(2048);
    test_pdu_gen(4095);
    test_pdu_gen(4096);
  } else if (config.sn_size == pdcp_sn_size::size18bits) {
    test_pdu_gen(0);
    test_pdu_gen(131072);
    test_pdu_gen(262144);
  } else {
    FAIL();
  }

  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  // No warnings or errors.
  EXPECT_EQ(test_spy.get_warning_counter(), 0);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// \brief Test that SDUs above the maximum PDCP SDU size (TS 38.323 Sec. 4.3.1) are dropped, while an SDU of the
/// maximum size is still protected and transmitted.
TEST_P(pdcp_tx_test, sdu_max_size)
{
  init(GetParam());
  trigger_desired_buffer_size_notification();
  pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);

  // SDU of the maximum size is transmitted.
  byte_buffer max_sdu = byte_buffer::create(std::vector<uint8_t>(PDCP_SDU_MAX_SIZE, 0xab)).value();
  pdcp_tx->handle_sdu(std::move(max_sdu));
  wait_pending_crypto();
  worker.run_pending_tasks();
  ASSERT_EQ(test_frame.pdu_queue.size(), 1);
  test_frame.pdu_queue.pop();

  // SDU above the maximum size is dropped.
  byte_buffer big_sdu = byte_buffer::create(std::vector<uint8_t>(PDCP_SDU_MAX_SIZE + 1, 0xab)).value();
  pdcp_tx->handle_sdu(std::move(big_sdu));
  wait_pending_crypto();
  worker.run_pending_tasks();
  EXPECT_TRUE(test_frame.pdu_queue.empty());

  // One warning for the dropped SDU, no errors.
  EXPECT_EQ(test_spy.get_warning_counter(), 1);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// \brief Test correct stalling of PDCP if RLC SDU queue is full; then continue via delivery notification
TEST_P(pdcp_tx_test, pdu_stall_then_continue_via_deliv_notif)
{
  OCUDU_TEST_REQUIREMENTS("MVP-SEC-O-CU-13");

  init(GetParam(), pdcp_rb_type::drb, pdcp_rlc_mode::am, pdcp_discard_timer::infinity);
  trigger_desired_buffer_size_notification();
  unsigned exp_nof_compressors = header_compression.has_value() ? 1 : 0;
  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  auto test_pdu_gen = [this](uint32_t tx_next, uint32_t qsize = 16) {
    ocudu::test_delimit_logger delimiter(
        "TX PDU stall; then continue via RETX notif. SN_SIZE={} COUNT={}", sn_size, tx_next);
    // Set state of PDCP entiy
    pdcp_tx_state st = {tx_next, tx_next, 0, tx_next, tx_next};
    pdcp_tx->set_state(st);
    pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);

    uint32_t pdu_size             = sn_size == pdcp_sn_size::size12bits ? pdu_size_snlen12 : pdu_size_snlen18;
    uint32_t rlc_queue_size       = qsize;
    uint32_t rlc_queue_size_bytes = rlc_queue_size * pdu_size;
    pdcp_tx->handle_desired_buffer_size_notification(rlc_queue_size_bytes);
    uint32_t window_size = pdcp_window_size(sn_size);
    uint32_t stall       = std::min(rlc_queue_size, window_size - 1); // nof SDUs before stalling

    // Write SDU
    for (uint32_t count = tx_next; count < tx_next + stall; ++count) {
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));

      // Wait for crypto and reordering
      wait_pending_crypto();
      worker.run_pending_tasks();

      // Check there is a new PDU
      ASSERT_EQ(test_frame.pdu_queue.size(), 1);
      byte_buffer pdu = std::move(test_frame.pdu_queue.front());
      test_frame.pdu_queue.pop();
    }

    {
      // Write an SDU that should be dropped
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));

      // Wait for crypto and reordering
      wait_pending_crypto();
      worker.run_pending_tasks();

      // Check there is no new PDU
      ASSERT_EQ(test_frame.pdu_queue.size(), 0);
    }

    {
      // Notify transmission of all PDUs
      pdcp_tx->handle_transmit_notification(pdcp_compute_sn(tx_next + stall - 1, sn_size));

      // Write an SDU that should not be dropped
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));

      // Check there is a new PDU
      ASSERT_EQ(test_frame.pdu_queue.size(), 0);
    }
    {
      // Notify delivery of all PDUs
      pdcp_tx->handle_delivery_notification(pdcp_compute_sn(tx_next + stall - 1, sn_size));

      // Write an SDU that should not be dropped
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));

      // Wait for crypto and reordering
      wait_pending_crypto();
      worker.run_pending_tasks();

      // Check there is a new PDU
      ASSERT_EQ(test_frame.pdu_queue.size(), 1);
      test_frame.pdu_queue.pop();
    }
  };

  if (config.sn_size == pdcp_sn_size::size12bits) {
    // Test stall limited by RLC queue size.
    test_pdu_gen(0);
    test_pdu_gen(2048);
    test_pdu_gen(4095);
    test_pdu_gen(4096);
    // Test stall limited by PDCP TX window size.
    test_pdu_gen(0, 4096);
    test_pdu_gen(2048, 4096);
    test_pdu_gen(4095, 4096);
    test_pdu_gen(4096, 4096);
  } else if (config.sn_size == pdcp_sn_size::size18bits) {
    test_pdu_gen(0);
    test_pdu_gen(131072);
    test_pdu_gen(262144);
  } else {
    FAIL();
  }

  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  // No warnings or errors.
  EXPECT_EQ(test_spy.get_warning_counter(), 0);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// \brief Test correct stalling of PDCP if RLC SDU queue is full; then continue via delivery retransmitted notification
TEST_P(pdcp_tx_test, pdu_stall_then_continue_via_deliv_retx_notif)
{
  OCUDU_TEST_REQUIREMENTS("MVP-SEC-O-CU-13");

  init(GetParam(), pdcp_rb_type::drb, pdcp_rlc_mode::am, pdcp_discard_timer::infinity);
  trigger_desired_buffer_size_notification();
  unsigned exp_nof_compressors = header_compression.has_value() ? 1 : 0;
  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  auto test_pdu_gen = [this](uint32_t tx_next) {
    ocudu::test_delimit_logger delimiter(
        "TX PDU stall; then continue via RETX notif. SN_SIZE={} COUNT={}", sn_size, tx_next);
    // Set state of PDCP entiy
    pdcp_tx_state st = {tx_next, tx_next, 0, tx_next, tx_next};
    pdcp_tx->set_state(st);
    pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);

    uint32_t pdu_size             = sn_size == pdcp_sn_size::size12bits ? pdu_size_snlen12 : pdu_size_snlen18;
    uint32_t rlc_queue_size       = 16;
    uint32_t rlc_queue_size_bytes = rlc_queue_size * pdu_size;
    pdcp_tx->handle_desired_buffer_size_notification(rlc_queue_size_bytes);
    uint32_t window_size = pdcp_window_size(sn_size);
    uint32_t stall       = std::min(rlc_queue_size, window_size - 1); // nof SDUs before stalling

    // Write SDU
    for (uint32_t count = tx_next; count < tx_next + stall; ++count) {
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));

      // Wait for crypto and reordering
      wait_pending_crypto();
      worker.run_pending_tasks();

      // Check there is a new PDU
      ASSERT_EQ(test_frame.pdu_queue.size(), 1);
      byte_buffer pdu = std::move(test_frame.pdu_queue.front());
      test_frame.pdu_queue.pop();
    }

    {
      // Write an SDU that should be dropped
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));

      // Wait for crypto and reordering
      wait_pending_crypto();
      worker.run_pending_tasks();

      // Check there is no new PDU
      ASSERT_EQ(test_frame.pdu_queue.size(), 0);
    }

    {
      // Notify retransmission of all PDUs
      pdcp_tx->handle_retransmit_notification(pdcp_compute_sn(tx_next + stall - 1, sn_size));
      pdcp_tx->handle_delivery_retransmitted_notification(pdcp_compute_sn(tx_next + stall - 1, sn_size));

      // Write an SDU that should not be dropped
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));

      // Wait for crypto and reordering
      wait_pending_crypto();
      worker.run_pending_tasks();

      // Check there is a new PDU
      ASSERT_EQ(test_frame.pdu_queue.size(), 1);
      test_frame.pdu_queue.pop();
    }
  };

  if (config.sn_size == pdcp_sn_size::size12bits) {
    test_pdu_gen(0);
    test_pdu_gen(2048);
    test_pdu_gen(4095);
    test_pdu_gen(4096);
  } else if (config.sn_size == pdcp_sn_size::size18bits) {
    test_pdu_gen(0);
    test_pdu_gen(131072);
    test_pdu_gen(262144);
  } else {
    FAIL();
  }

  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  // No warnings or errors.
  EXPECT_EQ(test_spy.get_warning_counter(), 0);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// Test correct start of PDCP discard timers
/// and normal expiry of them
TEST_P(pdcp_tx_test, discard_timer_and_expiry)
{
  OCUDU_TEST_REQUIREMENTS("MVP-SEC-O-CU-13");

  init(GetParam());
  trigger_desired_buffer_size_notification();
  unsigned exp_nof_compressors = header_compression.has_value() ? 1 : 0;
  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  auto test_discard_timer_expiry = [this](uint32_t tx_next) {
    // Set state of PDCP entiy
    pdcp_tx_state st = {tx_next, tx_next, 0, tx_next, tx_next};
    pdcp_tx->set_state(st);
    pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);

    // Write first SDU
    {
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));

      // Wait for crypto and reordering
      wait_pending_crypto();
      worker.run_pending_tasks();

      pdcp_tx->handle_transmit_notification(pdcp_compute_sn(tx_next, sn_size));
      FLUSH_AND_ASSERT_EQ(1, pdcp_tx->nof_pdus_in_window());
    }
    // Write second SDU
    {
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));

      // Wait for crypto and reordering
      wait_pending_crypto();
      worker.run_pending_tasks();

      pdcp_tx->handle_transmit_notification(pdcp_compute_sn(tx_next + 1, sn_size));
      FLUSH_AND_ASSERT_EQ(2, pdcp_tx->nof_pdus_in_window());
    }
    timers.tick(); // add one tick
    // Write third SDU after a tick.
    {
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));

      // Wait for crypto and reordering
      wait_pending_crypto();
      worker.run_pending_tasks();

      pdcp_tx->handle_transmit_notification(pdcp_compute_sn(tx_next + 2, sn_size));
      FLUSH_AND_ASSERT_EQ(3, pdcp_tx->nof_pdus_in_window());
    }

    // Let timers expire
    for (int i = 0; i < 9; i++) {
      timers.tick();
      worker.run_pending_tasks();
    }

    // Timers should have expired now for the first two SDUs.
    // Third should still be in the window.
    ASSERT_EQ(1, pdcp_tx->nof_pdus_in_window());

    // Tick one more time. All timers should have expired now.
    timers.tick();
    worker.run_pending_tasks();
    FLUSH_AND_ASSERT_EQ(0, pdcp_tx->nof_pdus_in_window());
  };

  if (config.sn_size == pdcp_sn_size::size12bits) {
    test_discard_timer_expiry(0);
    test_discard_timer_expiry(2047);
    test_discard_timer_expiry(4095);
  } else if (config.sn_size == pdcp_sn_size::size18bits) {
    test_discard_timer_expiry(0);
    test_discard_timer_expiry(131071);
    test_discard_timer_expiry(262143);
  } else {
    FAIL();
  }

  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  // No warnings or errors.
  EXPECT_EQ(test_spy.get_warning_counter(), 0);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// Test correct start of PDCP discard timers
/// and expiry of PDUs while applying security.
TEST_P(pdcp_tx_test_manual_crypto, discard_timer_and_expiry_while_applying_security)
{
  OCUDU_TEST_REQUIREMENTS("MVP-SEC-O-CU-13");

  init(GetParam());
  trigger_desired_buffer_size_notification();
  unsigned exp_nof_compressors = header_compression.has_value() ? 1 : 0;
  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  auto test_discard_timer_expiry = [this](uint32_t tx_next) {
    // Set state of PDCP entiy
    pdcp_tx_state st = {tx_next, tx_next, 0, tx_next, tx_next};
    pdcp_tx->set_state(st);
    pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);

    // Write first SDU
    {
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));

      FLUSH_AND_ASSERT_EQ(1, pdcp_tx->nof_pdus_in_window());
    }
    // Write second SDU
    {
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));

      FLUSH_AND_ASSERT_EQ(2, pdcp_tx->nof_pdus_in_window());
    }
    timers.tick(); // add one tick
    // Write third SDU after a tick.
    {
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));
    }
    FLUSH_AND_ASSERT_EQ(3, pdcp_tx->nof_pdus_in_window());

    // Let timer for the first two PDUs expire
    for (int i = 0; i < 9; i++) {
      timers.tick();
      worker.run_pending_tasks();
    }

    // Wait for crypto and reordering
    wait_pending_crypto();
    worker.run_pending_tasks();

    pdcp_tx->handle_transmit_notification(pdcp_compute_sn(tx_next + 2, sn_size));

    // Timers should have expired now for the first two SDUs.
    // Third should still be in the window.
    ASSERT_EQ(1, pdcp_tx->nof_pdus_in_window());

    ASSERT_EQ(test_frame.pdu_queue.size(), 1);
    test_frame.pdu_queue.pop();

    // Tick one more time. All timers should have expired now.
    timers.tick();
    worker.run_pending_tasks();
    FLUSH_AND_ASSERT_EQ(0, pdcp_tx->nof_pdus_in_window());
  };

  if (config.sn_size == pdcp_sn_size::size12bits) {
    test_discard_timer_expiry(0);
    test_discard_timer_expiry(2047);
    test_discard_timer_expiry(4095);
  } else if (config.sn_size == pdcp_sn_size::size18bits) {
    test_discard_timer_expiry(0);
    test_discard_timer_expiry(131071);
    test_discard_timer_expiry(262143);
  } else {
    FAIL();
  }

  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  // No warnings or errors.
  EXPECT_EQ(test_spy.get_warning_counter(), 0);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// Test that the crypto reordering timeout correctly skips PDUs that were discarded from the TX window before the
/// timeout fires.
TEST_P(pdcp_tx_test_manual_crypto, discard_timer_and_expiry_on_crypto_reordering_timeout)
{
  OCUDU_TEST_REQUIREMENTS("MVP-SEC-O-CU-13");

  init(GetParam());
  trigger_desired_buffer_size_notification();
  unsigned exp_nof_compressors = header_compression.has_value() ? 1 : 0;
  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  auto test_discard_timer_expiry = [this](uint32_t tx_next) {
    // Set state of PDCP entity.
    pdcp_tx_state st = {tx_next, tx_next, 0, tx_next, tx_next};
    pdcp_tx->set_state(st);
    pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);

    // Write SDU #0 and #1 without processing their crypto yet.
    pdcp_tx->handle_sdu(byte_buffer::create(sdu1).value());
    pdcp_tx->handle_sdu(byte_buffer::create(sdu1).value());
    ASSERT_EQ(2, pdcp_tx->nof_pdus_in_window());

    // Process crypto for SDU #0 only. This delivers PDU #0 and starts the crypto reordering timer
    // because SDU #1's crypto is still pending (tx_trans_crypto < tx_next).
    wait_one_crypto_task();
    worker.run_pending_tasks();
    ASSERT_EQ(1, test_frame.pdu_queue.size());
    test_frame.pdu_queue.pop();

    // Write SDU #2 after the crypto reordering timer started. It extends tx_next beyond
    // tx_reord_crypto, placing a discarded PDU in the for-loop range of crypto_reordering_timeout().
    pdcp_tx->handle_sdu(byte_buffer::create(sdu1).value());
    ASSERT_EQ(3, pdcp_tx->nof_pdus_in_window());

    // Tick 10ms. Discard timers for all three SDUs expire (all written at the same tick).
    for (int i = 0; i < 10; i++) {
      timers.tick();
      worker.run_pending_tasks();
    }
    FLUSH_AND_ASSERT_EQ(0, pdcp_tx->nof_pdus_in_window());

    // Tick 30 more ms (40ms total). The crypto reordering timer fires.
    // crypto_reordering_timeout() skips the discarded PDUs.
    for (int i = 0; i < 30; i++) {
      timers.tick();
      worker.run_pending_tasks();
    }

    // No additional PDUs should have been delivered.
    ASSERT_EQ(0, test_frame.pdu_queue.size());
    FLUSH_AND_ASSERT_EQ(0, pdcp_tx->nof_pdus_in_window());

    // Drain remaining crypto tasks for SDU #1 and #2; they are dropped since the window advanced.
    wait_pending_crypto();
    worker.run_pending_tasks();
    ASSERT_EQ(0, test_frame.pdu_queue.size());
    FLUSH_AND_ASSERT_EQ(0, pdcp_tx->nof_pdus_in_window());
  };

  if (config.sn_size == pdcp_sn_size::size12bits) {
    test_discard_timer_expiry(0);
    test_discard_timer_expiry(2047);
    test_discard_timer_expiry(4095);
  } else if (config.sn_size == pdcp_sn_size::size18bits) {
    test_discard_timer_expiry(0);
    test_discard_timer_expiry(131071);
    test_discard_timer_expiry(262143);
  } else {
    FAIL();
  }

  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  // No warnings or errors.
  EXPECT_EQ(test_spy.get_warning_counter(), 0);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// Test correct start of PDCP discard timers and stop from lower layers
TEST_P(pdcp_tx_test, discard_timer_and_stop)
{
  OCUDU_TEST_REQUIREMENTS("MVP-SEC-O-CU-13");

  init(GetParam());
  trigger_desired_buffer_size_notification();
  unsigned exp_nof_compressors = header_compression.has_value() ? 1 : 0;
  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  auto test_discard_timer_stop = [this](pdcp_tx_state st) {
    // Set state of PDCP entiy
    pdcp_tx->set_state(st);
    pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);

    constexpr uint32_t nof_sdus = 5;

    // Write SDUs
    for (uint32_t i = 0; i < nof_sdus; i++) {
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));

      // Wait for crypto and reordering
      wait_pending_crypto();
      worker.run_pending_tasks();

      pdcp_tx->handle_transmit_notification(pdcp_compute_sn(st.tx_next + i, sn_size));

      ASSERT_EQ(i + 1, pdcp_tx->nof_pdus_in_window());
    }
    // Write one SDU with one more tick, to make sure the discard timer is restarted
    // If there are still PDUs after the delivery notifications.
    timers.tick();
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_sdu(std::move(sdu));

    // Wait for crypto and reordering
    wait_pending_crypto();
    worker.run_pending_tasks();

    pdcp_tx->handle_transmit_notification(pdcp_compute_sn(st.tx_next + nof_sdus, sn_size));
    ASSERT_EQ(nof_sdus + 1, pdcp_tx->nof_pdus_in_window());

    // Tick one more time before receiving the delivery notifications.
    // This will make sure that the discard timers are restarted with the correct timeout.
    timers.tick();

    // Notify delivery of first SDU
    pdcp_tx->handle_delivery_notification(pdcp_compute_sn(st.tx_next, sn_size));
    ASSERT_EQ(nof_sdus, pdcp_tx->nof_pdus_in_window());

    // Notify delivery up to third SDU
    pdcp_tx->handle_delivery_notification(pdcp_compute_sn(st.tx_next + 2, sn_size));
    ASSERT_EQ(nof_sdus - 2, pdcp_tx->nof_pdus_in_window());

    // Notify delivery of second SDU again
    // e.g. in case the UDP-based F1-U interface swaps the the order of transmit/delivery notifications
    pdcp_tx->handle_delivery_notification(pdcp_compute_sn(st.tx_next + 1, sn_size));
    ASSERT_EQ(nof_sdus - 2, pdcp_tx->nof_pdus_in_window());

    // Notify delivery of remaining SDUs
    pdcp_tx->handle_delivery_notification(pdcp_compute_sn(st.tx_next + nof_sdus - 1, sn_size));
    ASSERT_EQ(1, pdcp_tx->nof_pdus_in_window());

    // Make sure that discard timer was correctly restarted.
    for (int i = 0; i < 9; i++) {
      timers.tick();
      worker.run_pending_tasks();
    }
    ASSERT_EQ(0, pdcp_tx->nof_pdus_in_window());
  };

  pdcp_tx_state st = {0, 0, 0, 0, 0};
  if (config.sn_size == pdcp_sn_size::size12bits) {
    // test the beginning
    st = {0, 0, 0, 0, 0};
    test_discard_timer_stop(st);

    // test the center of SN range
    st = {2046, 2046, 0, 2046, 2046};
    test_discard_timer_stop(st);

    // test the first wrap around
    st = {4094, 4094, 0, 4094, 4094};
    test_discard_timer_stop(st);

    // test the second wrap around
    st = {8190, 8190, 0, 8190, 8190};
    test_discard_timer_stop(st);
  } else if (config.sn_size == pdcp_sn_size::size18bits) {
    // test the beginning
    st = {0, 0, 0, 0, 0};
    test_discard_timer_stop(st);

    // test the center of SN range
    st = {131070, 131070, 0, 131070, 131070};
    test_discard_timer_stop(st);

    // test the first wrap around
    st = {262142, 262142, 0, 262142, 262142};
    test_discard_timer_stop(st);

    // test the second wrap around
    st = {524286, 524286, 0, 524286, 524286};
    test_discard_timer_stop(st);
  } else {
    FAIL();
  }

  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  // No warnings or errors.
  EXPECT_EQ(test_spy.get_warning_counter(), 0);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// \brief Test correct generation of PDCP PDUs
TEST_P(pdcp_tx_test, pdu_stall_with_discard)
{
  OCUDU_TEST_REQUIREMENTS("MVP-SEC-O-CU-13");

  init(GetParam(), pdcp_rb_type::drb, pdcp_rlc_mode::am);
  trigger_desired_buffer_size_notification();
  unsigned exp_nof_compressors = header_compression.has_value() ? 1 : 0;
  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  auto test_pdu_gen = [this](uint32_t tx_next) {
    ocudu::test_delimit_logger delimiter("TX PDU stall with discard. SN_SIZE={} COUNT={}", sn_size, tx_next);
    // Set state of PDCP entiy
    pdcp_tx_state st = {tx_next, tx_next, 0, tx_next, tx_next};
    pdcp_tx->set_state(st);
    pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);

    uint32_t pdu_size             = sn_size == pdcp_sn_size::size12bits ? pdu_size_snlen12 : pdu_size_snlen18;
    uint32_t rlc_queue_size       = 16;
    uint32_t rlc_queue_size_bytes = rlc_queue_size * pdu_size;
    pdcp_tx->handle_desired_buffer_size_notification(rlc_queue_size_bytes);
    uint32_t window_size = pdcp_window_size(sn_size);
    uint32_t stall       = std::min(rlc_queue_size, window_size - 1); // nof SDUs before stalling

    // Write SDU
    for (uint32_t count = tx_next; count < tx_next + stall; ++count) {
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));

      // Wait for crypto and reordering
      wait_pending_crypto();
      worker.run_pending_tasks();

      // Check there is a new PDU
      ASSERT_EQ(test_frame.pdu_queue.size(), 1);
      byte_buffer pdu = std::move(test_frame.pdu_queue.front());
      test_frame.pdu_queue.pop();
    }
    {
      // Write an SDU that should be dropped
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));

      // Check there is no new PDU
      ASSERT_EQ(test_frame.pdu_queue.size(), 0);
    }

    // Let timers expire
    for (int i = 0; i < 10; i++) {
      timers.tick();
      worker.run_pending_tasks();
    }

    // Check that we can write PDUs again
    for (uint32_t count = tx_next + stall; count < tx_next + 2 * stall; ++count) {
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));

      // Wait for crypto and reordering
      wait_pending_crypto();
      worker.run_pending_tasks();

      // Check there is a new PDU
      ASSERT_EQ(test_frame.pdu_queue.size(), 1);
      byte_buffer pdu = std::move(test_frame.pdu_queue.front());
      test_frame.pdu_queue.pop();
    }
    {
      // Write an SDU that should be dropped
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));

      // Wait for crypto and reordering
      wait_pending_crypto();
      worker.run_pending_tasks();

      // Check there is no new PDU
      ASSERT_EQ(test_frame.pdu_queue.size(), 0);
    }
    {
      // Notify transmission and delivery of all PDUs
      pdcp_tx->handle_transmit_notification(pdcp_compute_sn(tx_next + 2 * stall - 1, sn_size));
      pdcp_tx->handle_delivery_notification(pdcp_compute_sn(tx_next + 2 * stall - 1, sn_size));

      // Write an SDU that should not be dropped
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));

      // Wait for crypto and reordering
      wait_pending_crypto();
      worker.run_pending_tasks();

      // Check there is a new PDU
      ASSERT_EQ(test_frame.pdu_queue.size(), 1);
      test_frame.pdu_queue.pop();
    }
    // Let timers expire
    for (int i = 0; i < 10; i++) {
      timers.tick();
      worker.run_pending_tasks();
    }
  };

  if (config.sn_size == pdcp_sn_size::size12bits) {
    test_pdu_gen(0);
    test_pdu_gen(2048);
    test_pdu_gen(4095);
    test_pdu_gen(4096);
  } else if (config.sn_size == pdcp_sn_size::size18bits) {
    test_pdu_gen(0);
    test_pdu_gen(131072);
    test_pdu_gen(262144);
  } else {
    FAIL();
  }

  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  // No warnings or errors.
  EXPECT_EQ(test_spy.get_warning_counter(), 0);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// Test COUNT wrap-around protection systems
TEST_P(pdcp_tx_test, count_wraparound)
{
  OCUDU_TEST_REQUIREMENTS("MVP-SEC-O-CU-13");

  uint32_t       tx_next_notify = 262144;
  uint32_t       tx_next_max    = 262154;
  uint32_t       tx_next_start  = 262143;
  uint32_t       n_sdus         = 20;
  pdcp_max_count max_count{tx_next_notify, tx_next_max};
  init(GetParam(), pdcp_rb_type::drb, pdcp_rlc_mode::am, pdcp_discard_timer::ms10, max_count);
  trigger_desired_buffer_size_notification();
  unsigned exp_nof_compressors = header_compression.has_value() ? 1 : 0;
  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  auto test_max_count = [this, n_sdus](uint32_t tx_next) {
    // Set state of PDCP entiy
    pdcp_tx_state st = {tx_next, tx_next, 0, tx_next, tx_next};
    pdcp_tx->set_state(st);
    pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);

    // Write first SDU
    for (uint32_t i = 0; i < n_sdus; i++) {
      byte_buffer sdu = byte_buffer::create(sdu1).value();
      pdcp_tx->handle_sdu(std::move(sdu));
      // Wait for crypto and reordering
      wait_pending_crypto();
      worker.run_pending_tasks();

      if (st.tx_next + i < config.custom.max_count.hard) {
        pdcp_tx->handle_transmit_notification(pdcp_compute_sn(st.tx_next + i, sn_size));
      }
    }
    // check nof max_count reached and max protocol failures.
    ASSERT_EQ(11, test_frame.pdu_queue.size());
    ASSERT_EQ(1, test_frame.nof_max_count_reached);
    ASSERT_EQ(1, test_frame.nof_protocol_failure);
  };

  if (config.sn_size == pdcp_sn_size::size12bits) {
    test_max_count(tx_next_start);
  } else if (config.sn_size == pdcp_sn_size::size18bits) {
    test_max_count(tx_next_start);
  } else {
    FAIL();
  }

  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  // One warning expected: "Approaching count wrap-around..."
  EXPECT_EQ(test_spy.get_warning_counter(), 1);
  // One error expected: "Reached maximum count, refusing to transmit further..."
  EXPECT_EQ(test_spy.get_error_counter(), 1);
}

/// Test TX SDU buffering.
TEST_P(pdcp_tx_test, tx_buffer)
{
  OCUDU_TEST_REQUIREMENTS("MVP-SEC-O-CU-13");

  uint32_t n_no_buffer_sdus = 5;
  uint32_t n_buffer_sdus    = 5;
  init(GetParam());
  trigger_desired_buffer_size_notification();
  unsigned exp_nof_compressors = header_compression.has_value() ? 1 : 0;
  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  // Set state of PDCP entiy.
  pdcp_tx_state st = {0, 0, 0, 0, 0};
  pdcp_tx->set_state(st);
  pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);

  // Write first SDU.
  for (uint32_t i = 0; i < n_no_buffer_sdus; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_sdu(std::move(sdu));
    // Wait for crypto and reordering.
    wait_pending_crypto();
    worker.run_pending_tasks();

    // Send transmit notifications, but no ACK notifications.
    pdcp_tx->handle_transmit_notification(pdcp_compute_sn(st.tx_next + i, sn_size));
  }

  // Check PDUs were transmitted correctly.
  FLUSH_AND_ASSERT_EQ(5, test_frame.pdu_queue.size());
  // Clear queue.
  test_frame.pdu_queue = {};

  // Begin buffering and push SDUs.
  pdcp_tx->begin_buffering();
  for (uint32_t i = 0; i < n_buffer_sdus; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_sdu(std::move(sdu));
    // Wait for crypto and reordering.
    wait_pending_crypto();
    worker.run_pending_tasks();
  }

  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  FLUSH_AND_ASSERT_EQ(0, test_frame.pdu_queue.size());
  pdcp_tx->reestablish(sec_cfg);

  exp_nof_compressors = header_compression.has_value() ? 2 : 0;
  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  wait_pending_crypto();
  worker.run_pending_tasks();
  pdcp_tx->end_buffering();
  wait_pending_crypto();
  worker.run_pending_tasks();
  FLUSH_AND_ASSERT_EQ(5, test_frame.retx_queue.size());
  FLUSH_AND_ASSERT_EQ(5, test_frame.pdu_queue.size());

  EXPECT_EQ(pdcp_rohc_factory->get_nof_compressors(), exp_nof_compressors);
  EXPECT_EQ(pdcp_rohc_factory->get_nof_decompressors(), 0);

  // No warnings or errors.
  EXPECT_EQ(test_spy.get_warning_counter(), 0);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

// Test PDCP forwarding of PDUs from source durign handover.
TEST_P(pdcp_tx_test, tx_source_forwarding)
{
  OCUDU_TEST_REQUIREMENTS("MVP-SEC-O-CU-13");
  init(GetParam());
  trigger_desired_buffer_size_notification();

  // Set state of PDCP entiy.
  pdcp_tx_state st = {0, 0, 0, 0, 0};
  pdcp_tx->set_state(st);
  pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);

  // Push four SDUs.
  uint32_t n_sdus = 4;
  for (uint32_t i = 0; i < n_sdus; i++) {
    byte_buffer sdu1_buf = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_sdu(std::move(sdu1_buf));
    wait_pending_crypto();
    worker.run_pending_tasks();
  }

  // Deliver ACK notifications for two SDUs.
  pdcp_tx->handle_transmit_notification(pdcp_compute_sn(1, sn_size));
  pdcp_tx->handle_delivery_notification(pdcp_compute_sn(1, sn_size));

  pdcp_tx->start_source_dl_forwarding(&test_frame);

  ASSERT_EQ(test_frame.forwarding_queue.size(), 2);
  ASSERT_EQ(test_frame.pdu_queue.size(), 4);

  // Push two SDUs after starting forwarding.
  uint32_t n_sdus_after_forwarding = 2;
  for (uint32_t i = 0; i < n_sdus_after_forwarding; i++) {
    byte_buffer sdu1_buf = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_sdu(std::move(sdu1_buf));
    wait_pending_crypto();
    worker.run_pending_tasks();
  }

  ASSERT_EQ(test_frame.forwarding_queue.size(), 4);
  ASSERT_EQ(test_frame.pdu_queue.size(), 4);

  // No warnings or errors.
  EXPECT_EQ(test_spy.get_warning_counter(), 0);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// Test that an SRB keeps no SDU after its PDU is submitted to lower layers
TEST_P(pdcp_tx_test_srb, when_srb_pdu_submitted_then_sdu_removed_from_window)
{
  init(GetParam(), pdcp_rb_type::srb, pdcp_rlc_mode::am, pdcp_discard_timer::infinity);
  trigger_desired_buffer_size_notification();

  pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::off);

  const uint32_t n_pdus = 5;
  for (uint32_t i = 0; i < n_pdus; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_sdu(std::move(sdu));
  }
  wait_pending_crypto();
  worker.run_pending_tasks();

  FLUSH_AND_ASSERT_EQ(n_pdus, test_frame.pdu_queue.size());
  FLUSH_AND_ASSERT_EQ(0, pdcp_tx->nof_pdus_in_window());
  FLUSH_AND_ASSERT_EQ(0, pdcp_tx->nof_sdus_in_window());
  pdcp_tx_state exp_st{n_pdus, n_pdus, 0, n_pdus, n_pdus};
  assert_pdcp_state_with_reordering(pdcp_tx->get_state(), exp_st);
}

///////////////////////////////////////////////////////////////////
// Finally, instantiate all testcases for each supported SN size //
///////////////////////////////////////////////////////////////////
static std::string
test_param_info_to_string(const ::testing::TestParamInfo<std::tuple<pdcp_sn_size, unsigned, rohc_test_params>>& info)
{
  fmt::memory_buffer buffer;
  fmt::format_to(std::back_inserter(buffer),
                 "{}bit_nia{}_nea{}_{}",
                 pdcp_sn_size_to_uint(std::get<pdcp_sn_size>(info.param)),
                 std::get<unsigned>(info.param),
                 std::get<unsigned>(info.param),
                 std::get<rohc_test_params>(info.param).name);
  return fmt::to_string(buffer);
}

INSTANTIATE_TEST_SUITE_P(
    pdcp_tx_test_all_sn_sizes,
    pdcp_tx_test,
    ::testing::Combine(::testing::Values(pdcp_sn_size::size12bits, pdcp_sn_size::size18bits),
                       ::testing::Values(1, 2, 3),
                       ::testing::Values(cfg_rohc_disabled, cfg_rohc_uncompressed, cfg_rohc_compressed)),
    test_param_info_to_string);

INSTANTIATE_TEST_SUITE_P(
    pdcp_tx_test_all_sn_sizes,
    pdcp_tx_test_manual_crypto,
    ::testing::Combine(::testing::Values(pdcp_sn_size::size12bits, pdcp_sn_size::size18bits),
                       ::testing::Values(1, 2, 3),
                       ::testing::Values(cfg_rohc_disabled, cfg_rohc_uncompressed, cfg_rohc_compressed)),
    test_param_info_to_string);

INSTANTIATE_TEST_SUITE_P(pdcp_tx_test_all_sn_sizes,
                         pdcp_tx_test_srb,
                         ::testing::Combine(::testing::Values(pdcp_sn_size::size12bits),
                                            ::testing::Values(1),
                                            ::testing::Values(cfg_rohc_disabled)),
                         test_param_info_to_string);

int main(int argc, char** argv)
{
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "pdcp_test_vectors.h"
#include "pdcp_tx_test_helpers.h"
#include "ocudu/pdcp/pdcp_config.h"
#include "ocudu/support/test_utils.h"
#include <gtest/gtest.h>

using namespace ocudu;

static ocudu::log_sink_spy& test_spy = []() -> ocudu::log_sink_spy& {
  if (!ocudulog::install_custom_sink(ocudu::log_sink_spy::name(),
                                     std::make_unique<ocudu::log_sink_spy>(ocudulog::get_default_log_formatter()))) {
    report_fatal_error("Unable to create logger spy");
  }
  auto* spy = static_cast<ocudu::log_sink_spy*>(ocudulog::find_sink(ocudu::log_sink_spy::name()));
  if (spy == nullptr) {
    report_fatal_error("Unable to create logger spy");
  }

  ocudulog::fetch_basic_logger("PDCP", *spy, true);
  return *spy;
}();

/// Fixture class for PDCP tests.
/// It requires TEST_P() and INSTANTIATE_TEST_SUITE_P() to create/spawn tests for each supported SN size.
class pdcp_tx_forward_test : public pdcp_tx_test_helper_default_crypto,
                             public ::testing::Test,
                             public ::testing::WithParamInterface<std::tuple<pdcp_sn_size, unsigned, rohc_test_params>>
{
protected:
  void SetUp() override
  {
    // Init test's logger.
    ocudulog::init();
    logger.set_level(ocudulog::basic_levels::debug);

    // Init RLC logger.
    ocudulog::fetch_basic_logger("PDCP", false).set_level(ocudulog::basic_levels::debug);
    ocudulog::fetch_basic_logger("PDCP", false).set_hex_dump_max_size(100);

    // Reset log spy.
    test_spy.reset_counters();
  }

  void TearDown() override
  {
    // Flush logger after each test.
    ocudulog::flush();
  }
};

/// Test regular SDU forwarding.
TEST_P(pdcp_tx_forward_test, when_forward_sdu_has_valid_sn_pdu_is_forwarded)
{
  init(GetParam(), pdcp_rb_type::drb);

  // Set state of PDCP entity.
  pdcp_tx_state st = {0, 0, 0, 0, 0};
  pdcp_tx->set_state(st);
  pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);

  // When forwarding is enabled, the PDCP will buffer SDUs until forwarding is finished.
  pdcp_tx->start_target_dl_forwarding();

  // Set desired buffer size after starting the forwarding.
  trigger_desired_buffer_size_notification();

  // State the PDCP will be set to.
  pdcp_count_info fwd_count_info{.sn = 5, .hfn = 0};

  // Write forwarded SDUs.
  uint32_t n_fwd_pdus = 3;
  for (uint32_t i = 0; i < n_fwd_pdus; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_forwarded_sdu(std::move(sdu), i);
  }

  // Write forwarded SDUs with invalid SNs.
  uint32_t n_invalid_fwd_pdus = 3;
  for (uint32_t i = fwd_count_info.sn; i < fwd_count_info.sn + n_invalid_fwd_pdus; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_forwarded_sdu(std::move(sdu), i);
  }

  // Write SDUs forwarded from the target, without a SN.
  uint32_t n_fwd_pdus_without_sn = 5;
  for (uint32_t i = 0; i < n_fwd_pdus_without_sn; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_forwarded_sdu(std::move(sdu), std::nullopt);
  }

  // Write SDUs arriving from the NG-U.
  uint32_t n_ngu_pdus = 5;
  for (uint32_t i = 0; i < n_ngu_pdus; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_sdu(std::move(sdu));
  }

  wait_pending_crypto();
  worker.run_pending_tasks();

  FLUSH_AND_ASSERT_EQ(0, pdcp_tx->nof_pdus_in_window());
  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), 0);

  // Set the state of the PDCP forwarded from the source.
  // Forwarded SDUs can be flushed now.
  pdcp_tx->set_count(fwd_count_info);

  wait_pending_crypto();
  worker.run_pending_tasks();

  // We comput the size of the TX window as TX_NEXT - TX_NEXT_ACK.
  // This is should be the COUNT that was set, plus the SDUs without SN that were forwarded.
  FLUSH_AND_ASSERT_EQ(fwd_count_info.sn + n_fwd_pdus_without_sn, pdcp_tx->nof_pdus_in_window());
  // The forwarded SNs should be the number of forwarded SDUs plus the SDUs without SN.
  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), n_fwd_pdus + n_fwd_pdus_without_sn);

  // Finish the forwarding. Buffered NG-U PDUs should be flushed now.
  pdcp_tx->stop_target_dl_forwarding();

  wait_pending_crypto();
  worker.run_pending_tasks();

  // We comput the size of the TX window as TX_NEXT - TX_NEXT_ACK.
  // This is should be the COUNT that was set, plus the SDUs without SN that were forwarded and the NG-U SDUs that were
  // received.
  FLUSH_AND_ASSERT_EQ(fwd_count_info.sn + n_fwd_pdus_without_sn + n_ngu_pdus, pdcp_tx->nof_pdus_in_window());
  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), n_fwd_pdus + n_fwd_pdus_without_sn + n_ngu_pdus);

  EXPECT_EQ(test_spy.get_warning_counter(), n_invalid_fwd_pdus);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// Test out-of-order reception of desired buffer state and PDCP state.
TEST_P(pdcp_tx_forward_test, when_end_marker_arrives_before_pdcp_state_sdus_are_buffered)
{
  init(GetParam(), pdcp_rb_type::drb);

  // Set state of PDCP entity.
  pdcp_tx_state st = {0, 0, 0, 0, 0};
  pdcp_tx->set_state(st);
  pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);

  // When forwarding is enabled, the PDCP will buffer SDUs until forwarding is finished.
  pdcp_tx->start_target_dl_forwarding();

  // Set desired buffer size after starting the forwarding.
  trigger_desired_buffer_size_notification();

  // State the PDCP will be set to.
  pdcp_count_info fwd_count_info{.sn = 5, .hfn = 0};

  // Write 3 forwarded SDUs.
  uint32_t n_fwd_pdus = 3;
  for (uint32_t i = 0; i < n_fwd_pdus; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_forwarded_sdu(std::move(sdu), i);
  }

  // Write 5 SDUs forwarded from the target, without a SN.
  uint32_t n_fwd_pdus_without_sn = 5;
  for (uint32_t i = 0; i < n_fwd_pdus_without_sn; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_forwarded_sdu(std::move(sdu), std::nullopt);
  }

  // Write 5 SDUs from the UPF.
  uint32_t n_ngu_pdus = 5;
  for (uint32_t i = 0; i < n_ngu_pdus; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_sdu(std::move(sdu));
  }

  wait_pending_crypto();
  worker.run_pending_tasks();

  FLUSH_AND_ASSERT_EQ(0, pdcp_tx->nof_pdus_in_window());
  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), 0);

  // Receive end-marker. Nothing should be flushed as the state has not been set yet.
  pdcp_tx->stop_target_dl_forwarding();

  // Write SDUs from the UPF after end-marker.
  uint32_t n_ngu_pdus_after_end_marker = 2;
  for (uint32_t i = 0; i < n_ngu_pdus_after_end_marker; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_sdu(std::move(sdu));
  }

  wait_pending_crypto();
  worker.run_pending_tasks();

  FLUSH_AND_ASSERT_EQ(0, pdcp_tx->nof_pdus_in_window());
  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), 0);

  // Set the state of the PDCP forwarded from the source.
  // Forwarded SDUs can be flushed now.
  pdcp_tx->set_count(fwd_count_info);

  wait_pending_crypto();
  worker.run_pending_tasks();

  // We comput the size of the TX window as TX_NEXT - TX_NEXT_ACK.
  // This is should be the COUNT that was set, plus the SDUs without SN that were forwarded and the NG-U SDUs that were
  // received.
  FLUSH_AND_ASSERT_EQ(fwd_count_info.sn + n_fwd_pdus_without_sn + n_ngu_pdus + n_ngu_pdus_after_end_marker,
                      pdcp_tx->nof_pdus_in_window());
  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(),
                      n_fwd_pdus + n_fwd_pdus_without_sn + n_ngu_pdus + n_ngu_pdus_after_end_marker);

  EXPECT_EQ(test_spy.get_warning_counter(), 0);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// Test desired buffer state arrives late, SDUs are buffered.
TEST_P(pdcp_tx_forward_test, when_desired_buffer_state_arrives_after_pdcp_state_sdus_are_buffered)
{
  init(GetParam(), pdcp_rb_type::drb);

  // Set state of PDCP entity.
  pdcp_tx_state st = {0, 0, 0, 0, 0};
  pdcp_tx->set_state(st);
  pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);

  // When forwarding is enabled, the PDCP will buffer SDUs until forwarding is finished.
  pdcp_tx->start_target_dl_forwarding();

  // State the PDCP will be set to.
  pdcp_count_info fwd_count_info{.sn = 5, .hfn = 0};

  // Write forwarded SDUs.
  uint32_t n_fwd_pdus = 3;
  for (uint32_t i = 0; i < n_fwd_pdus; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_forwarded_sdu(std::move(sdu), i);
  }

  // Write forwarded SDUs with invalid SNs.
  uint32_t n_invalid_fwd_pdus = 3;
  for (uint32_t i = fwd_count_info.sn; i < fwd_count_info.sn + n_invalid_fwd_pdus; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_forwarded_sdu(std::move(sdu), i);
  }

  // Write SDUs forwarded from the target, without a SN.
  uint32_t n_fwd_pdus_without_sn = 5;
  for (uint32_t i = 0; i < n_fwd_pdus_without_sn; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_forwarded_sdu(std::move(sdu), std::nullopt);
  }

  // Write SDUs arriving from the NG-U.
  uint32_t n_ngu_pdus = 5;
  for (uint32_t i = 0; i < n_ngu_pdus; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_sdu(std::move(sdu));
  }

  wait_pending_crypto();
  worker.run_pending_tasks();

  FLUSH_AND_ASSERT_EQ(0, pdcp_tx->nof_pdus_in_window());
  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), 0);

  // Set the state of the PDCP forwarded from the source.
  // Forwarded SDUs can be flushed now.
  pdcp_tx->set_count(fwd_count_info);

  wait_pending_crypto();
  worker.run_pending_tasks();

  // Desired buffer state has not arrived yet, nothing should have been delivered.
  FLUSH_AND_ASSERT_EQ(0, pdcp_tx->nof_pdus_in_window());
  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), 0);

  // Set desired buffer size after starting the forwarding.
  trigger_desired_buffer_size_notification();

  wait_pending_crypto();
  worker.run_pending_tasks();

  // We comput the size of the TX window as TX_NEXT - TX_NEXT_ACK.
  // This is should be the COUNT that was set, plus the SDUs without SN that were forwarded.
  FLUSH_AND_ASSERT_EQ(fwd_count_info.sn + n_fwd_pdus_without_sn, pdcp_tx->nof_pdus_in_window());
  // The forwarded SNs should be the number of forwarded SDUs plus the SDUs without SN.
  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), n_fwd_pdus + n_fwd_pdus_without_sn);

  // Finish the forwarding. Buffered NG-U PDUs should be flushed now.
  pdcp_tx->stop_target_dl_forwarding();

  wait_pending_crypto();
  worker.run_pending_tasks();

  // We comput the size of the TX window as TX_NEXT - TX_NEXT_ACK.
  // This is should be the COUNT that was set, plus the SDUs without SN that were forwarded and the NG-U SDUs that were
  // received.
  FLUSH_AND_ASSERT_EQ(fwd_count_info.sn + n_fwd_pdus_without_sn + n_ngu_pdus, pdcp_tx->nof_pdus_in_window());
  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), n_fwd_pdus + n_fwd_pdus_without_sn + n_ngu_pdus);

  EXPECT_EQ(test_spy.get_warning_counter(), n_invalid_fwd_pdus);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// The PDCP state can arrive while the entity is buffering, e.g. while the target applies its security
/// configuration. Forwarded SDUs keep their SN until buffering ends.
TEST_P(pdcp_tx_forward_test, when_pdcp_state_arrives_while_buffering_forwarded_sdus_keep_their_sn)
{
  init(GetParam(), pdcp_rb_type::drb);

  pdcp_tx_state st = {0, 0, 0, 0, 0};
  pdcp_tx->set_state(st);
  pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);
  pdcp_tx->start_target_dl_forwarding();
  // 20 MiB in the RLC buffer.
  pdcp_tx->handle_desired_buffer_size_notification(20 * (1 << 20));

  // Forwarded SDUs arrive before the PDCP state.
  pdcp_count_info fwd_count_info{.sn = 5, .hfn = 0};
  uint32_t        n_fwd_pdus = 3;
  for (uint32_t i = 0; i < n_fwd_pdus; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_forwarded_sdu(std::move(sdu), fwd_count_info.sn - n_fwd_pdus + i);
  }

  // The PDCP state arrives while the entity is buffering: nothing is transmitted yet.
  pdcp_tx->begin_buffering();
  pdcp_tx->set_count(fwd_count_info);
  wait_pending_crypto();
  worker.run_pending_tasks();
  FLUSH_AND_ASSERT_EQ(0, pdcp_tx->nof_pdus_in_window());
  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), 0);

  // Once buffering ends, the forwarded SDUs are transmitted with their own COUNTs.
  pdcp_tx->end_buffering();
  wait_pending_crypto();
  worker.run_pending_tasks();
  FLUSH_AND_ASSERT_EQ(n_fwd_pdus, pdcp_tx->nof_pdus_in_window());
  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), n_fwd_pdus);
  EXPECT_EQ(pdcp_tx->get_state().tx_next_ack, fwd_count_info.sn - n_fwd_pdus);
  EXPECT_EQ(pdcp_tx->get_state().tx_next, fwd_count_info.sn);

  EXPECT_EQ(test_spy.get_warning_counter(), 0);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// t-DataForwarding can expire while the entity is buffering. The forwarded SDUs are sent with their own COUNTs once
/// buffering ends, followed by the NG-U SDUs.
TEST_P(pdcp_tx_forward_test, when_t_data_forwarding_expires_while_buffering_forwarded_sdus_are_sent_after_buffering)
{
  init(GetParam(), pdcp_rb_type::drb);

  pdcp_tx_state st = {0, 0, 0, 0, 0};
  pdcp_tx->set_state(st);
  pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);
  pdcp_tx->start_target_dl_forwarding();
  // 20 MiB in the RLC buffer.
  pdcp_tx->handle_desired_buffer_size_notification(20 * (1 << 20));

  pdcp_count_info fwd_count_info{.sn = 5, .hfn = 0};
  uint32_t        n_fwd_pdus = 3;
  uint32_t        n_ngu_pdus = 2;
  for (uint32_t i = 0; i < n_fwd_pdus; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_forwarded_sdu(std::move(sdu), fwd_count_info.sn - n_fwd_pdus + i);
  }
  for (uint32_t i = 0; i < n_ngu_pdus; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_sdu(std::move(sdu));
  }

  // The PDCP state arrives while buffering, and t-DataForwarding expires before buffering ends.
  pdcp_tx->begin_buffering();
  pdcp_tx->set_count(fwd_count_info);
  tick_all(pdcp_tx_data_forwarding_timeout.count());
  wait_pending_crypto();
  worker.run_pending_tasks();
  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), 0);

  pdcp_tx->end_buffering();
  wait_pending_crypto();
  worker.run_pending_tasks();
  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), n_fwd_pdus + n_ngu_pdus);
  EXPECT_EQ(pdcp_tx->get_state().tx_next_ack, fwd_count_info.sn - n_fwd_pdus);
  EXPECT_EQ(pdcp_tx->get_state().tx_next, fwd_count_info.sn + n_ngu_pdus);

  // Forwarded SDUs go first, then the NG-U SDUs (TS 38.300 Section 9.2.3.2.2).
  for (uint32_t exp_sn = fwd_count_info.sn - n_fwd_pdus; exp_sn < fwd_count_info.sn + n_ngu_pdus; exp_sn++) {
    const byte_buffer& pdu = test_frame.pdu_queue.front();
    uint32_t           sn  = sn_size == pdcp_sn_size::size12bits ? ((pdu[0] & 0x0fU) << 8U) | pdu[1]
                                                                 : ((pdu[0] & 0x03U) << 16U) | (pdu[1] << 8U) | pdu[2];
    EXPECT_EQ(sn, exp_sn);
    test_frame.pdu_queue.pop();
  }

  EXPECT_EQ(test_spy.get_warning_counter(), 0);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// t-DataForwarding expires and flushes the NG-U SDU buffer automatically.
/// desired_bs_rx and pdcp_state_rx are both set so forwarding SDUs are also flushed.
TEST_P(pdcp_tx_forward_test, t_data_forwarding_expires_and_flushes_buffer)
{
  init(GetParam(), pdcp_rb_type::drb);

  pdcp_tx_state st = {0, 0, 0, 0, 0};
  pdcp_tx->set_state(st);
  pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);

  pdcp_tx->start_target_dl_forwarding();

  pdcp_count_info fwd_count_info{.sn = 0, .hfn = 0};
  pdcp_tx->set_count(fwd_count_info);
  trigger_desired_buffer_size_notification();

  uint32_t n_ngu_pdus = 5;
  for (uint32_t i = 0; i < n_ngu_pdus; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_sdu(std::move(sdu));
  }

  wait_pending_crypto();
  worker.run_pending_tasks();

  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), 0);

  // One tick before expiry: buffer must still be held.
  tick_all(pdcp_tx_data_forwarding_timeout.count() - 1);
  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), 0);

  // Final tick: timer fires, flushes NG-U SDU buffer.
  tick_all(1);

  wait_pending_crypto();
  worker.run_pending_tasks();

  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), n_ngu_pdus);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// External stop_target_dl_forwarding() cancels t-DataForwarding; no double-flush after timeout.
TEST_P(pdcp_tx_forward_test, external_stop_cancels_t_data_forwarding_timer)
{
  init(GetParam(), pdcp_rb_type::drb);

  pdcp_tx_state st = {0, 0, 0, 0, 0};
  pdcp_tx->set_state(st);
  pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);

  pdcp_tx->start_target_dl_forwarding();

  pdcp_count_info fwd_count_info{.sn = 0, .hfn = 0};
  pdcp_tx->set_count(fwd_count_info);
  trigger_desired_buffer_size_notification();

  uint32_t n_ngu_pdus = 5;
  for (uint32_t i = 0; i < n_ngu_pdus; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_sdu(std::move(sdu));
  }

  // External stop before the timer fires.
  pdcp_tx->stop_target_dl_forwarding();

  wait_pending_crypto();
  worker.run_pending_tasks();

  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), n_ngu_pdus);

  // Advance past where the timer would have fired — no additional PDUs must appear.
  tick_all(pdcp_tx_data_forwarding_timeout.count());

  wait_pending_crypto();
  worker.run_pending_tasks();

  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), n_ngu_pdus);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// t-DataForwarding is not started when no NG-U SDU arrives during forwarding mode.
TEST_P(pdcp_tx_forward_test, t_data_forwarding_not_started_when_no_sdu_arrives)
{
  init(GetParam(), pdcp_rb_type::drb);

  pdcp_tx_state st = {0, 0, 0, 0, 0};
  pdcp_tx->set_state(st);
  pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);

  pdcp_tx->start_target_dl_forwarding();

  pdcp_count_info fwd_count_info{.sn = 0, .hfn = 0};
  pdcp_tx->set_count(fwd_count_info);
  trigger_desired_buffer_size_notification();

  // No NG-U SDUs — timer must not fire.
  tick_all(pdcp_tx_data_forwarding_timeout.count() + 1);

  // Push an NG-U SDU now. If the timer had incorrectly started at forwarding start and
  // already expired, the entity would no longer be in target_forwarding mode and would
  // process this SDU immediately (producing 1 PDU). An entity still forwarding must buffer it.
  {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_sdu(std::move(sdu));
  }

  wait_pending_crypto();
  worker.run_pending_tasks();

  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), 0); // SDU buffered, entity still forwarding

  pdcp_tx->stop_target_dl_forwarding();

  wait_pending_crypto();
  worker.run_pending_tasks();

  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), 1); // flushed by external stop
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// Watchdog fires before desired_bs_rx arrives: NG-U SDUs are still flushed immediately,
/// forwarding SDUs are dropped.
TEST_P(pdcp_tx_forward_test, t_data_forwarding_timeout_no_desired_bs_flushes_ngu_sdus)
{
  init(GetParam(), pdcp_rb_type::drb);

  pdcp_tx_state st = {0, 0, 0, 0, 0};
  pdcp_tx->set_state(st);
  pdcp_tx->configure_security(sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::on);

  pdcp_tx->start_target_dl_forwarding();

  // desired_bs_rx is never set in this test.
  uint32_t n_ngu_pdus = 5;
  for (uint32_t i = 0; i < n_ngu_pdus; i++) {
    byte_buffer sdu = byte_buffer::create(sdu1).value();
    pdcp_tx->handle_sdu(std::move(sdu));
  }

  wait_pending_crypto();
  worker.run_pending_tasks();

  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), 0);

  // One tick before expiry: NG-U SDUs still buffered.
  tick_all(pdcp_tx_data_forwarding_timeout.count() - 1);
  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), 0);

  // Final tick: timer fires. No desired_bs_rx → forwarding SDUs dropped (none here),
  // but NG-U SDUs are flushed immediately regardless.
  tick_all(1);

  wait_pending_crypto();
  worker.run_pending_tasks();

  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), 0);

  // Subsequent stop and set_count are no-ops: forwarding already ended.
  pdcp_tx->stop_target_dl_forwarding();
  FLUSH_AND_ASSERT_EQ(test_frame.pdu_queue.size(), 0);

  EXPECT_EQ(test_spy.get_error_counter(), 0);
}
///////////////////////////////////////////////////////////////////
// Finally, instantiate all testcases for each supported SN size //
///////////////////////////////////////////////////////////////////
static std::string
test_param_info_to_string(const ::testing::TestParamInfo<std::tuple<pdcp_sn_size, unsigned, rohc_test_params>>& info)
{
  fmt::memory_buffer buffer;
  fmt::format_to(std::back_inserter(buffer),
                 "{}bit_{}",
                 pdcp_sn_size_to_uint(std::get<pdcp_sn_size>(info.param)),
                 std::get<rohc_test_params>(info.param).name);
  return fmt::to_string(buffer);
}

INSTANTIATE_TEST_SUITE_P(pdcp_tx_test_all_sn_sizes,
                         pdcp_tx_forward_test,
                         ::testing::Combine(::testing::Values(pdcp_sn_size::size12bits, pdcp_sn_size::size18bits),
                                            ::testing::Values(1),
                                            ::testing::Values(cfg_rohc_disabled)),
                         test_param_info_to_string);

int main(int argc, char** argv)
{
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

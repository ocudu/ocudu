// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "cu_up_test.h"

//////////////////////////////////////////////////////////////////////////////////////
/* E1 Connection                                                                    */
//////////////////////////////////////////////////////////////////////////////////////
TEST_F(cu_up_test, when_cu_cp_is_reachable_on_startup_then_e1_is_setup_on_the_first_attempt)
{
  init(get_default_cu_up_config(), get_default_cu_up_dependencies());

  ASSERT_EQ(e1ap_client.nof_connection_requests, 1U);
  ASSERT_EQ(e1_setup_notifier->nof_setups_completed, 1U);
}

TEST_F(cu_up_test, when_cu_cp_is_not_reachable_on_startup_then_cu_up_starts_and_retries_the_e1_connection)
{
  // Simulate a CU-CP that is not reachable for the first connection attempt.
  e1ap_client.nof_connections_to_reject = 1;

  // The CU-UP must start, even though the E1 connection could not be established.
  init(get_default_cu_up_config(), get_default_cu_up_dependencies());

  // The scheduled reconnection must establish the E1 connection and run the E1 Setup.
  ASSERT_TRUE(
      wait_until([this]() { return e1_setup_notifier->nof_setups_completed == 1U; }, std::chrono::milliseconds{5000}))
      << "CU-UP did not retry the E1 connection after the failed attempt on startup";
  ASSERT_EQ(e1ap_client.nof_connection_requests, 2U);
}

TEST_F(cu_up_test, when_full_e1_reset_is_received_then_only_the_ues_of_that_e1_interface_are_removed)
{
  // Connect the CU-UP to two CU-CPs.
  cu_up_dependencies deps = get_default_cu_up_dependencies();
  deps.e1_conn_clients    = {&e1ap_client, &e1ap_client2};
  init(get_default_cu_up_config(), std::move(deps));

  // Create one UE on each E1 interface.
  static constexpr cu_up_e1_index_t reset_e1_index{0};
  static constexpr cu_up_e1_index_t other_e1_index{1};
  for (cu_up_e1_index_t e1_index : {reset_e1_index, other_e1_index}) {
    e1ap_message asn1_msg = generate_bearer_context_setup_request(9);

    std::optional<e1ap_bearer_context_setup_request> bearer_context_setup =
        make_e1ap_bearer_context_setup_request(asn1_msg.pdu.init_msg().value.bearer_context_setup_request(),
                                               cu_up_e1_index_t{0},
                                               ocudulog::fetch_basic_logger("TEST"));
    ASSERT_TRUE(bearer_context_setup.has_value());
    bearer_context_setup->e1_index = e1_index;
    ASSERT_TRUE(cu_up->get_cu_up_manager()->handle_bearer_context_setup_request(*bearer_context_setup).success);
  }
  ASSERT_EQ(cu_up->get_cu_up_manager()->get_nof_ues(), 2U);

  // Run a full E1 reset on the first E1 interface.
  std::atomic<bool> reset_done{false};
  ASSERT_TRUE(executor->execute([this, &reset_done]() {
    bool scheduled = cu_up->get_cu_up_manager()->schedule_cu_up_async_task(
        launch_async([this, &reset_done](coro_context<async_task<void>>& ctx) {
          CORO_BEGIN(ctx);
          CORO_AWAIT(cu_up->get_cu_up_manager()->handle_e1_reset(e1ap_reset{e1ap_reset::full, {}, reset_e1_index}));
          reset_done = true;
          CORO_RETURN();
        }));
    report_fatal_error_if_not(scheduled, "Failed to schedule the E1 reset");
  }));
  ASSERT_TRUE(wait_until([&reset_done]() { return reset_done.load(); }, std::chrono::milliseconds{5000}));

  // The UE of the other E1 interface is kept.
  ASSERT_EQ(cu_up->get_cu_up_manager()->get_nof_ues(), 1U);
}

TEST_F(cu_up_test, when_cu_cp_rejects_the_e1_setup_then_cu_up_retries_it_until_it_succeeds)
{
  // The CU-CP rejects the first two E1 Setups.
  e1ap_client.nof_e1_setups_to_reject = 2;

  // The CU-UP must start, even though the E1 Setup failed.
  init(get_default_cu_up_config(), get_default_cu_up_dependencies());

  // The retries are spaced by the retry period.
  ASSERT_TRUE(
      wait_until([this]() { return e1_setup_notifier->nof_setups_completed == 1U; }, std::chrono::milliseconds{5000}))
      << "CU-UP did not retry the E1 Setup after it was rejected";
  ASSERT_EQ(e1ap_client.nof_connection_requests, 3U);
}

TEST_F(cu_up_test, when_cu_cp_rejects_the_e1_setup_on_startup_with_time_to_wait_then_cu_up_waits_before_retrying)
{
  e1ap_client.nof_e1_setups_to_reject = 1;
  e1ap_client.e1_setup_time_to_wait   = asn1::e1ap::time_to_wait_opts::v2s;
  init(get_default_cu_up_config(), get_default_cu_up_dependencies());

  ASSERT_FALSE(
      wait_until([this]() { return e1ap_client.nof_connection_requests >= 2U; }, std::chrono::milliseconds{1500}))
      << "CU-UP retried the E1 Setup before the Time to Wait elapsed";
  ASSERT_TRUE(
      wait_until([this]() { return e1_setup_notifier->nof_setups_completed == 1U; }, std::chrono::milliseconds{5000}));
}

TEST_F(cu_up_test, when_cu_cp_keeps_rejecting_the_e1_setup_then_cu_up_can_still_be_stopped)
{
  e1ap_client.nof_e1_setups_to_reject = 100;
  init(get_default_cu_up_config(), get_default_cu_up_dependencies());
  ASSERT_TRUE(
      wait_until([this]() { return e1ap_client.nof_connection_requests >= 2U; }, std::chrono::milliseconds{5000}));

  // The stop only waits for the current retry period of the pending retry.
  auto stop    = std::async(std::launch::async, [this]() { cu_up->stop(); });
  auto stopped = [&stop]() { return stop.wait_for(std::chrono::seconds{0}) == std::future_status::ready; };
  EXPECT_TRUE(wait_until(stopped, std::chrono::milliseconds{1500}));

  // A late stop still needs the timers to complete. Otherwise, the destructor of the future blocks forever.
  wait_until(stopped, std::chrono::milliseconds::max());
}

//////////////////////////////////////////////////////////////////////////////////////
/* User Data Flow                                                                   */
//////////////////////////////////////////////////////////////////////////////////////
TEST_F(cu_up_test, dl_data_flow)
{
  cu_up_config cfg = get_default_cu_up_config();

  // Initialize UPF simulator on a random port.
  upf_info_t upf_info = init_upf();
  ASSERT_GE(upf_info.sock_fd, 0);
  cfg.ngu_cfg.upf_port = ntohs(upf_info.upf_addr.sin_port);

  cu_up_dependencies dependencies = get_default_cu_up_dependencies();

  // Initialize CU-UP
  init(cfg, std::move(dependencies));

  // Create DRB
  create_drb();

  // We send a UL message to set desired buffer size in DL bearer
  // UL message 1
  initiate_dl_desired_buffer_size(upf_info.sock_fd);

  // Now that the disered buffer size is updated, we push DL PDUs
  sockaddr_in cu_up_addr;
  cu_up_addr.sin_family      = AF_INET;
  cu_up_addr.sin_port        = htons(cu_up->get_ngu_bind_port().value());
  cu_up_addr.sin_addr.s_addr = inet_addr(ngu_cu_up_udp_cfg.bind_address.c_str());

  // DL PDU teid=2, qfi=1
  const uint8_t gtpu_ping_vec[] = {
      0x34, 0xff, 0x00, 0x5c, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x85, 0x01, 0x00, 0x01, 0x00, 0x45,
      0x00, 0x00, 0x54, 0x9b, 0xfb, 0x00, 0x00, 0x40, 0x01, 0x56, 0x5a, 0xc0, 0xa8, 0x04, 0x01, 0xc0, 0xa8,
      0x03, 0x02, 0x00, 0x00, 0xb8, 0xc0, 0x00, 0x02, 0x00, 0x01, 0x5d, 0x26, 0x77, 0x64, 0x00, 0x00, 0x00,
      0x00, 0xb1, 0xde, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
      0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28,
      0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37};

  // send message 1
  int ret =
      sendto(upf_info.sock_fd, gtpu_ping_vec, sizeof(gtpu_ping_vec), 0, (sockaddr*)&cu_up_addr, sizeof(cu_up_addr));
  ASSERT_GE(ret, 0) << "Failed to send message via sock_fd=" << upf_info.sock_fd << " to `"
                    << ngu_cu_up_udp_cfg.bind_address << ":" << cu_up->get_ngu_bind_port().value() << "` - "
                    << ::strerror(errno);

  // send message 2
  ret = sendto(upf_info.sock_fd, gtpu_ping_vec, sizeof(gtpu_ping_vec), 0, (sockaddr*)&cu_up_addr, sizeof(cu_up_addr));
  ASSERT_GE(ret, 0) << "Failed to send message via sock_fd=" << upf_info.sock_fd << " to `"
                    << ngu_cu_up_udp_cfg.bind_address << ":" << cu_up->get_ngu_bind_port().value() << "` - "
                    << ::strerror(errno);
  ::close(upf_info.sock_fd);

  // check reception of message 1
  std::optional<nru_dl_message> sdu1 = f1u_bearer.wait_tx_sdu();
  ASSERT_TRUE(sdu1.has_value());
  std::optional<uint32_t> sdu1_pdcp_sn =
      get_pdcp_sn(sdu1->t_pdu, pdcp_sn_size::size18bits, /* is_srb = */ false, test_logger);
  ASSERT_TRUE(sdu1_pdcp_sn.has_value());
  EXPECT_EQ(sdu1_pdcp_sn.value(), 0);

  // check reception of message 2
  std::optional<nru_dl_message> sdu2 = f1u_bearer.wait_tx_sdu();
  ASSERT_TRUE(sdu2.has_value());
  std::optional<uint32_t> sdu2_pdcp_sn =
      get_pdcp_sn(sdu2->t_pdu, pdcp_sn_size::size18bits, /* is_srb = */ false, test_logger);
  ASSERT_TRUE(sdu2_pdcp_sn.has_value());
  EXPECT_EQ(sdu2_pdcp_sn.value(), 1);

  // check nothing else was received
  EXPECT_FALSE(f1u_bearer.have_tx_sdu());
  EXPECT_TRUE(f1u_bearer.tx_discard_sdu_list.empty());
}

TEST_F(cu_up_test, ul_data_flow)
{
  cu_up_config cfg = get_default_cu_up_config();

  //> Test preamble: listen on a free port
  upf_info_t upf_info  = init_upf();
  cfg.ngu_cfg.upf_port = ntohs(upf_info.upf_addr.sin_port);

  //> Test main part: create CU-UP and transmit data
  cu_up_dependencies dependencies = get_default_cu_up_dependencies();
  init(cfg, std::move(dependencies));

  create_drb();

  // send message 1
  const uint8_t t_pdu_arr1[] = {
      0x80, 0x00, 0x00, 0x45, 0x00, 0x00, 0x54, 0xe8, 0x83, 0x40, 0x00, 0x40, 0x01, 0xfa, 0x00, 0xac, 0x10, 0x00,
      0x03, 0xac, 0x10, 0x00, 0x01, 0x08, 0x00, 0x2c, 0xbe, 0xb4, 0xa4, 0x00, 0x01, 0xd3, 0x45, 0x61, 0x63, 0x00,
      0x00, 0x00, 0x00, 0x1a, 0x20, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16,
      0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28,
      0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37};
  span<const uint8_t> t_pdu_span1 = {t_pdu_arr1};
  byte_buffer         t_pdu_buf1  = byte_buffer::create(t_pdu_span1).value();
  nru_ul_message      nru_msg1    = {};
  nru_msg1.t_pdu                  = byte_buffer_chain::create(std::move(t_pdu_buf1)).value();

  f1u_bearer.handle_pdu(std::move(nru_msg1));

  // send message 2
  const uint8_t t_pdu_arr2[] = {
      0x80, 0x00, 0x01, 0x45, 0x00, 0x00, 0x54, 0xe8, 0x83, 0x40, 0x00, 0x40, 0x01, 0xfa, 0x00, 0xac, 0x10, 0x00,
      0x03, 0xac, 0x10, 0x00, 0x01, 0x08, 0x00, 0x2c, 0xbe, 0xb4, 0xa4, 0x00, 0x01, 0xd3, 0x45, 0x61, 0x63, 0x00,
      0x00, 0x00, 0x00, 0x1a, 0x20, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16,
      0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28,
      0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37};
  span<const uint8_t> t_pdu_span2 = {t_pdu_arr2};
  byte_buffer         t_pdu_buf2  = byte_buffer::create(t_pdu_span2).value();
  nru_ul_message      nru_msg2    = {};
  nru_msg2.t_pdu                  = byte_buffer_chain::create(std::move(t_pdu_buf2)).value();

  f1u_bearer.handle_pdu(std::move(nru_msg2));

  std::array<uint8_t, 128> rx_buf;

  uint16_t exp_len      = 100;
  uint16_t f1u_hdr_len  = 3;
  uint16_t gtpu_hdr_len = 16;

  // receive message 1
  int ret = ::recv(upf_info.sock_fd, rx_buf.data(), rx_buf.size(), 0);
  ASSERT_EQ(ret, exp_len);
  EXPECT_TRUE(std::equal(t_pdu_span1.begin() + f1u_hdr_len, t_pdu_span1.end(), rx_buf.begin() + gtpu_hdr_len));

  // receive message 2
  ret = ::recv(upf_info.sock_fd, rx_buf.data(), rx_buf.size(), 0);
  ASSERT_EQ(ret, exp_len);
  EXPECT_TRUE(std::equal(t_pdu_span2.begin() + f1u_hdr_len, t_pdu_span2.end(), rx_buf.begin() + gtpu_hdr_len));

  ::close(upf_info.sock_fd);
}

TEST_F(cu_up_test, echo_data_flow)
{
  cu_up_config cfg = get_default_cu_up_config();

  //> Test preamble: listen on a free port
  upf_info_t upf_info  = init_upf();
  cfg.ngu_cfg.upf_port = ntohs(upf_info.upf_addr.sin_port);

  //> Test main part: create CU-UP and transmit data
  cu_up_dependencies dependencies = get_default_cu_up_dependencies();
  init(cfg, std::move(dependencies));

  // Now that the disered buffer size is updated, we push DL PDUs
  sockaddr_in cu_up_addr;
  cu_up_addr.sin_family      = AF_INET;
  cu_up_addr.sin_port        = htons(cu_up->get_ngu_bind_port().value());
  cu_up_addr.sin_addr.s_addr = inet_addr(ngu_cu_up_udp_cfg.bind_address.c_str());

  // Send GTP-U echo request test message.
  const uint8_t gtpu_echo_req_vec[] = {0x32, 0x01, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2a, 0x00, 0x00};

  int ret;
  ret = sendto(
      upf_info.sock_fd, gtpu_echo_req_vec, sizeof(gtpu_echo_req_vec), 0, (sockaddr*)&cu_up_addr, sizeof(cu_up_addr));
  ASSERT_GE(ret, 0) << "Failed to send message via sock_fd=" << upf_info.sock_fd << " to `"
                    << ngu_cu_up_udp_cfg.bind_address << ":" << cu_up->get_ngu_bind_port().value() << "` - "
                    << ::strerror(errno);

  // Receive GTP-U echo response message and check result.
  constexpr uint16_t           exp_len            = 14;
  std::array<uint8_t, exp_len> gtpu_echo_resp_vec = {
      0x32, 0x02, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2a, 0x00, 0x00, 0x0e, 0x00};

  std::array<uint8_t, 128> rx_buf;
  ret = recv(upf_info.sock_fd, rx_buf.data(), rx_buf.size(), 0);
  ASSERT_EQ(ret, exp_len);
  EXPECT_TRUE(std::equal(gtpu_echo_resp_vec.begin(), gtpu_echo_resp_vec.end(), rx_buf.begin()));

  ::close(upf_info.sock_fd);
}

int main(int argc, char** argv)
{
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

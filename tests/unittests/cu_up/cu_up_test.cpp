// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "cu_up_test_helpers.h"
#include "lib/cu_up/cu_up_impl.h"
#include "lib/e1ap/cu_up/e1ap_cu_up_asn1_helpers.h"
#include "lib/gtpu/gtpu_teid_pool_impl.h"
#include "ocudu/asn1/e1ap/e1ap.h"
#include "ocudu/ran/pdcp/pdcp_sn_util.h"
#include "ocudu/support/async/async_test_utils.h"
#include "ocudu/support/executors/task_worker.h"
#include "ocudu/support/io/io_broker_factory.h"
#include <arpa/inet.h>
#include <chrono>
#include <future>
#include <gtest/gtest.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace ocudu;
using namespace ocuup;
using namespace asn1::e1ap;

/// This implementation returns back to the E1 interface a dummy CU-UP E1 Setup Response message upon the receival of
/// the CU-UP E1 Setup Request message.
class dummy_cu_cp_handler : public e1_connection_client
{
public:
  std::unique_ptr<e1ap_message_notifier>
  handle_cu_up_connection_request(std::unique_ptr<e1ap_message_notifier> cu_up_rx_pdu_notifier_) override
  {
    class dummy_cu_up_tx_pdu_notifier : public e1ap_message_notifier
    {
    public:
      dummy_cu_up_tx_pdu_notifier(dummy_cu_cp_handler& parent_) : parent(parent_) {}
      ~dummy_cu_up_tx_pdu_notifier() override { parent.cu_up_rx_pdu_notifier.reset(); }

      void on_new_message(const e1ap_message& msg) override
      {
        if (msg.pdu.type() != asn1::e1ap::e1ap_pdu_c::types::init_msg) {
          return;
        }

        if (parent.nof_e1_setups_to_reject > 0 and
            msg.pdu.init_msg().value.type().value ==
                asn1::e1ap::e1ap_elem_procs_o::init_msg_c::types_opts::gnb_cu_up_e1_setup_request) {
          // Reject the E1 Setup.
          // Note: Only the CU-UP thread decrements the counter.
          parent.nof_e1_setups_to_reject--;
          e1ap_message fail;
          fail.pdu.set_unsuccessful_outcome().load_info_obj(ASN1_E1AP_ID_GNB_CU_UP_E1_SETUP);
          auto& setup_fail                   = fail.pdu.unsuccessful_outcome().value.gnb_cu_up_e1_setup_fail();
          setup_fail->transaction_id         = msg.pdu.init_msg().value.gnb_cu_up_e1_setup_request()->transaction_id;
          setup_fail->cause.set_misc().value = cause_misc_opts::unspecified;
          if (parent.e1_setup_time_to_wait.has_value()) {
            setup_fail->time_to_wait_present = true;
            setup_fail->time_to_wait.value   = *parent.e1_setup_time_to_wait;
          }
          parent.cu_up_rx_pdu_notifier->on_new_message(fail);
          return;
        }

        e1ap_message response;
        if (msg.pdu.init_msg().value.type().value ==
            asn1::e1ap::e1ap_elem_procs_o::init_msg_c::types_opts::gnb_cu_up_e1_setup_request) {
          // Generate a dummy CU-UP E1 Setup response message and pass it back to the CU-UP.
          response.pdu.set_successful_outcome();
          response.pdu.successful_outcome().load_info_obj(ASN1_E1AP_ID_GNB_CU_UP_E1_SETUP);

          auto& setup_res = response.pdu.successful_outcome().value.gnb_cu_up_e1_setup_resp();
          // Use the same transaction ID as in the request message.
          setup_res->transaction_id = msg.pdu.init_msg().value.gnb_cu_up_e1_setup_request()->transaction_id;
        } else if (msg.pdu.init_msg().value.type().value ==
                   asn1::e1ap::e1ap_elem_procs_o::init_msg_c::types_opts::e1_release_request) {
          // Generate a dummy E1 Release response message and pass it back to the CU-UP.
          response.pdu.set_successful_outcome();
          response.pdu.successful_outcome().load_info_obj(ASN1_E1AP_ID_E1_RELEASE);

          auto& release_res = response.pdu.successful_outcome().value.e1_release_resp();
          // Use the same transaction ID as in the request message.
          release_res->transaction_id = msg.pdu.init_msg().value.e1_release_request()->transaction_id;
        } else {
          // do nothing
          return;
        }

        // Send response to DU.
        parent.cu_up_rx_pdu_notifier->on_new_message(response);
      }

    private:
      dummy_cu_cp_handler& parent;
    };

    nof_connection_requests++;

    if (nof_connections_to_reject > 0) {
      // Simulate a CU-CP that is not reachable. Dropping the Rx notifier tears the E1 interface down again.
      nof_connections_to_reject--;
      return nullptr;
    }

    cu_up_rx_pdu_notifier = std::move(cu_up_rx_pdu_notifier_);

    return std::make_unique<dummy_cu_up_tx_pdu_notifier>(*this);
  }

  /// Number of connection requests that are rejected before the CU-CP starts accepting them.
  std::atomic<unsigned> nof_connections_to_reject{0};
  /// Number of connection requests received so far.
  std::atomic<unsigned> nof_connection_requests{0};
  /// Number of E1 Setup Requests still to be answered with an E1 Setup Failure.
  std::atomic<unsigned> nof_e1_setups_to_reject{0};
  /// Time to Wait sent in the E1 Setup Failures, if any.
  std::optional<asn1::e1ap::time_to_wait_opts::options> e1_setup_time_to_wait;

private:
  std::unique_ptr<e1ap_message_notifier> cu_up_rx_pdu_notifier;
};

/// Counts the successful E1 Setup procedures.
class dummy_e1_setup_notifier : public cu_up_e1_setup_complete_notifier
{
public:
  void on_e1_setup_complete(byte_buffer req, byte_buffer resp, gnb_cu_up_id_t gnb_cu_up_id) override
  {
    nof_setups_completed++;
  }

  std::atomic<unsigned> nof_setups_completed{0};
};

/// Fixture class for CU-UP test
class cu_up_test : public ::testing::Test
{
protected:
  void SetUp() override
  {
    ocudulog::fetch_basic_logger("TEST").set_level(ocudulog::basic_levels::debug);
    ocudulog::init();

    ocudulog::fetch_basic_logger("CU-UP").set_level(ocudulog::basic_levels::debug);
    ocudulog::fetch_basic_logger("GTPU").set_level(ocudulog::basic_levels::debug);
    ocudulog::fetch_basic_logger("E1AP").set_level(ocudulog::basic_levels::debug);

    // create worker thread and executor
    worker   = std::make_unique<task_worker>("thread", 128, os_thread_realtime_priority::no_realtime());
    executor = make_task_executor_ptr(*worker);

    exec_pool          = std::make_unique<dummy_cu_up_executor_mapper>(executor.get());
    app_timers         = std::make_unique<timer_manager>(256);
    f1u_teid_allocator = std::make_unique<gtpu_teid_pool_impl>(
        16384 * MAX_NOF_PDU_SESSIONS, GTPU_DEFAULT_TEID_RELEASE_LINGER_TIME, *app_timers);
    f1u_gw       = std::make_unique<dummy_f1u_gateway>(f1u_bearer);
    broker       = create_io_broker(io_broker_type::epoll);
    upf_addr_str = "127.0.0.1";

    // Set default UDP configs
    ngu_cu_up_udp_cfg.if_name      = "ngu";
    ngu_cu_up_udp_cfg.bind_port    = 0;           // Random free port selected by the OS.
    ngu_cu_up_udp_cfg.bind_address = "127.0.0.2"; // NG-U bind address

    // Set default UDP configs
    xnu_cu_up_udp_cfg.if_name      = "xnu";
    xnu_cu_up_udp_cfg.bind_port    = 0;           // Random free port selected by the OS.
    xnu_cu_up_udp_cfg.bind_address = "127.0.0.3"; // Xn-U bind address
  }

  static cu_up_config get_default_cu_up_config()
  {
    // create config
    cu_up_config cfg;

    cfg.plmns                   = {"00101"};
    cfg.qos[uint_to_five_qi(9)] = {};

    cfg.ngu_cfg.gtpu_reordering_timer     = std::chrono::milliseconds(0);
    cfg.ngu_cfg.gtpu_rate_limiting_period = std::chrono::milliseconds(100);
    cfg.ngu_cfg.gtpu_queue_size           = 8192;
    cfg.ngu_cfg.gtpu_batch_size           = 256;
    cfg.ngu_cfg.gtpu_ignore_ue_ambr       = false;
    cfg.ngu_cfg.warn_on_drop              = false;

    cfg.xnu_cfg.gtpu_reordering_timer     = std::chrono::milliseconds(0);
    cfg.xnu_cfg.gtpu_rate_limiting_period = std::chrono::milliseconds(100);
    cfg.xnu_cfg.gtpu_queue_size           = 8192;
    cfg.xnu_cfg.gtpu_batch_size           = 256;
    cfg.xnu_cfg.warn_on_drop              = false;

    cfg.statistics_report_period = std::chrono::seconds(1);

    return cfg;
  }

  cu_up_dependencies get_default_cu_up_dependencies()
  {
    auto setup_notifier = std::make_unique<dummy_e1_setup_notifier>();
    e1_setup_notifier   = setup_notifier.get();

    cu_up_dependencies deps{.exec_mapper          = *exec_pool,
                            .f1u_teid_allocator   = *f1u_teid_allocator,
                            .f1u_gateway          = *f1u_gw,
                            .timers               = *app_timers,
                            .ngu_gtpu_pcap        = dummy_pcap,
                            .xnu_gtpu_pcap        = dummy_pcap,
                            .logger               = ocudulog::fetch_basic_logger("TEST"),
                            .pdcp_metric_notifier = nullptr,
                            .e1_conn_clients      = {&e1ap_client},
                            .ngu_gws              = {},
                            .e1_setup_notifier    = std::move(setup_notifier)};
    deps.ngu_gws.push_back(create_udp_gtpu_gateway(ngu_cu_up_udp_cfg, *broker, *executor, *executor));
    deps.xnu_gws.push_back(create_udp_gtpu_gateway(xnu_cu_up_udp_cfg, *broker, *executor, *executor));
    return deps;
  }

  /// Polls \c predicate until it holds or \c timeout of timer time elapses, ticking the timers once per millisecond.
  /// Note: The timeout counts ticks rather than wall-clock time, so that a slow host does not shorten it.
  bool wait_until(const std::function<bool()>& predicate, std::chrono::milliseconds timeout)
  {
    for (auto nof_ticks = timeout.count(); not predicate(); --nof_ticks) {
      if (nof_ticks == 0) {
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
      app_timers->tick();
    }
    return true;
  }

  void init(const cu_up_config& cfg, cu_up_dependencies&& deps)
  {
    auto cfg_copy = cfg;
    cu_up         = std::make_unique<ocuup::cu_up>(cfg_copy, std::move(deps));
    cu_up->start();
  }

  void TearDown() override
  {
    // flush logger after each test
    ocudulog::flush();
  }

  std::unique_ptr<task_worker>                 worker;
  std::unique_ptr<task_executor>               executor;
  std::unique_ptr<dummy_cu_up_executor_mapper> exec_pool;

  std::unique_ptr<timer_manager> app_timers;

  dummy_cu_cp_handler                e1ap_client;
  dummy_cu_cp_handler                e1ap_client2;
  dummy_e1_setup_notifier*           e1_setup_notifier = nullptr;
  dummy_inner_f1u_bearer             f1u_bearer;
  std::unique_ptr<gtpu_teid_pool>    f1u_teid_allocator;
  std::unique_ptr<dummy_f1u_gateway> f1u_gw;
  std::unique_ptr<io_broker>         broker;
  std::unique_ptr<gtpu_gateway>      ngu_gw;
  std::unique_ptr<ocuup::cu_up>      cu_up;
  ocudulog::basic_logger&            test_logger = ocudulog::fetch_basic_logger("TEST");

  udp_network_gateway_config ngu_cu_up_udp_cfg{};
  udp_network_gateway_config xnu_cu_up_udp_cfg{};

  null_dlt_pcap dummy_pcap;

  std::string upf_addr_str;

  void create_drb()
  {
    // Generate BearerContextSetupRequest
    e1ap_message asn1_bearer_context_setup_msg = generate_bearer_context_setup_request(9);

    // Convert to common type
    std::optional<e1ap_bearer_context_setup_request> bearer_context_setup = make_e1ap_bearer_context_setup_request(
        asn1_bearer_context_setup_msg.pdu.init_msg().value.bearer_context_setup_request(),
        cu_up_e1_index_t::min,
        ocudulog::fetch_basic_logger("TEST"));
    ASSERT_TRUE(bearer_context_setup.has_value());
    bearer_context_setup->e1_index = cu_up_e1_index_t{0};

    // Setup bearer
    cu_up->get_cu_up_manager()->handle_bearer_context_setup_request(*bearer_context_setup);
  }

  void initiate_dl_desired_buffer_size(int upf_sock)
  {
    // We send a UL message to set desired buffer size in DL bearer
    // UL message 1
    nru_ul_message nru_msg1     = {};
    const uint8_t  t_pdu_arr1[] = {
        0x80, 0x00, 0x00, 0x45, 0x00, 0x00, 0x54, 0xe8, 0x83, 0x40, 0x00, 0x40, 0x01, 0xfa, 0x00, 0xac, 0x10, 0x00,
        0x03, 0xac, 0x10, 0x00, 0x01, 0x08, 0x00, 0x2c, 0xbe, 0xb4, 0xa4, 0x00, 0x01, 0xd3, 0x45, 0x61, 0x63, 0x00,
        0x00, 0x00, 0x00, 0x1a, 0x20, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16,
        0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28,
        0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37};
    span<const uint8_t> t_pdu_span1  = {t_pdu_arr1};
    byte_buffer         t_pdu_buf1   = byte_buffer::create(t_pdu_span1).value();
    nru_msg1.t_pdu                   = byte_buffer_chain::create(std::move(t_pdu_buf1)).value();
    nru_dl_data_delivery_status ddds = {};
    ddds.desired_buffer_size_for_drb = 1 << 20; // 1MBi RLC SDU queue size
    nru_msg1.data_delivery_status    = ddds;

    f1u_bearer.handle_pdu(std::move(nru_msg1));

    test_logger.info("Waiting UL PDU. This is required to update DDDS");

    // We wait here for the UL PDU to arrive, to make sure the DDDS has been processed.
    // receive message 1
    std::array<uint8_t, 128> rx_buf;
    ::recv(upf_sock, rx_buf.data(), rx_buf.size(), 0);

    test_logger.info("Processed UL PDU. DDDS is updated");
  }

  void create_drb_with_dl_forward_info()
  {
    // Generate BearerContextSetupRequest
    e1ap_message asn1_bearer_context_setup_msg = generate_bearer_context_setup_request(9);

    // Convert to common type
    std::optional<e1ap_bearer_context_setup_request> bearer_context_setup = make_e1ap_bearer_context_setup_request(
        asn1_bearer_context_setup_msg.pdu.init_msg().value.bearer_context_setup_request(),
        cu_up_e1_index_t{0},
        ocudulog::fetch_basic_logger("TEST"));

    bearer_context_setup->direct_forwarding_path_available = true;
    for (e1ap_pdu_session_res_to_setup_item& pdu_session : bearer_context_setup->pdu_session_res_to_setup_list) {
      for (e1ap_drb_to_setup_item_ng_ran& drb_to_setup : pdu_session.drb_to_setup_list_ng_ran) {
        e1ap_data_forwarding_info_request                        data_fwd_req;
        slotted_id_vector<qos_flow_id_t, e1ap_qos_flow_map_item> qos_flows_forwarded_on_fwd_tunnels;
        e1ap_qos_flow_map_item                                   qos_item;
        qos_item.qos_flow_id = uint_to_qos_flow_id(1);
        data_fwd_req.qos_flows_forwarded_on_fwd_tunnels.emplace(qos_item.qos_flow_id, qos_item);
        drb_to_setup.drb_data_forwarding_info_request = data_fwd_req;
      }
    }

    // Setup bearer
    e1ap_bearer_context_setup_response response =
        cu_up->get_cu_up_manager()->handle_bearer_context_setup_request(*bearer_context_setup);
  }

  void set_sn_status()
  {
    // Generate BearerContextSetupRequest
    e1ap_message asn1_bearer_context_mod_msg = generate_bearer_context_modification_request(9, 9, {0, 1});

    // Convert to common type
    e1ap_bearer_context_modification_request bearer_context_modification;
    bearer_context_modification.ue_index = cu_up_ue_index_t{0};

    ocudu::e1ap_ng_ran_bearer_context_mod_request& ng_ran_mod =
        bearer_context_modification.ng_ran_bearer_context_mod_request.emplace();

    e1ap_drb_to_modify_item_ng_ran drb_to_mod;
    drb_to_mod.drb_id                            = drb_id_t{4};
    ocudu::e1ap_pdcp_sn_status_info& status_info = drb_to_mod.pdcp_sn_status_info.emplace();
    status_info.pdcp_status_transfer_dl.pdcp_sn  = 1;
    status_info.pdcp_status_transfer_dl.hfn      = 0;
    status_info.pdcp_status_transfer_ul          = {};

    e1ap_pdu_session_res_to_modify_item pdu_session;
    pdu_session.pdu_session_id = pdu_session_id_t{2};
    pdu_session.drb_to_modify_list_ng_ran.emplace(drb_to_mod.drb_id, drb_to_mod);

    ng_ran_mod.pdu_session_res_to_modify_list.emplace(pdu_session.pdu_session_id, pdu_session);

    // Bearer modification.
    std::atomic<bool> mod_done{false};
    ASSERT_TRUE(executor->execute([this, &mod_done, bearer_context_modification]() {
      bool scheduled = cu_up->get_cu_up_manager()->schedule_cu_up_async_task(
          launch_async([this, &mod_done, bearer_context_modification](coro_context<async_task<void>>& ctx) {
            CORO_BEGIN(ctx);
            CORO_AWAIT(
                cu_up->get_cu_up_manager()->handle_bearer_context_modification_request(bearer_context_modification));
            mod_done = true;
            CORO_RETURN();
          }));
      report_fatal_error_if_not(scheduled, "Failed to schedule the E1 reset");
    }));
    ASSERT_TRUE(wait_until([&mod_done]() { return mod_done.load(); }, std::chrono::milliseconds{5000}));
  }

  struct upf_info_t {
    int         sock_fd = -1;
    sockaddr_in upf_addr;
  };

  upf_info_t init_upf()
  {
    int sock_fd = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock_fd < 0) {
      return {sock_fd, {}};
    }

    int         upf_port = 0; // Random free port selected by the OS: Avoid port conflicts with other tests.
    sockaddr_in upf_addr;
    upf_addr.sin_family      = AF_INET;
    upf_addr.sin_port        = htons(upf_port);
    upf_addr.sin_addr.s_addr = inet_addr(upf_addr_str.c_str());

    int ret = 0;

    ret = ::bind(sock_fd, (sockaddr*)&upf_addr, sizeof(upf_addr));
    if (ret < 0) {
      fmt::print(stderr, "Failed to bind socket to `{}:{}` - {}\n", upf_addr_str, upf_port, ::strerror(errno));
      return {ret, {}};
    }

    // Find out the port that was assigned
    socklen_t upf_addr_len = sizeof(upf_addr);
    ret                    = ::getsockname(sock_fd, (struct sockaddr*)&upf_addr, &upf_addr_len);
    if (ret < 0) {
      fmt::print(stderr, "Failed to read port of socket bound to `{}:0` - {}", upf_addr_str, ::strerror(errno));
      return {ret, {}};
    }
    if (upf_addr_len != sizeof(upf_addr)) {
      fmt::print(stderr, "Mismatching upf_addr_len after ::getsockname()");
      return {-1, {}};
    }
    return {sock_fd, upf_addr};
  }
};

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

TEST_F(cu_up_test, dl_data_forwarding)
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
  create_drb_with_dl_forward_info();

  // We send a UL message to set desired buffer size in DL bearer
  initiate_dl_desired_buffer_size(upf_info.sock_fd);

  // Send GTP-U DL forward message. DL TEID 1 to go to forward tunnel.
  const uint8_t gtpu_ping_vec[] = {
      0x34, 0xff, 0x00, 0x65, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x03, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x45, 0x00, 0x00, 0x00, 0x00, 0x45, 0x00, 0x00, 0x54, 0x9b, 0xfb, 0x00, 0x00, 0x40, 0x01, 0x56, 0x5a, 0xc0,
      0xa8, 0x04, 0x01, 0xc0, 0xa8, 0x03, 0x02, 0x00, 0x00, 0xb8, 0xc0, 0x00, 0x02, 0x00, 0x01, 0x5d, 0x26, 0x77, 0x64,
      0x00, 0x00, 0x00, 0x00, 0xb1, 0xde, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16,
      0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29,
      0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37};

  // Now that the disered buffer size is updated, we push DL PDUs
  sockaddr_in xnu_cu_up_addr;
  xnu_cu_up_addr.sin_family      = AF_INET;
  xnu_cu_up_addr.sin_port        = htons(cu_up->get_xnu_bind_port().value());
  xnu_cu_up_addr.sin_addr.s_addr = inet_addr(xnu_cu_up_udp_cfg.bind_address.c_str());

  int ret;
  ret = sendto(
      upf_info.sock_fd, gtpu_ping_vec, sizeof(gtpu_ping_vec), 0, (sockaddr*)&xnu_cu_up_addr, sizeof(xnu_cu_up_addr));
  ASSERT_GE(ret, 0) << "Failed to send message via sock_fd=" << upf_info.sock_fd << " to `"
                    << ngu_cu_up_udp_cfg.bind_address << ":" << cu_up->get_ngu_bind_port().value() << "` - "
                    << ::strerror(errno);
  test_logger.info("Sent GTP-U SDU to Xn-U interface");

  // Send NG-U SDU. This will also buffered until the end-marker is received.
  sockaddr_in cu_up_addr;
  cu_up_addr.sin_family      = AF_INET;
  cu_up_addr.sin_port        = htons(cu_up->get_ngu_bind_port().value());
  cu_up_addr.sin_addr.s_addr = inet_addr(ngu_cu_up_udp_cfg.bind_address.c_str());

  // DL PDU teid=2, qfi=1
  const uint8_t gtpu_ping_vec2[] = {
      0x34, 0xff, 0x00, 0x5c, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x85, 0x01, 0x00, 0x01, 0x00, 0x45,
      0x00, 0x00, 0x54, 0x9b, 0xfb, 0x00, 0x00, 0x40, 0x01, 0x56, 0x5a, 0xc0, 0xa8, 0x04, 0x01, 0xc0, 0xa8,
      0x03, 0x02, 0x00, 0x00, 0xb8, 0xc0, 0x00, 0x02, 0x00, 0x01, 0x5d, 0x26, 0x77, 0x64, 0x00, 0x00, 0x00,
      0x00, 0xb1, 0xde, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
      0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28,
      0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37};

  // send message 1
  ret = sendto(upf_info.sock_fd, gtpu_ping_vec2, sizeof(gtpu_ping_vec2), 0, (sockaddr*)&cu_up_addr, sizeof(cu_up_addr));
  ASSERT_GE(ret, 0) << "Failed to send message via sock_fd=" << upf_info.sock_fd << " to `"
                    << ngu_cu_up_udp_cfg.bind_address << ":" << cu_up->get_ngu_bind_port().value() << "` - "
                    << ::strerror(errno);

  // Check forwarded PDU is being buffered.
  std::optional<nru_dl_message> empty_pdu = f1u_bearer.wait_tx_sdu();
  ASSERT_FALSE(empty_pdu.has_value());

  // Set the DRB PDCP state with the COUNT from the source.
  // Buffered forwarded PDUs should be flushed now.
  set_sn_status();

  // Check forwarded PDU was sent.
  std::optional<nru_dl_message> fwd_pdu = f1u_bearer.wait_tx_sdu();
  ASSERT_TRUE(fwd_pdu.has_value());

  const uint8_t exp_fwd[] = {
      0x80, 0x00, 0x00, 0x45, 0x00, 0x00, 0x00, 0x00, 0x45, 0x00, 0x00, 0x54, 0x9b, 0xfb, 0x00, 0x00, 0x40, 0x01, 0x56,
      0x5a, 0xc0, 0xa8, 0x04, 0x01, 0xc0, 0xa8, 0x03, 0x02, 0x00, 0x00, 0xb8, 0xc0, 0x00, 0x02, 0x00, 0x01, 0x5d, 0x26,
      0x77, 0x64, 0x00, 0x00, 0x00, 0x00, 0xb1, 0xde, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x11, 0x12, 0x13, 0x14,
      0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27,
      0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37};

  span<const uint8_t> exp_fwd_span = {exp_fwd};
  byte_buffer         exp_fwd_buf  = byte_buffer::create(exp_fwd_span).value();
  ASSERT_EQ(exp_fwd_buf, fwd_pdu->t_pdu);

  // Check NG-U PDU was *not* sent.
  std::optional<nru_dl_message> empty_ngu_pdu = f1u_bearer.wait_tx_sdu();
  ASSERT_FALSE(empty_ngu_pdu.has_value());

  // Send Xn-U end-marker.
  const uint8_t xnu_end_marker[] = {0x30, 0xfe, 0x0, 0x0, 0x0, 0x0, 0x0, 0x1};

  ret = sendto(
      upf_info.sock_fd, xnu_end_marker, sizeof(xnu_end_marker), 0, (sockaddr*)&xnu_cu_up_addr, sizeof(xnu_cu_up_addr));
  ASSERT_GE(ret, 0) << "Failed to send message via sock_fd=" << upf_info.sock_fd << " to `"
                    << ngu_cu_up_udp_cfg.bind_address << ":" << cu_up->get_ngu_bind_port().value() << "` - "
                    << ::strerror(errno);
  test_logger.info("Sent GTP-U SDU to Xn-U interface");

  // Check NG-U PDU was sent.
  std::optional<nru_dl_message> ngu_pdu = f1u_bearer.wait_tx_sdu();
  ASSERT_TRUE(ngu_pdu.has_value());

  const uint8_t exp_ngu[] = {0x80, 0x00, 0x01, 0x45, 0x00, 0x00, 0x54, 0x9b, 0xfb, 0x00, 0x00, 0x40, 0x01, 0x56, 0x5a,
                             0xc0, 0xa8, 0x04, 0x01, 0xc0, 0xa8, 0x03, 0x02, 0x00, 0x00, 0xb8, 0xc0, 0x00, 0x02, 0x00,
                             0x01, 0x5d, 0x26, 0x77, 0x64, 0x00, 0x00, 0x00, 0x00, 0xb1, 0xde, 0x02, 0x00, 0x00, 0x00,
                             0x00, 0x00, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c,
                             0x1d, 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b,
                             0x2c, 0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37};

  span<const uint8_t> exp_ngu_span = {exp_ngu};
  byte_buffer         exp_ngu_buf  = byte_buffer::create(exp_ngu_span).value();
  ASSERT_EQ(exp_ngu_buf, ngu_pdu->t_pdu);
  ::close(upf_info.sock_fd);
}

int main(int argc, char** argv)
{
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

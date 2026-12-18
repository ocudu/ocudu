// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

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

  void create_drb_with_dl_forward_info(bool direct_path)
  {
    // Generate BearerContextSetupRequest
    e1ap_message asn1_bearer_context_setup_msg = generate_bearer_context_setup_request(9);

    // Convert to common type
    std::optional<e1ap_bearer_context_setup_request> bearer_context_setup = make_e1ap_bearer_context_setup_request(
        asn1_bearer_context_setup_msg.pdu.init_msg().value.bearer_context_setup_request(),
        cu_up_e1_index_t{0},
        ocudulog::fetch_basic_logger("TEST"));

    bearer_context_setup->direct_forwarding_path_available = direct_path;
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

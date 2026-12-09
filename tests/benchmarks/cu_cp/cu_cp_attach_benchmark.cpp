// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// \brief Benchmark of the number of UE attaches per second that the CU-CP handles.
///
/// The benchmark connects the CU-CP to an emulated DU, AMF and CU-UP. These peers run on their own thread and answer
/// every CU-CP message at once. A fixed number of UEs is in flight at all times. Each UE runs the RRC Setup, the
/// registration, the setup of one PDU session and the UE Context Release. A new UE starts when a UE completes the
/// release. The attach latency of a UE spans from the Initial UL RRC Message Transfer to the PDU Session Resource Setup
/// Response.
///
/// The CU-CP runs on a strand of a worker pool, like in the CU-CP application. The F1AP, NGAP and E1AP messages are
/// encoded and decoded where the SCTP gateways of the CU-CP application do it: the CU-CP encodes its messages on its
/// own strand, and decodes the peer messages on one strand per peer in the worker pool. The benchmark excludes SCTP.

#include "lib/ngap/ngap_asn1_utils.h"
#include "tests/test_doubles/e1ap/e1ap_cu_cp_test_messages.h"
#include "tests/test_doubles/f1ap/f1ap_test_messages.h"
#include "tests/test_doubles/rrc/rrc_test_messages.h"
#include "tests/unittests/cu_cp/test_helpers.h"
#include "tests/unittests/ngap/ngap_test_messages.h"
#include "ocudu/asn1/e1ap/e1ap_pdu_contents.h"
#include "ocudu/asn1/f1ap/f1ap_pdu_contents_ue.h"
#include "ocudu/asn1/ngap/ngap_pdu_contents.h"
#include "ocudu/cu_cp/cu_cp.h"
#include "ocudu/cu_cp/cu_cp_configuration.h"
#include "ocudu/cu_cp/cu_cp_executor_mapper.h"
#include "ocudu/cu_cp/cu_cp_factory.h"
#include "ocudu/e1ap/common/e1ap_message.h"
#include "ocudu/e1ap/cu_cp/cu_cp_e1_handler.h"
#include "ocudu/f1ap/cu_cp/cu_cp_f1c_handler.h"
#include "ocudu/f1ap/f1ap_message.h"
#include "ocudu/ngap/gateways/n2_connection_client.h"
#include "ocudu/ngap/ngap_message.h"
#include "ocudu/support/executors/strand_executor.h"
#include "ocudu/support/executors/task_worker.h"
#include "ocudu/support/executors/task_worker_pool.h"
#include "ocudu/support/io/io_broker_factory.h"
#include "ocudu/support/io/io_timer_source.h"
#include "ocudu/support/string_parsing_utils.h"
#include "ocudu/support/timers.h"
#include <algorithm>
#include <atomic>
#include <ctime>
#include <future>
#include <getopt.h>
#include <optional>

using namespace ocudu;
using namespace ocucp;

namespace {

/// Parameters of the benchmark.
struct bench_params {
  /// Number of UEs that attach and release.
  unsigned nof_ues = 10000;
  /// Number of UEs in flight at the same time.
  unsigned nof_concurrent_ues = 64;
  /// Number of threads of the worker pool that runs the CU-CP.
  unsigned nof_workers = 4;
  /// Log level of the CU-CP layers.
  ocudulog::basic_levels log_level = ocudulog::basic_levels::warning;
  /// Encode and decode the messages between the CU-CP and the peers.
  bool encode_messages = true;
};

/// Upper limit of the UEs in flight. The byte buffer pool and the task queues are sized for it.
constexpr unsigned max_nof_concurrent_ues = 1024;

/// Time without a completed UE after which the benchmark fails.
/// Must exceed the longest per-UE procedure timeout (rrc_procedure_guard_time_ms = 30s) plus release work.
constexpr std::chrono::seconds stall_timeout{60};

/// Sizes of the task queues of the CU-CP worker pool, the peer thread and the timer thread.
constexpr unsigned cu_cp_pool_queue_size = 4096;
constexpr unsigned peer_queue_size       = 65536;
constexpr unsigned timer_queue_size      = 128;

/// Number of segments of the byte buffer pool. It covers the byte buffers of the maximum number of UEs in flight.
constexpr unsigned byte_buffer_pool_nof_segments = 65536;

/// Number of timers that the timer manager reserves at the start.
constexpr unsigned nof_prereserved_timers = 8192;

/// C-RNTI of the UE in the first UE slot.
constexpr rnti_t first_crnti = to_rnti(0x4601);

/// PDU session, DRB and QoS flow that every UE sets up.
constexpr pdu_session_id_t bench_psi = uint_to_pdu_session_id(1);
constexpr drb_id_t         bench_drb = drb_id_t::drb1;
constexpr qos_flow_id_t    bench_qfi = uint_to_qos_flow_id(1);
constexpr uint16_t         bench_5qi = 9;

void usage(const char* prog, const bench_params& params)
{
  fmt::print("Usage: {} [-U nof_ues] [-C nof_concurrent_ues] [-w nof_workers] [-v level] [-s]\n", prog);
  fmt::print("\t-U Number of UEs that attach and release [Default {}]\n", params.nof_ues);
  fmt::print("\t-C Number of UEs in flight at the same time, at most {} [Default {}]\n",
             max_nof_concurrent_ues,
             params.nof_concurrent_ues);
  fmt::print("\t-w Number of threads of the CU-CP worker pool [Default {}]\n", params.nof_workers);
  fmt::print("\t-v Log level of the CU-CP layers (none, error, warning, info, debug) [Default warning]\n");
  fmt::print("\t-s Send the messages as ASN.1 structs, without encoding\n");
  fmt::print("\t-h Show this message\n");
}

void parse_args(int argc, char** argv, bench_params& params)
{
  // Returns the value of a numeric option. Prints the usage and exits on a value that is not an unsigned integer.
  auto parse_count = [&](const char* value) {
    expected<unsigned, std::string> count = parse_int<unsigned>(value);
    if (not count.has_value()) {
      usage(argv[0], params);
      std::exit(1);
    }
    return count.value();
  };

  int opt = 0;
  while ((opt = getopt(argc, argv, "U:C:w:v:sh")) != -1) {
    switch (opt) {
      case 'U':
        params.nof_ues = parse_count(optarg);
        break;
      case 'C':
        params.nof_concurrent_ues = parse_count(optarg);
        break;
      case 'w':
        params.nof_workers = parse_count(optarg);
        break;
      case 'v': {
        std::optional<ocudulog::basic_levels> level = ocudulog::str_to_basic_level(optarg);
        if (not level.has_value()) {
          usage(argv[0], params);
          std::exit(1);
        }
        params.log_level = *level;
        break;
      }
      case 's':
        params.encode_messages = false;
        break;
      case 'h':
      default:
        usage(argv[0], params);
        std::exit(0);
    }
  }
  if (params.nof_ues == 0 or params.nof_concurrent_ues == 0 or params.nof_concurrent_ues > max_nof_concurrent_ues or
      params.nof_workers == 0) {
    usage(argv[0], params);
    std::exit(1);
  }
}

/// Prints the latency statistics of the samples.
void print_latency(std::string_view name, std::vector<std::chrono::microseconds>& samples)
{
  if (samples.empty()) {
    return;
  }
  std::sort(samples.begin(), samples.end());
  auto percentile = [&samples](double p) {
    return samples[std::min(samples.size() - 1, static_cast<size_t>(p * samples.size()))].count();
  };
  std::chrono::microseconds sum{0};
  for (const auto& sample : samples) {
    sum += sample;
  }
  fmt::print("{} latency [us]: mean={} p50={} p90={} p99={} max={}\n",
             name,
             sum.count() / samples.size(),
             percentile(0.5),
             percentile(0.9),
             percentile(0.99),
             samples.back().count());
}

/// Encodes an F1AP, NGAP or E1AP PDU, like the SCTP gateways of the CU-CP application.
template <typename Pdu>
byte_buffer encode_pdu(const Pdu& pdu)
{
  byte_buffer   buf{byte_buffer::fallback_allocation_tag{}};
  asn1::bit_ref bref(buf);
  report_fatal_error_if_not(asn1::pack(bref, pdu) == asn1::OCUDUASN_SUCCESS, "Failed to encode PDU");
  return buf;
}

/// Decodes an F1AP, NGAP or E1AP message, like the SCTP gateways of the CU-CP application.
template <typename Message>
Message decode_message(const byte_buffer& buf)
{
  Message        msg;
  asn1::cbit_ref bref(buf);
  report_fatal_error_if_not(asn1::unpack(msg.pdu, bref) == asn1::OCUDUASN_SUCCESS, "Failed to decode PDU");
  return msg;
}

/// \brief DU, AMF and CU-UP that answer every CU-CP message at once.
///
/// The CU-CP calls the Rx handlers of the peers from its own executor. The handlers read the UE IDs from the message
/// and run the rest of the handling on the peer thread. Only the peer thread accesses the UE contexts.
class attach_peers final : public n2_connection_client
{
public:
  attach_peers(const bench_params& params_, task_executor& peer_exec_, task_executor& pool_exec) :
    params(params_),
    peer_exec(peer_exec_),
    du_decode_strand(&pool_exec, decode_queue_size),
    amf_decode_strand(&pool_exec, decode_queue_size),
    cu_up_decode_strand(&pool_exec, decode_queue_size),
    ues(params.nof_concurrent_ues)
  {
    // Prepare the RRC Setup Complete of each UE slot. Its NAS PDU holds the slot index, so that the AMF can find the
    // UE of an Initial UE Message.
    rrc_setup_completes.reserve(params.nof_concurrent_ues);
    for (unsigned slot = 0; slot != params.nof_concurrent_ues; ++slot) {
      asn1::rrc_nr::ul_dcch_msg_s msg = test_helpers::create_rrc_setup_complete();
      msg.msg.c1().rrc_setup_complete().crit_exts.rrc_setup_complete().ded_nas_msg.from_string(
          fmt::format("{:08x}", slot));
      rrc_setup_completes.push_back(to_bytes(test_helpers::pack_ul_dcch_msg(msg)));
    }

    attach_latencies.reserve(params.nof_ues);
    cycle_latencies.reserve(params.nof_ues);
  }

  // N2 connection client.
  std::unique_ptr<ngap_message_notifier>
  handle_cu_cp_connection_request(std::unique_ptr<ngap_rx_message_notifier> cu_cp_rx_pdu_notifier) override
  {
    amf_tx_notifier = std::move(cu_cp_rx_pdu_notifier);
    return std::make_unique<amf_rx_notifier>(*this);
  }

  /// Connects the DU to the CU-CP and runs the F1 Setup.
  void connect_du(cu_cp_f1c_handler& f1c_handler)
  {
    du_tx_notifier = f1c_handler.handle_new_du_connection(std::make_unique<du_rx_notifier>(*this));
    report_fatal_error_if_not(du_tx_notifier != nullptr, "The CU-CP rejected the DU connection");
    send_to_cu_cp(test_helpers::generate_f1_setup_request());
    f1_setup_completed.get_future().wait();
  }

  /// Connects the CU-UP to the CU-CP and runs the E1 Setup.
  void connect_cu_up(cu_cp_e1_handler& e1_handler)
  {
    cu_up_tx_notifier = e1_handler.handle_new_cu_up_connection(std::make_unique<cu_up_rx_notifier>(*this));
    report_fatal_error_if_not(cu_up_tx_notifier != nullptr, "The CU-CP rejected the CU-UP connection");
    send_to_cu_cp(generate_valid_cu_up_e1_setup_request());
    e1_setup_completed.get_future().wait();
  }

  /// Releases the notifiers that the peers use to send messages to the CU-CP.
  void disconnect()
  {
    du_tx_notifier.reset();
    cu_up_tx_notifier.reset();
    amf_tx_notifier.reset();
  }

  /// Runs all UEs until the last UE completes the release.
  void run()
  {
    auto start_time = std::chrono::steady_clock::now();
    post([this]() {
      peer_cpu_start_time = get_thread_cpu_time();
      for (unsigned slot = 0, e = std::min(params.nof_ues, params.nof_concurrent_ues); slot != e; ++slot) {
        start_ue(slot);
      }
    });

    // Fail the benchmark when no UE completes within the stall timeout.
    std::future<void> completed     = all_ues_completed.get_future();
    unsigned          last_progress = 0;
    while (completed.wait_for(stall_timeout) != std::future_status::ready) {
      unsigned progress = nof_completed_ues.load(std::memory_order_relaxed);
      if (progress == last_progress) {
        std::promise<void> dumped;
        post([this, &dumped]() {
          print_stalled_ues();
          dumped.set_value();
        });
        dumped.get_future().wait();
        report_fatal_error("No UE completed the release within {}s", stall_timeout.count());
      }
      last_progress = progress;
    }
    duration = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start_time);
  }

  void print_results()
  {
    fmt::print("Duration: {:.3f} s\n", duration.count() / 1e6);
    fmt::print("Attach rate: {:.1f} UEs/s\n", params.nof_ues / (duration.count() / 1e6));
    // A peer thread load close to 100% means that the peers limit the attach rate, not the CU-CP.
    fmt::print("Peer thread load: {:.1f}%\n", 100.0 * peer_cpu_time.count() / duration.count());
    print_latency("Attach", attach_latencies);
    print_latency("Attach and release", cycle_latencies);
  }

private:
  /// Procedure that a UE runs.
  enum class ue_stage { idle, rrc_setup, registration, pdu_session_setup, release };

  struct ue_context {
    ue_stage                              stage           = ue_stage::idle;
    unsigned                              generation      = 0;
    gnb_du_ue_f1ap_id_t                   du_ue_id        = gnb_du_ue_f1ap_id_t::invalid;
    gnb_cu_ue_f1ap_id_t                   cu_ue_id        = gnb_cu_ue_f1ap_id_t::invalid;
    ran_ue_id_t                           ran_ue_id       = ran_ue_id_t::invalid;
    amf_ue_id_t                           amf_ue_id       = amf_ue_id_t::invalid;
    rnti_t                                crnti           = rnti_t::INVALID_RNTI;
    unsigned                              nof_dl_rrc_msgs = 0;
    unsigned                              nof_ul_nas_msgs = 0;
    std::chrono::steady_clock::time_point start_time;
  };

  class du_rx_notifier final : public f1ap_message_notifier
  {
  public:
    explicit du_rx_notifier(attach_peers& parent_) : parent(parent_) {}
    void on_new_message(const f1ap_message& msg) override
    {
      if (parent.params.encode_messages) {
        encode_pdu(msg.pdu);
      }
      parent.handle_f1ap_tx_pdu(msg);
    }

  private:
    attach_peers& parent;
  };

  class amf_rx_notifier final : public ngap_message_notifier
  {
  public:
    explicit amf_rx_notifier(attach_peers& parent_) : parent(parent_) {}
    // The CU-CP waits for the AMF to close the Rx path when it closes the Tx path.
    ~amf_rx_notifier() override { parent.amf_tx_notifier.reset(); }
    [[nodiscard]] bool on_new_message(const ngap_message& msg) override
    {
      if (parent.params.encode_messages) {
        encode_pdu(msg.pdu);
      }
      parent.handle_ngap_tx_pdu(msg);
      return true;
    }

  private:
    attach_peers& parent;
  };

  class cu_up_rx_notifier final : public e1ap_message_notifier
  {
  public:
    explicit cu_up_rx_notifier(attach_peers& parent_) : parent(parent_) {}
    void on_new_message(const e1ap_message& msg) override
    {
      if (parent.params.encode_messages) {
        encode_pdu(msg.pdu);
      }
      parent.handle_e1ap_tx_pdu(msg);
    }

  private:
    attach_peers& parent;
  };

  static std::chrono::microseconds get_thread_cpu_time()
  {
    ::timespec ts = {};
    ::clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return std::chrono::seconds{ts.tv_sec} +
           std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::nanoseconds{ts.tv_nsec});
  }

  static std::vector<uint8_t> to_bytes(const byte_buffer& buf) { return {buf.begin(), buf.end()}; }

  static byte_buffer to_buffer(const std::vector<uint8_t>& bytes) { return byte_buffer::create(bytes).value(); }

  template <typename Task>
  void post(Task&& task)
  {
    report_fatal_error_if_not(peer_exec.execute(std::forward<Task>(task)), "The peer task queue is full");
  }

  /// Gets the UE whose gNB-DU UE F1AP ID and AMF UE NGAP ID are equal to the given value.
  ue_context& get_ue(uint64_t id)
  {
    ue_context& ue = ues[id % params.nof_concurrent_ues];
    report_fatal_error_if_not(to_underlying(ue.du_ue_id) == id, "No UE with id={}", id);
    return ue;
  }

  void start_ue(unsigned slot)
  {
    ue_context& ue = ues[slot];
    // The DU and AMF UE IDs encode the slot and a generation that changes on each reuse of the slot.
    unsigned max_generation = std::numeric_limits<uint32_t>::max() / params.nof_concurrent_ues;
    unsigned generation     = (ue.generation + 1) % max_generation;
    uint64_t id             = static_cast<uint64_t>(generation) * params.nof_concurrent_ues + slot;
    ue                      = ue_context{.stage      = ue_stage::rrc_setup,
                                         .generation = generation,
                                         .du_ue_id   = int_to_gnb_du_ue_f1ap_id(id),
                                         .amf_ue_id  = uint_to_amf_ue_id(id),
                                         .crnti      = to_rnti(to_underlying(first_crnti) + slot),
                                         .start_time = std::chrono::steady_clock::now()};
    ++nof_started_ues;

    send_to_cu_cp(test_helpers::generate_init_ul_rrc_message_transfer(ue.du_ue_id, ue.crnti));
  }

  void complete_ue(ue_context& ue)
  {
    cycle_latencies.push_back(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - ue.start_time));
    ue.stage = ue_stage::idle;

    unsigned nof_completed = nof_completed_ues.fetch_add(1, std::memory_order_relaxed) + 1;
    if (nof_started_ues < params.nof_ues) {
      start_ue(to_underlying(ue.du_ue_id) % params.nof_concurrent_ues);
    } else if (nof_completed == params.nof_ues) {
      peer_cpu_time = get_thread_cpu_time() - peer_cpu_start_time;
      all_ues_completed.set_value();
    }
  }

  void print_stalled_ues() const
  {
    for (unsigned slot = 0; slot != ues.size(); ++slot) {
      const ue_context& ue = ues[slot];
      if (ue.stage != ue_stage::idle) {
        fmt::print("Stalled UE: slot={} du_ue={} stage={} nof_dl_rrc_msgs={} nof_ul_nas_msgs={}\n",
                   slot,
                   to_underlying(ue.du_ue_id),
                   fmt::underlying(ue.stage),
                   ue.nof_dl_rrc_msgs,
                   ue.nof_ul_nas_msgs);
      }
    }
  }

  void send_to_cu_cp(const f1ap_message& msg) { send_to_cu_cp(msg, du_decode_strand, du_tx_notifier); }
  void send_to_cu_cp(const ngap_message& msg) { send_to_cu_cp(msg, amf_decode_strand, amf_tx_notifier); }
  void send_to_cu_cp(const e1ap_message& msg) { send_to_cu_cp(msg, cu_up_decode_strand, cu_up_tx_notifier); }

  /// Sends a message to the CU-CP. The decoding of an encoded message runs on the decode strand of the peer.
  template <typename Message, typename Notifier>
  void send_to_cu_cp(const Message& msg, task_executor& decode_strand, std::unique_ptr<Notifier>& cu_cp_notifier)
  {
    if (not params.encode_messages) {
      cu_cp_notifier->on_new_message(msg);
      return;
    }
    report_fatal_error_if_not(decode_strand.execute([&cu_cp_notifier, pdu = encode_pdu(msg.pdu)]() {
      cu_cp_notifier->on_new_message(decode_message<Message>(pdu));
    }),
                              "The decode task queue is full");
  }

  // DU.

  /// Reads the UE IDs of an F1AP message that the CU-CP sends to the DU. It runs on the CU-CP executor.
  void handle_f1ap_tx_pdu(const f1ap_message& msg)
  {
    using init_types    = asn1::f1ap::f1ap_elem_procs_o::init_msg_c::types_opts;
    using outcome_types = asn1::f1ap::f1ap_elem_procs_o::successful_outcome_c::types_opts;

    if (msg.pdu.type().value == asn1::f1ap::f1ap_pdu_c::types_opts::successful_outcome and
        msg.pdu.successful_outcome().value.type().value == outcome_types::f1_setup_resp) {
      post([this]() { f1_setup_completed.set_value(); });
      return;
    }
    if (msg.pdu.type().value != asn1::f1ap::f1ap_pdu_c::types_opts::init_msg) {
      post([type = msg.pdu.type().to_string()]() { report_fatal_error("Unexpected F1AP PDU type {}", type); });
      return;
    }

    const auto& value = msg.pdu.init_msg().value;
    switch (value.type().value) {
      case init_types::dl_rrc_msg_transfer: {
        const auto& ies = *value.dl_rrc_msg_transfer();
        post([this,
              du_ue_id = int_to_gnb_du_ue_f1ap_id(ies.gnb_du_ue_f1ap_id),
              cu_ue_id = int_to_gnb_cu_ue_f1ap_id(ies.gnb_cu_ue_f1ap_id),
              srb_id   = int_to_srb_id(ies.srb_id)]() { du_handle_dl_rrc_message(du_ue_id, cu_ue_id, srb_id); });
        break;
      }
      case init_types::ue_context_setup_request:
        post([this, du_ue_id = int_to_gnb_du_ue_f1ap_id(value.ue_context_setup_request()->gnb_du_ue_f1ap_id)]() {
          du_handle_ue_context_setup_request(du_ue_id);
        });
        break;
      case init_types::ue_context_mod_request:
        post([this, du_ue_id = int_to_gnb_du_ue_f1ap_id(value.ue_context_mod_request()->gnb_du_ue_f1ap_id)]() {
          du_handle_ue_context_modification_request(du_ue_id);
        });
        break;
      case init_types::ue_context_release_cmd:
        post([this, du_ue_id = int_to_gnb_du_ue_f1ap_id(value.ue_context_release_cmd()->gnb_du_ue_f1ap_id)]() {
          du_handle_ue_context_release_command(du_ue_id);
        });
        break;
      default:
        post([type = value.type().to_string()]() { report_fatal_error("Unexpected F1AP message {}", type); });
        break;
    }
  }

  void du_handle_dl_rrc_message(gnb_du_ue_f1ap_id_t du_ue_id, gnb_cu_ue_f1ap_id_t cu_ue_id, srb_id_t srb_id)
  {
    ue_context& ue = get_ue(to_underlying(du_ue_id));

    if (srb_id == srb_id_t::srb0) {
      // RRC Setup.
      ue.cu_ue_id = cu_ue_id;
      send_to_cu_cp(test_helpers::generate_ul_rrc_message_transfer(
          du_ue_id, cu_ue_id, srb_id_t::srb1, 0, to_buffer(rrc_setup_completes[to_underlying(du_ue_id) % ues.size()])));
      return;
    }

    switch (++ue.nof_dl_rrc_msgs) {
      case 1:
        // NAS Authentication Request.
        send_ul_rrc_message(ue, authentication_response);
        break;
      case 2:
        // NAS Security Mode Command.
        send_ul_rrc_message(ue, nas_security_mode_complete);
        break;
      case 3:
        // RRC UE Capability Enquiry.
        send_ul_rrc_message(ue, ue_capability_information);
        break;
      case 4:
        // NAS Registration Accept.
        send_ul_rrc_message(ue, registration_complete);
        send_ul_rrc_message(ue, pdu_session_establishment_request);
        break;
      case 5:
        // NAS Configuration Update Command.
        break;
      case 6:
        // RRC Reconfiguration.
        send_ul_rrc_message(ue, rrc_reconfiguration_complete);
        break;
      default:
        report_fatal_error("du_ue={}: Unexpected DL RRC Message Transfer", to_underlying(du_ue_id));
    }
  }

  void du_handle_ue_context_setup_request(gnb_du_ue_f1ap_id_t du_ue_id)
  {
    ue_context& ue = get_ue(to_underlying(du_ue_id));
    // The UE Context Setup Request holds the RRC Security Mode Command.
    send_to_cu_cp(test_helpers::generate_ue_context_setup_response(ue.cu_ue_id, ue.du_ue_id));
    send_ul_rrc_message(ue, rrc_security_mode_complete);
  }

  void du_handle_ue_context_modification_request(gnb_du_ue_f1ap_id_t du_ue_id)
  {
    ue_context& ue = get_ue(to_underlying(du_ue_id));
    send_to_cu_cp(test_helpers::generate_ue_context_modification_response(ue.du_ue_id, ue.cu_ue_id, ue.crnti));
  }

  void du_handle_ue_context_release_command(gnb_du_ue_f1ap_id_t du_ue_id)
  {
    ue_context& ue = get_ue(to_underlying(du_ue_id));
    send_to_cu_cp(test_helpers::generate_ue_context_release_complete(ue.cu_ue_id, ue.du_ue_id));
  }

  void send_ul_rrc_message(const ue_context& ue, const std::vector<uint8_t>& pdcp_pdu)
  {
    send_to_cu_cp(
        test_helpers::generate_ul_rrc_message_transfer(ue.du_ue_id, ue.cu_ue_id, srb_id_t::srb1, to_buffer(pdcp_pdu)));
  }

  // AMF.

  /// Reads the UE IDs of an NGAP message that the CU-CP sends to the AMF. It runs on the CU-CP executor.
  void handle_ngap_tx_pdu(const ngap_message& msg)
  {
    using init_types    = asn1::ngap::ngap_elem_procs_o::init_msg_c::types_opts;
    using outcome_types = asn1::ngap::ngap_elem_procs_o::successful_outcome_c::types_opts;

    if (msg.pdu.type().value == asn1::ngap::ngap_pdu_c::types_opts::init_msg) {
      const auto& value = msg.pdu.init_msg().value;
      switch (value.type().value) {
        case init_types::ng_setup_request:
          post([this]() { send_to_cu_cp(generate_ng_setup_response()); });
          return;
        case init_types::init_ue_msg: {
          const auto& ies = *value.init_ue_msg();
          report_fatal_error_if_not(ies.nas_pdu.size() == 4, "Unexpected NAS PDU in the Initial UE Message");
          unsigned slot = (ies.nas_pdu[0] << 24U) | (ies.nas_pdu[1] << 16U) | (ies.nas_pdu[2] << 8U) | ies.nas_pdu[3];
          post([this, slot, ran_ue_id = uint_to_ran_ue_id(ies.ran_ue_ngap_id)]() {
            amf_handle_initial_ue_message(slot, ran_ue_id);
          });
          return;
        }
        case init_types::ul_nas_transport:
          post([this, id = value.ul_nas_transport()->amf_ue_ngap_id]() { amf_handle_ul_nas_transport(id); });
          return;
        case init_types::ue_radio_cap_info_ind:
          return;
        default:
          break;
      }
    } else if (msg.pdu.type().value == asn1::ngap::ngap_pdu_c::types_opts::successful_outcome) {
      const auto& value = msg.pdu.successful_outcome().value;
      switch (value.type().value) {
        case outcome_types::init_context_setup_resp:
          return;
        case outcome_types::pdu_session_res_setup_resp: {
          const auto& ies = *value.pdu_session_res_setup_resp();
          post([this,
                id      = ies.amf_ue_ngap_id,
                success = ies.pdu_session_res_setup_list_su_res_present and
                          not ies.pdu_session_res_failed_to_setup_list_su_res_present]() {
            amf_handle_pdu_session_resource_setup_response(id, success);
          });
          return;
        }
        case outcome_types::ue_context_release_complete:
          post([this, id = value.ue_context_release_complete()->amf_ue_ngap_id]() {
            amf_handle_ue_context_release_complete(id);
          });
          return;
        default:
          break;
      }
    }

    post([name = asn1_utils::get_message_type_str(msg.pdu)]() {
      report_fatal_error("Unexpected NGAP message {}", name);
    });
  }

  void amf_handle_initial_ue_message(unsigned slot, ran_ue_id_t ran_ue_id)
  {
    ue_context& ue = ues[slot];
    report_fatal_error_if_not(ue.stage == ue_stage::rrc_setup, "slot={}: Unexpected Initial UE Message", slot);
    ue.stage     = ue_stage::registration;
    ue.ran_ue_id = ran_ue_id;
    // NAS Authentication Request.
    send_to_cu_cp(generate_downlink_nas_transport_message(ue.amf_ue_id, ue.ran_ue_id));
  }

  void amf_handle_ul_nas_transport(uint64_t amf_ue_id)
  {
    ue_context& ue = get_ue(amf_ue_id);
    switch (++ue.nof_ul_nas_msgs) {
      case 1:
        // NAS Authentication Response. Send the NAS Security Mode Command.
        send_to_cu_cp(generate_downlink_nas_transport_message(ue.amf_ue_id, ue.ran_ue_id));
        break;
      case 2:
        // NAS Security Mode Complete.
        send_to_cu_cp(generate_valid_initial_context_setup_request_message(ue.amf_ue_id, ue.ran_ue_id));
        break;
      case 3:
        // NAS Registration Complete.
        break;
      case 4:
        // NAS PDU Session Establishment Request.
        ue.stage = ue_stage::pdu_session_setup;
        send_to_cu_cp(generate_downlink_nas_transport_message(
            ue.amf_ue_id, ue.ran_ue_id, to_buffer(configuration_update_command)));
        send_to_cu_cp(generate_valid_pdu_session_resource_setup_request_message(
            ue.amf_ue_id, ue.ran_ue_id, {{bench_psi, {pdu_session_type_t::ipv4, {{bench_qfi, bench_5qi}}}}}));
        break;
      default:
        report_fatal_error("amf_ue={}: Unexpected UL NAS Transport", amf_ue_id);
    }
  }

  void amf_handle_pdu_session_resource_setup_response(uint64_t amf_ue_id, bool success)
  {
    ue_context& ue = get_ue(amf_ue_id);
    report_fatal_error_if_not(success, "amf_ue={}: PDU Session Resource Setup failed", amf_ue_id);
    attach_latencies.push_back(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - ue.start_time));
    ue.stage = ue_stage::release;
    // The UE deregisters after the PDU session setup.
    ngap_message release_cmd = generate_valid_ue_context_release_command_with_amf_ue_ngap_id(ue.amf_ue_id);
    release_cmd.pdu.init_msg().value.ue_context_release_cmd()->cause.set_nas() = asn1::ngap::cause_nas_opts::deregister;
    send_to_cu_cp(release_cmd);
  }

  void amf_handle_ue_context_release_complete(uint64_t amf_ue_id)
  {
    ue_context& ue = get_ue(amf_ue_id);
    report_fatal_error_if_not(ue.stage == ue_stage::release, "amf_ue={}: Unexpected UE Context Release", amf_ue_id);
    complete_ue(ue);
  }

  // CU-UP.

  /// Reads the UE IDs of an E1AP message that the CU-CP sends to the CU-UP. It runs on the CU-CP executor.
  void handle_e1ap_tx_pdu(const e1ap_message& msg)
  {
    using init_types    = asn1::e1ap::e1ap_elem_procs_o::init_msg_c::types_opts;
    using outcome_types = asn1::e1ap::e1ap_elem_procs_o::successful_outcome_c::types_opts;

    if (msg.pdu.type().value == asn1::e1ap::e1ap_pdu_c::types_opts::successful_outcome and
        msg.pdu.successful_outcome().value.type().value == outcome_types::gnb_cu_up_e1_setup_resp) {
      post([this]() { e1_setup_completed.set_value(); });
      return;
    }
    if (msg.pdu.type().value != asn1::e1ap::e1ap_pdu_c::types_opts::init_msg) {
      post([type = msg.pdu.type().to_string()]() { report_fatal_error("Unexpected E1AP PDU type {}", type); });
      return;
    }

    // The CU-UP UE E1AP ID is equal to the CU-CP UE E1AP ID.
    const auto& value = msg.pdu.init_msg().value;
    switch (value.type().value) {
      case init_types::bearer_context_setup_request:
        post([this, id = int_to_gnb_cu_cp_ue_e1ap_id(value.bearer_context_setup_request()->gnb_cu_cp_ue_e1ap_id)]() {
          send_to_cu_cp(generate_bearer_context_setup_response(
              id, int_to_gnb_cu_up_ue_e1ap_id(to_underlying(id)), {{bench_psi, {{bench_drb, bench_qfi}}}}));
        });
        break;
      case init_types::bearer_context_mod_request:
        post([this, id = int_to_gnb_cu_cp_ue_e1ap_id(value.bearer_context_mod_request()->gnb_cu_cp_ue_e1ap_id)]() {
          send_to_cu_cp(generate_bearer_context_modification_response(
              id, int_to_gnb_cu_up_ue_e1ap_id(to_underlying(id)), {}, {{bench_psi, bench_drb}}));
        });
        break;
      case init_types::bearer_context_release_cmd:
        post([this, id = int_to_gnb_cu_cp_ue_e1ap_id(value.bearer_context_release_cmd()->gnb_cu_cp_ue_e1ap_id)]() {
          send_to_cu_cp(generate_bearer_context_release_complete(id, int_to_gnb_cu_up_ue_e1ap_id(to_underlying(id))));
        });
        break;
      default:
        post([type = value.type().to_string()]() { report_fatal_error("Unexpected E1AP message {}", type); });
        break;
    }
  }

  /// Size of the task queue of each decode strand.
  static constexpr unsigned decode_queue_size = 16384;

  const bench_params& params;
  task_executor&      peer_exec;

  task_strand<task_executor*, concurrent_queue_policy::lockfree_mpmc> du_decode_strand;
  task_strand<task_executor*, concurrent_queue_policy::lockfree_mpmc> amf_decode_strand;
  task_strand<task_executor*, concurrent_queue_policy::lockfree_mpmc> cu_up_decode_strand;

  std::unique_ptr<f1ap_message_notifier>    du_tx_notifier;
  std::unique_ptr<ngap_rx_message_notifier> amf_tx_notifier;
  std::unique_ptr<e1ap_message_notifier>    cu_up_tx_notifier;
  std::promise<void>                        f1_setup_completed;
  std::promise<void>                        e1_setup_completed;

  // SRB1 PDCP PDUs that every UE sends. The RRC transaction ID and the PDCP COUNT of each RRC message follow the order
  // of the attach.
  const std::vector<uint8_t> authentication_response    = to_bytes(generate_authentication_response_pdu());
  const std::vector<uint8_t> nas_security_mode_complete = to_bytes(generate_nas_security_mode_complete_pdu());
  const std::vector<uint8_t> rrc_security_mode_complete = to_bytes(generate_rrc_security_mode_complete_pdu());
  const std::vector<uint8_t> ue_capability_information =
      to_bytes(generate_protected_ul_dcch_pdu(test_helpers::create_ue_capability_info(2), 4));
  const std::vector<uint8_t> registration_complete = to_bytes(generate_registration_complete_pdu());
  const std::vector<uint8_t> pdu_session_establishment_request =
      to_bytes(generate_pdu_session_establishment_request_pdu());
  const std::vector<uint8_t> rrc_reconfiguration_complete = to_bytes(generate_rrc_reconfiguration_complete_pdu(3, 7));
  // NAS PDU that the AMF sends to every UE.
  const std::vector<uint8_t> configuration_update_command = to_bytes(generate_configuration_update_command_nas_pdu());
  // RRC Setup Complete of each UE slot.
  std::vector<std::vector<uint8_t>> rrc_setup_completes;

  std::vector<ue_context> ues;
  unsigned                nof_started_ues = 0;
  std::atomic<unsigned>   nof_completed_ues{0};
  std::promise<void>      all_ues_completed;

  std::chrono::microseconds peer_cpu_start_time{0};
  std::chrono::microseconds peer_cpu_time{0};
  std::chrono::microseconds duration{0};

  std::vector<std::chrono::microseconds> attach_latencies;
  std::vector<std::chrono::microseconds> cycle_latencies;
};

cu_cp_configuration make_cu_cp_config()
{
  cu_cp_configuration cfg;
  cfg.admission.max_nof_ues = max_nof_concurrent_ues * 2;
  // Real-time timers expire before the DU/CU-UP responds when the benchmark runs under valgrind.
  cfg.f1ap.proc_timeout               = std::chrono::seconds{30};
  cfg.e1ap.proc_timeout               = std::chrono::seconds{30};
  cfg.rrc.rrc_procedure_guard_time_ms = std::chrono::seconds{30};
  cfg.ue.request_pdu_session_timeout  = std::chrono::seconds{30};
  cfg.ngap.amfs.push_back(cu_cp_configuration::amf_configuration{{supported_tracking_area{
      7, {plmn_item{plmn_identity::test_value(), {s_nssai_t{slice_service_type{1}, slice_differentiator{}}}}}}}});
  return cfg;
}

} // namespace

int main(int argc, char** argv)
{
  bench_params params;
  parse_args(argc, argv, params);

  for (const char* name : {"ALL",
                           "ASN1",
                           "IO-EPOLL",
                           "CU-CP",
                           "CU-CP-F1",
                           "CU-CP-E1",
                           "CU-UEMNG",
                           "NGAP",
                           "RRC",
                           "PDCP",
                           "SEC",
                           "XNAP",
                           "NRPPA"}) {
    ocudulog::fetch_basic_logger(name).set_level(params.log_level);
  }
  ocudulog::init();

  init_byte_buffer_segment_pool(byte_buffer_pool_nof_segments);

  // Executors and timers of the CU-CP, like in the CU-CP application.
  task_worker_pool<concurrent_queue_policy::lockfree_mpmc> pool{
      "cu_cp_pool", params.nof_workers, cu_cp_pool_queue_size};
  task_worker_pool_executor<concurrent_queue_policy::lockfree_mpmc> pool_exec{pool};
  std::unique_ptr<cu_cp_executor_mapper>                            exec_mapper =
      make_cu_cp_executor_mapper(strand_based_executor_config{pool_exec});
  timer_manager                  timers{nof_prereserved_timers};
  std::unique_ptr<io_broker>     epoll_broker = create_io_broker(io_broker_type::epoll);
  task_worker                    timer_worker{"timers", timer_queue_size};
  task_worker_executor           timer_exec{timer_worker};
  std::optional<io_timer_source> timer_source{
      std::in_place, timers, *epoll_broker, timer_exec, std::chrono::milliseconds{1}};

  // Peers.
  task_worker          peer_worker{"peers", peer_queue_size};
  task_worker_executor peer_exec{peer_worker};
  attach_peers         peers{params, peer_exec, pool_exec};

  // CU-CP.
  std::unique_ptr<cu_cp> cu_cp_inst = create_cu_cp(
      make_cu_cp_config(),
      cu_cp_dependencies{.n2_gws = {&peers}, .cu_cp_executor = exec_mapper->ctrl_executor(), .timers = timers});
  cu_cp_inst->start();
  peers.connect_du(cu_cp_inst->get_f1c_handler());
  peers.connect_cu_up(cu_cp_inst->get_e1_handler());

  fmt::print("CU-CP attach benchmark: nof_ues={} nof_concurrent_ues={} nof_workers={} encode_messages={}\n",
             params.nof_ues,
             params.nof_concurrent_ues,
             params.nof_workers,
             params.encode_messages);
  peers.run();
  peers.print_results();

  // Stop the CU-CP before its peers. Wait for the CU-CP to run the tasks of the peer disconnection.
  cu_cp_inst->stop();
  peers.disconnect();
  std::promise<void> drained;
  report_fatal_error_if_not(exec_mapper->ctrl_executor().defer([&drained]() { drained.set_value(); }),
                            "Failed to dispatch the CU-CP drain task");
  drained.get_future().wait();
  timer_source.reset();
  cu_cp_inst.reset();
  pool.stop();
  timer_worker.stop();
  peer_worker.stop();
  ocudulog::flush();

  return 0;
}

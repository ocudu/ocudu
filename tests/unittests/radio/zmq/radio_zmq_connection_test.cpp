// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/adt/format.h"
#include "ocudu/gateways/baseband/baseband_gateway_receiver.h"
#include "ocudu/gateways/baseband/baseband_gateway_transmitter.h"
#include "ocudu/gateways/baseband/buffer/baseband_gateway_buffer_dynamic.h"
#include "ocudu/radio/radio_factory.h"
#include "ocudu/support/executors/task_worker.h"
#include "ocudu/support/math/complex_normal_random.h"
#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <atomic>
#include <cerrno>
#include <gtest/gtest.h>
#include <limits>
#include <memory>
#include <netinet/in.h>
#include <random>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <tuple>
#include <unistd.h>
#include <utility>
#include <vector>

using namespace ocudu;

namespace {

/// Device arguments of the two sessions of a link.
using link_device_args = std::tuple<std::string, std::string>;

constexpr unsigned nof_samples      = 61440;
constexpr unsigned block_size       = 123;
constexpr double   sampling_rate_Hz = 3.84e6;
constexpr double   start_delay_s    = 0.1;
constexpr float    max_error        = 1.414213562f;

const ocudulog::basic_levels log_level = ocudulog::basic_levels::warning;

class radio_notifier_spy : public radio_event_notifier
{
public:
  void on_radio_rt_event(const event_description& description) override {}
};

/// One session of the link, with its sample counters and the number of mismatching received samples.
struct link_end {
  std::unique_ptr<radio_session> session;
  baseband_gateway_timestamp     start_time = 0;
  std::atomic<unsigned>          tx_count   = {0};
  std::atomic<unsigned>          rx_count   = {0};
  unsigned                       nof_errors = 0;
};

/// Binds a TCP socket to the loopback address and returns its file descriptor, or -1 on failure.
int bind_loopback(uint16_t port)
{
  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    return -1;
  }

  sockaddr_in address     = {};
  address.sin_family      = AF_INET;
  address.sin_port        = htons(port);
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
    ::close(fd);
    return -1;
  }
  return fd;
}

/// Returns two distinct free TCP ports of the loopback address.
std::pair<uint16_t, uint16_t> get_free_ports()
{
  std::array<int, 2>      fds   = {bind_loopback(0), bind_loopback(0)};
  std::array<uint16_t, 2> ports = {};
  for (unsigned i = 0; i != fds.size(); ++i) {
    sockaddr_in address = {};
    socklen_t   length  = sizeof(address);
    if ((fds[i] >= 0) && (::getsockname(fds[i], reinterpret_cast<sockaddr*>(&address), &length) == 0)) {
      ports[i] = ntohs(address.sin_port);
    }
  }
  for (int fd : fds) {
    if (fd >= 0) {
      ::close(fd);
    }
  }
  return {ports[0], ports[1]};
}

/// Returns true if a socket already listens on the loopback port.
bool is_port_bound(uint16_t port)
{
  int fd = bind_loopback(port);
  if (fd < 0) {
    return errno == EADDRINUSE;
  }
  ::close(fd);
  return false;
}

radio_configuration::radio
make_config(const std::string& device_args, const std::string& tx_address, const std::string& rx_address)
{
  radio_configuration::channel channel;
  channel.freq.center_frequency_Hz = 3.5e9;
  channel.gain_dB                  = 0.0;

  radio_configuration::stream tx_stream;
  channel.args = tx_address;
  tx_stream.channels.push_back(channel);

  radio_configuration::stream rx_stream;
  channel.args = rx_address;
  rx_stream.channels.push_back(channel);

  radio_configuration::radio config;
  config.tx_streams.push_back(tx_stream);
  config.rx_streams.push_back(rx_stream);
  config.sampling_rate_Hz = sampling_rate_Hz;
  config.tx_mode          = radio_configuration::transmission_mode::continuous;
  config.log_level        = log_level;
  config.args             = device_args;
  return config;
}

std::vector<ci16_t> make_sequence(unsigned seed)
{
  static constexpr float            scaling_factor = std::numeric_limits<int16_t>::max() / 4;
  std::mt19937                      rgen(seed);
  complex_normal_distribution<cf_t> dist;

  std::vector<ci16_t> sequence(nof_samples);
  for (ci16_t& sample : sequence) {
    sample = to_ci16(dist(rgen) * scaling_factor);
  }
  return sequence;
}

void transmit_all(link_end& end, const std::vector<ci16_t>& sequence)
{
  baseband_gateway_transmitter&   transmitter = end.session->get_baseband_gateway(0).get_transmitter();
  baseband_gateway_buffer_dynamic buffer(1, block_size);

  while (end.tx_count != nof_samples) {
    unsigned count = std::min(block_size, nof_samples - end.tx_count);
    buffer.resize(count);
    span<ci16_t> view = buffer[0];
    std::copy_n(sequence.begin() + end.tx_count, count, view.begin());

    baseband_gateway_transmitter_metadata md;
    md.ts = end.start_time + end.tx_count;
    transmitter.transmit(buffer.get_reader(), md);

    end.tx_count += count;
  }
}

/// Receives every sample and counts mismatches instead of asserting, so that a failure does not leave the peer
/// transmitter blocked on a full buffer.
void receive_all(link_end& end, const std::vector<ci16_t>& expected)
{
  baseband_gateway_receiver&      receiver = end.session->get_baseband_gateway(0).get_receiver();
  baseband_gateway_buffer_dynamic buffer(1, block_size);

  while (end.rx_count != nof_samples) {
    unsigned count = std::min(block_size, nof_samples - end.rx_count);
    buffer.resize(count);

    // The receiver pads the transmitter of the same session with zeros up to the receive time. Keeping the
    // transmitter ahead makes the peer receive the transmitted sequence without gaps.
    while (end.tx_count < end.rx_count + count) {
      std::this_thread::sleep_for(std::chrono::microseconds(1));
    }

    baseband_gateway_receiver::metadata md = receiver.receive(buffer.get_writer());
    if (md.ts != end.start_time + end.rx_count) {
      ++end.nof_errors;
    }

    span<const ci16_t> view = buffer[0];
    for (unsigned i = 0; i != count; ++i) {
      if (std::abs(expected[end.rx_count + i] - view[i]) > max_error) {
        ++end.nof_errors;
      }
    }

    end.rx_count += count;
  }
}

class RadioZmqConnectionFixture : public ::testing::TestWithParam<link_device_args>
{
protected:
  static void SetUpTestSuite()
  {
    ocudulog::init();
    ocudulog::fetch_basic_logger("POOL").set_level(log_level);
  }
};

TEST_P(RadioZmqConnectionFixture, SamplesCrossInBothDirections)
{
  const auto& [args_a, args_b] = GetParam();

  // Each session has its own ZMQ context, which inproc endpoints cannot cross. TCP also makes the bound ports
  // observable.
  const auto [dl_port, ul_port] = get_free_ports();
  ASSERT_NE(dl_port, 0);
  ASSERT_NE(ul_port, 0);
  std::string dl_address = fmt::format("tcp://127.0.0.1:{}", dl_port);
  std::string ul_address = fmt::format("tcp://127.0.0.1:{}", ul_port);

  std::unique_ptr<radio_factory> factory = create_radio_factory("zmq");
  ASSERT_NE(factory, nullptr);

  task_worker                    worker_a("worker_a", 2 * RADIO_MAX_NOF_PORTS);
  task_worker                    worker_b("worker_b", 2 * RADIO_MAX_NOF_PORTS);
  std::unique_ptr<task_executor> executor_a = make_task_executor_ptr(worker_a);
  std::unique_ptr<task_executor> executor_b = make_task_executor_ptr(worker_b);
  radio_notifier_spy             notifier;

  // Side A transmits on the DL address and receives on the UL address. Side B is the peer.
  link_end a;
  link_end b;
  a.session = factory->create(make_config(args_a, dl_address, ul_address), *executor_a, notifier);
  ASSERT_NE(a.session, nullptr);

  // The default connections also exchange samples, so the sockets of side A are what show that the connections were
  // applied. A wrong connection can leave both sides waiting, so stop before the exchange.
  bool a_binds_tx = (args_a.find("tx_connection=connect") == std::string::npos);
  bool a_binds_rx = (args_a.find("rx_connection=bind") != std::string::npos);
  ASSERT_EQ(is_port_bound(dl_port), a_binds_tx) << "Transmit socket of side A (" << args_a << ").";
  ASSERT_EQ(is_port_bound(ul_port), a_binds_rx) << "Receive socket of side A (" << args_a << ").";

  b.session = factory->create(make_config(args_b, ul_address, dl_address), *executor_b, notifier);
  ASSERT_NE(b.session, nullptr);

  // A second bind of a port fails the session creation above. A port that no side binds leaves the exchange waiting.
  ASSERT_TRUE(is_port_bound(dl_port)) << "No side binds the DL port (" << args_a << "; " << args_b << ").";
  ASSERT_TRUE(is_port_bound(ul_port)) << "No side binds the UL port (" << args_a << "; " << args_b << ").";

  for (link_end* end : {&a, &b}) {
    end->start_time = end->session->read_current_time() + static_cast<uint64_t>(start_delay_s * sampling_rate_Hz);
    end->session->start(end->start_time);
  }

  const std::vector<ci16_t> sequence_a = make_sequence(0x1234);
  const std::vector<ci16_t> sequence_b = make_sequence(0x5678);

  std::thread tx_a([&] { transmit_all(a, sequence_a); });
  std::thread tx_b([&] { transmit_all(b, sequence_b); });
  std::thread rx_a([&] { receive_all(a, sequence_b); });
  std::thread rx_b([&] { receive_all(b, sequence_a); });
  tx_a.join();
  tx_b.join();
  rx_a.join();
  rx_b.join();

  a.session->stop();
  b.session->stop();
  worker_a.stop();
  worker_b.stop();

  EXPECT_EQ(a.nof_errors, 0) << "Side A (" << args_a << ") did not receive the sequence of side B.";
  EXPECT_EQ(b.nof_errors, 0) << "Side B (" << args_b << ") did not receive the sequence of side A.";
}

// Each port needs one side that binds and one side that connects. These are the four combinations that satisfy both
// ports.
INSTANTIATE_TEST_SUITE_P(RadioZmqConnectionTest,
                         RadioZmqConnectionFixture,
                         ::testing::Values(link_device_args{"", ""},
                                           link_device_args{"tx_connection=bind,rx_connection=bind",
                                                            "tx_connection=connect,rx_connection=connect"},
                                           link_device_args{"tx_connection=connect,rx_connection=connect",
                                                            "tx_connection=bind,rx_connection=bind"},
                                           link_device_args{"tx_connection=connect,rx_connection=bind",
                                                            "tx_connection=connect,rx_connection=bind"}));

} // namespace

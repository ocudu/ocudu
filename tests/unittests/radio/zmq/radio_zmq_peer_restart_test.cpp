// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

/// \file
/// \brief Restarts the peer of a ZMQ radio session and checks that the delay between the samples it sends and the ones
/// it receives does not change.

#include "ocudu/gateways/baseband/baseband_gateway_receiver.h"
#include "ocudu/gateways/baseband/baseband_gateway_transmitter.h"
#include "ocudu/gateways/baseband/buffer/baseband_gateway_buffer_dynamic.h"
#include "ocudu/radio/radio_factory.h"
#include "ocudu/support/executors/task_worker.h"
#include "ocudu/support/tsan_options.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <gtest/gtest.h>
#include <mutex>
#include <thread>
#include <zmq.h>

using namespace ocudu;

namespace {

/// Number of samples of every block that is transmitted and received.
constexpr unsigned block_size = 480;
/// Number of blocks that the transmitter is ahead of the receiver.
constexpr unsigned lead_blocks = 4;
/// Number of blocks between impulses.
constexpr unsigned impulse_period = 16;
/// Position of the impulse in its block.
constexpr unsigned impulse_position = 17;
/// Amplitude of the first impulse, and the difference with the amplitude of the next one.
constexpr int impulse_base = 100;
constexpr int impulse_step = 20;
/// Delay in samples that the peer adds when it echoes the samples it receives.
constexpr unsigned echo_delay = block_size;

class radio_notifier_spy : public radio_event_notifier
{
public:
  void on_radio_rt_event(const event_description& description) override {}
};

/// One of the two ends of the link, with its own radio session and asynchronous worker.
class radio_end
{
public:
  radio_end(radio_factory& factory, const std::vector<std::string>& tx_args, const std::vector<std::string>& rx_args) :
    worker("zmq_end", 2 * RADIO_MAX_NOF_PORTS), executor(make_task_executor_ptr(worker))
  {
    radio_configuration::radio config;
    for (const auto* args : {&tx_args, &rx_args}) {
      radio_configuration::stream stream_config;
      for (const std::string& arg : *args) {
        radio_configuration::channel channel_config;
        channel_config.freq.center_frequency_Hz = 3.5e9;
        channel_config.gain_dB                  = 0.0;
        channel_config.args                     = arg;
        stream_config.channels.push_back(channel_config);
      }
      (args == &tx_args ? config.tx_streams : config.rx_streams).push_back(stream_config);
    }
    config.log_level        = ocudulog::basic_levels::warning;
    config.sampling_rate_Hz = 3.84e6;
    config.tx_mode          = radio_configuration::transmission_mode::continuous;

    session = factory.create(config, *executor, notifier);
    if (session != nullptr) {
      start_time = session->read_current_time() + static_cast<uint64_t>(0.1 * config.sampling_rate_Hz);
      session->start(start_time);
    }
  }

  ~radio_end()
  {
    stop();
    worker.stop();
  }

  /// Stops the processing thread and the session, releasing a thread that waits for samples.
  void stop()
  {
    stopped = true;
    if (session != nullptr) {
      session->stop();
    }
    if (thread.joinable()) {
      thread.join();
    }
  }

  radio_session&                 get_session() { return *session; }
  baseband_gateway_timestamp     start_time = 0;
  std::atomic<bool>              stopped    = {false};
  std::thread                    thread;
  radio_notifier_spy             notifier;
  task_worker                    worker;
  std::unique_ptr<task_executor> executor;
  std::unique_ptr<radio_session> session;
};

/// Number of transmit and receive channels of the base station, which can differ. The peer has the opposite numbers.
struct channel_counts {
  unsigned nof_tx;
  unsigned nof_rx;
};

class RadioZmqPeerRestartFixture : public ::testing::TestWithParam<channel_counts>
{
protected:
  struct echo {
    unsigned channel;
    unsigned id;
    int64_t  delay;
  };

  static void SetUpTestSuite()
  {
    factory = create_radio_factory("zmq");
    ASSERT_NE(factory, nullptr);
    ocudulog::init();
  }

  void SetUp() override
  {
    nof_tx_channels = GetParam().nof_tx;
    nof_rx_channels = GetParam().nof_rx;

    // Reserve a free TCP port for every channel of each direction.
    void* context = ::zmq_ctx_new();
    for (auto* addresses : {&downlink_addresses, &uplink_addresses}) {
      for (unsigned i = 0, end = (addresses == &downlink_addresses ? nof_tx_channels : nof_rx_channels); i != end;
           ++i) {
        void* probe = ::zmq_socket(context, ZMQ_REP);
        ASSERT_EQ(::zmq_bind(probe, "tcp://127.0.0.1:*"), 0);
        char   endpoint[256];
        size_t size = sizeof(endpoint);
        ASSERT_EQ(::zmq_getsockopt(probe, ZMQ_LAST_ENDPOINT, endpoint, &size), 0);
        addresses->emplace_back(endpoint);
        int linger = 0;
        ::zmq_setsockopt(probe, ZMQ_LINGER, &linger, sizeof(linger));
        ::zmq_close(probe);
      }
    }
    ::zmq_ctx_term(context);
  }

  /// Acts as a base station: sends impulses and records when the peer echoes them.
  void run_transmitter(radio_end& end)
  {
    baseband_gateway&               gateway = end.get_session().get_baseband_gateway(0);
    baseband_gateway_buffer_dynamic tx_buffer(nof_tx_channels, block_size);
    baseband_gateway_buffer_dynamic rx_buffer(nof_rx_channels, block_size);
    std::vector<uint64_t>           sent;

    auto transmit_block = [&](unsigned index) {
      for (unsigned channel = 0; channel != nof_tx_channels; ++channel) {
        std::fill(tx_buffer[channel].begin(), tx_buffer[channel].end(), ci16_t{0, 0});
      }
      if (index % impulse_period == 0 && index != 0) {
        unsigned id = sent.size();
        sent.push_back(end.start_time + static_cast<uint64_t>(index) * block_size + impulse_position);
        for (unsigned channel = 0; channel != nof_tx_channels; ++channel) {
          tx_buffer[channel][impulse_position] = ci16_t{static_cast<int16_t>(impulse_base + impulse_step * id), 0};
        }
      }
      baseband_gateway_transmitter_metadata md;
      md.ts = end.start_time + static_cast<uint64_t>(index) * block_size;
      gateway.get_transmitter().transmit(tx_buffer.get_reader(), md);
    };

    for (unsigned index = 0; index != lead_blocks; ++index) {
      transmit_block(index);
    }
    for (unsigned index = lead_blocks; !end.stopped; ++index) {
      transmit_block(index);

      baseband_gateway_receiver::metadata md = gateway.get_receiver().receive(rx_buffer.get_writer());
      for (unsigned channel = 0; channel != nof_rx_channels; ++channel) {
        for (unsigned i = 0; i != block_size; ++i) {
          int amplitude = rx_buffer[channel][i].real();
          if (amplitude < impulse_base - impulse_step / 2) {
            continue;
          }
          unsigned id = (amplitude - impulse_base + impulse_step / 2) / impulse_step;
          if (id < sent.size()) {
            std::scoped_lock lock(mutex);
            echoes.push_back({channel, id, static_cast<int64_t>(md.ts + i) - static_cast<int64_t>(sent[id])});
          }
        }
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  /// Acts as a user equipment: sends back the samples that it receives after a fixed delay.
  void run_echo(radio_end& end)
  {
    baseband_gateway&               gateway = end.get_session().get_baseband_gateway(0);
    baseband_gateway_buffer_dynamic rx_buffer(nof_tx_channels, block_size);
    baseband_gateway_buffer_dynamic tx_buffer(nof_rx_channels, block_size);
    while (!end.stopped) {
      baseband_gateway_receiver::metadata rx_md = gateway.get_receiver().receive(rx_buffer.get_writer());
      // The peer has a single time reference, so every uplink channel echoes the first downlink channel. The downlink
      // channels can be a block apart after a restart, since each one continues from the samples it had sent.
      for (unsigned channel = 0; channel != nof_rx_channels; ++channel) {
        span<const ci16_t> source = rx_buffer[0];
        std::copy(source.begin(), source.end(), tx_buffer[channel].begin());
      }
      baseband_gateway_transmitter_metadata tx_md;
      tx_md.ts = rx_md.ts + echo_delay;
      gateway.get_transmitter().transmit(tx_buffer.get_reader(), tx_md);
    }
  }

  /// Returns the number of echoes recorded for each channel.
  std::vector<size_t> count_echoes()
  {
    std::scoped_lock    lock(mutex);
    std::vector<size_t> counts(nof_rx_channels, 0);
    for (const echo& e : echoes) {
      ++counts[e.channel];
    }
    return counts;
  }

  /// Waits until the base station has recorded the given number of new echoes on every channel.
  bool wait_for_echoes(const std::vector<size_t>& previous_counts, size_t nof_new_echoes)
  {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (std::chrono::steady_clock::now() < deadline) {
      std::vector<size_t> counts = count_echoes();
      bool                done   = true;
      for (unsigned channel = 0; channel != nof_rx_channels; ++channel) {
        done = done && counts[channel] >= previous_counts[channel] + nof_new_echoes;
      }
      if (done) {
        return true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
  }

  std::unique_ptr<radio_end> start_echo()
  {
    auto end = std::make_unique<radio_end>(*factory, uplink_addresses, downlink_addresses);
    if (end->session == nullptr) {
      return nullptr;
    }
    end->thread = std::thread([this, &end = *end]() { run_echo(end); });
    return end;
  }

  static std::unique_ptr<radio_factory> factory;
  unsigned                              nof_tx_channels;
  unsigned                              nof_rx_channels;
  std::vector<std::string>              downlink_addresses;
  std::vector<std::string>              uplink_addresses;
  std::mutex                            mutex;
  std::vector<echo>                     echoes;
};

std::unique_ptr<radio_factory> RadioZmqPeerRestartFixture::factory = nullptr;

} // namespace

TEST_P(RadioZmqPeerRestartFixture, delay_is_the_same_after_the_peer_restarts)
{
  // The base station binds the downlink and connects to the uplink of the peer.
  radio_end base_station(*factory, downlink_addresses, uplink_addresses);
  ASSERT_NE(base_station.session, nullptr);
  base_station.thread = std::thread([this, &base_station]() { run_transmitter(base_station); });

  // Every echo is delayed as the peer does.
  auto peer = start_echo();
  ASSERT_NE(peer, nullptr);
  ASSERT_TRUE(wait_for_echoes(std::vector<size_t>(nof_rx_channels, 0), 5));

  // The peer leaves and a new one that starts its time from the beginning takes its place.
  peer->stop();
  peer.reset();
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  std::vector<size_t> echoes_before_restart = count_echoes();
  size_t              nof_echoes_before_restart;
  {
    std::scoped_lock lock(mutex);
    nof_echoes_before_restart = echoes.size();
  }
  peer = start_echo();
  ASSERT_NE(peer, nullptr);
  bool restarted = wait_for_echoes(echoes_before_restart, 5);

  base_station.stop();
  peer->stop();

  ASSERT_TRUE(restarted) << "The base station did not receive the echoes of the new peer.";
  for (size_t i = 0; i != echoes.size(); ++i) {
    EXPECT_EQ(echoes[i].delay, echo_delay)
        << "Echo " << i << " of impulse " << echoes[i].id << (i < nof_echoes_before_restart ? " before" : " after")
        << " the restart of the peer.";
  }
}

INSTANTIATE_TEST_SUITE_P(
    RadioZmqPeerRestartTest,
    RadioZmqPeerRestartFixture,
    ::testing::Values(channel_counts{1, 1}, channel_counts{2, 2}, channel_counts{1, 2}, channel_counts{2, 1}),
    [](const ::testing::TestParamInfo<channel_counts>& test_param) {
      return "tx" + std::to_string(test_param.param.nof_tx) + "_rx" + std::to_string(test_param.param.nof_rx);
    });

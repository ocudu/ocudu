// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "radio_zmq_tx_channel.h"
#include "ocudu/radio/radio_event_notifier.h"
#include "ocudu/support/executors/task_worker.h"
#include "ocudu/support/tsan_options.h"
#include <algorithm>
#include <chrono>
#include <gtest/gtest.h>
#include <thread>
#include <vector>
#include <zmq.h>

using namespace ocudu;

namespace {

/// Radio event notifier that ignores every event.
class radio_notifier_spy : public radio_event_notifier
{
public:
  void on_radio_rt_event(const event_description& description) override {}
};

class RadioZmqTxChannelFixture : public ::testing::Test
{
protected:
  /// Samples carried by each response.
  static constexpr unsigned block_size = 16;
  /// Maximum time the test waits for the channel to talk to a peer.
  static constexpr int peer_timeout_ms = 5000;

  void SetUp() override
  {
    context = ::zmq_ctx_new();
    ASSERT_NE(context, nullptr);

    // Reserve a free TCP port for the channel to bind.
    void* probe = ::zmq_socket(context, ZMQ_REP);
    ASSERT_EQ(::zmq_bind(probe, "tcp://127.0.0.1:*"), 0);
    char   last_endpoint[256];
    size_t size = sizeof(last_endpoint);
    ASSERT_EQ(::zmq_getsockopt(probe, ZMQ_LAST_ENDPOINT, last_endpoint, &size), 0);
    endpoint = last_endpoint;
    close_socket(probe);

    radio_zmq_tx_channel::channel_description config = {};
    config.socket_type                               = ZMQ_REP;
    config.address                                   = endpoint;
    config.channel_id_str                            = "radio_zmq_tx_channel_test";
    config.log_level                                 = ocudulog::basic_levels::warning;
    config.buffer_size                               = 1024;
    channel = std::make_unique<radio_zmq_tx_channel>(context, config, notifier, *executor);
    ASSERT_TRUE(channel->is_successful());
    channel->start(0);
  }

  void TearDown() override
  {
    // A failed assertion leaves the channel running and the peers open, and the context cannot terminate with them.
    if (channel != nullptr) {
      channel->stop();
    }
    channel.reset();
    worker.stop();
    for (void* peer : peers) {
      close_socket(peer);
    }
    ::zmq_ctx_term(context);
  }

  static void close_socket(void* sock)
  {
    int linger = 0;
    ::zmq_setsockopt(sock, ZMQ_LINGER, &linger, sizeof(linger));
    ::zmq_close(sock);
  }

  /// Creates a request socket connected to the channel. It is closed at the end of the test if still open.
  void* create_peer()
  {
    void* sock = ::zmq_socket(context, ZMQ_REQ);
    EXPECT_NE(sock, nullptr);
    peers.push_back(sock);
    int timeout = peer_timeout_ms;
    ::zmq_setsockopt(sock, ZMQ_RCVTIMEO, &timeout, sizeof(timeout));
    EXPECT_EQ(::zmq_connect(sock, endpoint.c_str()), 0);
    return sock;
  }

  /// Closes a peer created by the test, so that the peer is not closed again at the end of the test.
  void close_peer(void* sock)
  {
    peers.erase(std::remove(peers.begin(), peers.end(), sock), peers.end());
    close_socket(sock);
  }

  /// Sends a request and receives the block that the channel replies with, or returns false if there is none.
  static bool request_block(void* peer, std::vector<cf_t>& block)
  {
    uint8_t request = 0;
    if (::zmq_send(peer, &request, sizeof(request), 0) != 1) {
      return false;
    }
    block.resize(block_size);
    return ::zmq_recv(peer, block.data(), block.size() * sizeof(cf_t), 0) ==
           static_cast<int>(block.size() * sizeof(cf_t));
  }

  void*                                 context = nullptr;
  std::vector<void*>                    peers;
  std::string                           endpoint;
  radio_notifier_spy                    notifier;
  task_worker                           worker{"zmq_tx_test", 16};
  std::unique_ptr<task_executor>        executor = make_task_executor_ptr(worker);
  std::unique_ptr<radio_zmq_tx_channel> channel;
};

} // namespace

TEST_F(RadioZmqTxChannelFixture, new_peer_starts_after_the_samples_sent_to_the_previous_one)
{
  // The first peer does not count as a new one.
  void*             first_peer = create_peer();
  std::vector<cf_t> first_block(block_size, cf_t(1.0F, 0.0F));
  channel->transmit(first_block);
  std::vector<cf_t> block;
  ASSERT_TRUE(request_block(first_peer, block));
  ASSERT_EQ(block, first_block);
  EXPECT_EQ(channel->get_peer_start().get().count, 0);

  // The next peer starts where the first one left.
  close_peer(first_peer);
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  EXPECT_EQ(channel->get_peer_start().get().count, 1);
  EXPECT_EQ(channel->get_peer_start().get().sample, block_size);

  // The second peer starts where the first one left.
  void*             second_peer = create_peer();
  std::vector<cf_t> second_block(block_size, cf_t(2.0F, 0.0F));
  channel->transmit(second_block);
  ASSERT_TRUE(request_block(second_peer, block));
  EXPECT_EQ(block, second_block);
}

TEST_F(RadioZmqTxChannelFixture, keeps_the_samples_for_the_next_peer_when_the_peer_leaves_without_taking_them)
{
  // The first peer asks for samples, which are not ready, and leaves.
  void*   first_peer = create_peer();
  uint8_t request    = 0;
  ASSERT_EQ(::zmq_send(first_peer, &request, sizeof(request), 0), 1);
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  close_peer(first_peer);
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  EXPECT_EQ(channel->get_peer_start().get().count, 1);
  EXPECT_EQ(channel->get_peer_start().get().sample, 0);

  // The samples go to the next peer, which the channel takes the request of even though the previous one is pending.
  std::vector<cf_t> expected(block_size, cf_t(3.0F, 0.0F));
  channel->transmit(expected);
  void*             second_peer = create_peer();
  std::vector<cf_t> block;
  ASSERT_TRUE(request_block(second_peer, block)) << "The channel did not take the request of the new peer.";
  EXPECT_EQ(block, expected);
}

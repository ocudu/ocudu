// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "radio_zmq_connection_parser.h"
#include "radio_zmq_peer_start.h"
#include "radio_zmq_rx_channel_fsm.h"
#include "radio_zmq_socket_monitor.h"
#include "ocudu/adt/blocking_queue.h"
#include "ocudu/adt/complex.h"
#include "ocudu/ocudulog/ocudulog.h"
#include "ocudu/radio/radio_event_notifier.h"
#include "ocudu/support/executors/task_executor.h"
#include "ocudu/support/synchronization/stop_event.h"
#include <zmq.h>

namespace ocudu {

/// Radio receive channel over ZeroMQ socket.
class radio_zmq_rx_channel
{
  /// Indicates the stream identifier. Used for notifying events.
  unsigned stream_id;
  /// Channel identifier. Used for notifying events.
  unsigned channel_id;
  /// Indicates the current state of the stream.
  radio_zmq_rx_channel_fsm state_fsm;
  /// Stop control.
  rt_stop_event_source stop_control;
  /// ZMQ socket.
  void* sock = nullptr;
  /// Tells when the peer of the ZMQ socket is lost.
  radio_zmq_socket_monitor monitor;
  /// ZMQ socket type.
  int socket_type;
  /// Logger.
  ocudulog::basic_logger& logger;
  /// Stores transmit buffer.
  blocking_queue<cf_t> circular_buffer;
  /// Transmission buffer.
  std::vector<cf_t> buffer;
  /// ZMQ context.
  void* context;
  /// Notification handler.
  radio_event_notifier& notification_handler;
  /// Asynchronous task executor.
  task_executor& async_executor;

public:
  /// Describes the necessary parameters to create a ZMQ Tx channel.
  struct channel_description {
    /// Indicates the socket type.
    int socket_type;
    /// Indicates whether the socket binds or connects.
    radio_zmq_connection_mode connection = radio_zmq_connection_mode::connect;
    /// Indicates the address to bind or connect.
    std::string address;
    /// Stream identifier.
    unsigned stream_id;
    /// Channel identifier.
    unsigned channel_id;
    /// Stream identifier string.
    std::string channel_id_str;
    /// Logging level.
    ocudulog::basic_levels log_level;
    /// Indicates the socket send and receive timeout in milliseconds. It is ignored if it is zero.
    unsigned trx_timeout_ms;
    /// Indicates the socket linger timeout in milliseconds. If is ignored if trx_timeout_ms is zero.
    unsigned linger_timeout_ms;
    /// Buffer size.
    unsigned buffer_size;
    /// Where the peer of the transmit stream starts. Ignored if it is nullptr.
    const radio_zmq_peer_start* tx_peer = nullptr;
  };

  radio_zmq_rx_channel(void*                      zmq_context,
                       const channel_description& config,
                       radio_event_notifier&      notification_handler,
                       task_executor&             async_executor_);

  ~radio_zmq_rx_channel();

  bool is_successful() const { return state_fsm.is_running(); }

  void start(uint64_t init_time = 0);

  void stop();

  void receive(span<cf_t> buffer);

private:
  /// Parameters to reopen the socket.
  channel_description description;
  /// Number of samples received, including the zeros pushed to align with the transmit channel.
  uint64_t received_count = 0;
  /// Number of peers of the transmit channel that the received samples are aligned with.
  unsigned tx_peer_count = 0;
  /// Sample up to which zeros are pushed to align with the latest peer of the transmit channel.
  uint64_t tx_peer_start = 0;
  /// Number of samples of the latest peer of the transmit channel that are dropped, as they precede the received ones.
  uint64_t tx_peer_skip = 0;

  /// Creates the socket and its monitor, and connects the socket to the peer.
  bool open_socket();

  /// Closes the monitor and the socket.
  void close_socket();

  /// Pushes zeros into the buffer up to the sample at which a new peer of the transmit channel starts.
  ///
  /// \return True if there are zeros left to push.
  bool align_to_tx_peer();

  void send_request();

  void receive_response();

  void run_async();
};

} // namespace ocudu

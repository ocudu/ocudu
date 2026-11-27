// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <fmt/format.h>
#include <zmq.h>

namespace ocudu {

/// Tells when the peer of a ZMQ socket disconnects.
class radio_zmq_socket_monitor
{
  /// Socket that receives the events of the monitored socket.
  void* socket = nullptr;

public:
  radio_zmq_socket_monitor() = default;

  radio_zmq_socket_monitor(const radio_zmq_socket_monitor&)            = delete;
  radio_zmq_socket_monitor& operator=(const radio_zmq_socket_monitor&) = delete;

  ~radio_zmq_socket_monitor() { close(); }

  /// \brief Starts monitoring a socket.
  ///
  /// The monitor must be opened before the socket connects or binds, otherwise the first connection is not reported.
  bool open(void* context, void* monitored_socket)
  {
    // Monitor addresses cannot be reused, as libzmq releases the address of a closed monitor asynchronously. Use a
    // different address every time.
    static std::atomic<unsigned> monitor_count{0};
    std::string                  address = fmt::format("inproc://radio_zmq_monitor_{}", monitor_count.fetch_add(1));
    if (::zmq_socket_monitor(monitored_socket, address.c_str(), ZMQ_EVENT_DISCONNECTED) == -1) {
      return false;
    }
    socket = ::zmq_socket(context, ZMQ_PAIR);
    return (socket != nullptr) && (::zmq_connect(socket, address.c_str()) != -1);
  }

  /// Stops monitoring.
  void close()
  {
    if (socket != nullptr) {
      ::zmq_close(socket);
      socket = nullptr;
    }
  }

  /// Reads the pending events and returns true if the peer disconnected since the last call.
  bool has_disconnected()
  {
    bool disconnected = false;

    // An event is two frames. The first one contains a 16-bit event identifier and a 32-bit value. The second frame
    // contains the endpoint address as a string and it is skipped.
    uint8_t event[6];
    while (::zmq_recv(socket, event, sizeof(event), ZMQ_DONTWAIT) == sizeof(event)) {
      uint16_t id = 0;
      std::memcpy(&id, event, sizeof(id));
      disconnected = disconnected || (id == ZMQ_EVENT_DISCONNECTED);

      // Skip the frame with the address of the peer.
      int    more = 0;
      size_t size = sizeof(more);
      ::zmq_getsockopt(socket, ZMQ_RCVMORE, &more, &size);
      while (more != 0) {
        ::zmq_recv(socket, nullptr, 0, 0);
        ::zmq_getsockopt(socket, ZMQ_RCVMORE, &more, &size);
      }
    }

    return disconnected;
  }
};

} // namespace ocudu

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include <cstdint>
#include <string>

namespace ocudu {

/// Traffic counters of a UDP network gateway, counted since the gateway was created.
struct udp_network_gateway_metrics {
  /// Number of PDUs written to the socket.
  uint64_t nof_tx_pdus = 0;
  /// Number of bytes written to the socket.
  uint64_t nof_tx_bytes = 0;
  /// Number of PDUs dropped before being written to the socket, e.g. due to a full TX queue.
  uint64_t nof_tx_dropped_pdus = 0;
  /// Number of PDUs read from the socket and forwarded to the upper layer.
  uint64_t nof_rx_pdus = 0;
  /// Number of bytes read from the socket and forwarded to the upper layer.
  uint64_t nof_rx_bytes = 0;
  /// Number of PDUs read from the socket but dropped, e.g. due to buffer pool depletion.
  uint64_t nof_rx_dropped_pdus = 0;

  /// Returns the counters accumulated since \c earlier was taken.
  udp_network_gateway_metrics operator-(const udp_network_gateway_metrics& earlier) const
  {
    return {nof_tx_pdus - earlier.nof_tx_pdus,
            nof_tx_bytes - earlier.nof_tx_bytes,
            nof_tx_dropped_pdus - earlier.nof_tx_dropped_pdus,
            nof_rx_pdus - earlier.nof_rx_pdus,
            nof_rx_bytes - earlier.nof_rx_bytes,
            nof_rx_dropped_pdus - earlier.nof_rx_dropped_pdus};
  }
};

/// Traffic counters of a UDP socket, with the address the socket is bound to.
struct udp_socket_metrics {
  /// Address the socket is bound to.
  std::string bind_address;
  /// Port the socket is bound to.
  uint16_t bind_port = 0;
  /// Traffic counters of the socket.
  udp_network_gateway_metrics counters;
};

} // namespace ocudu

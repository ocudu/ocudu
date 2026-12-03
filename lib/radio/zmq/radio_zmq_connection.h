// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "ocudu/adt/expected.h"
#include <string>

namespace ocudu {

/// \brief Selects whether a ZeroMQ radio socket binds its address or connects to it.
///
/// The socket types do not depend on the connection. The transmitter stays \c ZMQ_REP and the receiver stays
/// \c ZMQ_REQ, so the request/response lockstep is the same for every combination. Only \c zmq_bind and \c zmq_connect
/// change. The values are the ones of the GNU Radio ZeroMQ blocks.
enum class radio_zmq_connection {
  /// The socket binds its address and waits for the peer to connect.
  bind,
  /// The socket connects to the address of the peer.
  connect
};

/// Key of the device arguments that selects the connection of the transmit sockets.
inline constexpr const char* ZMQ_TX_CONNECTION_ARG_KEY = "tx_connection";

/// Key of the device arguments that selects the connection of the receive sockets.
inline constexpr const char* ZMQ_RX_CONNECTION_ARG_KEY = "rx_connection";

/// Returns the name of the connection as written in the device arguments.
const char* to_string(radio_zmq_connection connection);

/// \brief Extracts the connection of the transmit sockets from a comma separated device argument string.
///
/// \param[in] device_args Device arguments, for example "tx_connection=connect,rx_connection=bind".
/// \return The value of the \c tx_connection key, \c radio_zmq_connection::bind if the key is absent, or a human
/// readable error if the value is invalid or the key is set more than once.
expected<radio_zmq_connection, std::string> parse_radio_zmq_tx_connection(const std::string& device_args);

/// \brief Extracts the connection of the receive sockets from a comma separated device argument string.
///
/// \param[in] device_args Device arguments, for example "tx_connection=connect,rx_connection=bind".
/// \return The value of the \c rx_connection key, \c radio_zmq_connection::connect if the key is absent, or a human
/// readable error if the value is invalid or the key is set more than once.
expected<radio_zmq_connection, std::string> parse_radio_zmq_rx_connection(const std::string& device_args);

} // namespace ocudu

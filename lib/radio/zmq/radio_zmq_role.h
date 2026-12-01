// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include <string>

namespace ocudu {

/// \brief Selects which side of a ZeroMQ TCP connection a radio endpoint takes.
///
/// The socket types do not depend on the role. The transmitter stays \c ZMQ_REP and the receiver stays \c ZMQ_REQ, so
/// the request/response lockstep is the same in every role. Only \c zmq_bind and \c zmq_connect change.
enum class radio_zmq_role {
  /// Transmitter binds, receiver connects. Default role.
  legacy,
  /// Every endpoint of this side binds. This side waits for the peer to open the TCP connections.
  listen,
  /// Every endpoint of this side connects. This side opens the TCP connections.
  connect
};

/// Key of the device arguments that selects the role.
inline constexpr const char* ZMQ_ROLE_ARG_KEY = "zmq_role";

/// Returns the name of the role as written in the device arguments.
const char* to_string(radio_zmq_role role);

/// \brief Extracts the ZMQ role from a comma separated device argument string.
///
/// An absent \c zmq_role key selects \c radio_zmq_role::legacy.
///
/// \param[in]  device_args Device arguments, for example "tx_port=tcp://a:5000,rx_port=tcp://a:6000,zmq_role=listen".
/// \param[out] role        Parsed role. It is only modified on success.
/// \param[out] error       Human readable error. It is only modified on failure.
/// \return True if the arguments hold no \c zmq_role key or exactly one valid one, otherwise false.
bool parse_radio_zmq_role(const std::string& device_args, radio_zmq_role& role, std::string& error);

} // namespace ocudu

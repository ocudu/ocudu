// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "ocudu/ocudulog/ocudulog.h"
#include <string>

namespace ocudu {

/// \brief Binds a ZMQ socket, retrying while the address is in use.
///
/// Logs the address and the failures.
///
/// \param[in] sock    ZMQ socket.
/// \param[in] address Address to bind, for example "tcp://127.0.0.1:5000".
/// \param[in] logger  Logger of the channel.
/// \param[in] kind    Channel kind used in the failure messages, for example "transmitter".
/// \return True if the socket is bound.
bool radio_zmq_bind_socket(void* sock, const std::string& address, ocudulog::basic_logger& logger, const char* kind);

/// \brief Connects a ZMQ socket.
///
/// Logs the address and the failure.
///
/// \param[in] sock    ZMQ socket.
/// \param[in] address Address to connect.
/// \param[in] logger  Logger of the channel.
/// \param[in] kind    Channel kind used in the failure message, for example "receiver".
/// \return True if the socket is connected.
bool radio_zmq_connect_socket(void* sock, const std::string& address, ocudulog::basic_logger& logger, const char* kind);

} // namespace ocudu

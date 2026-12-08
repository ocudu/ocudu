// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "radio_zmq_connection.h"
#include "fmt/format.h"
#include <sstream>

using namespace ocudu;

/// Key of the device arguments that selects the connection of the transmit sockets.
static constexpr const char* ZMQ_TX_CONNECTION_ARG_KEY = "tx_connection";

/// Key of the device arguments that selects the connection of the receive sockets.
static constexpr const char* ZMQ_RX_CONNECTION_ARG_KEY = "rx_connection";

/// Removes leading and trailing white spaces.
static std::string trim(const std::string& str)
{
  static constexpr const char* WHITE_SPACES = " \t\r\n";
  std::size_t                  first        = str.find_first_not_of(WHITE_SPACES);
  if (first == std::string::npos) {
    return {};
  }
  std::size_t last = str.find_last_not_of(WHITE_SPACES);
  return str.substr(first, last - first + 1);
}

/// Extracts the connection selected by the given key, or returns the default connection if the key is absent.
static expected<radio_zmq_connection, std::string>
parse_radio_zmq_connection(const std::string& device_args, const char* key, radio_zmq_connection default_connection)
{
  bool                 found  = false;
  radio_zmq_connection parsed = default_connection;

  std::stringstream ss(device_args);
  std::string       item;
  while (std::getline(ss, item, ',')) {
    std::size_t eq = item.find('=');
    if (eq == std::string::npos || trim(item.substr(0, eq)) != key) {
      continue;
    }

    if (found) {
      return make_unexpected(fmt::format("The device argument '{}' is set more than once.", key));
    }
    found = true;

    std::string value = trim(item.substr(eq + 1));
    if (value == "bind") {
      parsed = radio_zmq_connection::bind;
    } else if (value == "connect") {
      parsed = radio_zmq_connection::connect;
    } else {
      return make_unexpected(
          fmt::format("Invalid value '{}' for the device argument '{}'. Valid values are: bind, connect.", value, key));
    }
  }

  return parsed;
}

const char* ocudu::to_string(radio_zmq_connection connection)
{
  switch (connection) {
    case radio_zmq_connection::bind:
      return "bind";
    case radio_zmq_connection::connect:
      return "connect";
  }
  return "invalid";
}

expected<radio_zmq_connection, std::string> ocudu::parse_radio_zmq_tx_connection(const std::string& device_args)
{
  return parse_radio_zmq_connection(device_args, ZMQ_TX_CONNECTION_ARG_KEY, radio_zmq_connection::bind);
}

expected<radio_zmq_connection, std::string> ocudu::parse_radio_zmq_rx_connection(const std::string& device_args)
{
  return parse_radio_zmq_connection(device_args, ZMQ_RX_CONNECTION_ARG_KEY, radio_zmq_connection::connect);
}

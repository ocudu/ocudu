// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "radio_zmq_role.h"
#include <sstream>

using namespace ocudu;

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

const char* ocudu::to_string(radio_zmq_role role)
{
  switch (role) {
    case radio_zmq_role::legacy:
      return "legacy";
    case radio_zmq_role::listen:
      return "listen";
    case radio_zmq_role::connect:
      return "connect";
  }
  return "invalid";
}

bool ocudu::parse_radio_zmq_role(const std::string& device_args, radio_zmq_role& role, std::string& error)
{
  bool           found  = false;
  radio_zmq_role parsed = radio_zmq_role::legacy;

  std::stringstream ss(device_args);
  std::string       item;
  while (std::getline(ss, item, ',')) {
    std::size_t eq = item.find('=');
    if (eq == std::string::npos || trim(item.substr(0, eq)) != ZMQ_ROLE_ARG_KEY) {
      continue;
    }

    if (found) {
      error = std::string("The device argument '") + ZMQ_ROLE_ARG_KEY + "' is set more than once.";
      return false;
    }
    found = true;

    std::string value = trim(item.substr(eq + 1));
    if (value == "legacy") {
      parsed = radio_zmq_role::legacy;
    } else if (value == "listen") {
      parsed = radio_zmq_role::listen;
    } else if (value == "connect") {
      parsed = radio_zmq_role::connect;
    } else {
      error = std::string("Invalid value '") + value + "' for the device argument '" + ZMQ_ROLE_ARG_KEY +
              "'. Valid values are: legacy, listen, connect.";
      return false;
    }
  }

  role = parsed;
  return true;
}

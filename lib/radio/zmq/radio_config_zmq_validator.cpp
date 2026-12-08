// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "radio_config_zmq_validator.h"
#include "radio_zmq_connection.h"
#include "ocudu/adt/interval.h"
#include "ocudu/support/string_parsing_utils.h"
#include "fmt/base.h"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <limits>
#include <string_view>

using namespace ocudu;

static bool validate_clock_sources(const radio_configuration::clock_sources& sources)
{
  if (sources.clock != radio_configuration::clock_sources::source::DEFAULT) {
    fmt::print("Only 'default' clock source is available.\n");
    return false;
  }

  if (sources.sync != radio_configuration::clock_sources::source::DEFAULT) {
    fmt::print("Only 'default' sync source is available.\n");
    return false;
  }

  return true;
}

static bool validate_lo_freq(const radio_configuration::lo_frequency& lo_freq)
{
  if (!std::isnormal(lo_freq.center_frequency_Hz)) {
    fmt::print("The center frequency must be non-zero, NAN nor infinite.\n");
    return false;
  }

  if (lo_freq.lo_frequency_Hz != 0.0) {
    fmt::print("The custom LO frequency is not currently supported.\n");
    return false;
  }

  return true;
}

/// Returns true if the host of a TCP address is a name or an IPv4 address.
static bool is_valid_tcp_host(std::string_view host)
{
  return !host.empty() && std::all_of(host.begin(), host.end(), [](char c) {
    return (std::isalnum(static_cast<unsigned char>(c)) != 0) || (c == '.') || (c == '-') || (c == '_');
  });
}

/// Returns true if the port of a TCP address is a number from 1 to 65535.
static bool is_valid_tcp_port(std::string_view port)
{
  static constexpr interval<unsigned, true> valid_port_range(1, std::numeric_limits<uint16_t>::max());

  expected<unsigned, std::string> value = parse_int<unsigned>(port);
  return value.has_value() && valid_port_range.contains(*value);
}

/// Checks every field of a socket address for the transports that a ZMQ radio socket can use.
static bool
validate_channel_address(const std::string& address, radio_zmq_connection connection, const char* socket_name)
{
  static constexpr std::string_view transport_separator = "://";

  std::string_view            address_view  = address;
  std::string_view::size_type transport_end = address_view.find(transport_separator);
  if (transport_end == std::string_view::npos) {
    fmt::print("Channel address {} is missing the transport, for example tcp://.\n", address);
    return false;
  }
  std::string_view transport = address_view.substr(0, transport_end);
  std::string_view endpoint  = address_view.substr(transport_end + transport_separator.size());
  bool             connects  = (connection == radio_zmq_connection::connect);

  if (transport == "ipc") {
    if (endpoint.empty()) {
      fmt::print("Channel address {} is missing the IPC path.\n", address);
      return false;
    }
    // "ipc://*" makes a binding socket pick a unique file name, so there is nothing to connect to.
    if (connects && (endpoint == "*")) {
      fmt::print("The {} socket connects, so its address {} needs an IPC file path, not the wildcard '*'.\n",
                 socket_name,
                 address);
      return false;
    }
    return true;
  }

  // Each session has its own ZMQ context, which inproc endpoints cannot cross. pgm and epgm do not support request and
  // reply sockets, and the other transports are optional in libzmq.
  if (transport != "tcp") {
    fmt::print(
        "Channel address {} uses the unsupported transport {}. Valid transports are: tcp, ipc.\n", address, transport);
    return false;
  }

  // The port follows the last colon.
  std::string_view::size_type port_start = endpoint.rfind(':');
  if (port_start == std::string_view::npos) {
    fmt::print("Channel address {} is missing the TCP port.\n", address);
    return false;
  }
  std::string_view host = endpoint.substr(0, port_start);
  std::string_view port = endpoint.substr(port_start + 1);

  if (host == "*") {
    // A wildcard host is only meaningful for a socket that binds.
    if (connects) {
      fmt::print("The {} socket connects and cannot use the wildcard host of {}.\n", socket_name, address);
      return false;
    }
  } else if (!is_valid_tcp_host(host)) {
    fmt::print("Channel address {} has an invalid TCP host.\n", address);
    return false;
  }

  if (!is_valid_tcp_port(port)) {
    fmt::print("Channel address {} has an invalid TCP port. The port must be a number from 1 to 65535.\n", address);
    return false;
  }

  return true;
}

static bool
validate_channel(const radio_configuration::channel& channel, radio_zmq_connection connection, const char* socket_name)
{
  if (!validate_lo_freq(channel.freq)) {
    return false;
  }

  if (std::isnan(channel.gain_dB) || std::isinf(channel.gain_dB)) {
    fmt::print("Channel gain must not be NAN nor infinite.\n");
    return false;
  }

  if (channel.gain_dB > 0.0) {
    fmt::print("Channel gain must be <= 0.0 dB for ZMQ-device.\n");
    return false;
  }

  if (!validate_channel_address(channel.args, connection, socket_name)) {
    return false;
  }

  return true;
}

static bool
validate_stream(const radio_configuration::stream& stream, radio_zmq_connection connection, const char* socket_name)
{
  if (stream.channels.empty()) {
    fmt::print("Streams must contain at least one channel.\n");
    return false;
  }

  for (const radio_configuration::channel& channel : stream.channels) {
    if (!validate_channel(channel, connection, socket_name)) {
      return false;
    }
  }

  if (!stream.args.empty()) {
    fmt::print("Stream arguments are not currently supported.\n");
    return false;
  }

  return true;
}

static bool validate_sampling_rate(double sampling_rate)
{
  if (!std::isnormal(sampling_rate)) {
    fmt::print("The sampling rate must be non-zero, NAN nor infinite.\n");
    return false;
  }

  if (sampling_rate < 0.0) {
    fmt::print("The sampling rate must be greater than zero.\n");
    return false;
  }

  return true;
}

static bool validate_otw_format(radio_configuration::over_the_wire_format otw_format)
{
  if (otw_format != radio_configuration::over_the_wire_format::DEFAULT) {
    fmt::print("Only default OTW format is currently supported.\n");
    return false;
  }

  return true;
}

bool radio_config_zmq_config_validator::is_configuration_valid(const radio_configuration::radio& config) const
{
  if (!validate_clock_sources(config.clock)) {
    return false;
  }

  expected<radio_zmq_connection, std::string> tx_connection = parse_radio_zmq_tx_connection(config.args);
  if (!tx_connection.has_value()) {
    fmt::print("{}\n", tx_connection.error());
    return false;
  }

  expected<radio_zmq_connection, std::string> rx_connection = parse_radio_zmq_rx_connection(config.args);
  if (!rx_connection.has_value()) {
    fmt::print("{}\n", rx_connection.error());
    return false;
  }

  if (config.tx_streams.size() != config.rx_streams.size()) {
    fmt::print("Transmit and receive number of streams must be equal.\n");
    return false;
  }

  if (config.tx_streams.empty()) {
    fmt::print("At least one transmit and one receive stream must be configured.\n");
    return false;
  }

  for (const radio_configuration::stream& tx_stream : config.tx_streams) {
    if (!validate_stream(tx_stream, *tx_connection, "transmit")) {
      return false;
    }
  }

  for (const radio_configuration::stream& rx_stream : config.rx_streams) {
    if (!validate_stream(rx_stream, *rx_connection, "receive")) {
      return false;
    }
  }

  if (!validate_sampling_rate(config.sampling_rate_Hz)) {
    return false;
  }

  if (!validate_otw_format(config.otw_format)) {
    return false;
  }

  if (config.tx_mode != radio_configuration::transmission_mode::continuous) {
    fmt::print("Discontinuous transmission modes are not supported by the ZMQ radio.\n");
    return false;
  }

  if (config.power_ramping_us != 0.0F) {
    fmt::print("Power ramping is not supported by the ZMQ radio.\n");
    return false;
  }

  return true;
}

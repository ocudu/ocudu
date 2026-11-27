// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "apps/services/metrics/metrics_channel.h"
#include "ocudu/adt/unique_function.h"
#include "ocudu/gateways/udp_network_gateway_metrics.h"
#include <chrono>
#include <string>
#include <vector>

namespace ocudu {

class timer_manager;

namespace app_services {
class remote_server_metrics_gateway;
} // namespace app_services

namespace app_helpers {

struct metrics_config;

/// UDP traffic metrics of the sockets of one interface, e.g. NG-U or F1-U, over one report period.
struct udp_gateway_metrics_impl {
  /// Name of the interface, e.g. NG-U or F1-U.
  std::string if_name;
  /// Duration of the report period.
  std::chrono::milliseconds period;
  /// Traffic counted on each socket of the interface during the report period.
  std::vector<udp_socket_metrics> sockets;
};

/// Function returning the traffic counters of the UDP sockets of an interface, counted since the sockets were created.
using udp_socket_metrics_source = unique_function<std::vector<udp_socket_metrics>()>;

/// \brief Registers the UDP traffic metrics of an interface in the metrics service.
///
/// The counters are read from \c source on every report period. The rates are computed over the time the timers of
/// the application advanced, so that they match the rates of the other layers also when the timers do not follow the
/// wall clock, e.g. with a ZMQ radio.
///
/// \param[in,out] metrics_channels Metrics channels of the application, extended with the UDP metrics of the interface.
/// \param[in] if_name              Name of the interface, e.g. NG-U or F1-U.
/// \param[in] source               Function returning the counters of the sockets of the interface.
/// \param[in] timers               Timers of the application, which drive the report period.
/// \param[in] consumers_cfg        Metrics consumers configuration, i.e. whether to log and/or send JSON metrics.
/// \param[in] json_gateway         Gateway used to send the JSON metrics.
void add_udp_gateway_metrics(app_services::metrics_channel_collection&    metrics_channels,
                             std::string                                  if_name,
                             udp_socket_metrics_source                    source,
                             timer_manager&                               timers,
                             const metrics_config&                        consumers_cfg,
                             app_services::remote_server_metrics_gateway* json_gateway);

} // namespace app_helpers
} // namespace ocudu

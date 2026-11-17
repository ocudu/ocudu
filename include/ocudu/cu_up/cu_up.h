// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/gateways/udp_network_gateway_metrics.h"
#include <cstdint>
#include <optional>
#include <vector>

namespace ocudu::ocuup {

/// \brief Public interface to the main CU-UP class
class cu_up_interface
{
public:
  virtual ~cu_up_interface() = default;

  virtual void start() = 0;

  /// \brief Stop the CU-UP. This call is blocking and only returns once all tasks in the CU-UP are completed.
  virtual void stop() = 0;

  /// \brief Get the traffic counters of the NG-U UDP sockets, one entry per socket.
  ///
  /// Thread-safe: it may be called from any execution context while the CU-UP runs.
  virtual std::vector<udp_socket_metrics> get_ngu_socket_metrics() const = 0;
};

} // namespace ocudu::ocuup

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "radio_zmq_peer_start.h"
#include "ocudu/gateways/baseband/baseband_gateway_timestamp.h"
#include <chrono>

namespace ocudu {

/// Interface for transmitter alignment from the receiver.
class radio_zmq_tx_align_interface
{
public:
  /// Default destructor.
  virtual ~radio_zmq_tx_align_interface() = default;

  /// Aligns a transmit stream by transmitting zeros until the indicated timestamp.
  virtual bool align(baseband_gateway_timestamp timestamp, std::chrono::milliseconds timeout) = 0;

  /// \brief Returns where the peer of the transmit stream starts.
  ///
  /// The start is the one of the first transmit channel. All the receive channels of the stream align to it.
  ///
  /// \note The transmit channels are not aligned with each other. After a peer restart, the downlink samples of the
  /// other transmit channels can be offset from the ones of the first channel.
  virtual const radio_zmq_peer_start& get_peer_start() const = 0;
};

} // namespace ocudu

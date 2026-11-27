// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include <cstdint>
#include <mutex>

namespace ocudu {

/// Tells where the current peer of a transmit channel starts in the stream of samples.
class radio_zmq_peer_start
{
public:
  /// Consistent view of the start of the current peer.
  struct snapshot {
    /// Number of times that a new peer started to request samples after the previous one disconnected.
    unsigned count = 0;
    /// Index of the first sample that the latest of those peers receives.
    uint64_t sample = 0;
  };

  /// Publishes the start of a new peer. The count and the sample are updated together, so they cannot be read apart.
  void publish(uint64_t sample)
  {
    std::lock_guard lock(mutex);
    ++value.count;
    value.sample = sample;
  }

  /// Returns the count and the start sample of the latest peer.
  snapshot get() const
  {
    std::lock_guard lock(mutex);
    return value;
  }

private:
  mutable std::mutex mutex;
  snapshot           value;
};

} // namespace ocudu

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/adt/complex.h"
#include "ocudu/adt/expected.h"
#include "ocudu/adt/ring_buffer.h"
#include "ocudu/adt/span.h"
#include "ocudu/gateways/baseband/baseband_gateway_timestamp.h"
#include "ocudu/gateways/baseband/buffer/baseband_gateway_buffer_writer.h"
#include "ocudu/ocuduvec/prod.h"
#include "ocudu/phy/lower/processors/lower_phy_cfo_controller.h"
#include "ocudu/phy/lower/sampling_rate.h"
#include "ocudu/support/math/math_utils.h"
#include <chrono>
#include <cmath>
#include <optional>

namespace ocudu {

/// \brief Baseband carrier frequency offset processor.
///
/// Applies the configured carrier frequency offset to baseband signals.
class baseband_cfo_processor : public lower_phy_cfo_controller
{
public:
  explicit baseband_cfo_processor(sampling_rate srate_) : srate(srate_) {}

  /// \brief Notifies a new CFO command.
  /// \param time Time at which the new CFO value is used.
  /// \param cfo_Hz New CFO value in Hertz.
  /// \param cfo_drift_Hz_s New CFO drift value in Hertz per second.
  /// \return \c true if the command is queued, \c false if a value is not finite or the queue is full.
  bool schedule_cfo_command(time_point time_, float cfo_Hz_, float cfo_drift_Hz_s_ = 0) override
  {
    if (!std::isfinite(cfo_Hz_) || !std::isfinite(cfo_drift_Hz_s_)) {
      return false;
    }
    cfo_command command{time_, cfo_Hz_, cfo_drift_Hz_s_};
    return cfo_command_queue.try_push(command);
  }

  /// Updates the CFO if any command is queued.
  void next_cfo_command()
  {
    // Skip if there are no commands.
    if (cfo_command_queue.empty()) {
      return;
    }

    // Get the reference of the next command.
    const cfo_command& command             = *cfo_command_queue.begin();
    auto [cfo_start_ts, cfo_Hz, cfo_drift] = command;

    // Get the current time.
    auto now = std::chrono::system_clock::now();

    // If the time for the command has come...
    if (now >= cfo_start_ts) {
      // Update the current normalized CFO.
      initial_cfo         = cfo_Hz / srate.to_Hz<float>();
      current_cfo         = initial_cfo;
      cfo_start_timestamp = cfo_start_ts;
      cfo_drift_hz_s      = cfo_drift;

      // Pop the current command.
      cfo_command_queue.pop();
    }

    if (std::isnormal(cfo_drift_hz_s)) {
      auto elapsed_time_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - cfo_start_timestamp).count();
      current_cfo          = initial_cfo + (cfo_drift_hz_s * elapsed_time_ms / 1e3) / srate.to_Hz<float>();
    }
  }

  /// \brief Advances the compensation phase to the given timestamp.
  ///
  /// The phase follows the elapsed samples, so that it stays continuous in time also across skipped or dropped
  /// samples. Call it before updating the CFO, so that the elapsed samples rotate with the CFO they were processed
  /// with.
  void advance_to(baseband_gateway_timestamp timestamp)
  {
    // A non-finite CFO is not applied, and it would leave the phase non-finite after the CFO is valid again.
    if (phase_timestamp.has_value() && std::isfinite(current_cfo)) {
      auto nof_samples = static_cast<int64_t>(timestamp - *phase_timestamp);
      phase_cycles     = std::fmod(phase_cycles + static_cast<double>(current_cfo) * nof_samples, 1.0);
    }
    phase_timestamp = timestamp;
  }

  /// Returns true if the current CFO is not zero.
  bool has_cfo() const { return std::isnormal(current_cfo); }

  /// Applies carrier frequency offset in-place to a baseband buffer.
  void process(baseband_gateway_buffer_writer& buffer) const
  {
    // Skip CFO process if the current CFO is zero, NaN or infinity.
    if (!has_cfo()) {
      return;
    }

    // Calculate the initial phase of the block in radians.
    float initial_phase = TWOPI * static_cast<float>(phase_cycles);

    // Apply CFO to each channel.
    for (unsigned i_port = 0, i_port_end = buffer.get_nof_channels(); i_port != i_port_end; ++i_port) {
      span<ci16_t> buff = buffer.get_channel_buffer(i_port);
      ocuduvec::prod_cexp(buff, buff, current_cfo, initial_phase);
    }
  }

private:
  /// CFO command data type.
  using cfo_command = std::tuple<time_point, float, float>;
  /// Maximum number of commands that can be enqueued.
  static constexpr unsigned max_nof_commands = 128;

  /// Baseband sampling rate
  sampling_rate srate;
  /// Queue of CFO commands.
  static_ring_buffer<cfo_command, max_nof_commands> cfo_command_queue;
  /// Compensation phase at \c phase_timestamp, in cycles.
  double phase_cycles = 0.0;
  /// Timestamp of the compensation phase.
  std::optional<baseband_gateway_timestamp> phase_timestamp;
  /// Current normalized CFO.
  float current_cfo = 0.0;
  /// Normalized CFO at the start time.
  float initial_cfo = 0.0;
  /// Current CFO start timestamp.
  time_point cfo_start_timestamp;
  /// Current CFO drift.
  float cfo_drift_hz_s = 0.0;
};

} // namespace ocudu

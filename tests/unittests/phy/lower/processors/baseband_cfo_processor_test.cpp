// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "baseband_cfo_processor.h"
#include "ocudu/gateways/baseband/buffer/baseband_gateway_buffer_dynamic.h"
#include <cmath>
#include <gtest/gtest.h>
#include <limits>
#include <vector>

using namespace ocudu;

namespace {

/// Sampling rate of the tests.
const sampling_rate srate = sampling_rate::from_MHz(1.92);
/// Number of samples of each processed buffer.
constexpr unsigned nof_samples = 1920;
/// Amplitude of the input samples.
constexpr int16_t amplitude = 16000;
/// Maximum phase error, in radians, caused by the 16-bit quantization and the single-precision phase.
constexpr double max_phase_error = 1e-3;

class BasebandCfoProcessorFixture : public ::testing::Test
{
protected:
  /// \brief Processes one buffer of constant samples, as done once per slot, and returns the phase of each output
  /// sample.
  /// \param timestamp Timestamp of the first sample of the buffer.
  std::vector<double> process_buffer(baseband_gateway_timestamp timestamp)
  {
    baseband_gateway_buffer_dynamic buffer(1, nof_samples);
    std::fill(buffer[0].begin(), buffer[0].end(), ci16_t(amplitude, 0));

    cfo_processor.advance_to(timestamp);
    cfo_processor.next_cfo_command();
    cfo_processor.process(buffer.get_writer());

    std::vector<double> phases;
    for (ci16_t sample : buffer[0]) {
      phases.push_back(std::atan2(sample.imag(), sample.real()));
    }
    return phases;
  }

  /// \brief Asserts that the phase of each sample follows the given CFO, modulo 2 pi.
  /// \param phases         Phases of the samples of a buffer.
  /// \param initial_phase  Expected phase of the first sample, in radians.
  /// \param cfo_Hz         CFO applied to the buffer.
  /// \param first_sample   Index of the first sample, for the failure message.
  /// \return The expected phase of the sample that follows the buffer.
  static double assert_phases(span<const double> phases, double initial_phase, double cfo_Hz, unsigned first_sample)
  {
    double expected_phase = initial_phase;
    for (unsigned i_sample = 0, i_end = phases.size(); i_sample != i_end; ++i_sample) {
      double error = std::remainder(phases[i_sample] - expected_phase, TWOPI);
      // Stop at the first error, so that a phase jump reports one sample instead of the whole buffer.
      if (std::abs(error) >= max_phase_error) {
        ADD_FAILURE() << "Sample " << first_sample + i_sample << " phase error " << error << " rad.";
        break;
      }
      expected_phase += TWOPI * cfo_Hz / srate.to_Hz<double>();
    }
    return initial_phase + TWOPI * cfo_Hz * phases.size() / srate.to_Hz<double>();
  }

  baseband_cfo_processor cfo_processor{srate};
};

} // namespace

TEST_F(BasebandCfoProcessorFixture, PhaseIsContinuousAcrossBuffers)
{
  // A CFO that is not a multiple of the buffer rate, so that the phase does not complete whole cycles in a buffer.
  constexpr double cfo_Hz = 1234.5;
  cfo_processor.schedule_cfo_command({}, cfo_Hz);

  double phase = 0;
  for (unsigned i_buffer = 0; i_buffer != 3; ++i_buffer) {
    std::vector<double> phases = process_buffer(i_buffer * nof_samples);
    phase                      = assert_phases(phases, phase, cfo_Hz, i_buffer * nof_samples);
  }
}

TEST_F(BasebandCfoProcessorFixture, PhaseIsContinuousAcrossCfoUpdates)
{
  constexpr double cfo1_Hz = 1234.5;
  constexpr double cfo2_Hz = -567.8;

  // The first buffer uses the first CFO.
  cfo_processor.schedule_cfo_command({}, cfo1_Hz);
  std::vector<double> phases = process_buffer(0);
  double              phase  = assert_phases(phases, 0, cfo1_Hz, 0);

  // The second buffer uses the second CFO and starts where the first one ended.
  cfo_processor.schedule_cfo_command({}, cfo2_Hz);
  phases = process_buffer(nof_samples);
  phase  = assert_phases(phases, phase, cfo2_Hz, nof_samples);

  // The third buffer starts after the phase advanced with the negative CFO.
  phases = process_buffer(2 * nof_samples);
  assert_phases(phases, phase, cfo2_Hz, 2 * nof_samples);
}

TEST_F(BasebandCfoProcessorFixture, PhaseFollowsTimeAcrossSkippedSamples)
{
  constexpr double cfo_Hz = 1234.5;
  cfo_processor.schedule_cfo_command({}, cfo_Hz);

  // The phase advances through the skipped buffers as if they were processed.
  for (unsigned i_buffer : {0U, 1U, 5U}) {
    std::vector<double> phases = process_buffer(i_buffer * nof_samples);
    assert_phases(
        phases, TWOPI * cfo_Hz * i_buffer * nof_samples / srate.to_Hz<double>(), cfo_Hz, i_buffer * nof_samples);
  }
}

TEST_F(BasebandCfoProcessorFixture, NonFiniteCfoIsRejected)
{
  constexpr double cfo_Hz = 1234.5;
  cfo_processor.schedule_cfo_command({}, cfo_Hz);
  std::vector<double> phases = process_buffer(0);
  double              phase  = assert_phases(phases, 0, cfo_Hz, 0);

  // Non-finite CFO and drift values are rejected, so the processor keeps the valid CFO and its phase.
  ASSERT_FALSE(cfo_processor.schedule_cfo_command({}, std::numeric_limits<float>::quiet_NaN()));
  ASSERT_FALSE(cfo_processor.schedule_cfo_command({}, std::numeric_limits<float>::infinity()));
  ASSERT_FALSE(cfo_processor.schedule_cfo_command({}, 0, std::numeric_limits<float>::infinity()));
  phases = process_buffer(nof_samples);
  assert_phases(phases, phase, cfo_Hz, nof_samples);
}

// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// \brief Sounding Reference Signal channel estimation on the GPU, as per TS 38.211, Section 6.4.1.4.
///
/// The estimator correlates the received grid against the sequence the user equipment transmitted,
/// and reports the channel coefficient of every receive and transmit port pair, the powers the
/// measurements rest on, and the time alignment.

#pragma once

#include "ocudu/adt/complex.h"
#include "ocudu/adt/span.h"
#include "ocudu/adt/static_vector.h"
#include "ocudu/cuda/adt/cuda_error.h"
#include "ocudu/cuda/adt/cuda_stream.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <memory>

namespace ocudu {
namespace cuda {

/// Largest number of receive ports an estimate covers.
static constexpr unsigned SRS_ESTIMATOR_MAX_RX_PORTS = 4;
/// Largest number of transmit ports an estimate covers.
static constexpr unsigned SRS_ESTIMATOR_MAX_TX_PORTS = 4;
/// Largest number of elements a sounding sequence holds.
static constexpr unsigned SRS_ESTIMATOR_MAX_SEQUENCE_LENGTH = 1632;
/// Largest transform the correlation runs through.
static constexpr unsigned SRS_ESTIMATOR_MAX_DFT_SIZE = 4096;

/// \brief Shape of the estimate, derived from the resource the sounding occupies.
///
/// The fields repeat what TS 38.211, Section 6.4.1.4 derives from the sounding configuration. They
/// are given rather than derived so that the estimate rests on the same resource the host picked.
struct srs_estimator_geometry {
  /// Number of receive ports the grid carries.
  unsigned nof_rx_ports = 0;
  /// Number of transmit ports the user equipment sounds from.
  unsigned nof_tx_ports = 0;
  /// Number of OFDM symbols the sounding occupies.
  unsigned nof_symbols = 0;
  /// First OFDM symbol of the sounding, counted from the start of the slot.
  unsigned start_symbol = 0;
  /// Number of elements the sounding sequence holds.
  unsigned sequence_length = 0;
  /// Comb size of the sounding, which is the spacing of its subcarriers.
  unsigned comb_size = 0;
  /// Number of ports the grid holds.
  unsigned grid_nof_ports = 0;
  /// Number of OFDM symbols the grid holds.
  unsigned grid_nof_symbols = 0;
  /// Number of subcarriers the grid holds.
  unsigned grid_nof_subcarriers = 0;
  /// Subcarrier spacing, in kilohertz.
  unsigned scs_khz = 0;
  /// Size of the transform the correlation runs through.
  unsigned dft_size = 0;
  /// \brief Number of correlation lags computed directly, or zero to transform the whole.
  ///
  /// A window under half of \ref dft_size correlates the lags [-correlation_window_size,
  /// correlation_window_size) directly and leaves the rest of the transform uncomputed. It has to
  /// hold the lags \ref ta_max_samples searches and the lags past them the peak is fitted over.
  unsigned correlation_window_size = 0;
  /// \brief Largest time alignment the search reports, in samples.
  ///
  /// The search covers the lags [-ta_max_samples, ta_max_samples).
  unsigned ta_max_samples = 0;
  /// The sounding of each transmit port starts on its own subcarrier rather than sharing one.
  bool interleaved_pilots = false;
  /// First subcarrier each transmit port is mapped to.
  std::array<unsigned, SRS_ESTIMATOR_MAX_TX_PORTS> initial_subcarrier = {};
  /// Ports of the grid the receive ports are read from.
  std::array<unsigned, SRS_ESTIMATOR_MAX_RX_PORTS> rx_ports = {};
};

/// Time alignment the estimate measured, and the bounds the measurement rests on.
struct srs_estimator_time_alignment {
  /// Time alignment, in seconds.
  float time_alignment_s = 0.0F;
  /// Spacing of the lags the search covered, in seconds.
  float resolution_s = 0.0F;
  /// Smallest time alignment the search could report, in seconds.
  float min_s = 0.0F;
  /// Largest time alignment the search could report, in seconds.
  float max_s = 0.0F;
};

/// Channel the estimate measured, and the powers it rests on.
struct srs_estimator_measurements {
  /// Channel coefficient of each receive and transmit port pair, the transmit port varying fastest.
  static_vector<cf_t, SRS_ESTIMATOR_MAX_RX_PORTS * SRS_ESTIMATOR_MAX_TX_PORTS> coefficients;
  /// Average energy per resource element, in linear scale.
  float epre_linear = 0.0F;
  /// Reference signal received power, in linear scale.
  float rsrp_linear = 0.0F;
  /// Noise variance the measurement left unexplained.
  float noise_variance = 0.0F;
  /// Average energy per resource element, in decibels.
  float epre_dB = 0.0F;
  /// Reference signal received power, in decibels.
  float rsrp_dB = 0.0F;
};

/// Result of an estimate.
struct srs_estimator_result {
  srs_estimator_time_alignment time_alignment;
  srs_estimator_measurements   measurements;
};

/// \brief Says whether an estimate was produced, or the wait for it gave up.
///
/// Giving up does not cancel the work queued on the stream. See \ref srs_estimator_backend::estimate().
enum class srs_estimator_outcome {
  /// The estimate completed and the result holds it.
  estimated,
  /// The work had not completed within the time the caller allowed, and the result is untouched.
  timed_out
};

/// \brief Estimates the channel a sounding reference signal travelled through.
///
/// An instance holds the device memory an estimate works in, so it is configured once for a
/// sounding shape and reused for every estimate of that shape.
class srs_estimator_backend
{
public:
  /// \brief Creates an estimator.
  ///
  /// \return An estimator, or a description of the error.
  static cuda_expected<srs_estimator_backend> create();

  /// Creates an estimator that holds no state, to be moved into.
  srs_estimator_backend();

  ~srs_estimator_backend();

  srs_estimator_backend(const srs_estimator_backend&)            = delete;
  srs_estimator_backend& operator=(const srs_estimator_backend&) = delete;
  srs_estimator_backend(srs_estimator_backend&& other) noexcept;
  srs_estimator_backend& operator=(srs_estimator_backend&& other) noexcept;

  /// \brief Returns true if the estimator holds the state an estimate needs.
  ///
  /// A configure() that does not succeed leaves the estimator holding no shape, and this stays
  /// false until one succeeds. An estimate is refused while it is false.
  bool is_valid() const;

  /// \brief Sets the sounding shape the estimator accepts, reserving the device memory it needs.
  ///
  /// \param[in] geometry  Shape of the sounding.
  /// \param[in] sequences Sequence each transmit port sounds with, one after another.
  /// \param[in] stream    Stream the work is queued on.
  /// \return A successful result, or a description of the error.
  ///
  /// \remark The sequences are uploaded on \c stream, and the call returns without waiting for that
  /// upload. The caller keeps \c sequences allocated and unchanged until \c stream drains.
  ///
  /// \remark Every later estimate reads what this call queues, and an estimate queued on another
  /// stream does not wait for it. The caller either estimates on \c stream, or makes the stream it
  /// estimates on wait for an event recorded on \c stream after this call returns.
  cuda_result configure(const srs_estimator_geometry& geometry, span<const cf_t> sequences, const cuda_stream& stream);

  /// \brief Estimates the channel from a received grid.
  ///
  /// \param[out] result       Channel and time alignment the estimate measured.
  /// \param[in]  d_grid       Received grid, in device memory, of brain floating point pairs.
  /// \param[in]  wait_timeout Longest the caller waits for the estimate before giving up.
  /// \param[in]  stream       Stream the work is queued on.
  /// \return Whether the estimate was produced, or a description of the error.
  ///
  /// \remark The extraction reads \c d_grid on \c stream. The caller keeps \c d_grid allocated and
  /// unchanged until \c stream drains. A grid returned to a pool any earlier can be written by
  /// another stream while the extraction is still reading it.
  ///
  /// \remark Giving up leaves the work queued on the stream. That work may still write the device
  /// memory this estimator holds, and still read \c d_grid. A caller that gives up leaves the
  /// estimator and the grid alone until a later query shows the stream has drained.
  ///
  /// \remark An error is no different once the work is queued: the steps that ran before the one
  /// that failed stay on the stream. A caller that takes an error drains \c stream before it
  /// releases \c d_grid, configures the estimator again or destroys it.
  cuda_expected<srs_estimator_outcome> estimate(srs_estimator_result&     result,
                                                const void*               d_grid,
                                                std::chrono::microseconds wait_timeout,
                                                const cuda_stream&        stream);

private:
  class impl;

  explicit srs_estimator_backend(std::unique_ptr<impl> impl_);

  std::unique_ptr<impl> pimpl;
};

/// Returns true if the build and the device can run the accelerated estimator.
bool is_srs_estimator_backend_available();

} // namespace cuda
} // namespace ocudu

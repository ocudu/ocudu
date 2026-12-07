// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/cuda/adt/cuda_copy.h"
#include "ocudu/cuda/adt/cuda_stream.h"
#include "ocudu/cuda/adt/device_vector.h"
#include "ocudu/cuda/phy/upper/signal_processors/srs/srs_estimator.h"
#include "ocudu/phy/upper/sequence_generators/sequence_generator_factories.h"
#include "ocudu/ran/resource_block.h"
#include "ocudu/ran/srs/srs_information.h"
#include "ocudu/ran/srs/srs_resource_configuration.h"
#include <cmath>
#include <complex>
#include <cuda_runtime.h>
#include <gtest/gtest.h>
#include <string>
#include <thread>
#include <vector>

using namespace ocudu;

namespace {

/// Returns true if a CUDA device is available to run the test.
bool has_cuda_device()
{
  int nof_devices = 0;
  return (::cudaGetDeviceCount(&nof_devices) == cudaSuccess) && (nof_devices > 0);
}

/// Shape of the sounding the cases estimate.
constexpr unsigned nof_prb          = 52;
constexpr unsigned grid_nof_subc    = nof_prb * static_cast<unsigned>(NOF_SUBCARRIERS_PER_RB);
constexpr unsigned grid_nof_symbols = 14;
constexpr unsigned start_symbol     = 13;
constexpr unsigned nof_srs_symbols  = 1;
constexpr unsigned comb_size        = 2;
constexpr unsigned scs_khz          = 30;

/// Channel the grid is built with, so that the estimate has something known to recover.
cf_t make_channel_coefficient(unsigned i_rx_port, unsigned i_tx_port)
{
  float real = 0.5F + 0.25F * static_cast<float>(i_rx_port);
  float imag = -0.125F * static_cast<float>(i_tx_port + 1U);
  return {real, imag};
}

class srs_estimator_kernel_test : public ::testing::Test
{
protected:
  void SetUp() override
  {
    ASSERT_TRUE(has_cuda_device()) << "No CUDA device available";

    cuda::cuda_expected<cuda::cuda_stream> created_stream = cuda::cuda_stream::create();
    ASSERT_TRUE(created_stream.has_value());
    stream = std::move(created_stream.value());

    cuda::cuda_expected<cuda::srs_estimator_backend> created = cuda::srs_estimator_backend::create();
    ASSERT_TRUE(created.has_value()) << created.error();
    gpu = std::move(created.value());

    sequence_generator = create_low_papr_sequence_generator_sw_factory()->create();
    ASSERT_NE(sequence_generator, nullptr);
  }

  /// Builds the sounding resource the cases share, for \c nof_tx_ports transmit ports.
  static srs_resource_configuration make_resource(unsigned nof_tx_ports)
  {
    srs_resource_configuration resource = {};
    resource.nof_antenna_ports          = static_cast<srs_resource_configuration::one_two_four_enum>(nof_tx_ports);
    resource.nof_symbols                = srs_nof_symbols::n1;
    resource.start_symbol               = start_symbol;
    resource.configuration_index        = 0;
    resource.sequence_id                = 0;
    resource.bandwidth_index            = 0;
    resource.comb_size                  = tx_comb_size::n2;
    resource.comb_offset                = 0;
    resource.cyclic_shift               = 0;
    resource.freq_position              = 0;
    resource.freq_shift                 = 0;
    resource.freq_hopping               = 0;
    resource.hopping                    = srs_group_or_sequence_hopping::neither;
    return resource;
  }

  /// \brief Builds a grid carrying the sounding of every transmit port through a known channel.
  ///
  /// \return The grid, of brain floating point pairs, indexed by port, symbol and subcarrier.
  std::vector<cbf16_t> make_grid(const srs_resource_configuration& resource,
                                 unsigned                          nof_rx_ports,
                                 unsigned                          nof_tx_ports,
                                 std::vector<cf_t>&                sequences_out)
  {
    unsigned sequence_length = get_srs_information(resource, 0).sequence_length;
    sequences_out.resize(nof_tx_ports * sequence_length);

    std::vector<cbf16_t> grid(static_cast<std::size_t>(nof_rx_ports) * grid_nof_symbols * grid_nof_subc, cbf16_t());
    std::vector<cf_t>    accumulator(grid.size(), cf_t());

    for (unsigned i_tx_port = 0; i_tx_port != nof_tx_ports; ++i_tx_port) {
      srs_information   info = get_srs_information(resource, i_tx_port);
      std::vector<cf_t> sequence(info.sequence_length);
      sequence_generator->generate(
          span<cf_t>(sequence), info.sequence_group, info.sequence_number, info.n_cs, info.n_cs_max);
      std::copy(sequence.begin(), sequence.end(), sequences_out.begin() + i_tx_port * sequence_length);

      for (unsigned i_rx_port = 0; i_rx_port != nof_rx_ports; ++i_rx_port) {
        cf_t channel = make_channel_coefficient(i_rx_port, i_tx_port);
        for (unsigned i_symbol = start_symbol; i_symbol != start_symbol + nof_srs_symbols; ++i_symbol) {
          std::size_t symbol_base = (static_cast<std::size_t>(i_rx_port) * grid_nof_symbols + i_symbol) * grid_nof_subc;
          for (unsigned i_re = 0; i_re != info.sequence_length; ++i_re) {
            unsigned k = info.mapping_initial_subcarrier + i_re * info.comb_size;
            accumulator[symbol_base + k] += channel * sequence[i_re];
          }
        }
      }
    }

    for (std::size_t i = 0; i != grid.size(); ++i) {
      grid[i] = accumulator[i];
    }
    return grid;
  }

  /// Fills in the shape the backend is configured with.
  static cuda::srs_estimator_geometry
  make_geometry(const srs_resource_configuration& resource, unsigned nof_rx_ports, unsigned nof_tx_ports)
  {
    srs_information info = get_srs_information(resource, 0);

    cuda::srs_estimator_geometry geometry = {};
    geometry.nof_rx_ports                 = nof_rx_ports;
    geometry.nof_tx_ports                 = nof_tx_ports;
    geometry.nof_symbols                  = nof_srs_symbols;
    geometry.start_symbol                 = start_symbol;
    geometry.sequence_length              = info.sequence_length;
    geometry.comb_size                    = info.comb_size;
    geometry.grid_nof_ports               = nof_rx_ports;
    geometry.grid_nof_symbols             = grid_nof_symbols;
    geometry.grid_nof_subcarriers         = grid_nof_subc;
    geometry.scs_khz                      = scs_khz;
    // A transform of twice the sequence gives the time alignment enough resolution for a sounding
    // that arrives without delay.
    geometry.dft_size       = 2048;
    geometry.ta_max_samples = 64;
    for (unsigned i_tx_port = 0; i_tx_port != nof_tx_ports; ++i_tx_port) {
      geometry.initial_subcarrier[i_tx_port] = get_srs_information(resource, i_tx_port).mapping_initial_subcarrier;
    }
    for (unsigned i_rx_port = 0; i_rx_port != nof_rx_ports; ++i_rx_port) {
      geometry.rx_ports[i_rx_port] = i_rx_port;
    }
    return geometry;
  }

  /// Runs an estimate over a grid built for the given port counts.
  void estimate(unsigned nof_rx_ports, unsigned nof_tx_ports, cuda::srs_estimator_result& result)
  {
    srs_resource_configuration resource = make_resource(nof_tx_ports);

    std::vector<cf_t>    sequences;
    std::vector<cbf16_t> grid = make_grid(resource, nof_rx_ports, nof_tx_ports, sequences);

    cuda::srs_estimator_geometry geometry = make_geometry(resource, nof_rx_ports, nof_tx_ports);
    ASSERT_TRUE(gpu.configure(geometry, span<const cf_t>(sequences), stream).has_value());

    cuda::cuda_expected<cuda::device_vector<cbf16_t>> d_grid = cuda::device_vector<cbf16_t>::create(grid.size());
    ASSERT_TRUE(d_grid.has_value());
    ASSERT_TRUE(cuda::copy_to_device(d_grid.value(), span<const cbf16_t>(grid)).has_value());

    cuda::cuda_expected<cuda::srs_estimator_outcome> outcome =
        gpu.estimate(result, d_grid.value().data(), std::chrono::milliseconds(100), stream);

    // An estimate that gives up on the bound, and one that fails, leave their kernels queued, and
    // those kernels read the grid and the sequences this function holds. The stream is drained
    // before the outcome is reported, so nothing returns from here while a kernel is still
    // reading a buffer that the return destroys. An estimate that runs has drained it already.
    if (!outcome.has_value() || (outcome.value() != cuda::srs_estimator_outcome::estimated)) {
      cuda::cuda_result drained = stream.synchronize();
      EXPECT_TRUE(drained.has_value()) << drained.error();
    }

    ASSERT_TRUE(outcome.has_value()) << outcome.error();
    ASSERT_EQ(outcome.value(), cuda::srs_estimator_outcome::estimated);
  }

  cuda::cuda_stream                            stream;
  cuda::srs_estimator_backend                  gpu;
  std::unique_ptr<low_papr_sequence_generator> sequence_generator;
};

} // namespace

TEST_F(srs_estimator_kernel_test, the_phase_of_the_channel_of_1_port_is_recovered)
{
  cuda::srs_estimator_result result;
  ASSERT_NO_FATAL_FAILURE(estimate(1, 1, result));

  // The reported matrix carries the signal to noise ratio: every coefficient is scaled by the
  // inverse of the noise standard deviation, which a noiseless grid leaves large and ill
  // conditioned. The phase survives that scaling, so it is what the channel is recovered from.
  ASSERT_EQ(result.measurements.coefficients.size(), 1U);
  cf_t expected = make_channel_coefficient(0, 0);
  cf_t actual   = result.measurements.coefficients[0];
  ASSERT_GT(std::abs(actual), 0.0F);
  EXPECT_NEAR(std::arg(actual), std::arg(expected), 0.05F);
}

TEST_F(srs_estimator_kernel_test, the_channel_of_every_port_pair_is_recovered_up_to_a_common_scale)
{
  cuda::srs_estimator_result result;
  ASSERT_NO_FATAL_FAILURE(estimate(2, 2, result));

  // Every coefficient shares the one scale of the normalisation, so the matrix is compared against
  // the channel through the ratio each coefficient bears to the first.
  ASSERT_EQ(result.measurements.coefficients.size(), 4U);
  cf_t reference_actual   = result.measurements.coefficients[0];
  cf_t reference_expected = make_channel_coefficient(0, 0);
  ASSERT_GT(std::abs(reference_actual), 0.0F);

  for (unsigned i_rx_port = 0; i_rx_port != 2; ++i_rx_port) {
    for (unsigned i_tx_port = 0; i_tx_port != 2; ++i_tx_port) {
      cf_t actual_ratio   = result.measurements.coefficients[i_rx_port * 2 + i_tx_port] / reference_actual;
      cf_t expected_ratio = make_channel_coefficient(i_rx_port, i_tx_port) / reference_expected;
      EXPECT_NEAR(actual_ratio.real(), expected_ratio.real(), 0.05F) << "port pair " << i_rx_port << ", " << i_tx_port;
      EXPECT_NEAR(actual_ratio.imag(), expected_ratio.imag(), 0.05F) << "port pair " << i_rx_port << ", " << i_tx_port;
    }
  }
}

TEST_F(srs_estimator_kernel_test, a_sounding_that_arrives_without_delay_reports_no_time_alignment)
{
  cuda::srs_estimator_result result;
  ASSERT_NO_FATAL_FAILURE(estimate(1, 1, result));

  // The grid carries the sequence as it was generated, so the correlation peaks at the first lag.
  EXPECT_NEAR(result.time_alignment.time_alignment_s, 0.0F, result.time_alignment.resolution_s);
  EXPECT_GT(result.time_alignment.resolution_s, 0.0F);
}

TEST_F(srs_estimator_kernel_test, the_powers_the_measurement_rests_on_are_reported)
{
  // The sounding sequence is unit modulus and the grid carries it through a channel that adds no
  // noise, so a received pilot holds the power of the channel it came through. The energy per
  // resource element sums the transmit ports that share a resource element and averages over the
  // receive ports, and the received power of the reference signal averages over the port pairs.
  //
  // The grid is held as brain floating point, which keeps 8 bits of mantissa, so the powers are
  // compared within a tolerance well above that quantization and well under the distance to any
  // value that does not depend on the grid.
  constexpr float tolerance = 0.02F;

  cuda::srs_estimator_result one_pair;
  ASSERT_NO_FATAL_FAILURE(estimate(1, 1, one_pair));

  float one_pair_power = std::norm(make_channel_coefficient(0, 0));
  EXPECT_NEAR(one_pair.measurements.epre_linear, one_pair_power, tolerance * one_pair_power);
  EXPECT_NEAR(one_pair.measurements.rsrp_linear, one_pair_power, tolerance * one_pair_power);

  // A noiseless grid leaves the fit nothing to account for, so what the variance holds is the
  // quantization of the grid alone.
  EXPECT_LT(one_pair.measurements.noise_variance, tolerance * one_pair.measurements.rsrp_linear);

  cuda::srs_estimator_result four_pairs;
  ASSERT_NO_FATAL_FAILURE(estimate(2, 2, four_pairs));

  float total_power = 0.0F;
  for (unsigned i_rx_port = 0; i_rx_port != 2; ++i_rx_port) {
    for (unsigned i_tx_port = 0; i_tx_port != 2; ++i_tx_port) {
      total_power += std::norm(make_channel_coefficient(i_rx_port, i_tx_port));
    }
  }

  // 2 transmit ports sound 2 receive ports here, so the energy per resource element is half of
  // the power of the 4 port pairs and the received power a quarter of it. Neither is what the
  // case above reports, and neither is a constant the estimate could carry.
  EXPECT_NEAR(four_pairs.measurements.epre_linear, total_power / 2.0F, tolerance * total_power / 2.0F);
  EXPECT_NEAR(four_pairs.measurements.rsrp_linear, total_power / 4.0F, tolerance * total_power / 4.0F);
  EXPECT_LT(four_pairs.measurements.noise_variance, tolerance * four_pairs.measurements.rsrp_linear);
}

TEST_F(srs_estimator_kernel_test, a_geometry_the_kernels_cannot_index_is_rejected)
{
  srs_resource_configuration resource = make_resource(2);
  std::vector<cf_t>          sequences;
  std::vector<cbf16_t>       grid = make_grid(resource, 2, 2, sequences);

  cuda::srs_estimator_geometry valid = make_geometry(resource, 2, 2);
  ASSERT_TRUE(gpu.configure(valid, span<const cf_t>(sequences), stream).has_value());

  // The inverse transform path packs the sequence of a port pair into a block of dft_size. The
  // block is the largest power of 2 under the sequence, so that VkFFT plans the transform over it
  // and the geometry is refused for the size of the block rather than for its factorisation.
  unsigned block = 1;
  while (block * 2U < valid.sequence_length) {
    block *= 2U;
  }
  ASSERT_LT(block, valid.sequence_length);
  cuda::srs_estimator_geometry sequence_over_transform = valid;
  sequence_over_transform.dft_size                     = block;
  sequence_over_transform.ta_max_samples               = block / 2U;
  EXPECT_FALSE(gpu.configure(sequence_over_transform, span<const cf_t>(sequences), stream).has_value());

  // The time alignment divides by a sampling rate the subcarrier spacing carries.
  cuda::srs_estimator_geometry no_subcarrier_spacing = valid;
  no_subcarrier_spacing.scs_khz                      = 0;
  EXPECT_FALSE(gpu.configure(no_subcarrier_spacing, span<const cf_t>(sequences), stream).has_value());

  // A grid holding more elements than the index of the extraction kernel reaches.
  cuda::srs_estimator_geometry grid_over_index = valid;
  grid_over_index.grid_nof_subcarriers         = 100000000;
  EXPECT_FALSE(gpu.configure(grid_over_index, span<const cf_t>(sequences), stream).has_value());

  // A comb that carries the last subcarrier of the mapping past what an int holds.
  cuda::srs_estimator_geometry comb_over_index = valid;
  comb_over_index.comb_size                    = 100000000;
  EXPECT_FALSE(gpu.configure(comb_over_index, span<const cf_t>(sequences), stream).has_value());

  // A grid whose dimensions carry their product past what the widest signed type holds. Each
  // dimension is within what the shape takes, and the sounding sits inside the grid, so the
  // refusal rests on the product and on nothing else.
  cuda::srs_estimator_geometry grid_over_product = valid;
  grid_over_product.grid_nof_ports               = 1073741824;
  grid_over_product.grid_nof_symbols             = 1073741824;
  grid_over_product.grid_nof_subcarriers         = 1073741824;
  EXPECT_FALSE(gpu.configure(grid_over_product, span<const cf_t>(sequences), stream).has_value());
}

TEST_F(srs_estimator_kernel_test, interleaved_pilots_without_a_second_transmit_port_are_rejected)
{
  srs_resource_configuration resource = make_resource(1);
  std::vector<cf_t>          sequences;
  std::vector<cbf16_t>       grid = make_grid(resource, 1, 1, sequences);

  cuda::srs_estimator_geometry geometry = make_geometry(resource, 1, 1);
  ASSERT_TRUE(gpu.configure(geometry, span<const cf_t>(sequences), stream).has_value());

  // The second noise set the interleaved pilots carry is produced by the 2nd transmit port, and
  // the kernel that reads the sets launches both whenever the pilots are interleaved.
  geometry.interleaved_pilots = true;
  EXPECT_FALSE(gpu.configure(geometry, span<const cf_t>(sequences), stream).has_value());
}

TEST_F(srs_estimator_kernel_test, a_sounding_that_leaves_the_noise_no_observation_is_rejected)
{
  srs_resource_configuration resource = make_resource(2);
  std::vector<cf_t>          sequences;
  std::vector<cbf16_t>       grid = make_grid(resource, 2, 2, sequences);

  cuda::srs_estimator_geometry geometry = make_geometry(resource, 2, 2);
  ASSERT_TRUE(gpu.configure(geometry, span<const cf_t>(sequences), stream).has_value());

  // One pilot on one symbol is spent by the fit of the 2 transmit ports, so the variance would
  // divide by nothing left over.
  geometry.sequence_length = 1;
  EXPECT_FALSE(gpu.configure(geometry, span<const cf_t>(sequences.data(), 2), stream).has_value());
}

TEST_F(srs_estimator_kernel_test, a_correlation_window_short_of_the_time_alignment_search_is_rejected)
{
  srs_resource_configuration resource = make_resource(2);
  std::vector<cf_t>          sequences;
  std::vector<cbf16_t>       grid = make_grid(resource, 2, 2, sequences);

  cuda::srs_estimator_geometry valid = make_geometry(resource, 2, 2);
  ASSERT_TRUE(gpu.configure(valid, span<const cf_t>(sequences), stream).has_value());

  // The windowed correlation computes the lags the window holds and nothing writes the rest. A
  // search this wide is fitted over a stencil of 5 taps, so it reads 2 lags past the one it
  // selects, and a window holding only the search leaves that fit reading lags never written.
  cuda::srs_estimator_geometry window_under_search = valid;
  window_under_search.correlation_window_size      = valid.ta_max_samples;
  EXPECT_FALSE(gpu.configure(window_under_search, span<const cf_t>(sequences), stream).has_value());

  window_under_search.correlation_window_size = valid.ta_max_samples + 1;
  EXPECT_FALSE(gpu.configure(window_under_search, span<const cf_t>(sequences), stream).has_value());

  // A window holding the search and the stencil both is accepted, so the rejection rests on the
  // relation rather than on the windowed path itself.
  window_under_search.correlation_window_size = valid.ta_max_samples + 2;
  EXPECT_TRUE(gpu.configure(window_under_search, span<const cf_t>(sequences), stream).has_value());

  // A search of 2 lags or fewer is fitted over 3 taps, which asks the window for 1 lag past it.
  cuda::srs_estimator_geometry short_search = valid;
  short_search.ta_max_samples               = 2;
  short_search.correlation_window_size      = 2;
  EXPECT_FALSE(gpu.configure(short_search, span<const cf_t>(sequences), stream).has_value());

  short_search.correlation_window_size = 3;
  EXPECT_TRUE(gpu.configure(short_search, span<const cf_t>(sequences), stream).has_value());
}

TEST_F(srs_estimator_kernel_test, estimating_without_a_grid_is_reported)
{
  srs_resource_configuration resource = make_resource(1);
  std::vector<cf_t>          sequences;
  std::vector<cbf16_t>       grid = make_grid(resource, 1, 1, sequences);

  cuda::srs_estimator_geometry geometry = make_geometry(resource, 1, 1);
  ASSERT_TRUE(gpu.configure(geometry, span<const cf_t>(sequences), stream).has_value());

  // The estimator holds everything else an estimate reads, and the cases above run this geometry,
  // so the refusal rests on the grid that is not there.
  cuda::srs_estimator_result                       result;
  cuda::cuda_expected<cuda::srs_estimator_outcome> outcome =
      gpu.estimate(result, nullptr, std::chrono::milliseconds(100), stream);
  EXPECT_FALSE(outcome.has_value());
}

TEST_F(srs_estimator_kernel_test, a_windowed_geometry_is_correlated_after_the_twiddles_are_resized)
{
  srs_resource_configuration resource = make_resource(1);
  std::vector<cf_t>          sequences;
  std::vector<cbf16_t>       grid = make_grid(resource, 1, 1, sequences);

  // The windowed correlation reads the twiddles the configuration generates. The window holds the
  // lags the time alignment scans and the stencil it fits the peak over.
  cuda::srs_estimator_geometry windowed = make_geometry(resource, 1, 1);
  windowed.correlation_window_size      = 128;
  cuda::srs_estimator_geometry full     = windowed;
  full.correlation_window_size          = 0;

  ASSERT_TRUE(gpu.configure(windowed, span<const cf_t>(sequences), stream).has_value());

  // The full transform geometry carries no twiddles, so it resizes the block that holds them. The
  // windowed geometry that follows reads the block again.
  ASSERT_TRUE(gpu.configure(full, span<const cf_t>(sequences), stream).has_value());
  ASSERT_TRUE(gpu.configure(windowed, span<const cf_t>(sequences), stream).has_value());

  cuda::cuda_expected<cuda::device_vector<cbf16_t>> d_grid = cuda::device_vector<cbf16_t>::create(grid.size());
  ASSERT_TRUE(d_grid.has_value());
  ASSERT_TRUE(cuda::copy_to_device(d_grid.value(), span<const cbf16_t>(grid)).has_value());

  cuda::srs_estimator_result                       result;
  cuda::cuda_expected<cuda::srs_estimator_outcome> outcome =
      gpu.estimate(result, d_grid.value().data(), std::chrono::milliseconds(100), stream);
  if (!outcome.has_value() || (outcome.value() != cuda::srs_estimator_outcome::estimated)) {
    cuda::cuda_result drained = stream.synchronize();
    EXPECT_TRUE(drained.has_value()) << drained.error();
  }
  ASSERT_TRUE(outcome.has_value()) << outcome.error();
  ASSERT_EQ(outcome.value(), cuda::srs_estimator_outcome::estimated);

  // The channel the grid carries is recovered through the phase, as the full transform path
  // recovers it, and the sounding arrives without delay.
  ASSERT_EQ(result.measurements.coefficients.size(), 1U);
  cf_t actual = result.measurements.coefficients[0];
  ASSERT_GT(std::abs(actual), 0.0F);
  EXPECT_NEAR(std::arg(actual), std::arg(make_channel_coefficient(0, 0)), 0.05F);
  EXPECT_NEAR(result.time_alignment.time_alignment_s, 0.0F, result.time_alignment.resolution_s);
}

TEST_F(srs_estimator_kernel_test, an_estimator_holds_a_shape_only_while_a_configure_has_succeeded)
{
  srs_resource_configuration resource = make_resource(2);
  std::vector<cf_t>          sequences;
  std::vector<cbf16_t>       grid = make_grid(resource, 2, 2, sequences);

  cuda::cuda_expected<cuda::srs_estimator_backend> created = cuda::srs_estimator_backend::create();
  ASSERT_TRUE(created.has_value()) << created.error();

  // The estimator reserves the device memory an estimate works in when it is configured, so until
  // a configure has succeeded there is nothing for the kernels to read or write.
  EXPECT_FALSE(created.value().is_valid());

  cuda::cuda_expected<cuda::device_vector<cbf16_t>> d_grid = cuda::device_vector<cbf16_t>::create(grid.size());
  ASSERT_TRUE(d_grid.has_value());
  ASSERT_TRUE(cuda::copy_to_device(d_grid.value(), span<const cbf16_t>(grid)).has_value());

  // The grid is one the estimator could read, so the refusal rests on the shape it does not hold.
  cuda::srs_estimator_result result;
  EXPECT_FALSE(
      created.value().estimate(result, d_grid.value().data(), std::chrono::milliseconds(100), stream).has_value());

  cuda::srs_estimator_geometry valid = make_geometry(resource, 2, 2);
  ASSERT_TRUE(created.value().configure(valid, span<const cf_t>(sequences), stream).has_value());
  EXPECT_TRUE(created.value().is_valid());

  // A configure that is refused takes the shape with it, so the shape the previous configure left
  // is not what a later estimate runs against.
  cuda::srs_estimator_geometry refused = valid;
  refused.scs_khz                      = 0;
  EXPECT_FALSE(created.value().configure(refused, span<const cf_t>(sequences), stream).has_value());
  EXPECT_FALSE(created.value().is_valid());
  EXPECT_FALSE(
      created.value().estimate(result, d_grid.value().data(), std::chrono::milliseconds(100), stream).has_value());

  // A configure that succeeds makes the estimator usable again, so the estimate that follows it
  // reports a result and not only a call that returned.
  ASSERT_TRUE(created.value().configure(valid, span<const cf_t>(sequences), stream).has_value());
  EXPECT_TRUE(created.value().is_valid());
  cuda::cuda_expected<cuda::srs_estimator_outcome> outcome =
      created.value().estimate(result, d_grid.value().data(), std::chrono::milliseconds(100), stream);

  // An estimate that reports anything but a result leaves its kernels on the stream, and the grid
  // they read is released where this case returns.
  if (!outcome.has_value() || (outcome.value() != cuda::srs_estimator_outcome::estimated)) {
    cuda::cuda_result drained = stream.synchronize();
    EXPECT_TRUE(drained.has_value()) << drained.error();
  }

  ASSERT_TRUE(outcome.has_value()) << outcome.error();
  EXPECT_EQ(outcome.value(), cuda::srs_estimator_outcome::estimated);
}

TEST_F(srs_estimator_kernel_test, estimators_on_several_threads_each_report_their_own_result)
{
  srs_resource_configuration resource = make_resource(1);
  std::vector<cf_t>          sequences;
  std::vector<cbf16_t>       grid = make_grid(resource, 1, 1, sequences);

  // The windowed geometry is the one that captures a graph, and the capture of an estimator is
  // skipped where another estimator holds the capture. Every estimate reports its own result
  // whether it ran from a graph or from the kernels launched directly.
  cuda::srs_estimator_geometry windowed = make_geometry(resource, 1, 1);
  windowed.correlation_window_size      = 128;

  constexpr unsigned nof_threads   = 4;
  constexpr unsigned nof_estimates = 8;

  struct record {
    bool        ok       = false;
    unsigned    nof_done = 0;
    float       phase    = 0.0F;
    std::string error;
  };
  std::vector<record>      records(nof_threads);
  std::vector<std::thread> threads;

  for (unsigned i_thread = 0; i_thread != nof_threads; ++i_thread) {
    threads.emplace_back([&, i_thread]() {
      record& rec = records[i_thread];

      cuda::cuda_expected<cuda::cuda_stream> created_stream = cuda::cuda_stream::create();
      if (!created_stream.has_value()) {
        rec.error = created_stream.error();
        return;
      }
      cuda::cuda_stream own_stream = std::move(created_stream.value());

      cuda::cuda_expected<cuda::srs_estimator_backend> created = cuda::srs_estimator_backend::create();
      if (!created.has_value()) {
        rec.error = created.error();
        return;
      }
      cuda::srs_estimator_backend own_gpu = std::move(created.value());

      if (!own_gpu.configure(windowed, span<const cf_t>(sequences), own_stream).has_value()) {
        rec.error = "the configuration of the estimator was refused";
        return;
      }

      cuda::cuda_expected<cuda::device_vector<cbf16_t>> own_grid = cuda::device_vector<cbf16_t>::create(grid.size());
      if (!own_grid.has_value()) {
        rec.error = own_grid.error();
        return;
      }
      // The copy is queued on this thread's own stream rather than taken through the blocking
      // copy_to_device(), which synchronizes the whole device and is refused while any thread
      // captures a graph.
      cuda::cuda_result copied = cuda::copy_to_device_async(own_grid.value(), span<const cbf16_t>(grid), own_stream);
      if (!copied.has_value()) {
        rec.error = copied.error();
        return;
      }
      cuda::cuda_result drained = own_stream.synchronize();
      if (!drained.has_value()) {
        rec.error = drained.error();
        return;
      }

      for (unsigned i_estimate = 0; i_estimate != nof_estimates; ++i_estimate) {
        cuda::srs_estimator_result                       result;
        cuda::cuda_expected<cuda::srs_estimator_outcome> outcome =
            own_gpu.estimate(result, own_grid.value().data(), std::chrono::milliseconds(500), own_stream);

        // An estimate that reports anything but a result leaves its kernels on the stream, and the
        // grid they read is released where this thread returns.
        if (!outcome.has_value() || (outcome.value() != cuda::srs_estimator_outcome::estimated)) {
          static_cast<void>(own_stream.synchronize());
          rec.error = outcome.has_value() ? "the estimate reported no result" : outcome.error();
          return;
        }
        if (result.measurements.coefficients.empty()) {
          rec.error = "the estimate carried no coefficient";
          return;
        }
        rec.phase = std::arg(result.measurements.coefficients[0]);
        ++rec.nof_done;
      }
      rec.ok = true;
    });
  }

  for (std::thread& worker : threads) {
    worker.join();
  }

  for (unsigned i_thread = 0; i_thread != nof_threads; ++i_thread) {
    EXPECT_TRUE(records[i_thread].ok) << records[i_thread].error;
    EXPECT_EQ(records[i_thread].nof_done, nof_estimates);
    EXPECT_NEAR(records[i_thread].phase, std::arg(make_channel_coefficient(0, 0)), 0.05F);
  }
}

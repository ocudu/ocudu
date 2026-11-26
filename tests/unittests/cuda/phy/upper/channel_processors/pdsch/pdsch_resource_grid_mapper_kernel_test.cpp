// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/cuda/adt/cuda_copy.h"
#include "ocudu/cuda/adt/cuda_stream.h"
#include "ocudu/cuda/adt/device_vector.h"
#include "ocudu/cuda/phy/upper/channel_processors/pdsch/pdsch_resource_grid_mapper.h"
#include "ocudu/phy/generic_functions/precoding/precoding_factories.h"
#include "ocudu/phy/support/re_buffer.h"
#include <cmath>
#include <cuda_runtime.h>
#include <gtest/gtest.h>
#include <random>
#include <vector>

using namespace ocudu;

namespace {

/// Word the grid is filled with before the mapping, to tell a resource element the kernel wrote
/// from one it left alone.
constexpr uint16_t untouched = 0xbeef;

/// Returns true if a CUDA device is available to run the test.
bool has_cuda_device()
{
  int nof_devices = 0;
  return (::cudaGetDeviceCount(&nof_devices) == cudaSuccess) && (nof_devices > 0);
}

/// Builds the modulation symbols of a grant, the same for a given shape on every run.
std::vector<int8_t> make_symbols(unsigned nof_re, unsigned nof_layers)
{
  std::vector<int8_t>                    symbols(2 * nof_re * nof_layers);
  std::mt19937                           rgen(0x5eed);
  std::uniform_int_distribution<int16_t> dist(-127, 127);
  for (int8_t& value : symbols) {
    value = static_cast<int8_t>(dist(rgen));
  }
  return symbols;
}

/// Builds a precoding matrix whose weights carry an imaginary part, the same on every run.
precoding_weight_matrix make_precoding(unsigned nof_layers, unsigned nof_ports)
{
  precoding_weight_matrix               precoding(nof_layers, nof_ports);
  std::mt19937                          rgen(0xc0ffee);
  std::uniform_real_distribution<float> dist(-0.7F, 0.7F);
  for (unsigned i_port = 0; i_port != nof_ports; ++i_port) {
    for (unsigned i_layer = 0; i_layer != nof_layers; ++i_layer) {
      precoding.set_coefficient(cf_t(dist(rgen), dist(rgen)), i_layer, i_port);
    }
  }
  return precoding;
}

/// Builds the offsets of a grant, spread over a port so that the mapping is not contiguous.
std::vector<uint32_t> make_offsets(unsigned nof_re, unsigned nof_grid_re_per_port)
{
  std::vector<uint32_t> offsets(nof_re);
  for (unsigned i_re = 0; i_re != nof_re; ++i_re) {
    offsets[i_re] = (i_re * 3) % nof_grid_re_per_port;
  }
  return offsets;
}

/// \brief Precodes 1 resource element the way the x86 channel precoders do.
///
/// The first layer opens the sum with a multiplication, and every layer after it is fused into the
/// running sum. Each product reaching std::fma as an argument keeps the compiler from fusing it
/// anywhere else, so the reference is the same on every host.
cf_t precode_resource_element(span<const int8_t> symbols, span<const cf_t> port_coefficients)
{
  unsigned nof_layers = port_coefficients.size();

  float first_re   = static_cast<float>(symbols[0]);
  float first_im   = static_cast<float>(symbols[1]);
  float first_w_re = port_coefficients[0].real();
  float first_w_im = port_coefficients[0].imag();
  float crossed_re = first_im * first_w_im;
  float crossed_im = first_im * first_w_re;
  float sum_re     = std::fma(first_re, first_w_re, -crossed_re);
  float sum_im     = std::fma(first_re, first_w_im, crossed_im);

  for (unsigned i_layer = 1; i_layer != nof_layers; ++i_layer) {
    float x_re = static_cast<float>(symbols[2 * i_layer]);
    float x_im = static_cast<float>(symbols[2 * i_layer + 1]);
    float w_re = port_coefficients[i_layer].real();
    float w_im = port_coefficients[i_layer].imag();

    sum_re = std::fma(-x_im, w_im, std::fma(x_re, w_re, sum_re));
    sum_im = std::fma(x_im, w_re, std::fma(x_re, w_im, sum_im));
  }

  return {sum_re, sum_im};
}

class pdsch_resource_grid_mapper_kernel_test : public ::testing::Test
{
protected:
  void SetUp() override
  {
    ASSERT_TRUE(has_cuda_device()) << "No CUDA device available";

    cuda::cuda_expected<cuda::cuda_stream> created_stream = cuda::cuda_stream::create();
    ASSERT_TRUE(created_stream.has_value()) << created_stream.error();
    stream = std::move(created_stream.value());
  }

  /// Maps the symbols on the device and returns the grid the kernel left.
  std::vector<uint16_t> map(span<const int8_t>             symbols,
                            span<const uint32_t>           offsets,
                            unsigned                       nof_grid_re_per_port,
                            const precoding_weight_matrix& precoding)
  {
    std::vector<uint16_t> grid(2 * precoding.get_nof_ports() * nof_grid_re_per_port, untouched);

    cuda::cuda_expected<cuda::device_vector<uint16_t>> d_grid    = cuda::device_vector<uint16_t>::create(grid.size());
    cuda::cuda_expected<cuda::device_vector<int8_t>>   d_symbols = cuda::device_vector<int8_t>::create(symbols.size());
    cuda::cuda_expected<cuda::device_vector<uint32_t>> d_offsets =
        cuda::device_vector<uint32_t>::create(offsets.size());
    EXPECT_TRUE(d_grid.has_value() && d_symbols.has_value() && d_offsets.has_value());

    EXPECT_TRUE(cuda::copy_to_device(d_grid.value(), span<const uint16_t>(grid)).has_value());
    EXPECT_TRUE(cuda::copy_to_device(d_symbols.value(), symbols).has_value());
    EXPECT_TRUE(cuda::copy_to_device(d_offsets.value(), offsets).has_value());

    cuda::cuda_result mapped = cuda::map_pdsch_resource_elements(d_grid.value().data(),
                                                                 d_symbols.value().data(),
                                                                 d_offsets.value().data(),
                                                                 offsets.size(),
                                                                 nof_grid_re_per_port,
                                                                 precoding,
                                                                 stream);
    EXPECT_TRUE(mapped.has_value()) << (mapped.has_value() ? std::string() : mapped.error());
    EXPECT_TRUE(stream.synchronize().has_value());
    EXPECT_TRUE(cuda::copy_to_host(span<uint16_t>(grid), d_grid.value()).has_value());

    return grid;
  }

  cuda::cuda_stream stream;
};

} // namespace

TEST_F(pdsch_resource_grid_mapper_kernel_test, every_port_carries_the_symbol_a_single_layer_sent)
{
  constexpr unsigned nof_re               = 600;
  constexpr unsigned nof_ports            = 4;
  constexpr unsigned nof_grid_re_per_port = 1024;

  // A weight of one leaves an 8-bit symbol unchanged, and BF16 holds it exactly, so the grid can
  // be compared against the symbols themselves.
  precoding_weight_matrix precoding(1, nof_ports);
  for (unsigned i_port = 0; i_port != nof_ports; ++i_port) {
    precoding.set_coefficient(cf_t(1.0F, 0.0F), 0, i_port);
  }

  std::vector<int8_t>   symbols = make_symbols(nof_re, 1);
  std::vector<uint32_t> offsets = make_offsets(nof_re, nof_grid_re_per_port);
  std::vector<uint16_t> grid    = map(symbols, offsets, nof_grid_re_per_port, precoding);

  for (unsigned i_re = 0; i_re != nof_re; ++i_re) {
    uint16_t expected_real = to_bf16(static_cast<float>(symbols[2 * i_re])).value();
    uint16_t expected_imag = to_bf16(static_cast<float>(symbols[2 * i_re + 1])).value();

    for (unsigned i_port = 0; i_port != nof_ports; ++i_port) {
      unsigned i_grid = 2 * (i_port * nof_grid_re_per_port + offsets[i_re]);
      ASSERT_EQ(grid[i_grid], expected_real) << "resource element " << i_re << " port " << i_port;
      ASSERT_EQ(grid[i_grid + 1], expected_imag) << "resource element " << i_re << " port " << i_port;
    }
  }
}

TEST_F(pdsch_resource_grid_mapper_kernel_test, the_ports_of_a_resource_element_carry_the_fused_sum_of_its_layers)
{
  constexpr unsigned nof_re               = 600;
  constexpr unsigned nof_ports            = 4;
  constexpr unsigned nof_grid_re_per_port = 1024;

  for (unsigned nof_layers : {1U, 2U, 4U}) {
    precoding_weight_matrix precoding = make_precoding(nof_layers, nof_ports);
    std::vector<int8_t>     symbols   = make_symbols(nof_re, nof_layers);
    std::vector<uint32_t>   offsets   = make_offsets(nof_re, nof_grid_re_per_port);
    std::vector<uint16_t>   grid      = map(symbols, offsets, nof_grid_re_per_port, precoding);

    for (unsigned i_port = 0; i_port != nof_ports; ++i_port) {
      span<const cf_t> port_coefficients = precoding.get_port_coefficients(i_port);

      for (unsigned i_re = 0; i_re != nof_re; ++i_re) {
        span<const int8_t> re_symbols = span<const int8_t>(symbols).subspan(2 * i_re * nof_layers, 2 * nof_layers);
        cbf16_t            expected   = precode_resource_element(re_symbols, port_coefficients);

        unsigned i_grid = 2 * (i_port * nof_grid_re_per_port + offsets[i_re]);
        ASSERT_EQ(grid[i_grid], expected.real.value())
            << nof_layers << " layers, resource element " << i_re << " port " << i_port;
        ASSERT_EQ(grid[i_grid + 1], expected.imag.value())
            << nof_layers << " layers, resource element " << i_re << " port " << i_port;
      }
    }
  }
}

TEST_F(pdsch_resource_grid_mapper_kernel_test, the_grid_agrees_with_the_host_precoder)
{
  constexpr unsigned nof_re               = 600;
  constexpr unsigned nof_ports            = 4;
  constexpr unsigned nof_grid_re_per_port = 1024;
  // A host precoder reaches the same value by its own order of fused and separate products, which
  // can leave the last bit of the BF16 result elsewhere. BF16 carries 8 bits of significand.
  constexpr float relative_tolerance = 1.0F / 128.0F;

  std::shared_ptr<channel_precoder_factory> precoder_factory = create_channel_precoder_factory("auto");
  ASSERT_NE(precoder_factory, nullptr);
  std::unique_ptr<channel_precoder> precoder = precoder_factory->create();
  ASSERT_NE(precoder, nullptr);

  for (unsigned nof_layers : {1U, 2U, 4U}) {
    precoding_weight_matrix precoding = make_precoding(nof_layers, nof_ports);
    std::vector<int8_t>     symbols   = make_symbols(nof_re, nof_layers);
    std::vector<uint32_t>   offsets   = make_offsets(nof_re, nof_grid_re_per_port);
    std::vector<uint16_t>   grid      = map(symbols, offsets, nof_grid_re_per_port, precoding);

    dynamic_re_buffer<cbf16_t> expected(nof_ports, nof_re);
    expected.resize(nof_ports, nof_re);
    precoder->apply_layer_map_and_precoding(
        expected, span<const ci8_t>(reinterpret_cast<const ci8_t*>(symbols.data()), nof_re * nof_layers), precoding);

    for (unsigned i_port = 0; i_port != nof_ports; ++i_port) {
      span<const cbf16_t> port_re = expected.get_slice(i_port);

      for (unsigned i_re = 0; i_re != nof_re; ++i_re) {
        unsigned i_grid = 2 * (i_port * nof_grid_re_per_port + offsets[i_re]);

        float produced_real = to_float(bf16_t(grid[i_grid]));
        float produced_imag = to_float(bf16_t(grid[i_grid + 1]));
        float expected_real = to_float(port_re[i_re].real);
        float expected_imag = to_float(port_re[i_re].imag);

        ASSERT_NEAR(produced_real, expected_real, std::abs(expected_real) * relative_tolerance)
            << nof_layers << " layers, resource element " << i_re << " port " << i_port;
        ASSERT_NEAR(produced_imag, expected_imag, std::abs(expected_imag) * relative_tolerance)
            << nof_layers << " layers, resource element " << i_re << " port " << i_port;
      }
    }
  }
}

TEST_F(pdsch_resource_grid_mapper_kernel_test, a_resource_element_outside_a_port_is_not_written)
{
  constexpr unsigned nof_re               = 4;
  constexpr unsigned nof_ports            = 2;
  constexpr unsigned nof_grid_re_per_port = 8;

  precoding_weight_matrix precoding(1, nof_ports);
  for (unsigned i_port = 0; i_port != nof_ports; ++i_port) {
    precoding.set_coefficient(cf_t(1.0F, 0.0F), 0, i_port);
  }

  std::vector<int8_t>   symbols = make_symbols(nof_re, 1);
  std::vector<uint32_t> offsets = {0, nof_grid_re_per_port, 2 * nof_grid_re_per_port, 3};
  std::vector<uint16_t> grid    = map(symbols, offsets, nof_grid_re_per_port, precoding);

  // The grid holds the 2 resource elements whose offset falls inside a port, and nothing else.
  unsigned nof_written = 0;
  for (uint16_t word : grid) {
    nof_written += (word != untouched) ? 1 : 0;
  }
  ASSERT_EQ(nof_written, 2 * 2 * nof_ports);

  for (unsigned i_port = 0; i_port != nof_ports; ++i_port) {
    ASSERT_NE(grid[2 * (i_port * nof_grid_re_per_port + 0)], untouched);
    ASSERT_NE(grid[2 * (i_port * nof_grid_re_per_port + 3)], untouched);
  }
}

TEST_F(pdsch_resource_grid_mapper_kernel_test, a_grant_the_mapping_cannot_place_is_rejected)
{
  constexpr unsigned nof_grid_re_per_port = 8;

  precoding_weight_matrix precoding(1, 1);
  precoding.set_coefficient(cf_t(1.0F, 0.0F), 0, 0);

  cuda::cuda_expected<cuda::device_vector<uint16_t>> d_grid    = cuda::device_vector<uint16_t>::create(16);
  cuda::cuda_expected<cuda::device_vector<int8_t>>   d_symbols = cuda::device_vector<int8_t>::create(16);
  cuda::cuda_expected<cuda::device_vector<uint32_t>> d_offsets = cuda::device_vector<uint32_t>::create(8);
  ASSERT_TRUE(d_grid.has_value() && d_symbols.has_value() && d_offsets.has_value());

  ASSERT_FALSE(
      cuda::map_pdsch_resource_elements(
          nullptr, d_symbols.value().data(), d_offsets.value().data(), 8, nof_grid_re_per_port, precoding, stream)
          .has_value());
  ASSERT_FALSE(cuda::map_pdsch_resource_elements(d_grid.value().data(),
                                                 d_symbols.value().data(),
                                                 d_offsets.value().data(),
                                                 0,
                                                 nof_grid_re_per_port,
                                                 precoding,
                                                 stream)
                   .has_value());
  ASSERT_FALSE(cuda::map_pdsch_resource_elements(
                   d_grid.value().data(), d_symbols.value().data(), d_offsets.value().data(), 8, 0, precoding, stream)
                   .has_value());
}

TEST_F(pdsch_resource_grid_mapper_kernel_test, a_matrix_with_more_layers_than_ports_is_rejected)
{
  constexpr unsigned nof_grid_re_per_port = 8;

  precoding_weight_matrix precoding(2, 1);
  precoding.set_coefficient(cf_t(1.0F, 0.0F), 0, 0);
  precoding.set_coefficient(cf_t(1.0F, 0.0F), 1, 0);

  cuda::cuda_expected<cuda::device_vector<uint16_t>> d_grid    = cuda::device_vector<uint16_t>::create(16);
  cuda::cuda_expected<cuda::device_vector<int8_t>>   d_symbols = cuda::device_vector<int8_t>::create(32);
  cuda::cuda_expected<cuda::device_vector<uint32_t>> d_offsets = cuda::device_vector<uint32_t>::create(8);
  ASSERT_TRUE(d_grid.has_value() && d_symbols.has_value() && d_offsets.has_value());

  ASSERT_FALSE(cuda::map_pdsch_resource_elements(d_grid.value().data(),
                                                 d_symbols.value().data(),
                                                 d_offsets.value().data(),
                                                 8,
                                                 nof_grid_re_per_port,
                                                 precoding,
                                                 stream)
                   .has_value());
}

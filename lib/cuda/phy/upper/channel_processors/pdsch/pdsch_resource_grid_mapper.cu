// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// \brief Layer mapping and antenna port mapping of the downlink shared channel on the GPU.
///
/// A thread takes 1 resource element: it reads the symbol of each layer, forms the sum each port
/// carries, and writes those sums into the grid. The ports of a resource element are written
/// together, so the layer symbols are read once however many ports the matrix feeds.

#include "ocudu/cuda/phy/upper/channel_processors/pdsch/pdsch_resource_grid_mapper.h"
#include "ocudu/ran/pdsch/pdsch_constants.h"
#include "ocudu/ran/precoding/precoding_constants.h"
#include <cuda_runtime.h>

namespace ocudu {
namespace cuda {

namespace {

/// Number of resource elements a thread block maps.
constexpr unsigned mapper_block_size = 256;

/// \brief Precoding matrix in a form a kernel takes by value.
///
/// precoding_weight_matrix holds its coefficients in a tensor the device cannot reach, so the
/// weights are copied into this structure and passed as a kernel argument.
struct device_precoding_weights {
  /// Number of layers the matrix combines.
  unsigned nof_layers = 0;
  /// Number of ports the matrix feeds.
  unsigned nof_ports = 0;
  /// Real part of the weight of a layer on a port.
  float re[precoding_constants::MAX_NOF_PORTS][pdsch_constants::MAX_NOF_LAYERS_PER_CODEWORD] = {};
  /// Imaginary part of the weight of a layer on a port.
  float im[precoding_constants::MAX_NOF_PORTS][pdsch_constants::MAX_NOF_LAYERS_PER_CODEWORD] = {};
};

/// \brief Rounds a single precision value to the bits of a BF16 value.
///
/// The 16 least significant bits are dropped and the rest rounded half to even, which is what
/// to_bf16() does on the host.
__device__ inline uint16_t float_to_bf16_bits(float value)
{
  uint32_t bits = __float_as_uint(value);
  bits += 0x7fffU + ((bits >> 16U) & 1U);
  return static_cast<uint16_t>(bits >> 16U);
}

__global__ void map_pdsch_resource_elements_kernel(uint16_t* __restrict__ d_grid,
                                                   const int8_t* __restrict__ d_symbols,
                                                   const uint32_t* __restrict__ d_re_offsets,
                                                   unsigned                 nof_re,
                                                   unsigned                 nof_grid_re_per_port,
                                                   device_precoding_weights weights)
{
  unsigned i_re = blockIdx.x * blockDim.x + threadIdx.x;
  if (i_re >= nof_re) {
    return;
  }

  // A mapping that disagrees with the grid would write over whatever follows the port.
  unsigned re_offset = d_re_offsets[i_re];
  if (re_offset >= nof_grid_re_per_port) {
    return;
  }

  float layer_re[pdsch_constants::MAX_NOF_LAYERS_PER_CODEWORD];
  float layer_im[pdsch_constants::MAX_NOF_LAYERS_PER_CODEWORD];
  for (unsigned i_layer = 0; i_layer != weights.nof_layers; ++i_layer) {
    unsigned i_symbol = i_re * weights.nof_layers + i_layer;
    layer_re[i_layer] = static_cast<float>(d_symbols[2U * i_symbol]);
    layer_im[i_layer] = static_cast<float>(d_symbols[2U * i_symbol + 1U]);
  }

  for (unsigned i_port = 0; i_port != weights.nof_ports; ++i_port) {
    // The first layer opens the sum with a multiplication, and every layer after it is fused into
    // the running sum. The intrinsics name each rounding, so the value rounded to BF16 below is
    // the value the host precoder rounds.
    float w_re   = weights.re[i_port][0];
    float w_im   = weights.im[i_port][0];
    float sum_re = __fmaf_rn(layer_re[0], w_re, -__fmul_rn(layer_im[0], w_im));
    float sum_im = __fmaf_rn(layer_re[0], w_im, __fmul_rn(layer_im[0], w_re));

    for (unsigned i_layer = 1; i_layer != weights.nof_layers; ++i_layer) {
      w_re       = weights.re[i_port][i_layer];
      w_im       = weights.im[i_port][i_layer];
      float x_re = layer_re[i_layer];
      float x_im = layer_im[i_layer];

      sum_re = __fmaf_rn(-x_im, w_im, __fmaf_rn(x_re, w_re, sum_re));
      sum_im = __fmaf_rn(x_im, w_re, __fmaf_rn(x_re, w_im, sum_im));
    }

    unsigned i_grid     = 2U * (i_port * nof_grid_re_per_port + re_offset);
    d_grid[i_grid]      = float_to_bf16_bits(sum_re);
    d_grid[i_grid + 1U] = float_to_bf16_bits(sum_im);
  }
}

} // namespace

cuda_result map_pdsch_resource_elements(uint16_t*                      d_grid,
                                        const int8_t*                  d_symbols,
                                        const uint32_t*                d_re_offsets,
                                        unsigned                       nof_re,
                                        unsigned                       nof_grid_re_per_port,
                                        const precoding_weight_matrix& precoding,
                                        const cuda_stream&             stream)
{
  if ((d_grid == nullptr) || (d_symbols == nullptr) || (d_re_offsets == nullptr)) {
    return make_unexpected(std::string("The resource element mapping call carries no buffer to work on"));
  }
  if ((nof_re == 0) || (nof_grid_re_per_port == 0)) {
    return make_unexpected(std::string("The resource element mapping call carries an empty grant or grid"));
  }

  unsigned nof_layers = precoding.get_nof_layers();
  unsigned nof_ports  = precoding.get_nof_ports();
  if ((nof_layers == 0) || (nof_layers > pdsch_constants::MAX_NOF_LAYERS_PER_CODEWORD)) {
    return make_unexpected(std::string("The number of layers is outside what a codeword is mapped to"));
  }
  if ((nof_ports < nof_layers) || (nof_ports > precoding_constants::MAX_NOF_PORTS)) {
    return make_unexpected(std::string("The number of ports is outside what the precoding matrix feeds"));
  }

  device_precoding_weights weights;
  weights.nof_layers = nof_layers;
  weights.nof_ports  = nof_ports;
  for (unsigned i_port = 0; i_port != nof_ports; ++i_port) {
    span<const cf_t> port_coefficients = precoding.get_port_coefficients(i_port);
    for (unsigned i_layer = 0; i_layer != nof_layers; ++i_layer) {
      weights.re[i_port][i_layer] = port_coefficients[i_layer].real();
      weights.im[i_port][i_layer] = port_coefficients[i_layer].imag();
    }
  }

  unsigned nof_blocks = (nof_re + mapper_block_size - 1) / mapper_block_size;

  ::cudaStream_t native_stream = static_cast<::cudaStream_t>(stream.native());
  map_pdsch_resource_elements_kernel<<<nof_blocks, mapper_block_size, 0, native_stream>>>(
      d_grid, d_symbols, d_re_offsets, nof_re, nof_grid_re_per_port, weights);

  return check_last_cuda_error("PDSCH resource element mapping");
}

} // namespace cuda
} // namespace ocudu

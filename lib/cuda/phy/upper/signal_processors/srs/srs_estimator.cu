// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// \brief Sounding Reference Signal channel estimation kernels.

#include "vkFFT.h"
#include "ocudu/cuda/adt/cuda_error.h"
#include "ocudu/cuda/adt/device_vector.h"
#include "ocudu/cuda/phy/upper/signal_processors/srs/srs_estimator.h"
#include <algorithm>
#include <cfloat>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cuComplex.h>
#include <cuda.h>
#include <cuda_runtime.h>
#include <memory>
#include <mutex>

namespace ocudu {
namespace cuda {

// Shapes the kernels read. They mirror srs_estimator_geometry and the result structures, in the
// layout the device code indexes, and are converted at the boundary of the class below.

struct srs_estimator_cf_t {
  float real;
  float imag;
};

struct srs_estimator_config_t {
  int nof_rx_ports;
  int nof_tx_ports;
  int nof_symbols;
  int start_symbol;
  int sequence_length;
  int comb_size;
  int grid_nof_ports;
  int grid_nof_symbols;
  int grid_nof_subcarriers;
  int scs_khz;
  int dft_size;
  int correlation_window_size;
  int ta_max_samples;
  int interleaved_pilots;
  int mapping_initial_subcarrier[SRS_ESTIMATOR_MAX_TX_PORTS];
  int rx_ports[SRS_ESTIMATOR_MAX_RX_PORTS];
};

struct srs_estimator_metrics_t {
  srs_estimator_cf_t coeff[SRS_ESTIMATOR_MAX_RX_PORTS * SRS_ESTIMATOR_MAX_TX_PORTS];
  float              epre_linear;
  float              rsrp_linear;
  float              noise_variance;
  float              epre_dB;
  float              rsrp_dB;
};

struct srs_estimator_time_alignment_t {
  float time_alignment_s;
  float resolution_s;
  float min_s;
  float max_s;
};

struct srs_estimator_device_result {
  srs_estimator_time_alignment_t time_alignment;
  srs_estimator_metrics_t        metrics;
};

class srs_estimator_backend::impl
{
public:
  // Operations on the estimator state, kept out of the interface.
  static void        destroy_graph(impl* ctx);
  static void        destroy_vkfft_plan(impl* ctx);
  static bool        ensure_capacity(impl* ctx);
  static bool        ensure_vkfft_plan(impl* ctx, cudaStream_t stream);
  static cuda_result launch_fast_auto_ta_operations(impl* handle, const void* d_grid_cbf16, cudaStream_t stream);
  static std::unique_ptr<impl> create();
  static cuda_result
  configure(impl* handle, const srs_estimator_config_t* cfg, const srs_estimator_cf_t* sequences, cudaStream_t stream);
  static cuda_expected<srs_estimator_outcome> estimate_auto_ta(impl*                           handle,
                                                               const void*                     d_grid_cbf16,
                                                               srs_estimator_time_alignment_t* time_alignment,
                                                               srs_estimator_metrics_t*        metrics,
                                                               std::chrono::microseconds       wait_timeout,
                                                               const cuda_stream&              stream);

  impl() = default;
  ~impl();

  impl(const impl&)            = delete;
  impl& operator=(const impl&) = delete;

  srs_estimator_config_t config = {};

  /// \brief True once a configure() has set the shape and reserved everything an estimate reads.
  ///
  /// A configure that gives up part way leaves the buffers at sizes that belong to neither shape,
  /// so it leaves this false and an estimate is refused until a configure succeeds.
  bool configured = false;

  device_vector<cuFloatComplex>                 d_sequences;
  device_vector<cuFloatComplex>                 d_lse;
  device_vector<cuFloatComplex>                 d_idft;
  device_vector<cuFloatComplex>                 d_twiddles;
  device_vector<cuFloatComplex>                 d_noise_help;
  device_vector<cuFloatComplex>                 d_coeff;
  device_vector<float>                          d_correlation;
  device_vector<srs_estimator_time_alignment_t> d_time_alignment_per_tx;
  device_vector<float>                          d_epre_partials;
  device_vector<float>                          d_noise_partials;
  device_vector<float>                          d_rsrp_partials;
  device_vector<srs_estimator_device_result>    d_result;

  /// Result read back from the device, in page-locked host memory so that the copy is asynchronous.
  /// The adt carries no page-locked host block, so this one is allocated and released by hand.
  srs_estimator_device_result* h_result = nullptr;

  cudaGraph_t     graph            = nullptr;
  cudaGraphExec_t graph_exec       = nullptr;
  const void*     graph_grid_cbf16 = nullptr;

  VkFFTApplication vkfft_app{};
  CUdevice         vkfft_device      = 0;
  cudaStream_t     vkfft_stream      = nullptr;
  void*            vkfft_buffer      = nullptr;
  pfUINT           vkfft_buffer_size = 0;
  int              vkfft_dft_size    = 0;
  int              vkfft_batch       = 0;
  bool             vkfft_valid       = false;

  bool twiddles_valid          = false;
  int  twiddle_dft_size        = 0;
  int  twiddle_sequence_length = 0;
  int  twiddle_window_size     = 0;
};

constexpr float TWO_PI                = 6.2831853071795864769f;
constexpr int   CEXP_TABLE_SIZE       = 1024;
constexpr int   SRS_ESTIMATOR_THREADS = 256;

__device__ __forceinline__ cuFloatComplex cbf16_to_fp32(unsigned int packed)
{
  unsigned int real_bits = packed & 0xFFFFU;
  unsigned int imag_bits = (packed >> 16U) & 0xFFFFU;
  unsigned int real_fp32 = real_bits << 16U;
  unsigned int imag_fp32 = imag_bits << 16U;
  float        real_f    = __uint_as_float(real_fp32);
  float        imag_f    = __uint_as_float(imag_fp32);
  return make_cuFloatComplex(real_f, imag_f);
}

__device__ __forceinline__ cuFloatComplex cmul(cuFloatComplex a, cuFloatComplex b)
{
  return make_cuFloatComplex(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

__device__ __forceinline__ cuFloatComplex cconj(cuFloatComplex a)
{
  return make_cuFloatComplex(a.x, -a.y);
}

__device__ __forceinline__ cuFloatComplex csub(cuFloatComplex a, cuFloatComplex b)
{
  return make_cuFloatComplex(a.x - b.x, a.y - b.y);
}

__device__ __forceinline__ float norm2(cuFloatComplex a)
{
  return a.x * a.x + a.y * a.y;
}

__host__ __device__ __forceinline__ float srs_to_db(float value)
{
  return value > 0.0f ? 10.0f * log10f(value) : -INFINITY;
}

__device__ __forceinline__ int round_half_away_from_zero(float value)
{
  return (value >= 0.0f) ? static_cast<int>(floorf(value + 0.5f)) : static_cast<int>(ceilf(value - 0.5f));
}

__device__ __forceinline__ cuFloatComplex quantized_phase(float phase)
{
  int index = round_half_away_from_zero(static_cast<float>(CEXP_TABLE_SIZE) * phase / TWO_PI);
  index &= (CEXP_TABLE_SIZE - 1);

  float s;
  float c;
  __sincosf(TWO_PI * static_cast<float>(index) / static_cast<float>(CEXP_TABLE_SIZE), &s, &c);
  return make_cuFloatComplex(c, s);
}

void srs_estimator_backend::impl::destroy_graph(srs_estimator_backend::impl* ctx)
{
  if (ctx == nullptr) {
    return;
  }
  if (ctx->graph_exec != nullptr) {
    cudaGraphExecDestroy(ctx->graph_exec);
    ctx->graph_exec = nullptr;
  }
  if (ctx->graph != nullptr) {
    cudaGraphDestroy(ctx->graph);
    ctx->graph = nullptr;
  }
  ctx->graph_grid_cbf16 = nullptr;
}

void srs_estimator_backend::impl::destroy_vkfft_plan(srs_estimator_backend::impl* ctx)
{
  if (ctx == nullptr || !ctx->vkfft_valid) {
    return;
  }

  deleteVkFFT(&ctx->vkfft_app);
  std::memset(&ctx->vkfft_app, 0, sizeof(ctx->vkfft_app));
  ctx->vkfft_stream      = nullptr;
  ctx->vkfft_buffer      = nullptr;
  ctx->vkfft_buffer_size = 0;
  ctx->vkfft_dft_size    = 0;
  ctx->vkfft_batch       = 0;
  ctx->vkfft_valid       = false;
}

bool uses_windowed_correlation(const srs_estimator_config_t& cfg)
{
  return (cfg.correlation_window_size > 0) && (cfg.correlation_window_size * 2 < cfg.dft_size);
}

/// Number of taps the time alignment fits the correlation peak with.
__host__ __device__ int nof_fractional_peak_taps(const srs_estimator_config_t& cfg)
{
  return (cfg.ta_max_samples > 2) ? 5 : 3;
}

bool validate_config(const srs_estimator_config_t& cfg)
{
  if (cfg.nof_rx_ports <= 0 || cfg.nof_rx_ports > SRS_ESTIMATOR_MAX_RX_PORTS) {
    return false;
  }
  if (cfg.nof_tx_ports <= 0 || cfg.nof_tx_ports > SRS_ESTIMATOR_MAX_TX_PORTS) {
    return false;
  }
  if (cfg.nof_symbols <= 0 || cfg.sequence_length <= 0 || cfg.sequence_length > SRS_ESTIMATOR_MAX_SEQUENCE_LENGTH) {
    return false;
  }
  if (cfg.comb_size <= 0 || cfg.grid_nof_ports <= 0 || cfg.grid_nof_symbols <= 0 || cfg.grid_nof_subcarriers <= 0) {
    return false;
  }
  // The time alignment divides by a sampling rate the subcarrier spacing carries.
  if (cfg.scs_khz <= 0) {
    return false;
  }
  // The extraction indexes the grid with int, so the grid has to fit one. The bound is divided by
  // a dimension rather than multiplied up by it, so a dimension past the bound is rejected before
  // anything multiplies it. The 1st comparison also covers the symbol stride the kernel builds
  // from the same 2 dimensions.
  if (cfg.grid_nof_subcarriers > INT_MAX / cfg.grid_nof_symbols) {
    return false;
  }
  if (cfg.grid_nof_ports > INT_MAX / (cfg.grid_nof_symbols * cfg.grid_nof_subcarriers)) {
    return false;
  }
  if (cfg.start_symbol < 0 || static_cast<std::int64_t>(cfg.start_symbol) + cfg.nof_symbols > cfg.grid_nof_symbols) {
    return false;
  }
  if (cfg.dft_size <= 0 || cfg.dft_size > SRS_ESTIMATOR_MAX_DFT_SIZE) {
    return false;
  }
  if (cfg.correlation_window_size < 0 || cfg.correlation_window_size > cfg.dft_size / 2) {
    return false;
  }
  if (cfg.ta_max_samples <= 0 || cfg.ta_max_samples > cfg.dft_size / 2) {
    return false;
  }
  // The time alignment scans the lags [-ta_max_samples, ta_max_samples) and fits the peak it
  // selects over a stencil reaching half of its taps further. The windowed correlation computes
  // the lags [-correlation_window_size, correlation_window_size) and nothing writes the rest, so
  // the window has to hold the scan and the stencil both.
  if (uses_windowed_correlation(cfg) &&
      (cfg.ta_max_samples + nof_fractional_peak_taps(cfg) / 2 > cfg.correlation_window_size)) {
    return false;
  }
  // The inverse transform path packs the sequence of a port pair into a block of dft_size, so a
  // sequence longer than that block writes past it.
  if (!uses_windowed_correlation(cfg) && (cfg.sequence_length > cfg.dft_size)) {
    return false;
  }
  // The second noise set of the interleaved pilots is produced by the 2nd transmit port, and the
  // kernel that reads the sets launches both whenever the pilots are interleaved.
  if ((cfg.interleaved_pilots != 0) && (cfg.nof_tx_ports < 2)) {
    return false;
  }
  // The noise variance divides by the observations the channel fit leaves, so the sounding has to
  // carry more of them than the fit spends.
  std::int64_t nof_observations = static_cast<std::int64_t>(cfg.nof_symbols) * cfg.sequence_length;
  std::int64_t nof_estimates    = (cfg.interleaved_pilots != 0) ? 2 : cfg.nof_tx_ports;
  if (nof_observations <= nof_estimates) {
    return false;
  }
  for (int tx = 0; tx != cfg.nof_tx_ports; ++tx) {
    std::int64_t last_subcarrier = static_cast<std::int64_t>(cfg.mapping_initial_subcarrier[tx]) +
                                   static_cast<std::int64_t>(cfg.sequence_length - 1) * cfg.comb_size;
    if (cfg.mapping_initial_subcarrier[tx] < 0 || last_subcarrier >= cfg.grid_nof_subcarriers) {
      return false;
    }
  }
  for (int rx = 0; rx != cfg.nof_rx_ports; ++rx) {
    if (cfg.rx_ports[rx] < 0 || cfg.rx_ports[rx] >= cfg.grid_nof_ports) {
      return false;
    }
  }
  return true;
}

std::mutex& graph_capture_mutex()
{
  static std::mutex mutex;
  return mutex;
}

bool srs_estimator_backend::impl::ensure_capacity(srs_estimator_backend::impl* ctx)
{
  const srs_estimator_config_t& cfg = ctx->config;

  size_t nof_seq  = static_cast<size_t>(cfg.nof_tx_ports) * cfg.sequence_length;
  size_t nof_lse  = static_cast<size_t>(cfg.nof_tx_ports) * cfg.nof_rx_ports * cfg.sequence_length;
  size_t nof_idft = static_cast<size_t>(cfg.nof_tx_ports) * cfg.nof_rx_ports * cfg.dft_size;
  size_t nof_twiddles =
      uses_windowed_correlation(cfg) ? static_cast<size_t>(cfg.correlation_window_size) * 2U * cfg.sequence_length : 1U;
  size_t nof_noise = static_cast<size_t>(2) * cfg.nof_rx_ports * cfg.sequence_length;
  size_t nof_coeff = static_cast<size_t>(cfg.nof_rx_ports) * cfg.nof_tx_ports;
  size_t nof_corr  = static_cast<size_t>(cfg.nof_tx_ports) * cfg.dft_size;
  size_t nof_sequence_blocks =
      static_cast<size_t>((cfg.sequence_length + SRS_ESTIMATOR_THREADS - 1) / SRS_ESTIMATOR_THREADS);
  size_t nof_epre_partials  = static_cast<size_t>(cfg.nof_tx_ports) * cfg.nof_rx_ports * nof_sequence_blocks;
  size_t nof_noise_partials = static_cast<size_t>(cfg.nof_rx_ports) * ((cfg.interleaved_pilots != 0) ? 2U : 1U);

  // The plan is built against the address of the inverse DFT block, which a growth of its capacity
  // moves.
  if (nof_idft > ctx->d_idft.capacity()) {
    destroy_vkfft_plan(ctx);
  }

  // The twiddles are held in the block below, and reserve() carries over the elements the size
  // reports. A configuration that resizes the block therefore leaves content the configuration
  // after it cannot correlate against, so the twiddles are marked for generation again.
  if (nof_twiddles != ctx->d_twiddles.size()) {
    ctx->twiddles_valid = false;
  }

  return ctx->d_sequences.resize(nof_seq).has_value() && ctx->d_lse.resize(nof_lse).has_value() &&
         ctx->d_idft.resize(nof_idft).has_value() && ctx->d_twiddles.resize(nof_twiddles).has_value() &&
         ctx->d_noise_help.resize(nof_noise).has_value() && ctx->d_coeff.resize(nof_coeff).has_value() &&
         ctx->d_correlation.resize(nof_corr).has_value() &&
         ctx->d_time_alignment_per_tx.resize(static_cast<size_t>(cfg.nof_tx_ports)).has_value() &&
         ctx->d_epre_partials.resize(nof_epre_partials).has_value() &&
         ctx->d_noise_partials.resize(nof_noise_partials).has_value() &&
         ctx->d_rsrp_partials.resize(nof_coeff).has_value() && ctx->d_result.resize(1).has_value() &&
         (ctx->h_result != nullptr || cudaHostAlloc(reinterpret_cast<void**>(&ctx->h_result),
                                                    sizeof(srs_estimator_device_result),
                                                    cudaHostAllocDefault) == cudaSuccess);
}

bool srs_estimator_backend::impl::ensure_vkfft_plan(srs_estimator_backend::impl* ctx, cudaStream_t stream)
{
  const srs_estimator_config_t& cfg   = ctx->config;
  int                           batch = cfg.nof_tx_ports * cfg.nof_rx_ports;

  if (ctx->vkfft_valid && ctx->vkfft_dft_size == cfg.dft_size && ctx->vkfft_batch == batch &&
      ctx->vkfft_stream == stream && ctx->vkfft_buffer == ctx->d_idft.data()) {
    return true;
  }

  destroy_vkfft_plan(ctx);

  int cuda_device = 0;
  if ((cudaGetDevice(&cuda_device) != cudaSuccess) || (cuDeviceGet(&ctx->vkfft_device, cuda_device) != CUDA_SUCCESS)) {
    return false;
  }

  ctx->vkfft_stream      = stream;
  ctx->vkfft_buffer      = ctx->d_idft.data();
  ctx->vkfft_buffer_size = static_cast<pfUINT>(static_cast<size_t>(batch) * cfg.dft_size * sizeof(cuFloatComplex));

  VkFFTConfiguration configuration     = {};
  configuration.FFTdim                 = 1;
  configuration.size[0]                = static_cast<pfUINT>(cfg.dft_size);
  configuration.device                 = &ctx->vkfft_device;
  configuration.stream                 = &ctx->vkfft_stream;
  configuration.num_streams            = 1;
  configuration.numberBatches          = batch;
  configuration.bufferSize             = &ctx->vkfft_buffer_size;
  configuration.buffer                 = &ctx->vkfft_buffer;
  configuration.makeInversePlanOnly    = 1;
  configuration.normalize              = 0;
  configuration.disableReorderFourStep = 1;
  configuration.useLUT                 = 1;
  configuration.aimThreads             = 128;

  if (initializeVkFFT(&ctx->vkfft_app, configuration) != VKFFT_SUCCESS) {
    std::memset(&ctx->vkfft_app, 0, sizeof(ctx->vkfft_app));
    ctx->vkfft_stream      = nullptr;
    ctx->vkfft_buffer      = nullptr;
    ctx->vkfft_buffer_size = 0;
    return false;
  }

  ctx->vkfft_dft_size = cfg.dft_size;
  ctx->vkfft_batch    = batch;
  ctx->vkfft_valid    = true;
  return true;
}

__global__ void srs_extract_lse_partial_kernel(const unsigned int* __restrict__ d_grid_cbf16,
                                               const cuFloatComplex* __restrict__ d_sequences,
                                               cuFloatComplex* __restrict__ d_lse,
                                               cuFloatComplex* __restrict__ d_noise_help,
                                               float* __restrict__ d_epre_partials,
                                               srs_estimator_config_t cfg)
{
  int tx = blockIdx.x;
  int rx = blockIdx.y;
  int n  = threadIdx.x + blockIdx.z * blockDim.x;
  if (tx >= cfg.nof_tx_ports || rx >= cfg.nof_rx_ports) {
    return;
  }

  __shared__ float partial_power[SRS_ESTIMATOR_THREADS];

  bool  contributes_noise = (tx == 0) || ((cfg.interleaved_pilots != 0) && (tx == 1));
  float power_sum         = 0.0f;

  if (n < cfg.sequence_length) {
    int rx_port = cfg.rx_ports[rx];
    int k       = cfg.mapping_initial_subcarrier[tx] + n * cfg.comb_size;
    int stride  = cfg.grid_nof_symbols * cfg.grid_nof_subcarriers;

    cuFloatComplex sum = make_cuFloatComplex(0.0f, 0.0f);
    for (int s = 0; s != cfg.nof_symbols; ++s) {
      int            symbol = cfg.start_symbol + s;
      int            idx    = rx_port * stride + symbol * cfg.grid_nof_subcarriers + k;
      cuFloatComplex y      = cbf16_to_fp32(d_grid_cbf16[idx]);
      sum.x += y.x;
      sum.y += y.y;
      power_sum += norm2(y);
    }

    cuFloatComplex seq   = d_sequences[tx * cfg.sequence_length + n];
    cuFloatComplex lse   = cmul(sum, cconj(seq));
    float          scale = 1.0f / static_cast<float>(cfg.nof_symbols);
    lse.x *= scale;
    lse.y *= scale;
    d_lse[(tx * cfg.nof_rx_ports + rx) * cfg.sequence_length + n] = lse;

    if (contributes_noise) {
      // The same sequence is sounded on every symbol, so what the variance is taken from is the sum of the symbols
      // rather than one residual per symbol, and srs_noise_partial_kernel() removes the recovered signal from it as
      // many times. srs_estimator_generic_impl.cpp holds the noise this way, and the sample count in
      // srs_finalize_result_kernel() is the one that goes with it.
      int set = (cfg.interleaved_pilots != 0) ? (tx & 1) : 0;
      d_noise_help[(set * cfg.nof_rx_ports + rx) * cfg.sequence_length + n] = sum;
    }
  }

  partial_power[threadIdx.x] = contributes_noise ? power_sum : 0.0f;
  __syncthreads();

  for (int offset = blockDim.x / 2; offset > 0; offset >>= 1) {
    if (threadIdx.x < offset) {
      partial_power[threadIdx.x] += partial_power[threadIdx.x + offset];
    }
    __syncthreads();
  }

  if (threadIdx.x == 0) {
    int nof_sequence_blocks = (cfg.sequence_length + blockDim.x - 1) / blockDim.x;
    int index               = (tx * cfg.nof_rx_ports + rx) * nof_sequence_blocks + blockIdx.z;
    d_epre_partials[index]  = partial_power[0];
  }
}

__global__ void srs_pack_lse_for_idft_kernel(const cuFloatComplex* __restrict__ d_lse,
                                             cuFloatComplex* __restrict__ d_idft,
                                             srs_estimator_config_t cfg)
{
  int path      = blockIdx.x;
  int n         = threadIdx.x + blockIdx.y * blockDim.x;
  int nof_paths = cfg.nof_tx_ports * cfg.nof_rx_ports;
  if (path >= nof_paths || n >= cfg.sequence_length) {
    return;
  }

  d_idft[path * cfg.dft_size + n] = d_lse[path * cfg.sequence_length + n];
}

__global__ void srs_generate_twiddles_kernel(cuFloatComplex* __restrict__ d_twiddles, srs_estimator_config_t cfg)
{
  int window_index = blockIdx.x;
  int n            = threadIdx.x + blockIdx.y * blockDim.x;
  int window_size  = cfg.correlation_window_size;
  if (window_index >= 2 * window_size || n >= cfg.sequence_length) {
    return;
  }

  int   k     = (window_index < window_size) ? window_index : (cfg.dft_size - (2 * window_size - window_index));
  float phase = TWO_PI * static_cast<float>(k) * static_cast<float>(n) / static_cast<float>(cfg.dft_size);
  float s;
  float c;
  sincosf(phase, &s, &c);
  d_twiddles[window_index * cfg.sequence_length + n] = make_cuFloatComplex(c, s);
}

__global__ void srs_correlation_window_kernel(const cuFloatComplex* __restrict__ d_lse,
                                              const cuFloatComplex* __restrict__ d_twiddles,
                                              float* __restrict__ d_correlation,
                                              srs_estimator_config_t cfg)
{
  int window_index = blockIdx.x;
  int tx           = blockIdx.y;
  int tid          = threadIdx.x;
  int window_size  = cfg.correlation_window_size;
  if (tx >= cfg.nof_tx_ports || window_index >= 2 * window_size) {
    return;
  }

  int k = (window_index < window_size) ? window_index : (cfg.dft_size - (2 * window_size - window_index));

  __shared__ float partial_re[256];
  __shared__ float partial_im[256];

  float correlation = 0.0f;
  for (int rx = 0; rx != cfg.nof_rx_ports; ++rx) {
    float sum_re = 0.0f;
    float sum_im = 0.0f;

    for (int n = tid; n < cfg.sequence_length; n += blockDim.x) {
      cuFloatComplex h = d_lse[(tx * cfg.nof_rx_ports + rx) * cfg.sequence_length + n];
      cuFloatComplex w = d_twiddles[window_index * cfg.sequence_length + n];
      sum_re += h.x * w.x - h.y * w.y;
      sum_im += h.x * w.y + h.y * w.x;
    }

    partial_re[tid] = sum_re;
    partial_im[tid] = sum_im;
    __syncthreads();

    for (int offset = blockDim.x / 2; offset > 0; offset >>= 1) {
      if (tid < offset) {
        partial_re[tid] += partial_re[tid + offset];
        partial_im[tid] += partial_im[tid + offset];
      }
      __syncthreads();
    }

    if (tid == 0) {
      correlation += partial_re[0] * partial_re[0] + partial_im[0] * partial_im[0];
    }
    __syncthreads();
  }

  if (tid == 0) {
    d_correlation[tx * cfg.dft_size + k] = correlation;
  }
}

__global__ void srs_correlation_from_idft_kernel(const cuFloatComplex* __restrict__ d_idft,
                                                 float* __restrict__ d_correlation,
                                                 srs_estimator_config_t cfg)
{
  int k  = threadIdx.x + blockIdx.x * blockDim.x;
  int tx = blockIdx.y;
  if (k >= cfg.dft_size || tx >= cfg.nof_tx_ports) {
    return;
  }

  float correlation = 0.0f;
  for (int rx = 0; rx != cfg.nof_rx_ports; ++rx) {
    cuFloatComplex h = d_idft[(tx * cfg.nof_rx_ports + rx) * cfg.dft_size + k];
    correlation += norm2(h);
  }
  d_correlation[tx * cfg.dft_size + k] = correlation;
}

__device__ float srs_fractional_peak(const float* __restrict__ correlation, int dft_size, int idx, int nof_taps)
{
  if (dft_size == SRS_ESTIMATOR_MAX_DFT_SIZE) {
    return 0.0f;
  }

  float num        = 0.0f;
  float den        = 0.0f;
  float correction = 1.0f;
  for (int i = 0; i != nof_taps; ++i) {
    int   sample_index = (idx + i + dft_size - nof_taps / 2) % dft_size;
    float sample       = correlation[sample_index];

    if (nof_taps == 5) {
      constexpr float num_weights[5] = {-0.4f, -0.2f, 0.0f, 0.2f, 0.4f};
      constexpr float den_weights[5] = {0.571429f, -0.285714f, -0.571429f, -0.285714f, 0.571429f};
      num += num_weights[i] * sample;
      den += den_weights[i] * sample;
    } else {
      constexpr float num_weights[3] = {-0.5f, 0.0f, 0.5f};
      constexpr float den_weights[3] = {0.5f, -1.0f, 0.5f};
      correction                     = 0.5f;
      num += num_weights[i] * sample;
      den += den_weights[i] * sample;
    }
  }

  float result = -correction * num / den;
  return (isnan(result) || isinf(result) || fabsf(result) > 1.0f) ? 0.0f : result;
}

__global__ void srs_estimate_ta_kernel(const float* __restrict__ d_correlation,
                                       srs_estimator_time_alignment_t* __restrict__ d_time_alignment_per_tx,
                                       srs_estimator_config_t cfg)
{
  int tx  = blockIdx.x;
  int tid = threadIdx.x;
  if (tx >= cfg.nof_tx_ports) {
    return;
  }

  __shared__ float delay_values[256];
  __shared__ int   delay_indices[256];
  __shared__ float advance_values[256];
  __shared__ int   advance_indices[256];

  const float* correlation = d_correlation + tx * cfg.dft_size;
  int          window      = cfg.ta_max_samples;

  float delay_value   = -FLT_MAX;
  int   delay_index   = 0;
  float advance_value = -FLT_MAX;
  int   advance_index = 0;

  for (int k = tid; k < window; k += blockDim.x) {
    float value = correlation[k];
    if (value > delay_value) {
      delay_value = value;
      delay_index = k;
    }
  }

  for (int k = tid; k < window; k += blockDim.x) {
    float value = correlation[cfg.dft_size - window + k];
    if (value > advance_value) {
      advance_value = value;
      advance_index = k;
    }
  }

  delay_values[tid]    = delay_value;
  delay_indices[tid]   = delay_index;
  advance_values[tid]  = advance_value;
  advance_indices[tid] = advance_index;
  __syncthreads();

  for (int offset = blockDim.x / 2; offset > 0; offset >>= 1) {
    if (tid < offset) {
      if (delay_values[tid + offset] > delay_values[tid]) {
        delay_values[tid]  = delay_values[tid + offset];
        delay_indices[tid] = delay_indices[tid + offset];
      }
      if (advance_values[tid + offset] > advance_values[tid]) {
        advance_values[tid]  = advance_values[tid + offset];
        advance_indices[tid] = advance_indices[tid + offset];
      }
    }
    __syncthreads();
  }

  if (tid == 0) {
    int idx = -(window - advance_indices[0]);
    if (delay_values[0] >= advance_values[0]) {
      idx = delay_indices[0];
    }

    int   nof_taps                = nof_fractional_peak_taps(cfg);
    float fractional_sample_index = srs_fractional_peak(correlation, cfg.dft_size, idx, nof_taps);
    // The factors are converted before they are multiplied: 4096 at 120 kHz over a comb of 8 is
    // beyond what an int holds.
    float sampling_rate_hz = static_cast<float>(cfg.dft_size) * static_cast<float>(cfg.scs_khz) * 1000.0f *
                             static_cast<float>(cfg.comb_size);

    d_time_alignment_per_tx[tx] =
        srs_estimator_time_alignment_t{(static_cast<float>(idx) + fractional_sample_index) / sampling_rate_hz,
                                       1.0f / sampling_rate_hz,
                                       -static_cast<float>(window) / sampling_rate_hz,
                                       static_cast<float>(window) / sampling_rate_hz};
  }
}

__global__ void srs_coeff_partial_kernel(const cuFloatComplex* __restrict__ d_lse,
                                         cuFloatComplex* __restrict__ d_coeff,
                                         float* __restrict__ d_rsrp_partials,
                                         float time_alignment_s,
                                         const srs_estimator_time_alignment_t* __restrict__ d_time_alignment,
                                         int                    use_device_time_alignment,
                                         srs_estimator_config_t cfg)
{
  int rx  = blockIdx.x;
  int tx  = blockIdx.y;
  int tid = threadIdx.x;
  if (rx >= cfg.nof_rx_ports || tx >= cfg.nof_tx_ports) {
    return;
  }

  __shared__ float partial_re[SRS_ESTIMATOR_THREADS];
  __shared__ float partial_im[SRS_ESTIMATOR_THREADS];

  if (use_device_time_alignment != 0) {
    float combined_time_alignment = 0.0f;
    for (int tx_index = 0; tx_index != cfg.nof_tx_ports; ++tx_index) {
      combined_time_alignment += d_time_alignment[tx_index].time_alignment_s;
    }
    time_alignment_s = combined_time_alignment / static_cast<float>(cfg.nof_tx_ports);
  }

  float phase_shift_subcarrier =
      TWO_PI * time_alignment_s * static_cast<float>(cfg.scs_khz) * 1000.0f * static_cast<float>(cfg.comb_size);
  float phase_shift_offset = phase_shift_subcarrier * static_cast<float>(cfg.mapping_initial_subcarrier[tx]) /
                             static_cast<float>(cfg.comb_size);

  float sum_re = 0.0f;
  float sum_im = 0.0f;
  for (int n = tid; n < cfg.sequence_length; n += blockDim.x) {
    cuFloatComplex h           = d_lse[(tx * cfg.nof_rx_ports + rx) * cfg.sequence_length + n];
    cuFloatComplex c           = quantized_phase(static_cast<float>(n) * phase_shift_subcarrier + phase_shift_offset);
    cuFloatComplex compensated = cmul(h, c);
    sum_re += compensated.x;
    sum_im += compensated.y;
  }

  partial_re[tid] = sum_re;
  partial_im[tid] = sum_im;
  __syncthreads();

  for (int offset = blockDim.x / 2; offset > 0; offset >>= 1) {
    if (tid < offset) {
      partial_re[tid] += partial_re[tid + offset];
      partial_im[tid] += partial_im[tid + offset];
    }
    __syncthreads();
  }

  if (tid == 0) {
    float          inv_len                      = 1.0f / static_cast<float>(cfg.sequence_length);
    cuFloatComplex coeff                        = make_cuFloatComplex(partial_re[0] * inv_len, partial_im[0] * inv_len);
    d_coeff[rx * cfg.nof_tx_ports + tx]         = coeff;
    d_rsrp_partials[rx * cfg.nof_tx_ports + tx] = norm2(coeff);
  }
}

__global__ void srs_noise_partial_kernel(const cuFloatComplex* __restrict__ d_noise_help,
                                         const cuFloatComplex* __restrict__ d_sequences,
                                         const cuFloatComplex* __restrict__ d_coeff,
                                         float* __restrict__ d_noise_partials,
                                         float time_alignment_s,
                                         const srs_estimator_time_alignment_t* __restrict__ d_time_alignment,
                                         int                    use_device_time_alignment,
                                         srs_estimator_config_t cfg)
{
  int rx       = blockIdx.x;
  int set      = blockIdx.y;
  int tid      = threadIdx.x;
  int nof_sets = (cfg.interleaved_pilots != 0) ? 2 : 1;
  if (rx >= cfg.nof_rx_ports || set >= nof_sets) {
    return;
  }

  __shared__ float partial[SRS_ESTIMATOR_THREADS];

  int reference_tx = (cfg.interleaved_pilots != 0) ? set : 0;
  if (use_device_time_alignment != 0) {
    float combined_time_alignment = 0.0f;
    for (int tx_index = 0; tx_index != cfg.nof_tx_ports; ++tx_index) {
      combined_time_alignment += d_time_alignment[tx_index].time_alignment_s;
    }
    time_alignment_s = combined_time_alignment / static_cast<float>(cfg.nof_tx_ports);
  }

  float phase_shift_subcarrier =
      TWO_PI * time_alignment_s * static_cast<float>(cfg.scs_khz) * 1000.0f * static_cast<float>(cfg.comb_size);
  float phase_shift_offset = phase_shift_subcarrier * static_cast<float>(cfg.mapping_initial_subcarrier[reference_tx]) /
                             static_cast<float>(cfg.comb_size);

  float local_sum = 0.0f;
  for (int n = tid; n < cfg.sequence_length; n += blockDim.x) {
    cuFloatComplex residual = d_noise_help[(set * cfg.nof_rx_ports + rx) * cfg.sequence_length + n];
    cuFloatComplex c        = quantized_phase(static_cast<float>(n) * phase_shift_subcarrier + phase_shift_offset);
    residual                = cmul(residual, c);

    for (int tx = 0; tx != cfg.nof_tx_ports; ++tx) {
      if ((cfg.interleaved_pilots != 0) && ((tx & 1) != set)) {
        continue;
      }
      cuFloatComplex seq       = d_sequences[tx * cfg.sequence_length + n];
      cuFloatComplex coeff     = d_coeff[rx * cfg.nof_tx_ports + tx];
      cuFloatComplex recovered = cmul(seq, coeff);
      recovered.x *= static_cast<float>(cfg.nof_symbols);
      recovered.y *= static_cast<float>(cfg.nof_symbols);
      residual = csub(residual, recovered);
    }
    local_sum += norm2(residual);
  }

  partial[tid] = local_sum;
  __syncthreads();

  for (int offset = blockDim.x / 2; offset > 0; offset >>= 1) {
    if (tid < offset) {
      partial[tid] += partial[tid + offset];
    }
    __syncthreads();
  }

  if (tid == 0) {
    d_noise_partials[rx * nof_sets + set] = partial[0];
  }
}

__global__ void srs_finalize_result_kernel(const cuFloatComplex* __restrict__ d_coeff,
                                           const float* __restrict__ d_epre_partials,
                                           const float* __restrict__ d_noise_partials,
                                           const float* __restrict__ d_rsrp_partials,
                                           const srs_estimator_time_alignment_t* __restrict__ d_time_alignment_per_tx,
                                           int   use_device_time_alignment,
                                           float time_alignment_s,
                                           srs_estimator_device_result* __restrict__ d_result,
                                           srs_estimator_config_t cfg)
{
  int tid = threadIdx.x;

  __shared__ float epre_sum;
  __shared__ float noise_sum;
  __shared__ float rsrp_sum;
  __shared__ float inv_noise_std;
  __shared__ float partial[SRS_ESTIMATOR_THREADS];

  int   nof_sequence_blocks = (cfg.sequence_length + blockDim.x - 1) / blockDim.x;
  int   nof_epre_partials   = cfg.nof_tx_ports * cfg.nof_rx_ports * nof_sequence_blocks;
  float local_sum           = 0.0f;
  for (int i = tid; i < nof_epre_partials; i += blockDim.x) {
    local_sum += d_epre_partials[i];
  }
  partial[tid] = local_sum;
  __syncthreads();
  for (int offset = blockDim.x / 2; offset > 0; offset >>= 1) {
    if (tid < offset) {
      partial[tid] += partial[tid + offset];
    }
    __syncthreads();
  }
  if (tid == 0) {
    epre_sum = partial[0];
  }
  __syncthreads();

  int nof_sets           = (cfg.interleaved_pilots != 0) ? 2 : 1;
  int nof_noise_partials = cfg.nof_rx_ports * nof_sets;
  local_sum              = 0.0f;
  for (int i = tid; i < nof_noise_partials; i += blockDim.x) {
    local_sum += d_noise_partials[i];
  }
  partial[tid] = local_sum;
  __syncthreads();
  for (int offset = blockDim.x / 2; offset > 0; offset >>= 1) {
    if (tid < offset) {
      partial[tid] += partial[tid + offset];
    }
    __syncthreads();
  }
  if (tid == 0) {
    noise_sum = partial[0];
  }
  __syncthreads();

  int nof_coeff = cfg.nof_rx_ports * cfg.nof_tx_ports;
  local_sum     = 0.0f;
  for (int i = tid; i < nof_coeff; i += blockDim.x) {
    local_sum += d_rsrp_partials[i];
  }
  partial[tid] = local_sum;
  __syncthreads();
  for (int offset = blockDim.x / 2; offset > 0; offset >>= 1) {
    if (tid < offset) {
      partial[tid] += partial[tid + offset];
    }
    __syncthreads();
  }
  if (tid == 0) {
    rsrp_sum = partial[0];
  }
  __syncthreads();

  if (tid == 0) {
    srs_estimator_time_alignment_t time_alignment = srs_estimator_time_alignment_t{time_alignment_s, 0.0f, 0.0f, 0.0f};
    if (use_device_time_alignment != 0) {
      float combined_time_alignment = 0.0f;
      float resolution              = 0.0f;
      float min_value               = -FLT_MAX;
      float max_value               = FLT_MAX;
      for (int tx = 0; tx != cfg.nof_tx_ports; ++tx) {
        combined_time_alignment += d_time_alignment_per_tx[tx].time_alignment_s;
        min_value  = fmaxf(min_value, d_time_alignment_per_tx[tx].min_s);
        max_value  = fminf(max_value, d_time_alignment_per_tx[tx].max_s);
        resolution = fmaxf(resolution, d_time_alignment_per_tx[tx].resolution_s);
      }
      time_alignment = srs_estimator_time_alignment_t{
          combined_time_alignment / static_cast<float>(cfg.nof_tx_ports), resolution, min_value, max_value};
    }
    d_result->time_alignment = time_alignment;

    // The residual holds the symbols summed, so the sample count the variance divides by is the one the host
    // estimator uses: srs_estimator_generic_impl.cpp divides by this same product. Dividing by another here would
    // report a variance the host does not, for the same grid.
    int   correction_factor = (cfg.interleaved_pilots != 0) ? 2 : 1;
    int   nof_estimates     = (cfg.interleaved_pilots != 0) ? 2 : cfg.nof_tx_ports;
    float noise_denom = static_cast<float>((cfg.nof_symbols * cfg.sequence_length - nof_estimates) * correction_factor *
                                           cfg.nof_rx_ports);
    d_result->metrics.noise_variance = noise_sum / noise_denom;
    d_result->metrics.epre_linear =
        epre_sum / static_cast<float>(cfg.sequence_length * cfg.nof_symbols * correction_factor * cfg.nof_rx_ports);
    d_result->metrics.rsrp_linear = rsrp_sum / static_cast<float>(cfg.nof_tx_ports * cfg.nof_rx_ports);
    d_result->metrics.epre_dB     = srs_to_db(d_result->metrics.epre_linear);
    d_result->metrics.rsrp_dB     = srs_to_db(d_result->metrics.rsrp_linear);

    // Keep the SNR of the normalized matrix, its squared Frobenius norm, below 40 dB. The floor is taken from
    // the RSRP summed over all port pairs, as in the host estimator, not from the per-pair average.
    float noise_std = fmaxf(sqrtf(d_result->metrics.noise_variance), sqrtf(rsrp_sum) * 0.01f);
    inv_noise_std   = (noise_std > 0.0f) ? (1.0f / noise_std) : 0.0f;
  }
  __syncthreads();

  for (int i = tid; i < nof_coeff; i += blockDim.x) {
    d_result->metrics.coeff[i].real = d_coeff[i].x * inv_noise_std;
    d_result->metrics.coeff[i].imag = d_coeff[i].y * inv_noise_std;
  }
}

cuda_result srs_estimator_backend::impl::launch_fast_auto_ta_operations(srs_estimator_backend::impl* handle,
                                                                        const void*                  d_grid_cbf16,
                                                                        cudaStream_t                 stream)
{
  const srs_estimator_config_t& cfg     = handle->config;
  constexpr int                 threads = SRS_ESTIMATOR_THREADS;

  dim3 blocks_lse(cfg.nof_tx_ports, cfg.nof_rx_ports, (cfg.sequence_length + threads - 1) / threads);
  srs_extract_lse_partial_kernel<<<blocks_lse, threads, 0, stream>>>(static_cast<const unsigned int*>(d_grid_cbf16),
                                                                     handle->d_sequences.data(),
                                                                     handle->d_lse.data(),
                                                                     handle->d_noise_help.data(),
                                                                     handle->d_epre_partials.data(),
                                                                     cfg);

  if (uses_windowed_correlation(cfg)) {
    dim3 blocks_corr(cfg.correlation_window_size * 2, cfg.nof_tx_ports);
    srs_correlation_window_kernel<<<blocks_corr, threads, 0, stream>>>(
        handle->d_lse.data(), handle->d_twiddles.data(), handle->d_correlation.data(), cfg);
  } else {
    size_t idft_bytes =
        static_cast<size_t>(cfg.nof_tx_ports) * cfg.nof_rx_ports * cfg.dft_size * sizeof(cuFloatComplex);
    if (cudaMemsetAsync(handle->d_idft.data(), 0, idft_bytes, stream) != cudaSuccess) {
      return make_unexpected(std::string("The SRS estimation failed on the device"));
    }

    dim3 blocks_pack(cfg.nof_tx_ports * cfg.nof_rx_ports, (cfg.sequence_length + threads - 1) / threads);
    srs_pack_lse_for_idft_kernel<<<blocks_pack, threads, 0, stream>>>(handle->d_lse.data(), handle->d_idft.data(), cfg);

    if (!ensure_vkfft_plan(handle, stream)) {
      return make_unexpected(std::string("The SRS estimation failed on the device"));
    }
    VkFFTLaunchParams launch_params = {};
    launch_params.buffer            = &handle->vkfft_buffer;
    if (VkFFTAppend(&handle->vkfft_app, 1, &launch_params) != VKFFT_SUCCESS) {
      return make_unexpected(std::string("The SRS estimation failed on the device"));
    }

    dim3 blocks_corr((cfg.dft_size + threads - 1) / threads, cfg.nof_tx_ports);
    srs_correlation_from_idft_kernel<<<blocks_corr, threads, 0, stream>>>(
        handle->d_idft.data(), handle->d_correlation.data(), cfg);
  }

  srs_estimate_ta_kernel<<<cfg.nof_tx_ports, threads, 0, stream>>>(
      handle->d_correlation.data(), handle->d_time_alignment_per_tx.data(), cfg);

  dim3 blocks_coeff(cfg.nof_rx_ports, cfg.nof_tx_ports);
  srs_coeff_partial_kernel<<<blocks_coeff, threads, 0, stream>>>(handle->d_lse.data(),
                                                                 handle->d_coeff.data(),
                                                                 handle->d_rsrp_partials.data(),
                                                                 0.0f,
                                                                 handle->d_time_alignment_per_tx.data(),
                                                                 1,
                                                                 cfg);

  int  nof_sets = (cfg.interleaved_pilots != 0) ? 2 : 1;
  dim3 blocks_noise(cfg.nof_rx_ports, nof_sets);
  srs_noise_partial_kernel<<<blocks_noise, threads, 0, stream>>>(handle->d_noise_help.data(),
                                                                 handle->d_sequences.data(),
                                                                 handle->d_coeff.data(),
                                                                 handle->d_noise_partials.data(),
                                                                 0.0f,
                                                                 handle->d_time_alignment_per_tx.data(),
                                                                 1,
                                                                 cfg);

  srs_finalize_result_kernel<<<1, threads, 0, stream>>>(handle->d_coeff.data(),
                                                        handle->d_epre_partials.data(),
                                                        handle->d_noise_partials.data(),
                                                        handle->d_rsrp_partials.data(),
                                                        handle->d_time_alignment_per_tx.data(),
                                                        1,
                                                        0.0f,
                                                        handle->d_result.data(),
                                                        cfg);
  return {};
}

std::unique_ptr<srs_estimator_backend::impl> srs_estimator_backend::impl::create()
{
  return std::make_unique<srs_estimator_backend::impl>();
}

srs_estimator_backend::impl::~impl()
{
  destroy_graph(this);
  destroy_vkfft_plan(this);
  // The device blocks release themselves. The page-locked result does not.
  cudaFreeHost(h_result);
}

cuda_result srs_estimator_backend::impl::configure(srs_estimator_backend::impl*  handle,
                                                   const srs_estimator_config_t* cfg,
                                                   const srs_estimator_cf_t*     sequences,
                                                   cudaStream_t                  stream)
{
  if (handle == nullptr || cfg == nullptr || sequences == nullptr) {
    return make_unexpected(std::string("The SRS estimation call carries an invalid configuration"));
  }

  // The shape stops being in effect here and is in effect again only where this function
  // succeeds, so no path out of it leaves an estimate running against what it half built.
  handle->configured = false;

  if (!validate_config(*cfg)) {
    return make_unexpected(std::string("The SRS estimation call carries an invalid configuration"));
  }

  destroy_graph(handle);
  handle->config = *cfg;
  if (uses_windowed_correlation(*cfg)) {
    destroy_vkfft_plan(handle);
  }
  if (!ensure_capacity(handle) || (!uses_windowed_correlation(*cfg) && !ensure_vkfft_plan(handle, stream))) {
    return make_unexpected(std::string("The SRS estimator could not reserve its device memory"));
  }

  size_t      nof_sequences = static_cast<size_t>(cfg->nof_tx_ports) * cfg->sequence_length;
  cudaError_t err           = cudaMemcpyAsync(
      handle->d_sequences.data(), sequences, nof_sequences * sizeof(cuFloatComplex), cudaMemcpyHostToDevice, stream);
  if (err != cudaSuccess) {
    return make_unexpected(std::string("The SRS estimation failed on the device"));
  }

  if (uses_windowed_correlation(*cfg) && (!handle->twiddles_valid || handle->twiddle_dft_size != cfg->dft_size ||
                                          handle->twiddle_sequence_length != cfg->sequence_length ||
                                          handle->twiddle_window_size != cfg->correlation_window_size)) {
    constexpr int threads = 256;
    dim3          blocks(cfg->correlation_window_size * 2, (cfg->sequence_length + threads - 1) / threads);
    srs_generate_twiddles_kernel<<<blocks, threads, 0, stream>>>(handle->d_twiddles.data(), *cfg);
    if (cudaGetLastError() != cudaSuccess) {
      handle->twiddles_valid = false;
      return make_unexpected(std::string("The SRS estimation failed on the device"));
    }
    handle->twiddle_dft_size        = cfg->dft_size;
    handle->twiddle_sequence_length = cfg->sequence_length;
    handle->twiddle_window_size     = cfg->correlation_window_size;
    handle->twiddles_valid          = true;
  }

  handle->configured = true;
  return {};
}

cuda_expected<srs_estimator_outcome>
srs_estimator_backend::impl::estimate_auto_ta(srs_estimator_backend::impl*    handle,
                                              const void*                     d_grid_cbf16,
                                              srs_estimator_time_alignment_t* time_alignment,
                                              srs_estimator_metrics_t*        metrics,
                                              std::chrono::microseconds       wait_timeout,
                                              const cuda_stream&              stream)
{
  if (handle == nullptr || !handle->configured || d_grid_cbf16 == nullptr || time_alignment == nullptr ||
      metrics == nullptr || handle->d_result.data() == nullptr || handle->h_result == nullptr) {
    return make_unexpected(std::string("The SRS estimation call carries an invalid configuration"));
  }

  ::cudaStream_t native_stream = static_cast<::cudaStream_t>(stream.native());

  const srs_estimator_config_t& cfg            = handle->config;
  bool                          graph_launched = false;

  if (uses_windowed_correlation(cfg)) {
    if ((handle->graph_exec != nullptr) && (handle->graph_grid_cbf16 == d_grid_cbf16)) {
      if (cudaGraphLaunch(handle->graph_exec, native_stream) == cudaSuccess) {
        graph_launched = true;
      } else {
        // The launch leaves its error latched, and the capture below starts a new attempt.
        destroy_graph(handle);
        (void)cudaGetLastError();
      }
    }

    if (!graph_launched) {
      destroy_graph(handle);

      // The capture serializes against the captures of the other estimators, and this estimate
      // carries a deadline that the wait below is bounded by. A capture that another estimator
      // holds is therefore skipped rather than waited for: this estimate launches its kernels
      // directly, which is what every estimate does until a graph exists, and the next estimate
      // of this shape captures again.
      std::unique_lock<std::mutex> lock(graph_capture_mutex(), std::try_to_lock);
      cudaGraph_t                  captured_graph = nullptr;
      if (lock.owns_lock() && cudaStreamBeginCapture(native_stream, cudaStreamCaptureModeThreadLocal) == cudaSuccess) {
        cuda_result launch_status  = launch_fast_auto_ta_operations(handle, d_grid_cbf16, native_stream);
        cudaError_t copy_status    = cudaMemcpyAsync(handle->h_result,
                                                  handle->d_result.data(),
                                                  sizeof(srs_estimator_device_result),
                                                  cudaMemcpyDeviceToHost,
                                                  native_stream);
        cudaError_t capture_status = cudaStreamEndCapture(native_stream, &captured_graph);
        if (launch_status.has_value() && copy_status == cudaSuccess && capture_status == cudaSuccess &&
            captured_graph != nullptr &&
            cudaGraphInstantiate(&handle->graph_exec, captured_graph, nullptr, nullptr, 0) == cudaSuccess) {
          handle->graph            = captured_graph;
          handle->graph_grid_cbf16 = d_grid_cbf16;
          if (cudaGraphLaunch(handle->graph_exec, native_stream) == cudaSuccess) {
            graph_launched = true;
          } else {
            destroy_graph(handle);
          }
        } else if (captured_graph != nullptr) {
          cudaGraphDestroy(captured_graph);
        }
      }
    }
  }

  if (!graph_launched) {
    // A capture that gives up leaves its error latched, and the check below covers only the
    // launches this function makes.
    (void)cudaGetLastError();

    cuda_result launch_status = launch_fast_auto_ta_operations(handle, d_grid_cbf16, native_stream);
    if (!launch_status.has_value()) {
      return make_unexpected(launch_status.error());
    }

    cudaError_t err = cudaMemcpyAsync(handle->h_result,
                                      handle->d_result.data(),
                                      sizeof(srs_estimator_device_result),
                                      cudaMemcpyDeviceToHost,
                                      native_stream);
    if (err != cudaSuccess) {
      return make_unexpected(std::string("The SRS estimation failed on the device"));
    }
  }

  if (cudaGetLastError() != cudaSuccess) {
    return make_unexpected(std::string("The SRS estimation failed on the device"));
  }
  cuda_expected<cuda_wait_outcome> drained = stream.synchronize_for(wait_timeout);
  if (!drained.has_value()) {
    return make_unexpected(std::string("The SRS estimation failed on the device"));
  }
  if (drained.value() == cuda_wait_outcome::timed_out) {
    // The estimation stays queued, so the caller takes the estimator out of use until it drains.
    return srs_estimator_outcome::timed_out;
  }

  *time_alignment = handle->h_result->time_alignment;
  *metrics        = handle->h_result->metrics;

  return srs_estimator_outcome::estimated;
}

// ============================================================================
// Estimator
// ============================================================================

cuda_expected<srs_estimator_backend> srs_estimator_backend::create()
{
  return srs_estimator_backend(impl::create());
}

srs_estimator_backend::srs_estimator_backend() = default;

srs_estimator_backend::srs_estimator_backend(std::unique_ptr<impl> impl_) : pimpl(std::move(impl_)) {}

srs_estimator_backend::srs_estimator_backend(srs_estimator_backend&& other) noexcept = default;

srs_estimator_backend& srs_estimator_backend::operator=(srs_estimator_backend&& other) noexcept = default;

srs_estimator_backend::~srs_estimator_backend() = default;

bool srs_estimator_backend::is_valid() const
{
  return (pimpl != nullptr) && pimpl->configured;
}

cuda_result srs_estimator_backend::configure(const srs_estimator_geometry& geometry,
                                             span<const cf_t>              sequences,
                                             const cuda_stream&            stream)
{
  if (pimpl == nullptr) {
    return make_unexpected(std::string("The SRS estimator holds no state"));
  }

  // This function gives up on its own before it reaches the one that reserves, so it drops the
  // shape here rather than leave one in effect that nothing has reserved for.
  pimpl->configured = false;

  if (geometry.nof_rx_ports > SRS_ESTIMATOR_MAX_RX_PORTS || geometry.nof_tx_ports > SRS_ESTIMATOR_MAX_TX_PORTS) {
    return make_unexpected(std::string("The sounding uses more ports than the estimator holds"));
  }
  if (sequences.size() != static_cast<size_t>(geometry.nof_tx_ports) * geometry.sequence_length) {
    return make_unexpected(std::string("The sequences do not hold 1 entry per transmit port and element"));
  }

  srs_estimator_config_t cfg  = {};
  cfg.nof_rx_ports            = static_cast<int>(geometry.nof_rx_ports);
  cfg.nof_tx_ports            = static_cast<int>(geometry.nof_tx_ports);
  cfg.nof_symbols             = static_cast<int>(geometry.nof_symbols);
  cfg.start_symbol            = static_cast<int>(geometry.start_symbol);
  cfg.sequence_length         = static_cast<int>(geometry.sequence_length);
  cfg.comb_size               = static_cast<int>(geometry.comb_size);
  cfg.grid_nof_ports          = static_cast<int>(geometry.grid_nof_ports);
  cfg.grid_nof_symbols        = static_cast<int>(geometry.grid_nof_symbols);
  cfg.grid_nof_subcarriers    = static_cast<int>(geometry.grid_nof_subcarriers);
  cfg.scs_khz                 = static_cast<int>(geometry.scs_khz);
  cfg.dft_size                = static_cast<int>(geometry.dft_size);
  cfg.correlation_window_size = static_cast<int>(geometry.correlation_window_size);
  cfg.ta_max_samples          = static_cast<int>(geometry.ta_max_samples);
  cfg.interleaved_pilots      = geometry.interleaved_pilots ? 1 : 0;
  for (unsigned i = 0; i != SRS_ESTIMATOR_MAX_TX_PORTS; ++i) {
    cfg.mapping_initial_subcarrier[i] = static_cast<int>(geometry.initial_subcarrier[i]);
  }
  for (unsigned i = 0; i != SRS_ESTIMATOR_MAX_RX_PORTS; ++i) {
    cfg.rx_ports[i] = static_cast<int>(geometry.rx_ports[i]);
  }

  // cf_t and the pair the kernels index have the same layout, so the sequences are handed over as
  // they are rather than copied into a second buffer.
  static_assert(sizeof(cf_t) == sizeof(srs_estimator_cf_t), "The sequence element layouts differ");

  return impl::configure(pimpl.get(),
                         &cfg,
                         reinterpret_cast<const srs_estimator_cf_t*>(sequences.data()),
                         static_cast<::cudaStream_t>(stream.native()));
}

cuda_expected<srs_estimator_outcome> srs_estimator_backend::estimate(srs_estimator_result&     result,
                                                                     const void*               d_grid,
                                                                     std::chrono::microseconds wait_timeout,
                                                                     const cuda_stream&        stream)
{
  if (pimpl == nullptr) {
    return make_unexpected(std::string("The SRS estimator holds no state"));
  }

  srs_estimator_time_alignment_t time_alignment = {};
  srs_estimator_metrics_t        metrics        = {};

  cuda_expected<srs_estimator_outcome> outcome =
      impl::estimate_auto_ta(pimpl.get(), d_grid, &time_alignment, &metrics, wait_timeout, stream);
  if (!outcome.has_value() || (outcome.value() == srs_estimator_outcome::timed_out)) {
    return outcome;
  }

  result.time_alignment.time_alignment_s = time_alignment.time_alignment_s;
  result.time_alignment.resolution_s     = time_alignment.resolution_s;
  result.time_alignment.min_s            = time_alignment.min_s;
  result.time_alignment.max_s            = time_alignment.max_s;

  result.measurements.epre_linear    = metrics.epre_linear;
  result.measurements.rsrp_linear    = metrics.rsrp_linear;
  result.measurements.noise_variance = metrics.noise_variance;
  result.measurements.epre_dB        = metrics.epre_dB;
  result.measurements.rsrp_dB        = metrics.rsrp_dB;

  unsigned nof_coefficients = static_cast<unsigned>(pimpl->config.nof_rx_ports * pimpl->config.nof_tx_ports);
  result.measurements.coefficients.resize(nof_coefficients);
  for (unsigned i = 0; i != nof_coefficients; ++i) {
    result.measurements.coefficients[i] = cf_t(metrics.coeff[i].real, metrics.coeff[i].imag);
  }

  return srs_estimator_outcome::estimated;
}

} // namespace cuda
} // namespace ocudu

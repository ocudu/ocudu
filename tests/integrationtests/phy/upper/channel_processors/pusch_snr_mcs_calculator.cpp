// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// \brief Derives the minimum SINR of each PUSCH MCS for a target first-transmission BLER.
///
/// For each MCS, the search runs in two phases over batches of concurrent transport blocks:
/// - Bracketing: a noisy bisection that steps the SINR up when the batch BLER exceeds the target and down otherwise,
///   halving the step on every direction reversal.
/// - Refinement: a logistic BLER model, fitted by maximum likelihood to the refinement samples, gives the target SINR
///   and its standard error. Each batch runs at the current target estimate, or one logit unit around it to keep the
///   slope observable. Until the first fit exists, a constant-gain outer-loop link adaptation walk picks the SINR. The
///   slope fitted for the previous MCS acts as a Gaussian prior. The refinement stops when the standard error drops
///   below half the requested resolution.
///
/// Each MCS starts from the result of the previous one, shifted by the Shannon SINR difference of the two MCS.
///
/// One table is derived for each combination of receive port count and PRB allocation.

#include "pxsch_bler_test_parse.h"
#include "pxsch_bler_test_runner.h"
#include "ocudu/adt/format.h"
#include "ocudu/phy/upper/equalization/equalization_factories.h"
#include "ocudu/ran/pdsch/pdsch_mcs.h"
#include "ocudu/ran/precoding/precoding_constants.h"
#include "ocudu/ran/resource_block.h"
#include "CLI/CLI11.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string_view>

using namespace ocudu;

namespace {

/// Calculator options.
struct calculator_configuration {
  pxsch_bler_test_configuration link;
  float                         target_bler = 0.1F;
  std::vector<unsigned>         mcs_indices;
  std::vector<unsigned>         rx_ports     = {1};
  std::vector<unsigned>         nof_prbs     = {52};
  float                         resolution   = 0.03F;
  unsigned                      batch_size   = 8;
  unsigned                      max_nof_tb   = 100000;
  unsigned                      min_nof_nack = 20;
  unsigned                      seed         = 0;
  std::optional<float>          sinr_start_dB;
  std::string                   csv_path;
};

/// SINR samples of one transport block.
struct tb_sample {
  float                sinr_dB;
  bool                 nack;
  std::optional<float> sinr_est_dB;
};

/// Logistic BLER fit result.
struct logistic_fit {
  /// SINR in dB at which the fitted BLER equals the target.
  double sinr_dB;
  /// Standard error of \c sinr_dB.
  double stderr_dB;
  /// BLER slope at the target point, in BLER per dB.
  double slope_per_dB;
  /// Logit slope, in logit units per dB.
  double logit_slope_per_dB;
};

/// Gaussian prior on the logit slope.
struct slope_prior {
  double mean;
  double stddev;
};

/// [Implementation-defined] Search limits of the injected SINR.
constexpr float sinr_min_dB = -20.0F;
constexpr float sinr_max_dB = 60.0F;
/// [Implementation-defined] Initial bracketing step for a cold and a warm start.
constexpr float bracket_step_cold_dB = 2.0F;
constexpr float bracket_step_warm_dB = 0.5F;
/// [Implementation-defined] Bracketing ends after this many reversals once the step falls to the minimum.
constexpr unsigned bracket_min_reversals = 2;
constexpr float    bracket_min_step_dB   = 0.25F;
/// [Implementation-defined] Refinement gain in dB per unit of BLER error.
constexpr float refine_gain_dB = 2.0F;
/// [Implementation-defined] Minimum number of NACKs before the fit can steer the refinement.
constexpr unsigned refine_min_fit_nof_nack = 10;
/// [Implementation-defined] Minimum number of ACKs before the fit can steer or stop the refinement.
constexpr unsigned refine_min_nof_ack = 20;
/// [Implementation-defined] Relative standard deviation of the slope prior.
constexpr double slope_prior_rel_stddev = 0.25;
/// [Implementation-defined] Largest SINR jump between consecutive refinement batches.
constexpr float refine_max_jump_dB = 0.5F;
/// Design offsets, in logit units of the fitted curve, cycled over the refinement batches.
constexpr std::array<float, 4> refine_design_logit_offsets = {0.0F, -1.0F, 0.0F, 1.0F};

std::optional<pdsch_mcs_table> to_mcs_table(const std::string& str)
{
  for (unsigned table_idx = 0; table_idx != 5; ++table_idx) {
    auto cur_table = static_cast<pdsch_mcs_table>(table_idx);
    if (str == to_string(cur_table)) {
      return cur_table;
    }
  }
  return std::nullopt;
}

/// Parses a decimal value in [min_value, max_value].
std::optional<unsigned> parse_bounded_value(std::string_view str, unsigned min_value, unsigned max_value)
{
  unsigned long value          = 0;
  const char*   str_end        = str.data() + str.size();
  auto [parse_end, error_code] = std::from_chars(str.data(), str_end, value);
  if ((error_code != std::errc()) || (parse_end != str_end) || (value < min_value) || (value > max_value)) {
    return std::nullopt;
  }
  return static_cast<unsigned>(value);
}

/// \brief Parses a comma-separated list of values and ranges such as "1,2" or "1-4" into sorted unique values.
///
/// Every value must be in [min_value, max_value].
std::optional<std::vector<unsigned>> parse_value_list(std::string_view str, unsigned min_value, unsigned max_value)
{
  std::vector<unsigned> values;
  std::size_t           start = 0;
  while (start <= str.size()) {
    std::size_t             end   = std::min(str.find(',', start), str.size());
    std::string_view        item  = str.substr(start, end - start);
    std::size_t             dash  = item.find('-');
    std::optional<unsigned> first = parse_bounded_value(item.substr(0, dash), min_value, max_value);
    std::optional<unsigned> last  = first;
    if (dash != std::string_view::npos) {
      last = parse_bounded_value(item.substr(dash + 1), min_value, max_value);
    }
    if (!first.has_value() || !last.has_value() || (*first > *last)) {
      return std::nullopt;
    }
    for (unsigned value = *first; value <= *last; ++value) {
      values.push_back(value);
    }
    start = end + 1;
  }
  std::sort(values.begin(), values.end());
  values.erase(std::unique(values.begin(), values.end()), values.end());
  return values;
}

std::optional<calculator_configuration> parse(int argc, char** argv, int& exit_code)
{
  CLI::App                 app{"PUSCH SINR to MCS table calculator"};
  calculator_configuration cfg;
  // Reference link: AWGN, first transmission only.
  cfg.link.rep_rv_sequence = {0};

  app.add_option("-t,--target-bler", cfg.target_bler, "Target first-transmission BLER")
      ->check(CLI::Range(0.001F, 0.5F));
  std::string mcs_str = "0-28";
  app.add_option("--mcs", mcs_str, "MCS indices, e.g. 0-28 or 0,5,10-12")->capture_default_str();
  app.add_option_function<std::string>(
         "-M,--mcs-table",
         [&cfg](const std::string& value) { cfg.link.mcs_table = to_mcs_table(value).value(); },
         "MCS table")
      ->check(CLI::IsMember({"qam64", "qam256", "qam64LowSe", "qam1024"}));
  app.add_option("-B,--bwp-size-rb", cfg.nof_prbs, "Comma-separated numbers of allocated PRBs, one table each")
      ->delimiter(',')
      ->check(CLI::Range(1U, static_cast<unsigned>(MAX_NOF_PRBS)));
  std::string rx_ports_str = "1";
  app.add_option("-P,--rx-ports", rx_ports_str, "Numbers of receive ports, one table each, e.g. 1,2,4 or 1-2")
      ->capture_default_str();
  app.add_option("-L,--layers", cfg.link.nof_layers, "Number of transmit layers")
      ->check(CLI::Range(1U, precoding_constants::MAX_NOF_LAYERS));
  app.add_option("-C,--channel-delay-profile", cfg.link.channel_delay_profile, "Channel delay profile")
      ->check(CLI::IsMember({"single-tap", "TDLA", "TDLB", "TDLC"}));
  app.add_option("-F,--channel-fading-distribution", cfg.link.channel_fading_distribution, "Fading distribution")
      ->check(CLI::IsMember({"uniform-phase", "rayleigh", "butler"}));
  app.add_option("--doppler-hz", cfg.link.doppler_Hz, "Maximum Doppler frequency in Hz")
      ->check(CLI::Range(0.0F, 2000.0F));
  app.add_option_function<unsigned>(
         "-A,--dmrs-additional-positions",
         [&cfg](unsigned value) { cfg.link.dmrs_additional_pos = static_cast<dmrs_additional_positions>(value); },
         "DM-RS additional positions (0-3)")
      ->check(CLI::Range(0U, 3U));
  app.add_option("-i,--ldpc-iterations", cfg.link.nof_ldpc_iterations, "Max number of LDPC decoder iterations")
      ->check(CLI::Range(1U, 100U));
  app.add_option("-j,--max-threads", cfg.link.max_nof_threads, "Maximum number of threads")
      ->check(CLI::Range(1U, 1024U));
  app.add_option("-b,--batch", cfg.batch_size, "Number of concurrent transport blocks per step")
      ->check(CLI::Range(1U, 16U));
  app.add_option("--resolution", cfg.resolution, "Target 95% confidence half-width in dB")
      ->check(CLI::Range(0.005F, 5.0F));
  app.add_option("--max-tb", cfg.max_nof_tb, "Maximum number of transport blocks per MCS, rounded up to whole batches")
      ->check(CLI::Range(100U, 100000000U));
  app.add_option("--min-nack", cfg.min_nof_nack, "Minimum number of NACKs before the fit can stop the refinement")
      ->check(CLI::Range(5U, 100000U));
  app.add_option("--sinr-start", cfg.sinr_start_dB, "Initial SINR in dB of the first MCS")
      ->check(CLI::Range(sinr_min_dB, sinr_max_dB));
  app.add_option("--seed", cfg.seed, "Random seed");
  app.add_option("--csv", cfg.csv_path, "Output CSV file path");
  app.add_option("-l,--log-level", cfg.link.log_level, "Log level");

  try {
    app.parse(argc, argv);
  } catch (const CLI::ParseError& e) {
    exit_code = app.exit(e);
    return std::nullopt;
  }
  if ((cfg.link.doppler_Hz != 0) && (cfg.link.channel_fading_distribution != "rayleigh")) {
    fmt::print(stderr, "Doppler requires the rayleigh fading distribution.\n");
    exit_code = EXIT_FAILURE;
    return std::nullopt;
  }
  // The range check accepts NaN.
  if (cfg.sinr_start_dB.has_value() && !std::isfinite(*cfg.sinr_start_dB)) {
    fmt::print(stderr, "Invalid initial SINR.\n");
    exit_code = EXIT_FAILURE;
    return std::nullopt;
  }
  std::optional<std::vector<unsigned>> mcs_indices = parse_value_list(mcs_str, 0, 31);
  if (!mcs_indices.has_value()) {
    fmt::print(stderr, "Invalid MCS indices '{}'. Valid values are 0 to 31.\n", mcs_str);
    exit_code = EXIT_FAILURE;
    return std::nullopt;
  }
  cfg.mcs_indices     = std::move(*mcs_indices);
  bool has_usable_mcs = false;
  for (unsigned mcs : cfg.mcs_indices) {
    // Reserved MCS indices have no code rate.
    has_usable_mcs |= pdsch_mcs_get_config(cfg.link.mcs_table, mcs).target_code_rate > 0;
  }
  if (!has_usable_mcs) {
    fmt::print(stderr, "No usable MCS among the selected indices.\n");
    exit_code = EXIT_FAILURE;
    return std::nullopt;
  }
  std::optional<std::vector<unsigned>> rx_ports =
      parse_value_list(rx_ports_str, 1, static_cast<unsigned>(precoding_constants::MAX_NOF_LAYERS));
  if (!rx_ports.has_value()) {
    fmt::print(stderr,
               "Invalid receive ports '{}'. Valid values are 1 to {}.\n",
               rx_ports_str,
               static_cast<unsigned>(precoding_constants::MAX_NOF_LAYERS));
    exit_code = EXIT_FAILURE;
    return std::nullopt;
  }
  cfg.rx_ports = std::move(*rx_ports);
  std::unique_ptr<channel_equalizer> equalizer =
      create_channel_equalizer_generic_factory(cfg.link.equalizer_algorithm)->create();
  for (unsigned nof_rx_ports : cfg.rx_ports) {
    if (!equalizer->is_supported(nof_rx_ports, cfg.link.nof_layers)) {
      fmt::print(stderr,
                 "The channel equalizer does not support {} receive ports with {} layers.\n",
                 nof_rx_ports,
                 cfg.link.nof_layers);
      exit_code = EXIT_FAILURE;
      return std::nullopt;
    }
  }
  return cfg;
}

/// Returns log(1 + exp(t)) without overflow.
double softplus(double t)
{
  return (t > 0) ? t + std::log1p(std::exp(-t)) : std::log1p(std::exp(t));
}

/// Log-posterior of the logistic BLER model, up to a constant.
double logistic_log_posterior(span<const tb_sample>      samples,
                              double                     x_ref,
                              double                     b0,
                              double                     b1,
                              std::optional<slope_prior> prior)
{
  double lp = 0;
  for (const tb_sample& s : samples) {
    double z = b0 + b1 * (s.sinr_dB - x_ref);
    lp -= s.nack ? softplus(-z) : softplus(z);
  }
  if (prior.has_value()) {
    double d = (b1 - prior->mean) / prior->stddev;
    lp -= d * d / 2;
  }
  return lp;
}

/// \brief Fits P(NACK) = 1 / (1 + exp(-(b0 + b1 (x - x_ref)))) by maximum likelihood.
///
/// Returns nothing if the fit does not converge to a decreasing BLER curve.
std::optional<logistic_fit>
fit_logistic(span<const tb_sample> samples, double target_bler, std::optional<slope_prior> prior)
{
  double x_ref = 0;
  for (const tb_sample& s : samples) {
    x_ref += s.sinr_dB;
  }
  x_ref /= static_cast<double>(samples.size());

  // Start from a flat curve at the empirical BLER, from which Newton steps stay stable.
  double nof_nack = 0;
  for (const tb_sample& s : samples) {
    nof_nack += s.nack ? 1.0 : 0.0;
  }
  double bler = std::clamp(nof_nack / static_cast<double>(samples.size()), 0.01, 0.99);
  double b0   = std::log(bler / (1 - bler));
  double b1   = -1.0;
  double lp   = logistic_log_posterior(samples, x_ref, b0, b1, prior);
  // Inverse Hessian of the negative log-likelihood, i.e. the parameter covariance.
  double c00       = 0;
  double c01       = 0;
  double c11       = 0;
  bool   converged = false;
  for (unsigned iter = 0; iter != 50; ++iter) {
    double g0  = 0;
    double g1  = 0;
    double h00 = 0;
    double h01 = 0;
    double h11 = 0;
    for (const tb_sample& s : samples) {
      double u = s.sinr_dB - x_ref;
      double p = 1.0 / (1.0 + std::exp(-(b0 + b1 * u)));
      double r = (s.nack ? 1.0 : 0.0) - p;
      double w = p * (1 - p);
      g0 += r;
      g1 += r * u;
      h00 += w;
      h01 += w * u;
      h11 += w * u * u;
    }
    if (prior.has_value()) {
      double inv_var = 1.0 / (prior->stddev * prior->stddev);
      g1 -= (b1 - prior->mean) * inv_var;
      h11 += inv_var;
    }
    double det = h00 * h11 - h01 * h01;
    if (!(det > 1e-12)) {
      return std::nullopt;
    }
    c00       = h11 / det;
    c01       = -h01 / det;
    c11       = h00 / det;
    double d0 = c00 * g0 + c01 * g1;
    double d1 = c01 * g0 + c11 * g1;
    // Backtracking keeps the posterior increasing where the full Newton step overshoots.
    double new_lp = logistic_log_posterior(samples, x_ref, b0 + d0, b1 + d1, prior);
    for (unsigned i_halving = 0; (i_halving != 30) && !(new_lp >= lp); ++i_halving) {
      d0 /= 2;
      d1 /= 2;
      new_lp = logistic_log_posterior(samples, x_ref, b0 + d0, b1 + d1, prior);
    }
    b0 += d0;
    b1 += d1;
    lp = new_lp;
    if ((std::abs(d0) < 1e-7) && (std::abs(d1) < 1e-7)) {
      converged = true;
      break;
    }
  }

  // A non-negative slope means the samples do not resolve the curve; a huge slope means separable samples.
  if (!converged || !(b1 < 0) || (b1 < -100)) {
    return std::nullopt;
  }

  double logit_target = std::log(target_bler / (1 - target_bler));
  double u_target     = (logit_target - b0) / b1;
  // Delta method on u = (L - b0) / b1.
  double j0  = -1.0 / b1;
  double j1  = -u_target / b1;
  double var = j0 * j0 * c00 + 2 * j0 * j1 * c01 + j1 * j1 * c11;
  if (!(var >= 0)) {
    return std::nullopt;
  }
  return logistic_fit{x_ref + u_target, std::sqrt(var), -b1 * target_bler * (1 - target_bler), b1};
}

/// Result of the search for one MCS.
struct mcs_result {
  unsigned mcs;
  unsigned tbs_bits;
  unsigned nof_cb;
  float    sinr_dB;
  float    stderr_dB;
  float    slope_per_dB;
  double   logit_slope_per_dB;
  float    sample_mean_dB;
  float    sinr_est_dB;
  unsigned nof_bracket_tb;
  unsigned nof_tb;
  double   wall_s;
  bool     converged;
};

class snr_mcs_calculator
{
public:
  explicit snr_mcs_calculator(const calculator_configuration& cfg_) :
    cfg(cfg_), runner(cfg_.link, cfg_.batch_size, cfg_.seed, true), batch(cfg_.batch_size)
  {
  }

  /// Searches the target SINR of an MCS, starting from the result of a previous MCS if given.
  mcs_result derive(unsigned mcs, const mcs_result* previous)
  {
    auto t_start = std::chrono::steady_clock::now();
    runner.configure(mcs);

    mcs_result result  = {};
    result.mcs         = mcs;
    result.tbs_bits    = runner.get_tbs().to_bits().value();
    result.nof_cb      = runner.get_nof_codeblocks();
    unsigned nof_tb    = 0;
    float    batch_len = static_cast<float>(cfg.batch_size);

    // Bracketing.
    float shannon_dB = shannon_sinr_dB(mcs);
    float x          = cfg.sinr_start_dB.value_or(shannon_dB + 1.0F);
    float step       = bracket_step_cold_dB;
    if (previous != nullptr) {
      x    = previous->sinr_dB + shannon_dB - shannon_sinr_dB(previous->mcs);
      step = bracket_step_warm_dB;
    }
    x                  = std::clamp(x, sinr_min_dB, sinr_max_dB);
    int      last_dir  = 0;
    unsigned reversals = 0;
    while (nof_tb < cfg.max_nof_tb) {
      unsigned nof_nack = run_batch(x).first;
      nof_tb += cfg.batch_size;
      int dir = (static_cast<float>(nof_nack) > batch_len * cfg.target_bler) ? 1 : -1;
      if ((last_dir != 0) && (dir != last_dir)) {
        step /= 2;
        ++reversals;
      }
      last_dir = dir;
      if ((reversals >= bracket_min_reversals) && (step <= bracket_min_step_dB)) {
        break;
      }
      x = std::clamp(x + static_cast<float>(dir) * step, sinr_min_dB, sinr_max_dB);
    }
    result.nof_bracket_tb = nof_tb;

    // Refinement.
    samples.clear();
    std::optional<slope_prior> prior;
    if ((previous != nullptr) && std::isfinite(previous->logit_slope_per_dB)) {
      prior =
          slope_prior{previous->logit_slope_per_dB, slope_prior_rel_stddev * std::abs(previous->logit_slope_per_dB)};
    }
    double                      sample_sum = 0;
    std::optional<logistic_fit> fit;
    unsigned                    nof_nack_total = 0;
    unsigned                    i_design       = 0;
    while (nof_tb < cfg.max_nof_tb) {
      sample_sum += x;
      unsigned nof_nack = run_batch(x).first;
      nof_tb += cfg.batch_size;
      nof_nack_total += nof_nack;

      unsigned nof_ack_total = samples.size() - nof_nack_total;
      if ((nof_nack_total >= refine_min_fit_nof_nack) && (nof_ack_total >= refine_min_nof_ack)) {
        fit = fit_logistic(samples, cfg.target_bler, prior);
      }
      // Half the resolution as standard error gives a 95% confidence half-width close to the resolution.
      if (fit.has_value() && (nof_nack_total >= cfg.min_nof_nack) && (fit->stderr_dB <= cfg.resolution / 2)) {
        result.converged = true;
        break;
      }

      float next_x = x + refine_gain_dB * (static_cast<float>(nof_nack) / batch_len - cfg.target_bler);
      if (fit.has_value()) {
        float offset_dB = refine_design_logit_offsets[i_design++ % refine_design_logit_offsets.size()] /
                          static_cast<float>(-fit->logit_slope_per_dB);
        next_x =
            std::clamp(static_cast<float>(fit->sinr_dB) + offset_dB, x - refine_max_jump_dB, x + refine_max_jump_dB);
      }
      x = std::clamp(next_x, sinr_min_dB, sinr_max_dB);
    }

    unsigned nof_steps    = samples.size() / cfg.batch_size;
    result.sample_mean_dB = (nof_steps != 0) ? static_cast<float>(sample_sum / nof_steps) : NAN;
    if (!fit.has_value()) {
      fit = fit_logistic(samples, cfg.target_bler, prior);
    }
    result.sinr_dB            = fit.has_value() ? fit->sinr_dB : NAN;
    result.stderr_dB          = fit.has_value() ? fit->stderr_dB : NAN;
    result.slope_per_dB       = fit.has_value() ? fit->slope_per_dB : NAN;
    result.logit_slope_per_dB = fit.has_value() ? fit->logit_slope_per_dB : NAN;

    // The estimator offset is nearly constant over the narrow refinement range.
    double   offset_sum = 0;
    unsigned nof_est    = 0;
    for (const tb_sample& s : samples) {
      if (s.sinr_est_dB.has_value()) {
        offset_sum += *s.sinr_est_dB - s.sinr_dB;
        ++nof_est;
      }
    }
    result.sinr_est_dB = (nof_est != 0) ? result.sinr_dB + static_cast<float>(offset_sum / nof_est) : NAN;
    result.nof_tb      = nof_tb;
    result.wall_s      = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count();
    return result;
  }

private:
  /// Shannon SINR of the MCS spectral efficiency.
  float shannon_sinr_dB(unsigned mcs) const
  {
    double se = pdsch_mcs_get_config(cfg.link.mcs_table, mcs).get_spectral_efficiency();
    return static_cast<float>(10.0 * std::log10(std::pow(2.0, se) - 1.0));
  }

  /// Runs a batch at the given SINR, records its samples and returns the number of NACKs and TBs.
  std::pair<unsigned, unsigned> run_batch(float sinr_dB)
  {
    runner.set_sinr(sinr_dB);
    runner.run_batch(batch);
    unsigned nof_nack = 0;
    for (const pxsch_trial_result& r : batch) {
      bool nack = !r.crc_ok;
      nof_nack += nack ? 1 : 0;
      samples.push_back({sinr_dB, nack, r.transmissions.front().csi.get_sinr_dB()});
    }
    return {nof_nack, batch.size()};
  }

  const calculator_configuration& cfg;
  pxsch_bler_test_runner          runner;
  std::vector<pxsch_trial_result> batch;
  std::vector<tb_sample>          samples;
};

/// Derives the table of one link configuration, writes its rows and returns the number of TBs used.
uint64_t derive_table(const calculator_configuration& cfg, std::FILE* csv, const std::string& csv_prefix)
{
  snr_mcs_calculator calculator(cfg);
  fmt::print("mcs  tbs_bits  ncb  snr_inj_dB  stderr_dB  slope/dB  sample_mean_dB  snr_est_dB  bracket_tb  nof_tb  "
             "wall_s  converged\n");
  std::optional<mcs_result> previous;
  uint64_t                  total_tb = 0;
  for (unsigned mcs : cfg.mcs_indices) {
    // Reserved MCS indices have no code rate.
    if (!(pdsch_mcs_get_config(cfg.link.mcs_table, mcs).target_code_rate > 0)) {
      continue;
    }
    mcs_result r = calculator.derive(mcs, previous.has_value() ? &*previous : nullptr);
    // A result without a fit cannot seed the next MCS.
    if (std::isfinite(r.sinr_dB)) {
      previous = r;
    }
    total_tb += r.nof_tb;
    fmt::print(
        "{:>3}  {:>8}  {:>3}  {:>10.3f}  {:>9.3f}  {:>8.3f}  {:>14.3f}  {:>10.3f}  {:>10}  {:>6}  {:>6.2f}  {}\n",
        r.mcs,
        r.tbs_bits,
        r.nof_cb,
        r.sinr_dB,
        r.stderr_dB,
        r.slope_per_dB,
        r.sample_mean_dB,
        r.sinr_est_dB,
        r.nof_bracket_tb,
        r.nof_tb,
        r.wall_s,
        r.converged ? "yes" : "no");
    std::fflush(stdout);
    // The CSV only holds thresholds that reached the requested resolution.
    if (csv != nullptr) {
      fmt::print(csv,
                 "{}{},{:.3f},{:.3f},{},{:.3f}\n",
                 csv_prefix,
                 r.mcs,
                 r.converged ? r.sinr_dB : NAN,
                 r.converged ? r.sinr_est_dB : NAN,
                 r.nof_tb,
                 r.wall_s);
      std::fflush(csv);
    }
  }
  return total_tb;
}

} // namespace

int main(int argc, char** argv)
{
  int                                     exit_code = EXIT_SUCCESS;
  std::optional<calculator_configuration> cfg       = parse(argc, argv, exit_code);
  if (!cfg.has_value()) {
    return exit_code;
  }

  // A single table keeps the output without the table columns.
  bool multi_table = (cfg->rx_ports.size() > 1) || (cfg->nof_prbs.size() > 1);

  std::FILE* csv = nullptr;
  if (!cfg->csv_path.empty()) {
    csv = std::fopen(cfg->csv_path.c_str(), "w");
    if (csv == nullptr) {
      fmt::print(stderr, "Cannot open {}.\n", cfg->csv_path);
      return EXIT_FAILURE;
    }
    fmt::print(csv, "{}mcs,snr_injected_dB,snr_est_mean_dB,nof_tb,wall_s\n", multi_table ? "rx_ports,nof_prb," : "");
  }

  auto     t_start  = std::chrono::steady_clock::now();
  uint64_t total_tb = 0;
  for (unsigned nof_rx_ports : cfg->rx_ports) {
    for (unsigned nof_prb : cfg->nof_prbs) {
      calculator_configuration table_cfg = *cfg;
      table_cfg.link.nof_rx_ports        = nof_rx_ports;
      table_cfg.link.bwp_size_rb         = nof_prb;
      if (multi_table) {
        fmt::print("Table: rx_ports={} nof_prb={}\n", nof_rx_ports, nof_prb);
      }
      std::string csv_prefix = multi_table ? fmt::format("{},{},", nof_rx_ports, nof_prb) : std::string();
      total_tb += derive_table(table_cfg, csv, csv_prefix);
    }
  }
  double total_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count();
  fmt::print("Total: {} TBs in {:.2f} s.\n", total_tb, total_s);

  // Write errors are sticky, so one check covers every row.
  if (csv != nullptr) {
    bool write_failed = (std::ferror(csv) != 0);
    write_failed |= (std::fclose(csv) != 0);
    if (write_failed) {
      fmt::print(stderr, "Failed to write {}.\n", cfg->csv_path);
      return EXIT_FAILURE;
    }
  }
  return EXIT_SUCCESS;
}

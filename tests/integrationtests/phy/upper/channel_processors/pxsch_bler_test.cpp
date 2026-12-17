// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "pxsch_bler_test_parse.h"
#include "pxsch_bler_test_runner.h"
#include "ocudu/adt/format.h"
#include "ocudu/support/math/stats.h"

using namespace ocudu;

class pxsch_bler_test
{
public:
  explicit pxsch_bler_test(const pxsch_bler_test_configuration& cfg_) : cfg(cfg_), runner(cfg_) {}

  void run() { loop(); }

private:
  void print_stats(double completion_percent)
  {
    double crc_bler        = static_cast<double>(crc_error_count) / static_cast<double>(count);
    double data_bler       = static_cast<double>(data_error_count) / static_cast<double>(count);
    double mean_iterations = static_cast<double>(count_iterations) /
                             static_cast<double>(count * runner.get_nof_codeblocks() * cfg.rep_rv_sequence.size());
    // Each transmission occupies a slot, so the throughput is relative to the transmissions, not the transport blocks.
    double throughput_percent = 100.0 * (1.0 - crc_bler) / repetitions_stats.get_mean();

    fmt::print("\r[{:>5.1f}%] "
               "Iterations={{{:<2} {:<2} {:<3.1f}}}; "
               "Repetitions={{{:<2} {:<2} {:<3.1f}}}; "
               "BLER={:.10f}/{:.10f}; "
               "Throughput={:.2f}%; "
               "SINR={{{:+.2f} {:+.2f} {:+.2f}}}; "
               "EVM={{{:.3f} {:.3f} {:.3f}}}; "
               "TA={{{:.2f} {:.2f} {:.2f}}}us; "
               "CFO={{{:.2f} {:.2f} {:.2f}}}Hz; "
               "pxsch={}",
               completion_percent,
               min_iterations,
               max_iterations,
               mean_iterations,
               repetitions_stats.get_min(),
               repetitions_stats.get_max(),
               repetitions_stats.get_mean(),
               crc_bler,
               data_bler,
               throughput_percent,
               sinr_stats.get_min(),
               sinr_stats.get_max(),
               sinr_stats.get_mean(),
               evm_stats.get_min(),
               evm_stats.get_max(),
               evm_stats.get_mean(),
               ta_stats_us.get_min(),
               ta_stats_us.get_max(),
               ta_stats_us.get_mean(),
               cfo_stats_Hz.get_min(),
               cfo_stats_Hz.get_max(),
               cfo_stats_Hz.get_mean(),
               cfg.pxsch_type);
  }

  void loop()
  {
    for (unsigned n = 0; n != cfg.nof_repetitions; ++n) {
      pxsch_trial_result result = runner.run_trial();

      repetitions_stats.update(result.nof_transmissions);

      // Accumulate counters.
      ++count;
      if (!result.crc_ok) {
        ++crc_error_count;
      }
      if (!result.data_ok) {
        ++data_error_count;
      }

      for (const pusch_processor_result_data& sch_result : result.transmissions) {
        max_iterations = std::max(sch_result.data.ldpc_decoder_stats.get_max(), max_iterations);
        min_iterations = std::min(sch_result.data.ldpc_decoder_stats.get_min(), min_iterations);
        count_iterations += static_cast<uint64_t>(sch_result.data.ldpc_decoder_stats.get_nof_observations() *
                                                  sch_result.data.ldpc_decoder_stats.get_mean());
        if (sch_result.csi.get_total_evm().has_value()) {
          evm_stats.update(sch_result.csi.get_total_evm().value());
        }
        if (sch_result.csi.get_sinr_dB().has_value()) {
          sinr_stats.update(sch_result.csi.get_sinr_dB().value());
        }
        if (sch_result.csi.get_time_alignment().has_value()) {
          ta_stats_us.update(sch_result.csi.get_time_alignment()->to_seconds() * 1e6);
        }
        if (sch_result.csi.get_cfo_Hz().has_value()) {
          cfo_stats_Hz.update(*sch_result.csi.get_cfo_Hz());
        }
      }

      if (cfg.show_stats && (n % 100 == 0)) {
        print_stats(static_cast<double>(n) / static_cast<double>(cfg.nof_repetitions) * 100.0);
      }
    }

    // Print final results.
    print_stats(100.0);
  }

  uint64_t                    count            = 0;
  uint64_t                    crc_error_count  = 0;
  uint64_t                    data_error_count = 0;
  unsigned                    max_iterations   = std::numeric_limits<unsigned>::min();
  unsigned                    min_iterations   = std::numeric_limits<unsigned>::max();
  uint64_t                    count_iterations = 0;
  sample_statistics<unsigned> repetitions_stats;
  sample_statistics<float>    sinr_stats;
  sample_statistics<float>    evm_stats;
  sample_statistics<float>    ta_stats_us;
  sample_statistics<float>    cfo_stats_Hz;

  const pxsch_bler_test_configuration& cfg;
  pxsch_bler_test_runner               runner;
};

int main(int argc, char** argv)
{
  auto cfg = parse_configuration(argc, argv);
  if (!cfg.has_value()) {
    return cfg.error();
  }

  pxsch_bler_test test(cfg.value());
  test.run();

  return 0;
}

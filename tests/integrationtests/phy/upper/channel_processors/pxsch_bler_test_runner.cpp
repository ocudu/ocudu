// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "pxsch_bler_test_runner.h"
#include "pxsch_bler_test_channel_emulator.h"
#include "pxsch_bler_test_factories.h"
#include "ocudu/phy/support/resource_grid.h"
#include "ocudu/phy/support/support_factories.h"
#include "ocudu/phy/upper/rx_buffer_pool.h"
#include "ocudu/phy/upper/unique_rx_buffer.h"
#include "ocudu/ran/harq_id.h"
#include "ocudu/ran/precoding/precoding_codebooks.h"
#include "ocudu/ran/pusch/pusch_dmrs_symbol_mask.h"
#include "ocudu/ran/resource_allocation/rb_interval.h"
#include "ocudu/ran/resource_block.h"
#include "ocudu/ran/sch/sch_dmrs_power.h"
#include "ocudu/ran/sch/sch_mcs.h"
#include "ocudu/ran/sch/sch_segmentation.h"
#include "ocudu/ran/sch/tbs_calculator.h"
#include "ocudu/support/math/math_utils.h"
#include <cmath>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <numeric>
#include <thread>

using namespace ocudu;

static constexpr subcarrier_spacing  scs                         = subcarrier_spacing::kHz30;
static constexpr rnti_t              rnti                        = to_rnti(0x1234);
static constexpr unsigned            bwp_start_rb                = 0;
static constexpr unsigned            nof_ofdm_symbols            = 14;
static constexpr unsigned            start_symbol_index          = 0;
static constexpr dmrs_typeA_position dmrs_typeA_pos              = dmrs_typeA_position::pos2;
static constexpr dmrs_config_type    dmrs                        = dmrs_config_type::type1;
static constexpr unsigned            nof_cdm_groups_without_data = 2;
static constexpr cyclic_prefix       cp_prefix                   = cyclic_prefix::NORMAL;
static constexpr unsigned            n_id                        = 0;
static constexpr unsigned            scrambling_id               = 0;
static constexpr bool                n_scid                      = false;
static constexpr bool                use_early_stop              = true;
/// [Implementation-defined] Number of HARQ processes, which sets the number of slots between retransmissions.
static constexpr unsigned nof_harq_processes = 16;

namespace {

/// Waits for the completion of a PDSCH transmission.
class pdsch_processor_notifier_adaptor : public pdsch_processor_notifier
{
public:
  void on_finish_processing() override { completed = true; }

  void wait_for_completion()
  {
    while (!completed.load()) {
      std::this_thread::sleep_for(std::chrono::microseconds(10));
    }
  }

private:
  std::atomic<bool> completed = {false};
};

/// Waits for the completion of a PUSCH reception and stores its shared channel result.
class pusch_processor_notifier_adaptor : public pusch_processor_result_notifier
{
public:
  void on_uci(const pusch_processor_result_control& uci_) override
  {
    std::unique_lock<std::mutex> lock(mutex);
    uci = uci_;
  }

  void on_sch(const pusch_processor_result_data& sch_) override
  {
    std::unique_lock<std::mutex> lock(mutex);
    completed = true;
    sch       = sch_;
    cvar.notify_all();
  }

  const pusch_processor_result_data& wait_for_completion()
  {
    std::unique_lock<std::mutex> lock(mutex);
    while (!completed) {
      cvar.wait(lock);
    }

    return sch;
  }

private:
  bool                           completed = false;
  pusch_processor_result_control uci;
  pusch_processor_result_data    sch;
  std::mutex                     mutex;
  std::condition_variable        cvar;
};

} // namespace

pxsch_bler_test_runner::pxsch_bler_test_runner(const pxsch_bler_test_configuration& cfg_,
                                               unsigned                             max_batch_size_,
                                               unsigned                             seed,
                                               bool                                 decorrelate) :
  cfg(cfg_), max_batch_size(max_batch_size_), nof_buffers(std::max(min_nof_buffers, max_batch_size_)), rgen(seed)
{
  // HARQ identifiers distinguish the concurrent buffers.
  report_fatal_error_if_not(
      (max_batch_size >= 1) && (max_batch_size <= 16), "Invalid maximum batch size {}.", max_batch_size);

  if (decorrelate && (cfg.doppler_Hz > 0)) {
    // The Jakes autocorrelation J0(2 pi fD t) has its first zero at t = 0.383 / fD.
    double slot_s  = 1e-3 / get_nof_slots_per_subframe(scs);
    double spacing = std::ceil(0.383 / (cfg.doppler_Hz * slot_s));
    report_fatal_error_if_not(spacing <= std::numeric_limits<unsigned>::max() - nof_harq_processes,
                              "Doppler of {} Hz is too low to decorrelate the trials.",
                              cfg.doppler_Hz);
    unsigned nof_slots = static_cast<unsigned>(spacing);
    // A multiple of the number of HARQ processes keeps the retransmissions in their own slots.
    trial_slot_stride = divide_ceil(nof_slots, nof_harq_processes) * nof_harq_processes;
  }

  ocudulog::init();

  // Prepare executors.
  worker_pool =
      std::make_unique<task_worker_pool<concurrent_queue_policy::locking_mpmc>>("thread", cfg.max_nof_threads, 1024);
  executor = std::make_unique<task_worker_pool_executor<concurrent_queue_policy::locking_mpmc>>(*worker_pool);

  // Prepare logging.
  auto log_level = ocudulog::str_to_basic_level(cfg.log_level).value_or(ocudulog::basic_levels::warning);
  ocudulog::fetch_basic_logger("ALL").set_level(log_level);
  ocudulog::fetch_basic_logger("PHY", true).set_level(log_level);

  unsigned nof_rep = cfg.rep_rv_sequence.size();

  // Create PDSCH processor factory.
  std::shared_ptr<pdsch_processor_factory> pdsch_proc_factory = create_sw_pdsch_processor_factory(
      *executor, cfg.max_nof_threads + 1, fmt::format("pxsch_bler_test {}", cfg.eal_arguments), cfg.pxsch_type);
  report_fatal_error_if_not(pdsch_proc_factory, "Failed to create PDSCH processor factory.");

  // Create a PDSCH processor pool factory - creates a PDSCH processor for each retransmission.
  pdsch_proc_factory = create_pdsch_processor_pool(pdsch_proc_factory, nof_rep);
  report_fatal_error_if_not(pdsch_proc_factory, "Failed to create PDSCH processor pool factory.");

  // Create PUSCH processor factory.
  std::shared_ptr<pusch_processor_factory> pusch_proc_factory =
      create_sw_pusch_processor_factory(*executor,
                                        max_batch_size * nof_rep * cfg.max_nof_threads + 1,
                                        cfg.nof_ldpc_iterations,
                                        use_early_stop,
                                        cfg.pxsch_type,
                                        cfg.td_interpolation_strategy,
                                        cfg.fd_smoothing_strategy,
                                        cfg.equalizer_algorithm);
  report_fatal_error_if_not(pusch_proc_factory, "Failed to create PUSCH processor factory.");

  // Create a PUSCH processor pool factory - creates a PUSCH processor for each concurrent transmission.
  pusch_processor_pool_factory_config pusch_proc_pool_config{
      .factory                = pusch_proc_factory,
      .uci_factory            = pusch_proc_factory,
      .nof_regular_processors = max_batch_size * nof_rep,
      .nof_uci_processors     = max_batch_size * nof_rep,
  };
  pusch_proc_factory = create_pusch_processor_pool(pusch_proc_pool_config);
  report_fatal_error_if_not(pusch_proc_factory, "Failed to create PUSCH processor pool factory.");

  // Create resource grid factory.
  std::shared_ptr<channel_precoder_factory> precod_factory = create_channel_precoder_factory("auto");
  report_fatal_error_if_not(precod_factory, "Failed to create channel precoding factory.");
  std::shared_ptr<resource_grid_factory> grid_factory = create_resource_grid_factory();
  report_fatal_error_if_not(grid_factory, "Failed to create resource grid factory.");

  // Create PDSCH processors and resource grids.
  for (unsigned i = 0, i_end = max_batch_size * nof_rep; i != i_end; ++i) {
    tx_processors.push_back(pdsch_proc_factory->create());
    report_fatal_error_if_not(tx_processors.back(), "Failed to create PDSCH processor.");
    tx_grids.emplace_back(grid_factory->create(cfg.nof_layers, MAX_NSYMB_PER_SLOT, MAX_NOF_SUBCARRIERS));
    rx_grids.emplace_back(grid_factory->create(cfg.nof_rx_ports, MAX_NSYMB_PER_SLOT, MAX_NOF_SUBCARRIERS));
  }

  // Create PUSCH processor.
  receiver = pusch_proc_factory->create(ocudulog::fetch_basic_logger("PHY"));
  report_fatal_error_if_not(receiver, "Failed to create PUSCH processor.");

  tx_data.resize(max_batch_size);
  rx_data.resize(max_batch_size);

  emulator = std::make_unique<channel_emulator>(cfg.channel_delay_profile,
                                                cfg.channel_fading_distribution,
                                                cfg.sinr_dB,
                                                cfg.cfo_Hz,
                                                cfg.doppler_Hz,
                                                cfg.mimo_correlation,
                                                cfg.nof_corrupted_re_per_ofdm_symbol,
                                                cfg.nof_layers,
                                                cfg.nof_rx_ports,
                                                MAX_NOF_SUBCARRIERS,
                                                nof_ofdm_symbols,
                                                cfg.max_nof_threads,
                                                scs,
                                                *executor,
                                                seed);

  configure(cfg.mcs_index);
}

pxsch_bler_test_runner::~pxsch_bler_test_runner()
{
  worker_pool->stop();
  ocudulog::flush();
}

void pxsch_bler_test_runner::set_sinr(float sinr_dB)
{
  emulator->set_sinr(sinr_dB);
}

void pxsch_bler_test_runner::configure(sch_mcs_index mcs)
{
  cfg.mcs_index = mcs;

  // Compute DM-RS symbol mask from higher-layer parameters.
  dmrs_symbol_mask dmrs_symbols = pusch_dmrs_symbol_mask_mapping_type_A_single_get({
      .typeA_pos           = dmrs_typeA_pos,
      .additional_position = cfg.dmrs_additional_pos,
      .last_symbol         = static_cast<uint8_t>(start_symbol_index + nof_ofdm_symbols - 1),
  });

  // Compute modulation and code scheme.
  sch_mcs_description mcs_descr = pdsch_mcs_get_config(cfg.mcs_table, cfg.mcs_index);

  // Frequency allocation equal to bandwidth part.
  prb_interval freq_allocation = {bwp_start_rb, cfg.bwp_size_rb};

  // Calculate transport block size.
  tbs_calculator_configuration tbs_config = {};
  tbs_config.mcs_descr                    = mcs_descr;
  tbs_config.n_prb                        = freq_allocation.length();
  tbs_config.nof_layers                   = cfg.nof_layers;
  tbs_config.nof_symb_sh                  = nof_ofdm_symbols;
  tbs_config.nof_dmrs_prb = get_nof_re_per_prb(dmrs) * dmrs_symbols.count() * nof_cdm_groups_without_data;
  units::bytes tbs        = tbs_calculator_calculate(tbs_config);

  // Select LDPC base graph.
  ldpc_base_graph_type ldpc_base_graph =
      get_ldpc_base_graph(mcs_descr.get_normalised_target_code_rate(), tbs.to_bits());

  // Generate frequency allocation.
  rb_allocation freq_alloc = rb_allocation::make_type1(freq_allocation.start(), freq_allocation.length(), std::nullopt);

  // Calculate number of codeblocks.
  nof_codeblocks = compute_nof_codeblocks(units::bits(tbs), ldpc_base_graph);

  // Grow the receive buffer pool when the codeblocks do not fit.
  if (nof_codeblocks > buffer_pool_nof_codeblocks) {
    rx_buffer_pool_config buffer_pool_config;
    buffer_pool_config.max_codeblock_size   = ldpc::MAX_CODEBLOCK_SIZE;
    buffer_pool_config.nof_buffers          = nof_buffers;
    buffer_pool_config.nof_codeblocks       = nof_buffers * nof_codeblocks;
    buffer_pool_config.expire_timeout_slots = 1;
    buffer_pool_config.external_soft_bits   = false;

    buffer_pool = create_rx_buffer_pool(buffer_pool_config);
    report_error_if_not(buffer_pool, "Failed to create buffer pool.");
    buffer_pool_nof_codeblocks = nof_codeblocks;
  }

  // Each layer is mapped to a DM-RS port, starting at port 1000.
  dmrs_port_mask dmrs_ports(DMRS_MAX_NPORTS);
  dmrs_ports.fill(0, cfg.nof_layers);

  // Keep the slot count across reconfigurations.
  slot_point tx_slot = pdsch_config.empty() ? slot_point(to_numerology_value(scs), 0) : pdsch_config.front().slot;

  pdsch_config.clear();
  pusch_config.clear();
  pusch_grants.clear();
  for (unsigned i_rep = 0, rep_end = cfg.rep_rv_sequence.size(); i_rep != rep_end; ++i_rep) {
    unsigned rep_rv = cfg.rep_rv_sequence[i_rep];

    pdsch_config.push_back(pdsch_processor::pdu_t{
        .context          = std::nullopt,
        .slot             = tx_slot,
        .rnti             = rnti,
        .bwp_size_rb      = cfg.bwp_size_rb,
        .bwp_start_rb     = bwp_start_rb,
        .cp               = cp_prefix,
        .codewords        = {pdsch_processor::codeword_description{mcs_descr.modulation, rep_rv, ldpc_base_graph}},
        .n_id             = n_id,
        .ref_point        = pdsch_processor::pdu_t::PRB0,
        .dmrs_symbol_mask = dmrs_symbols,
        .dmrs             = dmrs,
        .scrambling_id    = scrambling_id,
        .n_scid           = n_scid,
        .nof_cdm_groups_without_data = nof_cdm_groups_without_data,
        .dmrs_ports                  = dmrs_ports,
        .freq_alloc                  = freq_alloc,
        .start_symbol_index          = 0,
        .nof_symbols                 = nof_ofdm_symbols,
        .tbs_lbrm                    = tbs_lbrm_default,
        .reserved                    = {},
        .ratio_pdsch_dmrs_to_sss_dB  = get_sch_to_dmrs_ratio_dB(nof_cdm_groups_without_data),
        .ratio_pdsch_data_to_sss_dB  = 0.0F,
        .precoding_and_beamforming = precoding_beamforming_configuration::make_wideband(make_identity(cfg.nof_layers)),
    });

    static_vector<uint8_t, MAX_PORTS> rx_ports(cfg.nof_rx_ports);
    std::iota(rx_ports.begin(), rx_ports.end(), 0U);

    pusch_processor::dmrs_configuration dmrs_config = {
        .dmrs                        = dmrs,
        .scrambling_id               = scrambling_id,
        .n_scid                      = n_scid,
        .nof_cdm_groups_without_data = nof_cdm_groups_without_data,
    };

    pusch_processor::codeword_description cw_descr = {rep_rv, ldpc_base_graph, i_rep == 0, i_rep == rep_end - 1};

    pusch_config.push_back(pusch_processor::common_parameters{
        .slot               = tx_slot + cfg.ul_slot_offset,
        .slot_offset        = cfg.ul_slot_offset,
        .bwp_size_rb        = cfg.bwp_size_rb,
        .bwp_start_rb       = bwp_start_rb,
        .cp                 = cp_prefix,
        .rx_ports           = rx_ports,
        .dmrs_symbol_mask   = dmrs_symbols,
        .dmrs               = dmrs_config,
        .freq_alloc         = freq_alloc,
        .start_symbol_index = 0,
        .nof_symbols        = nof_ofdm_symbols,
        .dc_position =
            cfg.enable_dc_position ? std::optional(cfg.bwp_size_rb * NOF_SUBCARRIERS_PER_RB / 2) : std::nullopt,
    });
    pusch_grants.push_back(pusch_processor::ue_grant{
        .context    = {.rnti = rnti, .harq_id = INVALID_HARQ_ID, .n_rapid = std::nullopt},
        .mcs_descr  = mcs_descr,
        .codeword   = cw_descr,
        .uci        = {},
        .n_id       = n_id,
        .tbs_lbrm   = tbs_lbrm_default,
        .dmrs_ports = dmrs_ports,
    });
  }

  // Resize data to accommodate the transport block.
  for (unsigned i_batch = 0; i_batch != max_batch_size; ++i_batch) {
    tx_data[i_batch].resize(tbs.value());
    rx_data[i_batch].resize(tbs.value());
  }
}

pxsch_trial_result pxsch_bler_test_runner::run_trial()
{
  pxsch_trial_result result;
  run_batch(span<pxsch_trial_result>(&result, 1));
  return result;
}

void pxsch_bler_test_runner::run_batch(span<pxsch_trial_result> results)
{
  unsigned batch_size = results.size();
  report_fatal_error_if_not((batch_size >= 1) && (batch_size <= max_batch_size), "Invalid batch size {}.", batch_size);
  unsigned rep_end = cfg.rep_rv_sequence.size();
  unsigned nof_tx  = batch_size * rep_end;

  // Generate random data and process PDSCH. Index i = i_batch * rep_end + i_rep.
  std::vector<pdsch_processor_notifier_adaptor> tx_notifiers(nof_tx);
  for (unsigned i_batch = 0; i_batch != batch_size; ++i_batch) {
    std::vector<uint8_t>& data = tx_data[i_batch];
    std::generate(data.begin(), data.end(), [this]() { return static_cast<uint8_t>(rgen() & 0xff); });
    for (unsigned i_rep = 0; i_rep != rep_end; ++i_rep) {
      unsigned i = i_batch * rep_end + i_rep;
      tx_processors[i]->process(
          tx_grids[i]->get_writer(), tx_notifiers[i], {shared_transport_block(data)}, pdsch_config[i_rep]);
    }
  }

  // Wait for PDSCH processing to complete.
  for (pdsch_processor_notifier_adaptor& tx_notifier : tx_notifiers) {
    tx_notifier.wait_for_completion();
  }

  // Run channel emulator for each transmission. Without decorrelation, consecutive transport blocks occupy consecutive
  // HARQ processes. Either way, the retransmissions of a transport block are nof_harq_processes slots apart and every
  // transmission gets a distinct slot.
  for (unsigned i_batch = 0; i_batch != batch_size; ++i_batch) {
    uint64_t n = (trial_count + i_batch) * trial_slot_stride;
    for (unsigned i_rep = 0; i_rep != rep_end; ++i_rep) {
      unsigned i = i_batch * rep_end + i_rep;
      uint64_t i_slot =
          (n / nof_harq_processes) * nof_harq_processes * rep_end + i_rep * nof_harq_processes + n % nof_harq_processes;
      emulator->run(rx_grids[i]->get_writer(), tx_grids[i]->get_reader(), i_slot);
    }
  }

  // Process PUSCH.
  std::vector<pusch_processor_notifier_adaptor> rx_notifiers(nof_tx);
  // The UE parameters must remain valid until the processing completes.
  std::vector<pusch_processor::ue_specific_parameters> rx_ues(nof_tx);
  for (unsigned i_batch = 0; i_batch != batch_size; ++i_batch) {
    harq_id_t harq_id = to_harq_id((trial_count + i_batch) % nof_buffers);
    for (unsigned i_rep = 0; i_rep != rep_end; ++i_rep) {
      unsigned i        = i_batch * rep_end + i_rep;
      bool     new_data = (i_rep == 0);

      // Get a receive buffer.
      unique_rx_buffer buffer = buffer_pool->get_pool().reserve(
          pusch_config[i_rep].slot, trx_buffer_identifier(rnti, harq_id), nof_codeblocks, new_data);
      report_error_if_not(buffer, "Invalid buffer.");

      rx_ues[i] = {.grant = pusch_grants[i_rep], .rm_buffer = std::move(buffer), .data = rx_data[i_batch]};
      receiver->process(rx_notifiers[i],
                        rx_grids[i]->get_reader(),
                        pusch_config[i_rep],
                        span<pusch_processor::ue_specific_parameters>(&rx_ues[i], 1));
    }
  }

  // Wait for all PUSCH processing to complete and collect the results.
  for (unsigned i_batch = 0; i_batch != batch_size; ++i_batch) {
    pxsch_trial_result& result = results[i_batch];
    result.transmissions.clear();
    for (unsigned i_rep = 0; i_rep != rep_end; ++i_rep) {
      result.transmissions.push_back(rx_notifiers[i_batch * rep_end + i_rep].wait_for_completion());
    }

    auto ok_it    = std::find_if(result.transmissions.begin(),
                              result.transmissions.end(),
                              [](const pusch_processor_result_data& data) { return data.data.tb_crc_ok; });
    result.crc_ok = ok_it != result.transmissions.end();
    result.nof_transmissions =
        std::min(static_cast<unsigned>(std::distance(result.transmissions.begin(), ok_it)) + 1U, rep_end);
    result.data_ok = tx_data[i_batch] == rx_data[i_batch];
  }

  trial_count += batch_size;

  // Decoders release their receive buffers after notifying the result, so wait for every worker before the buffers
  // can be reserved again or the pool replaced.
  worker_pool->wait_pending_tasks();

  // Increment slots.
  for (unsigned i_rep = 0; i_rep != rep_end; ++i_rep) {
    ++pdsch_config[i_rep].slot;
    ++pusch_config[i_rep].slot;
  }
}

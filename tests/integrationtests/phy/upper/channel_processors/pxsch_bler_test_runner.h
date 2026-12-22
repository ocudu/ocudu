// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "pxsch_bler_test_parse.h"
#include "ocudu/adt/span.h"
#include "ocudu/phy/upper/channel_processors/pdsch/pdsch_processor.h"
#include "ocudu/phy/upper/channel_processors/pusch/pusch_processor.h"
#include "ocudu/phy/upper/channel_processors/pusch/pusch_processor_result_notifier.h"
#include "ocudu/support/executors/task_worker_pool.h"
#include "ocudu/support/units.h"
#include <memory>
#include <random>
#include <vector>

namespace ocudu {

class channel_emulator;
class resource_grid;
class rx_buffer_pool_controller;

/// Outcome of the transmission of one transport block over all the RVs of the retransmission sequence.
struct pxsch_trial_result {
  /// True if any transmission passes the transport block CRC.
  bool crc_ok = false;
  /// True if the received data matches the transmitted data.
  bool data_ok = false;
  /// Number of transmissions up to the first CRC pass, or all of them if none passes.
  unsigned nof_transmissions = 0;
  /// PUSCH results of each transmission in RV sequence order.
  std::vector<pusch_processor_result_data> transmissions;
};

/// \brief PDSCH-to-PUSCH link level trial runner.
///
/// Each trial encodes a random transport block with the PDSCH processor, passes every transmission of the RV sequence
/// through the channel emulator and decodes it with the PUSCH processor.
class pxsch_bler_test_runner
{
public:
  /// \brief Creates the runner and configures it with the MCS of \c cfg.
  /// \param[in] cfg            Test configuration.
  /// \param[in] max_batch_size Maximum number of transport blocks processed concurrently by run_batch(), up to 16.
  /// \param[in] seed           Seed of the data and channel random generators.
  /// \param[in] decorrelate    Spaces the trials in time so that their fading channels are uncorrelated.
  explicit pxsch_bler_test_runner(const pxsch_bler_test_configuration& cfg,
                                  unsigned                             max_batch_size = 1,
                                  unsigned                             seed           = 0,
                                  bool                                 decorrelate    = false);

  ~pxsch_bler_test_runner();

  /// Configures the transmissions for the given MCS index.
  void configure(sch_mcs_index mcs);

  /// Sets the channel SINR of the subsequent trials.
  void set_sinr(float sinr_dB);

  /// Runs one trial per element of \c results, concurrently.
  void run_batch(span<pxsch_trial_result> results);

  /// Runs a single trial.
  pxsch_trial_result run_trial();

  /// Gets the current transport block size.
  units::bytes get_tbs() const { return units::bytes(tx_data.front().size()); }

  /// Gets the current number of codeblocks per transport block.
  unsigned get_nof_codeblocks() const { return nof_codeblocks; }

private:
  /// Number of HARQ buffers for single-trial batches.
  static constexpr unsigned min_nof_buffers = 4;

  /// Test configuration.
  pxsch_bler_test_configuration cfg;
  /// Maximum number of concurrent trials.
  unsigned max_batch_size;
  /// Number of HARQ buffers.
  unsigned nof_buffers;
  /// Worker pool backing the asynchronous executor.
  std::unique_ptr<task_worker_pool<concurrent_queue_policy::locking_mpmc>> worker_pool;
  /// Asynchronous executor.
  std::unique_ptr<task_worker_pool_executor<concurrent_queue_policy::locking_mpmc>> executor;
  /// PDSCH processors, indexed by batch index and transmission.
  std::vector<std::unique_ptr<pdsch_processor>> tx_processors;
  /// PUSCH processor pool.
  std::unique_ptr<pusch_processor> receiver;
  /// Transmit grids, indexed by batch index and transmission.
  std::vector<std::unique_ptr<resource_grid>> tx_grids;
  /// Receive grids, indexed by batch index and transmission.
  std::vector<std::unique_ptr<resource_grid>> rx_grids;
  /// Receive buffer pool.
  std::unique_ptr<rx_buffer_pool_controller> buffer_pool;
  /// Number of codeblocks the buffer pool accommodates per buffer.
  unsigned buffer_pool_nof_codeblocks = 0;
  /// Number of codeblocks per transport block.
  unsigned nof_codeblocks = 0;
  /// PDSCH configuration of each transmission.
  std::vector<pdsch_processor::pdu_t> pdsch_config;
  /// PUSCH common configuration of each transmission.
  std::vector<pusch_processor::common_parameters> pusch_config;
  /// PUSCH grant of each transmission.
  std::vector<pusch_processor::ue_grant> pusch_grants;
  /// Transmitted data of each batch index.
  std::vector<std::vector<uint8_t>> tx_data;
  /// Received data of each batch index.
  std::vector<std::vector<uint8_t>> rx_data;
  /// Random generator for the transport block data.
  std::mt19937 rgen;
  /// Number of trials started since construction.
  uint64_t trial_count = 0;
  /// Number of slots between the first transmissions of consecutive trials.
  unsigned trial_slot_stride = 1;
  /// Channel emulator.
  std::unique_ptr<channel_emulator> emulator;
};

} // namespace ocudu

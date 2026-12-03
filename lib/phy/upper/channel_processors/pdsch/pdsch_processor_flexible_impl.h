// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "pdsch_processor_helpers.h"
#include "ocudu/ocudulog/ocudulog.h"
#include "ocudu/phy/upper/channel_coding/ldpc/ldpc_segmenter_buffer.h"
#include "ocudu/phy/upper/channel_coding/ldpc/ldpc_segmenter_tx.h"
#include "ocudu/phy/upper/channel_processors/pdsch/pdsch_block_processor.h"
#include "ocudu/phy/upper/channel_processors/pdsch/pdsch_processor.h"
#include "ocudu/phy/upper/signal_processors/pdsch/dmrs_pdsch_processor.h"
#include "ocudu/phy/upper/signal_processors/ptrs/ptrs_pdsch_generator.h"
#include "ocudu/support/executors/task_executor.h"
#include "ocudu/support/memory_pool/bounded_object_pool.h"

namespace ocudu {

/// \brief Implements a flexible PDSCH processor with parameterizable concurrent codeblock processing and memory
/// footprint.
///
/// \remark The number of PDSCH codeblock processor instances contained in \ref block_processor_pool must be equal to or
/// greater than the number of consumers in \ref executor times the maximum number of codewords, since a transmission
/// with codewords on overlapping resource grid ports takes two block processors per task. Otherwise, an error is
/// logged at runtime.
class pdsch_processor_flexible_impl : public pdsch_processor
{
public:
  /// PDSCH block processor pool type.
  using pdsch_block_processor_pool = bounded_unique_object_pool<pdsch_block_processor>;
  /// PDSCH DM-RS generator pool type.
  using pdsch_dmrs_generator_pool = bounded_unique_object_pool<dmrs_pdsch_processor>;
  /// PDSCH PT-RS generator pool type.
  using pdsch_ptrs_generator_pool = bounded_unique_object_pool<ptrs_pdsch_generator>;

  /// \brief Creates a flexible PDSCH processor with all the dependencies.
  /// \param[in] segmenter_                    LDPC segmenter.
  /// \param[in] mapper_                       Grid mapper.
  /// \param[in] block_processor_pool_         Block processor pool.
  /// \param[in] dmrs_generator_pool_          DM-RS for PDSCH generator.
  /// \param[in] ptrs_generator_pool_          PT-RS for PDSCH generator.
  /// \param[in] executor_                     Asynchronous task executor.
  /// \param[in] max_nof_codeblocks_per_batch_ Maximum number of codeblocks per processing batch.
  pdsch_processor_flexible_impl(std::array<std::unique_ptr<ldpc_segmenter_tx>, MAX_NOF_TRANSPORT_BLOCKS> segmenters_,
                                std::unique_ptr<resource_grid_mapper>                                    mapper_,
                                std::shared_ptr<pdsch_block_processor_pool> block_processor_pool_,
                                std::shared_ptr<pdsch_dmrs_generator_pool>  dmrs_generator_pool_,
                                std::shared_ptr<pdsch_ptrs_generator_pool>  ptrs_generator_pool_,
                                task_executor&                              executor_,
                                unsigned                                    max_nof_codeblocks_per_batch_) :
    logger(ocudulog::fetch_basic_logger("PHY")),
    segmenters(std::move(segmenters_)),
    mapper(std::move(mapper_)),
    block_processor_pool(std::move(block_processor_pool_)),
    dmrs_generator_pool(std::move(dmrs_generator_pool_)),
    ptrs_generator_pool(std::move(ptrs_generator_pool_)),
    executor(executor_),
    max_nof_codeblocks_per_batch(max_nof_codeblocks_per_batch_)
  {
    for (unsigned i_segmenter = 0; i_segmenter != MAX_NOF_TRANSPORT_BLOCKS; ++i_segmenter) {
      ocudu_assert(segmenters[i_segmenter], "Invalid LDPC segmenter pointer.");
    }

    // Homogeneous batches of CBs will be processed per thread, unless otherwise specified.
    nof_cb_per_batch = std::max(1U, max_nof_codeblocks_per_batch);

    ocudu_assert(mapper, "Invalid resource grid mapper pointer.");
    ocudu_assert(block_processor_pool, "Invalid CB processor pool pointer.");
    ocudu_assert(dmrs_generator_pool, "Invalid DM-RS pointer.");
    ocudu_assert(ptrs_generator_pool, "Invalid PT-RS pointer.");
  }

  // See interface for documentation.
  void process(resource_grid_writer&                                           grid,
               pdsch_processor_notifier&                                       notifier,
               static_vector<shared_transport_block, MAX_NOF_TRANSPORT_BLOCKS> data,
               const pdu_t&                                                    pdu) override;

private:
  /// PDSCH processor configuration parameters for each codeword.
  struct pdsch_processor_cw_context {
    /// Pointer to an LDPC segmenter output buffer interface.
    const ldpc_segmenter_buffer* segment_buffer = nullptr;
    /// Transport block data.
    shared_transport_block data;
    /// PDSCH block processor configuration.
    pdsch_block_processor::configuration block_config;
    /// Number of codeblocks that this codeword is divided into.
    unsigned nof_cb;
    /// Number of codeblock batches (asynchronous tasks) spawned for this codeword processing. Set to zero if codeword
    /// processing is synchronous.
    unsigned nof_cb_batches;
    /// Scaled precoding and beamforming configuration of the codeword. Unused if the codewords overlap.
    precoding_beamforming_configuration precoding_and_beamforming;
    /// Scaling of the codeword symbols.
    float scaling;
    /// Number of layers the codeword is mapped into.
    unsigned nof_layers;
    /// Map of the codeword codeblocks onto the PDSCH resource elements.
    pdsch_codeblock_re_map cb_map;
  };

  /// Configures a new transmission and saves process() parameters for future uses during an asynchronous execution.
  void initialize_new_transmission(resource_grid_writer&                                           grid,
                                   pdsch_processor_notifier&                                       notifier,
                                   static_vector<shared_transport_block, MAX_NOF_TRANSPORT_BLOCKS> data,
                                   const pdu_t&                                                    pdu);

  /// Configures a new codeword processing context.
  void initialize_codeword(unsigned i_cw, shared_transport_block& data, const pdu_t& pdu);

  /// Synchronous CB processing.
  void sync_pdsch_cb_processing();

  /// Creates code block processing batches and starts the asynchronous processing.
  void fork_codeword_processing(unsigned i_cw);

  /// \brief Creates the processing batches of two codewords mapped onto overlapping resource grid ports.
  ///
  /// The codeblocks of the first codeword set the batch boundaries. Each batch maps the resource elements of its
  /// first codeword codeblocks, together with the second codeword symbols on the same resource elements. The second
  /// codeword codeblocks that cross a batch boundary are processed by both batches.
  void fork_overlapped_processing();

  /// \brief Decrements the codeblock batch counter.
  ///
  /// After the last batch, it releases the transport blocks and, if no other task is pending, notifies the end of the
  /// processing.
  void on_cb_batch_finished();

  /// Gets the parameters of a codeblock batch of a codeword.
  pdsch_block_processor::batch_configuration get_batch_configuration(const pdsch_processor_cw_context& codeword_ctx,
                                                                     unsigned                          i_batch) const;

  /// Configures a block processor with a codeblock batch of a codeword.
  resource_grid_mapper::symbol_buffer&
  configure_block_processor(pdsch_block_processor&                            block_processor,
                            unsigned                                          i_cw,
                            const pdsch_block_processor::batch_configuration& batch_config) const;

  /// Logger instance.
  ocudulog::basic_logger& logger;
  /// List of PDSCH processor context per codeword in the current transmission.
  std::array<pdsch_processor_cw_context, MAX_NOF_TRANSPORT_BLOCKS> processor_context;
  /// List of pointers to LDPC segmenters, one per codeword.
  std::array<std::unique_ptr<ldpc_segmenter_tx>, MAX_NOF_TRANSPORT_BLOCKS> segmenters;
  /// Resource grid mapper.
  std::unique_ptr<resource_grid_mapper> mapper;
  /// Pool of block processors.
  std::shared_ptr<pdsch_block_processor_pool> block_processor_pool;
  /// DM-RS processor.
  std::shared_ptr<pdsch_dmrs_generator_pool> dmrs_generator_pool;
  /// PT-RS processor.
  std::shared_ptr<pdsch_ptrs_generator_pool> ptrs_generator_pool;
  /// Asynchronous task executor.
  task_executor& executor;

  resource_grid_writer*     grid;
  pdsch_processor_notifier* notifier;
  pdsch_processor::pdu_t    config;

  /// Maximum number of codeblocks per batch.
  unsigned max_nof_codeblocks_per_batch;
  /// Actual number of codeblocks per batch.
  unsigned nof_cb_per_batch;
  /// Indicates whether the current transmission is concurrent (true) or not.
  bool async_proc = false;
  /// Indicates the number of codewords of the current transmission - one or two.
  uint8_t nof_codewords;
  /// PDSCH transmission allocation pattern.
  resource_grid_mapper::allocation_configuration allocation;
  /// PDSCH transmission reserved elements pattern.
  re_pattern_list reserved;
  /// Pending code block batch counter.
  std::atomic<unsigned> cb_task_counter = {0};
  /// Pending asynchronous task counter (DM-RS and CB processing).
  std::atomic<unsigned> async_task_counter = {0};
  /// Number of resource elements used to map PDSCH on the resource grid - common for all codewords.
  unsigned nof_re_pdsch;
  /// Indicates whether the codewords of the current transmission share resource grid ports.
  bool overlapped = false;
  /// Transmission precoding with the layers of each codeword scaled, used if the codewords share resource grid ports.
  precoding_beamforming_configuration overlapped_precoding;
};

} // namespace ocudu

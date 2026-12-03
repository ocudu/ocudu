// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "pdsch_processor_flexible_impl.h"
#include "pdsch_codeword_interleaver.h"
#include "pdsch_processor_helpers.h"
#include "pdsch_processor_validator_impl.h"
#include "ocudu/adt/format.h"
#include "ocudu/adt/scope_exit.h"
#include "ocudu/instrumentation/traces/du_traces.h"
#include "ocudu/phy/upper/channel_modulation/modulation_mapper.h"
#include "ocudu/ran/sch/sch_segmentation.h"
#include "ocudu/support/rtsan.h"
#include "ocudu/support/tracing/event_tracing.h"

using namespace ocudu;

/// \brief Looks at the output of the validator and, if unsuccessful, fills \c msg with the error message.
///
/// This is used to call the validator inside the process methods only if asserts are active.
[[maybe_unused]] static bool handle_validation(std::string& msg, const error_type<std::string>& err)
{
  bool is_success = err.has_value();
  if (!is_success) {
    msg = err.error();
  }
  return is_success;
}

void pdsch_processor_flexible_impl::process(resource_grid_writer&                                           grid_,
                                            pdsch_processor_notifier&                                       notifier_,
                                            static_vector<shared_transport_block, MAX_NOF_TRANSPORT_BLOCKS> data_,
                                            const pdsch_processor::pdu_t&                                   pdu_)
{
  // Makes sure the PDU is valid.
  [[maybe_unused]] std::string msg;
  ocudu_assert(handle_validation(msg,
                                 pdsch_processor_validator_impl().is_valid(
                                     pdu_, divide_ceil(grid_.get_nof_subc(), NOF_SUBCARRIERS_PER_RB))),
               "{}",
               msg);

  // Initialize transmission and save inputs.
  initialize_new_transmission(grid_, notifier_, std::move(data_), pdu_);

  if (!async_proc) {
    trace_point process_pdsch_tp = l1_dl_tracer.now();

    // Synchronous CB processing.
    sync_pdsch_cb_processing();

    l1_dl_tracer << trace_event("sync_pdsch_cb_processing", process_pdsch_tp);
  } else {
    // Set the number of asynchronous tasks. It counts as CB processing and DM-RS generation.
    async_task_counter = 2;

    // Add PT-RS to the asynchronous tasks.
    if (config.ptrs) {
      ++async_task_counter;

      // Process PT-RS concurrently.
      auto ptrs_task = [this]() noexcept OCUDU_RTSAN_NONBLOCKING {
        auto execute_on_exit = make_scope_exit([this]() {
          // Decrement asynchronous task counter.
          if (async_task_counter.fetch_sub(1) == 1) {
            // Notify end of the processing.
            notifier->on_finish_processing();
          }
        });

        auto ptrs_generator = ptrs_generator_pool->get();
        if (!ptrs_generator) {
          logger.error("Failed to retrieve PT-RS generator (async).");
          return;
        }

        pdsch_process_ptrs(*grid, *ptrs_generator, config);
      };

      bool success_ptrs = executor.defer(ptrs_task);
      if (!success_ptrs) {
        ptrs_task();
      }
    }

    // Process DM-RS concurrently.
    auto dmrs_task = [this]() noexcept OCUDU_RTSAN_NONBLOCKING {
      auto execute_on_exit = make_scope_exit([this]() {
        // Decrement asynchronous task counter.
        if (async_task_counter.fetch_sub(1) == 1) {
          // Notify end of the processing.
          notifier->on_finish_processing();
        }
      });

      auto dmrs_generator = dmrs_generator_pool->get();
      if (!dmrs_generator) {
        logger.error("Failed to retrieve DM-RS generator (async).");
        return;
      }

      pdsch_process_dmrs(*grid, *dmrs_generator, config);
    };

    bool success_dmrs = executor.defer(dmrs_task);
    if (!success_dmrs) {
      dmrs_task();
    }

    // Fork codeblock processing tasks. Once the last task is forked, the processing can finish and the processor can
    // start a new transmission, so the loop must not read the processor members.
    if (overlapped) {
      fork_overlapped_processing();
    } else {
      for (unsigned i_cw = 0, i_cw_end = nof_codewords; i_cw != i_cw_end; ++i_cw) {
        fork_codeword_processing(i_cw);
      }
    }
  }
}

void pdsch_processor_flexible_impl::initialize_codeword(unsigned i_cw, shared_transport_block& data, const pdu_t& pdu)
{
  // Get the PDSCH processor context for this codeword.
  pdsch_processor_cw_context& codeword_context = processor_context[i_cw];

  // Set the transport block data.
  codeword_context.data = std::move(data);

  // Get the codeword LDPC base graph.
  ldpc_base_graph_type ldpc_base_graph = config.codewords[i_cw].ldpc_base_graph;

  // Calculate transport block size.
  units::bits tbs = units::bytes(codeword_context.data.get_buffer().size()).to_bits();

  // Calculate number of codeblocks.
  codeword_context.nof_cb = compute_nof_codeblocks(tbs, ldpc_base_graph);

  // Number of tasks, or codeblock batches, that the codeword will spawn.
  codeword_context.nof_cb_batches = divide_ceil(codeword_context.nof_cb, nof_cb_per_batch);

  // If the number of codeblocks per batch is very big (e.g., UINT_MAX), the result of the division is zero - ensure
  // at least one codeblock batch is processed.
  if (codeword_context.nof_cb_batches == 0) {
    codeword_context.nof_cb_batches = 1;
  }

  // If only one codeword is transmitted, the processing is asynchronous if the number of codeblocks for the codeword is
  // larger than the maximum number of codeblocks per batch.
  if (!async_proc) {
    async_proc = (codeword_context.nof_cb > max_nof_codeblocks_per_batch);
  }

  // Extract the modulation scheme.
  modulation_scheme modulation = config.codewords[i_cw].modulation;

  // Number of transmission layers from the precoding and beamforming configuration.
  unsigned nof_layers = pdu.precoding_and_beamforming.get_nof_layers();

  // The layer mapping per codeword is defined in TS38.211 Table 7.3.1.3-1.
  unsigned base_layers = nof_layers / nof_codewords;

  // Number of layers that each codeword is mapped into.
  std::array<unsigned, MAX_NOF_TRANSPORT_BLOCKS> nof_layers_per_cw = {base_layers, nof_layers - base_layers};

  // Number of layers that this codeword is mapped into.
  unsigned nof_layers_cw      = nof_layers_per_cw[i_cw];
  codeword_context.nof_layers = nof_layers_cw;

  // Calculate the codeword symbol scaling.
  codeword_context.scaling = convert_dB_to_amplitude(-config.ratio_pdsch_data_to_sss_dB) *
                             modulation_mapper::get_modulation_scaling(modulation);

  // Extract the precoding and beamforming of the codeword. Overlapping codewords use the transmission precoding.
  if (!overlapped) {
    codeword_context.precoding_and_beamforming =
        pdsch_extract_codeword_precoding(config.precoding_and_beamforming, nof_codewords, i_cw);
    codeword_context.precoding_and_beamforming *= codeword_context.scaling;
  }

  // Extract redundancy version.
  unsigned rv = config.codewords[i_cw].rv;

  // Calculate rate match buffer size.
  units::bits Nref = ldpc::compute_N_ref(config.tbs_lbrm, codeword_context.nof_cb);

  // Derive block processor configuration.
  codeword_context.block_config = pdsch_block_processor::configuration{.rnti            = config.rnti,
                                                                       .modulation      = modulation,
                                                                       .rv              = rv,
                                                                       .n_id            = config.n_id,
                                                                       .scrambling_id   = config.scrambling_id,
                                                                       .ldpc_base_graph = ldpc_base_graph,
                                                                       .nof_re_pdsch    = nof_re_pdsch,
                                                                       .Nref            = Nref,
                                                                       .nof_layers      = nof_layers_cw};

  // Initialize the segmenter.
  segmenter_config segmenter_cfg = {.transport_block_size = units::bytes(codeword_context.data.get_buffer().size()),
                                    .base_graph           = ldpc_base_graph,
                                    .rv                   = rv,
                                    .mod                  = modulation,
                                    .Nref                 = Nref.value(),
                                    .nof_layers           = nof_layers_cw,
                                    .nof_ch_symbols       = nof_layers_cw * nof_re_pdsch};

  const ldpc_segmenter_buffer& segment_buffer = segmenters[i_cw]->new_transmission(segmenter_cfg);
  codeword_context.segment_buffer             = &segment_buffer;

  // Map the codeblocks onto the resource elements.
  codeword_context.cb_map = pdsch_codeblock_re_map(nof_re_pdsch, nof_layers_cw, segment_buffer.get_nof_codeblocks());

  // The codeblocks of the map carry the codeword.
  ocudu_assert(units::bits(nof_re_pdsch * nof_layers_cw * get_bits_per_symbol(modulation)) ==
                   segment_buffer.get_cw_length(),
               "The resource elements carry {}, but the codeword length is {}.",
               units::bits(nof_re_pdsch * nof_layers_cw * get_bits_per_symbol(modulation)),
               segment_buffer.get_cw_length());

  // Add the codeword contribution to the total task counter. The batches of overlapping codewords follow the first
  // codeword.
  if (async_proc && (!overlapped || (i_cw == 0))) {
    cb_task_counter += codeword_context.nof_cb_batches;
  }
}

void pdsch_processor_flexible_impl::initialize_new_transmission(
    resource_grid_writer&                                           grid_,
    pdsch_processor_notifier&                                       notifier_,
    static_vector<shared_transport_block, MAX_NOF_TRANSPORT_BLOCKS> data_,
    const pdsch_processor::pdu_t&                                   pdu)
{
  using namespace units::literals;

  // Save process parameter inputs.
  grid          = &grid_;
  notifier      = &notifier_;
  config        = pdu;
  nof_codewords = data_.size();

  // Calculate the number of resource elements used to map PDSCH on the grid. Common for all codewords.
  nof_re_pdsch = pdsch_compute_nof_data_re(config);

  // If two codewords are transmitted, the processing is asynchronous.
  async_proc = (nof_codewords > 1);

  // Determine whether the codewords share resource grid ports.
  overlapped = pdsch_codewords_overlap(config.precoding_and_beamforming, nof_codewords);

  // First symbol used in this transmission.
  unsigned start_symbol_index = config.start_symbol_index;

  // Calculate the end symbol index (excluded) and assert it does not exceed the slot boundary.
  unsigned end_symbol_index = config.start_symbol_index + config.nof_symbols;

  // PDSCH OFDM symbol mask.
  symbol_slot_mask symbols;
  symbols.fill(start_symbol_index, end_symbol_index);

  // Prepare the allocation pattern for the resource grid mapper.
  allocation.bwp        = {pdu.bwp_start_rb, pdu.bwp_start_rb + pdu.bwp_size_rb};
  allocation.freq_alloc = pdu.freq_alloc;
  allocation.time_alloc = {pdu.start_symbol_index, pdu.start_symbol_index + pdu.nof_symbols};

  // Reserved REs, including DM-RS and CSI-RS.
  reserved = re_pattern_list(config.reserved);

  // Get DM-RS RE pattern.
  re_pattern dmrs_pattern = get_dmrs_pattern(config.dmrs,
                                             config.bwp_start_rb,
                                             config.bwp_size_rb,
                                             config.nof_cdm_groups_without_data,
                                             config.dmrs_symbol_mask);

  // Merge DM-RS RE pattern into the reserved RE patterns.
  reserved.merge(dmrs_pattern);

  // Initialize the processor for each codeword.
  for (unsigned i_cw = 0; i_cw != nof_codewords; ++i_cw) {
    initialize_codeword(i_cw, data_[i_cw], pdu);
  }

  // Scale the transmission precoding layers with the scaling of their codeword. The scaling applies to a copy, since
  // DM-RS and PT-RS use the transmission precoding without the codeword scaling.
  if (overlapped) {
    std::array<float, pdsch_constants::MAX_NOF_CODEWORDS> scaling = {processor_context[0].scaling,
                                                                     processor_context[1].scaling};
    overlapped_precoding                                          = config.precoding_and_beamforming;
    pdsch_scale_codeword_layers(overlapped_precoding, scaling);
  }
}

void pdsch_processor_flexible_impl::sync_pdsch_cb_processing()
{
  // Synchronous PDSCH processing is only allowed when only one codeword is transmitted.
  ocudu_assert(nof_codewords == 1, "Synchronous processing is only allowed for one codeword.");

  // Get codeword processing context and description.
  pdsch_processor_cw_context& codeword_context = processor_context.front();

  auto execute_on_exit = make_scope_exit([this]() {
    // The codeblock processing is complete. Release the transport block.
    processor_context.front().data.release();
    // Notify end of the processing.
    notifier->on_finish_processing();
  });

  // Select codeblock processor.
  auto block_processor = block_processor_pool->get();
  if (!block_processor) {
    logger.error("Failed to retrieve PDSCH block processor.");
    return;
  }

  // Configure the new transmission for all the resource elements of the codeword.
  resource_grid_mapper::symbol_buffer& grid_buffer = configure_block_processor(
      *block_processor, 0, codeword_context.cb_map.get_batch_configuration(0, codeword_context.nof_cb));

  // Map PDSCH.
  mapper->map(*grid, grid_buffer, allocation, reserved, codeword_context.precoding_and_beamforming);

  // Prepare PT-RS configuration and generate.
  if (config.ptrs) {
    auto ptrs_generator = ptrs_generator_pool->get();
    if (!ptrs_generator) {
      logger.error("Failed to retrieve PT-RS generator.");
      return;
    }

    pdsch_process_ptrs(*grid, *ptrs_generator, config);
  }

  // Process DM-RS.
  {
    auto dmrs_generator = dmrs_generator_pool->get();
    if (!dmrs_generator) {
      logger.error("Failed to retrieve DM-RS generator.");
      return;
    }

    pdsch_process_dmrs(*grid, *dmrs_generator, config);
  }
}

void pdsch_processor_flexible_impl::fork_codeword_processing(unsigned i_cw)
{
  // Get the codeword processing context.
  pdsch_processor_cw_context& codeword_ctx = processor_context[i_cw];
  // Get the number of codeblock batches that the codeword is divided into.
  unsigned nof_cb_batches_cw = codeword_ctx.nof_cb_batches;

  // Spawn a task for each codeblock batch.
  for (unsigned i_task = 0; i_task != nof_cb_batches_cw; ++i_task) {
    // The last batch is processed first because it takes longer, due to the transport block CRC calculation.
    unsigned i_batch = nof_cb_batches_cw - 1 - i_task;

    // Create asynchronous task for the codeblock batch.
    auto async_task = [this, i_batch, i_cw, &codeword_ctx]() noexcept OCUDU_RTSAN_NONBLOCKING {
      // Start PDSCH codeblock batch tracing.
      trace_point cb_batch_pdsch_tp = l1_dl_tracer.now();

      // Code to execute when returning.
      auto exec_at_exit = make_scope_exit([this]() { on_cb_batch_finished(); });

      // Select codeblock processor.
      auto block_processor = block_processor_pool->get();
      if (!block_processor) {
        logger.error("Failed to retrieve PDSCH codeblock processor.");
        return;
      }

      // Codeblocks of the batch.
      pdsch_block_processor::batch_configuration batch_config = get_batch_configuration(codeword_ctx, i_batch);

      // Configure new transmission.
      resource_grid_mapper::symbol_buffer& grid_buffer =
          configure_block_processor(*block_processor, i_cw, batch_config);

      // Map PDSCH, starting at the first resource element of the batch.
      mapper->map(*grid,
                  grid_buffer,
                  allocation,
                  reserved,
                  codeword_ctx.precoding_and_beamforming,
                  codeword_ctx.cb_map.get_re_range(batch_config).start());

      // Trace PDSCH.
      l1_dl_tracer << trace_event("CB batch", cb_batch_pdsch_tp);
    };

    // Try to execute task asynchronously.
    bool successful = false;
    if (codeword_ctx.nof_cb_batches > 1) {
      successful = executor.defer(async_task);
    }

    // Execute task locally if it was not enqueued.
    if (!successful) {
      async_task();
    }
  }
}

void pdsch_processor_flexible_impl::on_cb_batch_finished()
{
  // Decrement code block batch counter.
  if (cb_task_counter.fetch_sub(1) != 1) {
    return;
  }

  // No codeblock batch is pending. Release the transport blocks.
  for (unsigned i_cw = 0; i_cw != nof_codewords; ++i_cw) {
    processor_context[i_cw].data.release();
  }

  // Decrement asynchronous task counter.
  if (async_task_counter.fetch_sub(1) == 1) {
    // Notify end of the processing.
    notifier->on_finish_processing();
  }
}

void pdsch_processor_flexible_impl::fork_overlapped_processing()
{
  ocudu_assert(nof_codewords == 2, "Overlapped processing requires two codewords.");

  // Number of codeblock batches of the first codeword. Once the last task is forked, the processing can finish and the
  // processor can start a new transmission, so the loop must not read the processor members.
  unsigned nof_cb_batches = processor_context[0].nof_cb_batches;

  // Spawn a task for each codeblock batch of the first codeword.
  for (unsigned i_task = 0; i_task != nof_cb_batches; ++i_task) {
    // The last batch is processed first because it takes longer, due to the transport block CRC calculation.
    unsigned i_batch = nof_cb_batches - 1 - i_task;

    auto async_task = [this, i_batch]() noexcept OCUDU_RTSAN_NONBLOCKING {
      // Start PDSCH codeblock batch tracing.
      trace_point cb_batch_pdsch_tp = l1_dl_tracer.now();

      auto exec_at_exit = make_scope_exit([this]() { on_cb_batch_finished(); });

      pdsch_processor_cw_context& cw0 = processor_context[0];
      pdsch_processor_cw_context& cw1 = processor_context[1];

      // Select one codeblock processor per codeword.
      auto block_processor_cw0 = block_processor_pool->get();
      auto block_processor_cw1 = block_processor_pool->get();
      if (!block_processor_cw0 || !block_processor_cw1) {
        logger.error("Failed to retrieve PDSCH codeblock processors.");
        return;
      }

      // The first codeword codeblocks set the batch and its resource elements. The second codeword follows the same
      // resource elements, and its codeblocks that cross the batch boundaries are also processed by the neighboring
      // batches.
      pdsch_block_processor::batch_configuration batch_config_cw0 = get_batch_configuration(cw0, i_batch);
      interval<unsigned>                         re_range         = cw0.cb_map.get_re_range(batch_config_cw0);
      pdsch_block_processor::batch_configuration batch_config_cw1 = cw1.cb_map.get_batch_configuration(re_range);

      resource_grid_mapper::symbol_buffer& buffer_cw0 =
          configure_block_processor(*block_processor_cw0, 0, batch_config_cw0);
      resource_grid_mapper::symbol_buffer& buffer_cw1 =
          configure_block_processor(*block_processor_cw1, 1, batch_config_cw1);

      // Join the codeword symbols of each resource element.
      pdsch_codeword_interleaver interleaver(buffer_cw0, cw0.nof_layers, buffer_cw1, cw1.nof_layers);

      // Map PDSCH, starting at the first resource element of the batch.
      mapper->map(*grid, interleaver, allocation, reserved, overlapped_precoding, re_range.start());

      // Trace PDSCH.
      l1_dl_tracer << trace_event("CB batch", cb_batch_pdsch_tp);
    };

    // Try to execute task asynchronously.
    bool successful = false;
    if (nof_cb_batches > 1) {
      successful = executor.defer(async_task);
    }

    // Execute task locally if it was not enqueued.
    if (!successful) {
      async_task();
    }
  }
}

pdsch_block_processor::batch_configuration
pdsch_processor_flexible_impl::get_batch_configuration(const pdsch_processor_cw_context& codeword_ctx,
                                                       unsigned                          i_batch) const
{
  unsigned first_cb = i_batch * nof_cb_per_batch;
  unsigned nof_cb   = std::min(nof_cb_per_batch, codeword_ctx.nof_cb - first_cb);
  return codeword_ctx.cb_map.get_batch_configuration(first_cb, nof_cb);
}

resource_grid_mapper::symbol_buffer& pdsch_processor_flexible_impl::configure_block_processor(
    pdsch_block_processor&                            block_processor,
    unsigned                                          i_cw,
    const pdsch_block_processor::batch_configuration& batch_config) const
{
  const pdsch_processor_cw_context& codeword_ctx = processor_context[i_cw];
  return block_processor.configure_new_transmission(
      codeword_ctx.data.get_buffer(), i_cw, codeword_ctx.block_config, *codeword_ctx.segment_buffer, batch_config);
}

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "uplink_processor_impl.h"
#include "ocudu/adt/format.h"
#include "ocudu/instrumentation/traces/du_traces.h"
#include "ocudu/ocudulog/ocudulog.h"
#include "ocudu/phy/support/prach_buffer_context.h"
#include "ocudu/phy/upper/unique_rx_buffer.h"
#include "ocudu/phy/upper/upper_phy_rx_results_notifier.h"
#include "ocudu/ran/sch/sch_segmentation.h"
#include "ocudu/support/rtsan.h"
#include <algorithm>

using namespace ocudu;

/// Returns the expected UCI field sizes of a PUCCH Format 0 or 1 transmission.
static pucch_uci_message::configuration get_discarded_uci_config(unsigned nof_harq_ack)
{
  // The SR of Formats 0 and 1 is not part of the UCI payload, the PUCCH context carries the SR opportunity.
  return {.nof_sr = 0, .nof_harq_ack = nof_harq_ack, .nof_csi_part1 = 0, .nof_csi_part2 = 0};
}

/// Returns the expected UCI field sizes of a PUCCH transmission.
static pucch_uci_message::configuration get_discarded_uci_config(const uplink_pdu_slot_repository::pucch_pdu& pdu)
{
  return std::visit(
      [](const auto& config) -> pucch_uci_message::configuration {
        using config_type = std::decay_t<decltype(config)>;
        if constexpr (std::is_same_v<config_type, pucch_processor::format0_configuration> ||
                      std::is_same_v<config_type, pucch_processor::format1_configuration>) {
          return get_discarded_uci_config(config.nof_harq_ack);
        } else {
          // The CSI Part 2 size depends on the CSI Part 1 payload, which is not decoded.
          return {.nof_sr        = config.nof_sr,
                  .nof_harq_ack  = config.nof_harq_ack,
                  .nof_csi_part1 = config.nof_csi_part1,
                  .nof_csi_part2 = 0};
        }
      },
      pdu.config);
}

/// \brief Returns a PRACH detector slot configuration using the given PRACH buffer context.
static prach_detector::configuration get_prach_dectector_config_from_prach_context(const prach_buffer_context& context)
{
  prach_detector::configuration config;
  config.root_sequence_index   = context.root_sequence_index;
  config.format                = context.format;
  config.restricted_set        = context.restricted_set;
  config.zero_correlation_zone = context.zero_correlation_zone;
  config.start_preamble_index  = context.start_preamble_index;
  config.nof_preamble_indices  = context.nof_preamble_indices;
  config.ra_scs                = to_ra_subcarrier_spacing(context.pusch_scs, context.format);
  config.nof_rx_ports          = context.ports.size();
  config.slot                  = context.slot;
  config.td_occasion           = context.td_occasion;

  return config;
}

uplink_processor_impl::uplink_processor_impl(std::unique_ptr<prach_detector>  prach_,
                                             std::unique_ptr<pusch_processor> pusch_proc_,
                                             std::unique_ptr<pucch_processor> pucch_proc_,
                                             std::unique_ptr<srs_estimator>   srs_,
                                             std::unique_ptr<resource_grid>   grid_,
                                             std::unique_ptr<phy_tap>         ul_tap_,
                                             task_executor_collection&        task_executors_,
                                             rx_buffer_pool&                  rm_buffer_pool_,
                                             upper_phy_rx_results_notifier&   notifier_,
                                             unsigned                         max_nof_prb,
                                             unsigned                         max_nof_layers) :
  pdu_repository(grid_controller, state_machine),
  prach(std::move(prach_)),
  pusch_proc(std::move(pusch_proc_)),
  pucch_proc(std::move(pucch_proc_)),
  srs(std::move(srs_)),
  grid(std::move(grid_)),
  grid_controller(*grid),
  task_executors(task_executors_),
  rm_buffer_pool(rm_buffer_pool_),
  rx_payload_pool(max_nof_prb, max_nof_layers),
  logger(ocudulog::fetch_basic_logger("PHY", true)),
  notifier(notifier_),
  ul_tap(std::move(ul_tap_)),
  alternative_processor(*this, grid->get_reader(), ul_tap.get())
{
  ocudu_assert(prach, "A valid PRACH detector must be provided");
  ocudu_assert(pusch_proc, "A valid PUSCH processor must be provided");
  ocudu_assert(pucch_proc, "A valid PUCCH processor must be provided");
  ocudu_assert(srs, "A valid SRS channel estimator must be provided");
}

uplink_slot_processor& uplink_processor_impl::get_slot_processor(slot_point slot)
{
  // If the slot configured in the state machine does not match the given slot, give the dummy instance.
  if (!state_machine.is_ready_to_receive(slot)) {
    return alternative_processor;
  }

  return *this;
}

void uplink_processor_impl::stop()
{
  // Wait for all asynchronous tasks to complete.
  stop_control.stop();
}

unique_uplink_pdu_slot_repository uplink_processor_impl::get_pdu_slot_repository(slot_point slot)
{
  // It is not possible to configure a new slot if stop was requested.
  auto stop_token = stop_control.get_token();
  if (stop_token.is_stop_requested()) {
    return {};
  }

  // It is not possible to configure a new slot if the resource grid is still present in a scope.
  if (!grid_controller.is_available()) {
    return {};
  }

  // Discard current slot if needed. When the FSM is in `wait_rx_state`, i.e., the first symbol is not received yet, the
  // slot is discarded and the FSM is left back at idle state.
  discard_slot();

  // Try to configure a new slot in the state machine. Return an invalid repository if not possible.
  if (!state_machine.start_new_slot(slot)) {
    return {};
  }

  // Reset processor states.
  current_slot = slot;
  count_pusch_adaptors.store(0, std::memory_order_release);
  nof_processed_symbols = 0;
  rx_payload_pool.reset();
  pdu_repository.clear_queues();

  // Sets the dummy slot processor context.
  alternative_processor.activate_slot(slot);

  // Create a valid unique PDU slot repository. Transfer stop token to the PDU repository.
  return pdu_repository.create_unique_pdu_repository(std::move(stop_token));
}

void uplink_processor_impl::handle_rx_symbol(unsigned end_symbol_index, bool is_valid)
{
  // Notify event of handling the OFDM symbol to the state machine.
  if (!state_machine.on_handle_rx_symbol(is_valid)) {
    return;
  }

  // Verify that the symbol index is in increasing order.
  if (end_symbol_index < nof_processed_symbols) {
    logger.warning(current_slot.sfn(),
                   current_slot.slot_index(),
                   "Unexpected symbol index {} is back in time, expected {}.",
                   end_symbol_index,
                   nof_processed_symbols);
    return;
  }

  // Run rate matching buffer pool only at the first symbol.
  if (nof_processed_symbols == 0) {
    rm_buffer_pool.run_slot(current_slot);
  }

  // If the OFDM symbol is not valid, discard all PDUs for the rest of the slot.
  if (!is_valid) {
    // After discarding all requests, other valid OFDM symbols will be reported as they do not contain any associated
    // requests. Because of this, we deactivate the alternative slot processor.
    alternative_processor.deactivate_slot();

    // Iterate all symbols that have not been processed yet. As the processor might be executing asynchronous all
    // discarded PDUs must call state_machine.on_create_pdu_task and state_machine.on_finish_processing_pdu for managing
    // the state machine correctly.
    for (; nof_processed_symbols != MAX_NSYMB_PER_SLOT; ++nof_processed_symbols) {
      for (const auto& pdu : pdu_repository.get_pucch_pdus(nof_processed_symbols)) {
        notify_discard_pucch(pdu);
      }

      for (const auto& collection : pdu_repository.get_pucch_f1_repository(nof_processed_symbols)) {
        notify_discard_pucch(collection);
      }

      for (const auto& pdu : pdu_repository.get_pusch_pdus(nof_processed_symbols)) {
        notify_discard_pusch(pdu);
      }

      for ([[maybe_unused]] const auto& pdu : pdu_repository.get_srs_pdus(nof_processed_symbols)) {
        state_machine.on_finish_processing_pdu();
      }
    }
    return;
  }

  for (unsigned end_processed_symbol = std::min(end_symbol_index + 1, MAX_NSYMB_PER_SLOT);
       nof_processed_symbols != end_processed_symbol;
       ++nof_processed_symbols) {
    // Process the PDUs belonging to the received symbols.
    process_symbol_pdus(nof_processed_symbols);
  }

  // Notify the last processed symbol to the state machine.
  if (nof_processed_symbols == MAX_NSYMB_PER_SLOT) {
    state_machine.on_processed_last_symbol();
  }
}

void uplink_processor_impl::process_symbol_pdus(unsigned end_symbol_index)
{
  // Obtain all PDUs for the given end symbol index.
  span<const uplink_pdu_slot_repository::pusch_pdu> pusch_pdus = pdu_repository.get_pusch_pdus(end_symbol_index);
  span<const uplink_pdu_slot_repository::pucch_pdu> pucch_pdus = pdu_repository.get_pucch_pdus(end_symbol_index);
  span<const uplink_pdu_slot_repository_impl::pucch_f1_collection> pucch_f1_pdus =
      pdu_repository.get_pucch_f1_repository(end_symbol_index);
  span<const uplink_pdu_slot_repository::srs_pdu> srs_pdus = pdu_repository.get_srs_pdus(end_symbol_index);

  // If the phy tap is configured, send the UL symbols through the tap interface along with their associated PDUs.
  if (ul_tap) {
    // Extract PUCCH Format 1 common PDU parameters.
    static_vector<pucch_processor::format1_common_configuration, MAX_PUCCH_PDUS_PER_SLOT> pucch_f1_common_configs;
    for (const auto& pucch_f1 : pucch_f1_pdus) {
      pucch_f1_common_configs.push_back(pucch_f1.config.common_config);
    }

    // Send the symbols to the tap plugin for external analysis and processing.
    ul_tap->handle_ul_symbol(grid->get_writer(),
                             grid->get_reader(),
                             current_slot,
                             nof_processed_symbols,
                             pusch_pdus,
                             pucch_pdus,
                             pucch_f1_common_configs,
                             srs_pdus);
  }

  // Process each PDU.
  for (const auto& pdu : pucch_pdus) {
    process_pucch(pdu);
  }

  for (const auto& collection : pucch_f1_pdus) {
    process_pucch_f1(collection);
  }

  for (const auto& pdu : pusch_pdus) {
    process_pusch(pdu);
  }

  for (const auto& pdu : srs_pdus) {
    process_srs(pdu);
  }
}

void uplink_processor_impl::process_prach(shared_prach_buffer buffer, const prach_buffer_context& context_)
{
  // The FAPI adaptor drops PRACH PDUs without occasions, and the buffer holds every configured occasion.
  ocudu_assert(context_.nof_td_occasions != 0, "The PRACH context must have at least one time-domain occasion.");
  ocudu_assert(context_.nof_td_occasions <= buffer->get_max_nof_td_occasions(),
               "The PRACH context time-domain occasions (i.e., {}) exceed the buffer capacity (i.e., {}).",
               context_.nof_td_occasions,
               buffer->get_max_nof_td_occasions());

  // Skip any processing if stop was requested.
  auto stop_token = stop_control.get_token();
  if (stop_token.is_stop_requested()) {
    return;
  }

  // If the phy tap is configured, send the PRACH symbols through the tap interface.
  if (ul_tap) {
    ul_tap->handle_prach_window(*buffer, context_);
  }

  // The time-domain occasions are independent, so each one is detected in its own task.
  for (unsigned td_occasion = 0; td_occasion != context_.nof_td_occasions; ++td_occasion) {
    prach_buffer_context occasion_context = context_;
    occasion_context.td_occasion          = td_occasion;

    bool success = task_executors.prach_executor.execute(
        [this,
         buffer_ = buffer.clone(),
         occasion_context,
         stop_token_ = stop_control.get_token()]() noexcept OCUDU_RTSAN_NONBLOCKING {
          trace_point tp = l1_ul_tracer.now();

          ul_prach_results ul_results;
          ul_results.context = occasion_context;
          ul_results.result  = prach->detect(*buffer_, get_prach_dectector_config_from_prach_context(occasion_context));

          // Notify the PRACH results.
          notifier.on_new_prach_results(ul_results);

          l1_ul_tracer << trace_event("process_prach", tp);
        });

    if (!success) {
      logger.warning(current_slot.sfn(),
                     current_slot.slot_index(),
                     "Failed to execute PRACH of time-domain occasion {}. Ignoring detection.",
                     td_occasion);
    }
  }
}

void uplink_processor_impl::process_pusch(const uplink_pdu_slot_repository::pusch_pdu& pdu)
{
  auto stop_token = stop_control.get_token();
  if (stop_token.is_stop_requested()) {
    notify_discard_pusch(pdu);
    return;
  }

  // Select the PUSCH adaptor and the UE buffers storage for this transmission.
  // Assume that count_pusch_adaptors will not exceed MAX_PUSCH_PDUS_PER_SLOT.
  unsigned notifier_adaptor_id = count_pusch_adaptors.fetch_add(1, std::memory_order_acq_rel);
  static_vector<pusch_processor::ue_specific_parameters, pusch_constants::MAX_NOF_MU_MIMO_UES>& ues =
      pusch_ues[notifier_adaptor_id];
  ues.clear();

  // Reserve the buffers of each UE.
  for (const uplink_pdu_slot_repository::pusch_ue_pdu& ue_pdu : pdu.ues) {
    const pusch_processor::ue_grant& ue = ue_pdu.grant;

    // Temporal sanity check as PUSCH is only supported for data. Remove the check when the UCI is supported for PUSCH.
    ocudu_assert(ue.codeword.has_value(), "PUSCH PDU doesn't contain data. Currently, that mode is not supported.");

    // Create buffer identifier.
    trx_buffer_identifier id(ue.context.rnti, ue.context.harq_id);

    // Determine the number of codeblocks from the TBS and base graph.
    unsigned nof_codeblocks = compute_nof_codeblocks(ue_pdu.tb_size.to_bits(), ue.codeword->ldpc_base_graph);

    // Extract new data flag.
    bool new_data = ue.codeword->new_data;

    // Reserve receive buffer.
    unique_rx_buffer rm_buffer = rm_buffer_pool.reserve(current_slot, id, nof_codeblocks, new_data);

    // Skip processing if the buffer is not valid. The pool shall log the context and the reason of the failure.
    if (!rm_buffer) {
      ues.clear();
      notify_discard_pusch(pdu);
      return;
    }

    // Retrieves transport block data.
    span<uint8_t> data = rx_payload_pool.acquire_payload_buffer(ue_pdu.tb_size);
    if (data.empty()) {
      logger.warning(pdu.common.slot.sfn(),
                     pdu.common.slot.slot_index(),
                     "UL rnti={} h_id={}: insufficient available payload data in the buffer pool for TB of size {}",
                     ue.context.rnti,
                     ue.context.harq_id,
                     ue_pdu.tb_size);
      ues.clear();
      notify_discard_pusch(pdu);
      return;
    }

    ues.push_back({.grant = ue, .rm_buffer = std::move(rm_buffer), .data = data});
  }

  // Configure the notifier adaptor.
  pusch_processor_result_notifier& processor_notifier = pusch_adaptors[notifier_adaptor_id].configure(
      notifier, pdu.common.slot, ues, [this]() { state_machine.on_finish_processing_pdu(); });

  // Try to enqueue asynchronous processing.
  bool success = task_executors.pusch_executor.defer([this, &processor_notifier, &ues, &pdu, stop_token]() {
    trace_point tp = l1_ul_tracer.now();

    pusch_proc->process(processor_notifier, grid->get_reader(), pdu.common, ues);

    l1_ul_tracer << trace_event("process_pusch", tp);
  });

  // Report the execution failure.
  if (!success) {
    logger.warning(
        pdu.common.slot.sfn(), pdu.common.slot.slot_index(), "Failed to execute PUSCH. Ignoring processing.");
    ues.clear();
    notify_discard_pusch(pdu);
  }
}

void uplink_processor_impl::process_pucch(const uplink_pdu_slot_repository::pucch_pdu& pdu)
{
  auto stop_token = stop_control.get_token();
  if (stop_token.is_stop_requested()) {
    notify_discard_pucch(pdu);
    return;
  }

  bool success = task_executors.pucch_executor.defer([this, &pdu, stop_token]() {
    trace_point tp = l1_ul_tracer.now();

    pucch_processor_result proc_result;
    // Process the PUCCH.
    switch (pdu.context.format) {
      case pucch_format::FORMAT_0: {
        const auto& format0 = std::get<pucch_processor::format0_configuration>(pdu.config);
        proc_result         = pucch_proc->process(grid->get_reader(), format0);
        l1_ul_tracer << trace_event("pucch0", tp);
      } break;
      case pucch_format::FORMAT_1:
        // Do nothing.
        break;
      case pucch_format::FORMAT_2: {
        const auto& format2 = std::get<pucch_processor::format2_configuration>(pdu.config);
        proc_result         = pucch_proc->process(grid->get_reader(), format2);
        l1_ul_tracer << trace_event("pucch2", tp);
      } break;
      case pucch_format::FORMAT_3: {
        const auto& format3 = std::get<pucch_processor::format3_configuration>(pdu.config);
        proc_result         = pucch_proc->process(grid->get_reader(), format3);
        l1_ul_tracer << trace_event("pucch3", tp);
      } break;
      case pucch_format::FORMAT_4: {
        const auto& format4 = std::get<pucch_processor::format4_configuration>(pdu.config);
        proc_result         = pucch_proc->process(grid->get_reader(), format4);
        l1_ul_tracer << trace_event("pucch4", tp);
      } break;
      default:
        ocudu_assert(0, "Invalid PUCCH format={}", fmt::underlying(pdu.context.format));
    }

    // Write the results.
    ul_pucch_results result;
    result.context          = pdu.context;
    result.processor_result = proc_result;

    // Notify the PUCCH results.
    notifier.on_new_pucch_results(result);
    state_machine.on_finish_processing_pdu();
  });

  // Report failed execution.
  if (!success) {
    logger.warning(
        pdu.context.slot.sfn(), pdu.context.slot.slot_index(), "Failed to execute PUCCH. Ignoring processing.");
    notify_discard_pucch(pdu);
  }
}

void uplink_processor_impl::process_pucch_f1(const uplink_pdu_slot_repository_impl::pucch_f1_collection& collection)
{
  auto stop_token = stop_control.get_token();
  if (stop_token.is_stop_requested()) {
    notify_discard_pucch(collection);
    return;
  }

  bool success = task_executors.pucch_executor.defer([this, &collection, stop_token]() {
    trace_point tp = l1_ul_tracer.now();

    // Process all PUCCH Format 1 in one go.
    const pucch_format1_map<pucch_processor_result>& results =
        pucch_proc->process(grid->get_reader(), collection.config);

    // Iterate each UE context.
    for (const auto& entry : collection.ue_contexts) {
      // Result for the given initial cyclic shift is not available.
      if (!results.contains(entry.initial_cyclic_shift, entry.time_domain_occ)) {
        logger.warning(collection.config.common_config.slot.sfn(),
                       collection.config.common_config.slot.slot_index(),
                       "Missing PUCCH F1 result for rnti={}, cs={} and occ={}.",
                       entry.context.rnti,
                       entry.initial_cyclic_shift,
                       entry.time_domain_occ);

        // Obtain number of HARQ-ACK.
        unsigned nof_harq_ack =
            collection.config.entries.get(entry.initial_cyclic_shift, entry.time_domain_occ).nof_harq_ack;

        // Report control-related discarded result if HARQ-ACK feedback is present.
        if (nof_harq_ack > 0) {
          ul_pucch_results discarded_results =
              ul_pucch_results::create_discarded(entry.context, get_discarded_uci_config(nof_harq_ack));
          notifier.on_new_pucch_results(discarded_results);
        }
        continue;
      }

      // Write the results.
      ul_pucch_results notifier_result;
      notifier_result.context          = entry.context;
      notifier_result.processor_result = results.get(entry.initial_cyclic_shift, entry.time_domain_occ);

      // Notify the PUCCH results.
      notifier.on_new_pucch_results(notifier_result);
    }
    l1_ul_tracer << trace_event("pucch1", tp);
    state_machine.on_finish_processing_pdu();
  });

  // Notify the discarded transmissions if the executor failed.
  if (!success) {
    logger.warning(collection.config.common_config.slot.sfn(),
                   collection.config.common_config.slot.slot_index(),
                   "Failed to execute PUCCH. Ignoring processing.");
    notify_discard_pucch(collection);
  }
}

void uplink_processor_impl::process_srs(const uplink_pdu_slot_repository::srs_pdu& pdu)
{
  auto stop_token = stop_control.get_token();
  if (stop_token.is_stop_requested()) {
    state_machine.on_finish_processing_pdu();
    return;
  }

  bool success = task_executors.srs_executor.defer([this, &pdu, stop_token]() {
    trace_point tp = l1_ul_tracer.now();

    ul_srs_results result;
    result.context          = pdu.context;
    result.processor_result = srs->estimate(grid->get_reader(), pdu.config);

    l1_ul_tracer << trace_event("process_srs", tp);

    notifier.on_new_srs_results(result);
    state_machine.on_finish_processing_pdu();
  });

  if (!success) {
    logger.warning(
        pdu.context.slot.sfn(), pdu.context.slot.slot_index(), "Failed to execute SRS. Ignoring processing.");
    state_machine.on_finish_processing_pdu();
  }
}

void uplink_processor_impl::notify_discard_pusch(const uplink_pdu_slot_repository::pusch_pdu& pdu)
{
  for (const uplink_pdu_slot_repository::pusch_ue_pdu& ue_pdu : pdu.ues) {
    const pusch_processor::ue_grant& ue = ue_pdu.grant;
    // Report data-related discarded result if shared channel data is present.
    if (ue.codeword.has_value()) {
      ul_pusch_results_data discarded_results =
          ul_pusch_results_data::create_discarded(ue.context.rnti, pdu.common.slot, ue.context.harq_id);
      notifier.on_new_pusch_results_data(discarded_results);
    }

    // Report control-related discarded result if HARQ-ACK feedback is present.
    if (ue.uci.nof_harq_ack > 0) {
      ul_pusch_results_control discarded_results =
          ul_pusch_results_control::create_discarded(ue.context.rnti, pdu.common.slot, ue.uci.nof_harq_ack);
      notifier.on_new_pusch_results_control(discarded_results);
    }
  }

  state_machine.on_finish_processing_pdu();
}

void uplink_processor_impl::notify_discard_pucch(const uplink_pdu_slot_repository::pucch_pdu& pdu)
{
  // Select the expected UCI field sizes.
  const pucch_uci_message::configuration uci_cfg = get_discarded_uci_config(pdu);

  // Report control-related discarded result if HARQ-ACK, SR or CSI feedback is present.
  if ((uci_cfg.nof_harq_ack > 0) || (uci_cfg.nof_sr > 0) || (uci_cfg.nof_csi_part1 > 0)) {
    ul_pucch_results discarded_results = ul_pucch_results::create_discarded(pdu.context, uci_cfg);
    notifier.on_new_pucch_results(discarded_results);
  }
  state_machine.on_finish_processing_pdu();
}

void uplink_processor_impl::notify_discard_pucch(const uplink_pdu_slot_repository_impl::pucch_f1_collection& collection)
{
  // Iterate all PUCCH Format 1 entries in the collection.
  for (const auto& entry : collection.ue_contexts) {
    // Obtain number of HARQ-ACK.
    unsigned nof_harq_ack =
        collection.config.entries.get(entry.initial_cyclic_shift, entry.time_domain_occ).nof_harq_ack;

    // Report control-related discarded result if HARQ-ACK feedback is present.
    if (nof_harq_ack > 0) {
      ul_pucch_results discarded_results =
          ul_pucch_results::create_discarded(entry.context, get_discarded_uci_config(nof_harq_ack));
      notifier.on_new_pucch_results(discarded_results);
    }
  }
  state_machine.on_finish_processing_pdu();
}

void uplink_processor_impl::discard_slot()
{
  // Skip any processing if stop was requested.
  auto stop_token = stop_control.get_token();
  if (stop_token.is_stop_requested()) {
    return;
  }

  // Notify to the repository the discard of the slot. It skips the discard if the current state does not require it.
  if (!state_machine.on_discard_slot()) {
    return;
  }

  logger.warning(current_slot.sfn(), current_slot.slot_index(), "Discarded uplink slot. Ignoring processing.");

  // After discarding all requests, other valid OFDM symbols will be reported as they do not contain any associated
  // requests. Because of this, we deactivate the alternative slot processor.
  alternative_processor.deactivate_slot();

  // Iterate all symbols that have not been processed yet.
  for (; nof_processed_symbols != MAX_NSYMB_PER_SLOT; ++nof_processed_symbols) {
    for (const auto& pdu : pdu_repository.get_pucch_pdus(nof_processed_symbols)) {
      notify_discard_pucch(pdu);
    }

    for (const auto& collection : pdu_repository.get_pucch_f1_repository(nof_processed_symbols)) {
      notify_discard_pucch(collection);
    }

    for (const auto& pdu : pdu_repository.get_pusch_pdus(nof_processed_symbols)) {
      notify_discard_pusch(pdu);
    }

    for ([[maybe_unused]] const auto& pdu : pdu_repository.get_srs_pdus(nof_processed_symbols)) {
      state_machine.on_finish_processing_pdu();
    }
  }
}

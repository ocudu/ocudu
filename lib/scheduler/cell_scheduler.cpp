// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "cell_scheduler.h"

using namespace ocudu;

cell_scheduler::cell_scheduler(const scheduler_expert_config&                  sched_cfg,
                               const sched_cell_configuration_request_message& msg,
                               const cell_configuration&                       cell_cfg_,
                               ue_scheduler&                                   ue_sched_) :
  cell_cfg(cell_cfg_),
  res_grid(cell_cfg),
  event_logger(cell_cfg.cell_index, cell_cfg.params.pci),
  metrics(cell_cfg, msg.metrics),
  result_logger(sched_cfg.log_broadcast_messages, cell_cfg.params.pci),
  cell_tracer(schedtrace::create_cell_tracer(cell_cfg)),
  logger(ocudulog::fetch_basic_logger("SCHED")),
  ssb_sch(cell_cfg),
  pdcch_sch(cell_cfg),
  si_sch(cell_cfg, pdcch_sch, msg),
  csi_sch(cell_cfg),
  prs_sch(cell_cfg),
  pucch_alloc(cell_cfg, sched_cfg.ue.max_pucchs_per_slot, sched_cfg.ue.max_ul_grants_per_slot),
  uci_alloc(cell_cfg, pucch_alloc),
  ra_ue_repo(cell_cfg, logger),
  ue_cell_db(cell_cfg, &metrics),
  ra_sch(cell_cfg, pdcch_sch, pucch_alloc, uci_alloc, ra_ue_repo, ue_cell_db, event_logger, metrics),
  prach_sch(cell_cfg),
  // The SRS allocator is only used if the cell uses aperiodic SRS.
  srs_alloc(cell_cfg),
  srs_sch(cell_cfg, ue_cell_db),
  uci_sch(cell_cfg, uci_alloc, ue_cell_db),
  uci_sel(uci_timeout_fwd,
          uci_indication_selector::DEFAULT_ACK_TIMEOUT_SLOTS,
          MAX_PUCCH_PDUS_PER_SLOT,
          cell_cfg.max_nof_ue_contexts,
          sched_cfg.ue.pucch_sinr_threshold_dB),
  pg_sch(cell_cfg, pdcch_sch),
  // Note: Created before the event manager, which dispatches to the handler that it owns.
  ue_sched(ue_sched_.add_cell(ue_cell_scheduler_creation_request{msg.cell_index,
                                                                 &pdcch_sch,
                                                                 &pucch_alloc,
                                                                 &uci_alloc,
                                                                 &srs_alloc,
                                                                 &srs_sch,
                                                                 &uci_sch,
                                                                 &res_grid,
                                                                 &metrics,
                                                                 &event_logger,
                                                                 &ra_ue_repo,
                                                                 &ue_cell_db})),
  ev_mng(cell_cfg,
         res_grid,
         ue_cell_db,
         si_sch,
         pg_sch,
         ra_sch,
         srs_sch,
         ue_sched->get_event_handler(),
         ra_ue_repo,
         uci_sel,
         metrics,
         event_logger,
         *cell_tracer,
         logger)
{
  // The event manager consumes the UCI timeouts detected by the UCI indication handler.
  uci_timeout_fwd.connect(ev_mng);
}

void cell_scheduler::handle_pws_si_update_request(const pws_si_scheduling_update_request& msg)
{
  ev_mng.handle_pws_si_update_request(msg);
}

void cell_scheduler::handle_si_update_request(const si_scheduling_update_request& msg)
{
  ev_mng.handle_si_update_request(msg);
}

void cell_scheduler::handle_slice_reconfiguration_request(const du_cell_slice_reconfig_request& slice_reconf_req)
{
  ev_mng.handle_slice_reconfiguration_request(slice_reconf_req);
}

void cell_scheduler::handle_crc_indication(const ul_crc_indication& crc_ind)
{
  // The cell event manager selects the CRCs of the RA procedure and those of the UEs of this cell.
  ev_mng.handle_crc_indication(crc_ind);
}

sched_slot_result_reader cell_scheduler::run_slot(slot_point_extended sl_tx_ext)
{
  // Mark the start of the slot.
  slot_point sl_tx         = sl_tx_ext.without_hyper_sfn();
  auto       slot_start_tp = std::chrono::steady_clock::now();

  // If there are skipped slots, handle them. Otherwise, the cell grid and cached results are not correctly cleared.
  if (OCUDU_LIKELY(res_grid.slot_tx().valid())) {
    while (OCUDU_UNLIKELY(res_grid.slot_tx() + 1 != sl_tx)) {
      const slot_point skipped_slot = res_grid.slot_tx() + 1;
      logger.info("cell={}: Detected skipped slot={}.", cell_cfg.cell_index, skipped_slot);

      // Account for the skipped slot in the metrics.
      metrics.handle_skipped_slot(sl_tx_ext - static_cast<uint32_t>(sl_tx - skipped_slot));

      reset_resource_grid(skipped_slot);
    }
  } else {
    if (OCUDU_UNLIKELY(not active)) {
      // Implicitly activate cell on slot_indication.
      start();
    }
  }

  // > Start with clearing old allocations from the grid.
  reset_resource_grid(sl_tx);

  // > Process the events pending for this cell.
  ev_mng.run_slot(sl_tx);

  // > SSB scheduling.
  ssb_sch.run_slot(res_grid, sl_tx);

  // > Schedule CSI-RS.
  csi_sch.run_slot(res_grid[0]);

  // > Schedule DL-PRS.
  prs_sch.run_slot(res_grid);

  // > Schedule SIB1 and SI-message signalling.
  si_sch.run_slot(res_grid, sl_tx_ext.hyper_sfn());

  // > Schedule PRACH PDUs.
  prach_sch.run_slot(res_grid);

  // > Schedule RARs and Msg3.
  ra_sch.run_slot(res_grid);

  // > Schedule Paging.
  pg_sch.run_slot(res_grid, sl_tx_ext.hyper_sfn());

  // > Schedule the periodic UCI (SR and CSI) before any UL grant.
  uci_sch.run_slot(res_grid);

  // > Schedule the periodic SRS before any UE grant.
  srs_sch.run_slot(res_grid);

  // > Schedule UE DL and UL data.
  ue_sched->run_slot(sl_tx);

  // > Update the UCI indication handler with the UCI grants of the finished slot.
  const auto slot_result = res_grid[0].result_reader();
  uci_sel.handle_result(sl_tx, slot_result);

  // > Mark stop of the slot processing
  auto slot_stop_tp = std::chrono::steady_clock::now();
  auto slot_dur     = std::chrono::duration_cast<std::chrono::microseconds>(slot_stop_tp - slot_start_tp);

  // > Log processed events.
  event_logger.log();

  // > Log the scheduler results.
  result_logger.on_scheduler_result(slot_result, slot_dur);
  cell_tracer->on_scheduler_result(sl_tx, slot_result, slot_dur);

  // > Push the scheduler results to the metrics handler.
  metrics.push_result(sl_tx_ext, slot_result, slot_dur);

  return slot_result;
}

void cell_scheduler::handle_error_indication(slot_point sl_tx, scheduler_slot_handler::error_outcome event)
{
  ev_mng.handle_error_indication(sl_tx, event);
}

void cell_scheduler::reset_resource_grid(slot_point sl_tx)
{
  // Reset cell resource grid.
  res_grid.slot_indication(sl_tx);

  // Reset PDCCH slot context.
  pdcch_sch.slot_indication(sl_tx);

  // Reset PUCCH slot context.
  pucch_alloc.slot_indication(sl_tx);

  // Reset UCI slot context.
  uci_alloc.slot_indication(sl_tx);

  // Reset SRS slot context.
  srs_alloc.slot_indication(sl_tx);
}

void cell_scheduler::start()
{
  if (active) {
    return;
  }
  active = true;
  logger.info("cell={}: Cell scheduling was activated.", cell_cfg.cell_index);

  ev_mng.start();
  ue_sched->start();
}

void cell_scheduler::stop()
{
  // From this point onwards, no slot indications are expected until the cell is reenabled.

  if (not active) {
    // Do nothing.
    return;
  }
  active = false;
  logger.info("cell={}: Cell scheduling was deactivated.", cell_cfg.cell_index);

  // Halt any pending events associated with this cell.
  ev_mng.stop();

  // Stop sub-schedulers.
  ssb_sch.stop();
  prs_sch.stop();
  si_sch.stop();
  prach_sch.stop();
  ra_sch.stop();
  pg_sch.stop();
  ue_sched->stop();
  srs_sch.stop();
  uci_sch.stop();

  // Reset resource grid and sub-allocators.
  res_grid.stop();
  pdcch_sch.stop();
  pucch_alloc.stop();
  uci_alloc.stop();

  // Report last metrics.
  metrics.handle_cell_deactivation();
}

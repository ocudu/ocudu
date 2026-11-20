// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "rx_resource_grid_printer_backend.h"
#include "ocudu/phy/upper/rx_symbol_printer_configuration.h"
#include "ocudu/phy/upper/upper_phy_rx_results_notifier.h"

namespace ocudu {

class upper_phy_rx_results_notifier_printer_decorator : public upper_phy_rx_results_notifier
{
public:
  explicit upper_phy_rx_results_notifier_printer_decorator(upper_phy_rx_results_notifier&         base_notifier_,
                                                           rx_resource_grid_printer_backend&      backend_,
                                                           unsigned                               sector_,
                                                           const rx_symbol_trigger_configuration& triggers_) :
    base_notifier(base_notifier_), backend(backend_), sector(sector_), triggers(triggers_)
  {
  }

  // See the upper_phy_rx_results_notifier interface for documentation.
  void on_new_prach_results(const ul_prach_results& result) override
  {
    bool trigger =
        (!std::isnan(triggers.prach_threshold_rssi_dB) && (result.result.rssi_dB > triggers.prach_threshold_rssi_dB));

    if (trigger) {
      backend.on_prach_trigger(sector, result.context);
    }

    base_notifier.on_new_prach_results(result);
  }

  // See the upper_phy_rx_results_notifier interface for documentation.
  void on_new_pusch_results_control(const ul_pusch_results_control& result) override
  {
    base_notifier.on_new_pusch_results_control(result);
  }

  // See the upper_phy_rx_results_notifier interface for documentation.
  void on_new_pusch_results_data(const ul_pusch_results_data& result) override
  {
    bool                 trigger = triggers.pusch_on_ko && !result.decoder_result.tb_crc_ok;
    std::optional<float> sinr    = result.csi.get_sinr_dB();
    trigger                      = trigger || (!std::isnan(triggers.pusch_threshold_sinr_dB) && sinr.has_value() &&
                          (sinr.value() < triggers.pusch_threshold_sinr_dB));
    float iter_avg               = result.decoder_result.ldpc_decoder_stats.get_mean();
    trigger = trigger || (!std::isnan(triggers.pusch_threshold_iter) && (iter_avg > triggers.pusch_threshold_iter));

    if (trigger) {
      backend.on_grid_trigger(sector, result.slot);
    }

    base_notifier.on_new_pusch_results_data(result);
  }

  // See the upper_phy_rx_results_notifier interface for documentation.
  void on_new_pucch_results(const ul_pucch_results& result) override
  {
    const pucch_uci_message& message = result.processor_result.message;
    uci_status               status  = message.get_status();
    std::optional<float>     sinr    = result.processor_result.csi.get_sinr_dB();

    // Discarded transmissions carry no measurements - the grid content is not meaningful.
    bool is_processed = sinr.has_value();
    // SR-only occasions are DTX when there is no pending SR.
    bool is_sr_only =
        (message.get_expected_nof_harq_ack_bits() == 0) && (message.get_expected_nof_csi_part1_bits() == 0);

    bool trigger = triggers.pucch_on_ko && is_processed && !is_sr_only && (status == uci_status::invalid);
    trigger      = trigger || (!std::isnan(triggers.pucch_threshold_sinr_dB) && is_processed &&
                          (status == uci_status::valid) && (sinr.value() < triggers.pucch_threshold_sinr_dB));

    if (trigger) {
      backend.on_grid_trigger(sector, result.context.slot);
    }

    base_notifier.on_new_pucch_results(result);
  }

  // See the upper_phy_rx_results_notifier interface for documentation.
  void on_new_srs_results(const ul_srs_results& result) override
  {
    bool trigger = (!std::isnan(triggers.srs_threshold_rsrp_dB) &&
                    (result.processor_result.rsrp_dB > triggers.srs_threshold_rsrp_dB));

    if (trigger) {
      backend.on_grid_trigger(sector, result.context.slot);
    }

    base_notifier.on_new_srs_results(result);
  }

private:
  upper_phy_rx_results_notifier&    base_notifier;
  rx_resource_grid_printer_backend& backend;
  unsigned                          sector;
  rx_symbol_trigger_configuration   triggers;
};
} // namespace ocudu

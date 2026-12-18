// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "sdap_entity_rx_impl.h"
#include "sdap_entity_tx_impl.h"
#include "sdap_session_logger.h"
#include "ocudu/sdap/sdap.h"
#include "ocudu/support/timers.h"
#include <unordered_map>

namespace ocudu {

namespace ocuup {

class sdap_entity_impl : public sdap_entity, public sdap_tx_sdu_handler
{
public:
  sdap_entity_impl(uint32_t ue_index_, pdu_session_id_t psi_, sdap_rx_sdu_notifier& rx_sdu_notifier_) :
    logger("SDAP", {ue_index_, psi_}), ue_index(ue_index_), psi(psi_), rx_sdu_notifier(rx_sdu_notifier_)
  {
  }
  ~sdap_entity_impl() override = default;

  sdap_rx_pdu_handler& get_sdap_rx_pdu_handler(drb_id_t drb_id) final
  {
    auto rx_it = rx_map.find(drb_id);
    ocudu_assert(rx_it != rx_map.end(), "Cannot find QFI mapping for {}", drb_id);
    return *rx_it->second;
  }
  sdap_tx_sdu_handler& get_sdap_tx_sdu_handler() final { return *this; }

  /// Handle the incoming SDU and redirect to mapped DRB.
  void handle_sdu(byte_buffer sdu, qos_flow_id_t qos_flow_id) final
  {
    auto tx_it = tx_map.find(qos_flow_id);
    if (tx_it == tx_map.end()) {
      logger.log_warning("No mapping for SDU with {}", qos_flow_id);
      return;
    }
    tx_it->second->handle_sdu(std::move(sdu));
  }

  void handle_end_marker_received(std::optional<qos_flow_id_t> qfi) override
  {
    if (!qfi.has_value()) {
      for (const auto& mapping : tx_map) {
        mapping.second->handle_end_marker_received();
      }
      return;
    }

    auto tx_it = tx_map.find(*qfi);
    if (tx_it == tx_map.end()) {
      logger.log_warning("No mapping for end-marker with {}", *qfi);
      return;
    }
    tx_it->second->handle_end_marker_received();
  }

  bool is_mapped(qos_flow_id_t qfi) final { return tx_map.find(qfi) != tx_map.end(); }

  bool
  add_mapping(qos_flow_id_t qfi, drb_id_t drb_id, sdap_config sdap_cfg, sdap_tx_pdu_notifier& tx_pdu_notifier) final
  {
    logger.log_info("Mapping {} {} {}", qfi, drb_id, sdap_cfg);
    // check preconditions
    if (is_mapped(qfi)) {
      logger.log_error("Cannot overwrite existing DL mapping for {}", qfi);
      return false;
    }
    // create TX mapping (one entry per QFI)
    std::unique_ptr<sdap_entity_tx_impl> tx =
        std::make_unique<sdap_entity_tx_impl>(ue_index, psi, qfi, drb_id, tx_pdu_notifier);
    tx_map.insert({qfi, std::move(tx)});

    // create RX mapping (one entry per DRB, shared across all QFIs on that DRB)
    if (rx_map.find(drb_id) == rx_map.end()) {
      std::unique_ptr<sdap_entity_rx_impl> rx =
          std::make_unique<sdap_entity_rx_impl>(ue_index, psi, qfi, drb_id, rx_sdu_notifier);
      rx_map.insert({drb_id, std::move(rx)});
    }

    return true;
  }

  void remove_mapping(drb_id_t drb_id) final
  {
    // remove TX mapping
    for (auto tx_it = tx_map.begin(); tx_it != tx_map.end();) {
      if (tx_it->second->get_drb_id() == drb_id) {
        logger.log_info("Unmapping DL {} {}", tx_it->first, drb_id);
        tx_it = tx_map.erase(tx_it);
      } else {
        ++tx_it;
      }
    }

    // remove RX mapping
    logger.log_info("Unmapping UL {}", drb_id);
    rx_map.erase(drb_id);
  }

private:
  sdap_session_logger   logger;
  uint32_t              ue_index;
  pdu_session_id_t      psi;
  sdap_rx_sdu_notifier& rx_sdu_notifier;

  std::unordered_map<qos_flow_id_t, std::unique_ptr<sdap_entity_tx_impl>> tx_map;
  std::unordered_map<drb_id_t, std::unique_ptr<sdap_entity_rx_impl>>      rx_map;
};

} // namespace ocuup

} // namespace ocudu

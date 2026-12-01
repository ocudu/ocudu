// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/gateways/udp_network_gateway.h"
#include "ocudu/gtpu/gtpu_tunnel_common_tx.h"
#include "ocudu/gtpu/gtpu_tunnel_pdcp_rx.h"
#include "ocudu/gtpu/gtpu_tunnel_psup_rx.h"
#include "ocudu/ocudulog/ocudulog.h"
#include "ocudu/pdcp/pdcp_tx.h"
#include "ocudu/sdap/sdap.h"

namespace ocudu::ocuup {

/// Adapter between GTP-U and Network Gateway.
class gtpu_network_gateway_adapter : public gtpu_tunnel_common_tx_upper_layer_notifier
{
public:
  gtpu_network_gateway_adapter()           = default;
  ~gtpu_network_gateway_adapter() override = default;

  void connect_network_gateway(udp_network_gateway_data_handler& gw_handler_) { gw_handler = &gw_handler_; }

  void disconnect() { gw_handler = nullptr; }

  // See interface for documentation.
  void on_new_pdu(byte_buffer pdu, const sockaddr_storage& addr) override
  {
    if (gw_handler == nullptr) {
      ocudulog::fetch_basic_logger("GTPU", false).debug("Dropped UL GTP-U PDU. Adapter is disconnected.");
      return;
    }

    gw_handler->handle_pdu(std::move(pdu), addr);
  }

private:
  udp_network_gateway_data_handler* gw_handler = nullptr;
};

/// Adapter between GTP-U and SDAP.
class gtpu_sdap_adapter : public gtpu_tunnel_psup_rx_lower_layer_notifier
{
public:
  gtpu_sdap_adapter()           = default;
  ~gtpu_sdap_adapter() override = default;

  void connect_sdap(sdap_tx_sdu_handler& sdap_handler_) { sdap_handler = &sdap_handler_; }

  // See interface for documentation.
  void on_new_sdu(byte_buffer sdu, qos_flow_id_t qos_flow_id) override
  {
    ocudu_assert(sdap_handler != nullptr, "SDAP handler must not be nullptr");
    if (sdap_handler == nullptr) {
      ocudulog::fetch_basic_logger("GTPU", false).debug("Dropped DL GTP-U SDU. Adapter is disconnected.");
      return;
    }

    sdap_handler->handle_sdu(std::move(sdu), qos_flow_id);
  }

  // See interface for documentation.
  void on_end_marker_received(qos_flow_id_t qos_flow_id) override
  {
    ocudu_assert(sdap_handler != nullptr, "SDAP handler must not be nullptr");
    if (sdap_handler == nullptr) {
      ocudulog::fetch_basic_logger("GTPU", false).debug("Dropped DL GTP-U SDU. Adapter is disconnected.");
      return;
    }

    sdap_handler->handle_end_marker_received(qos_flow_id);
  }

private:
  sdap_tx_sdu_handler* sdap_handler = nullptr;
};

/// Adapter between GTP-U and PDCP. Used for forwarding received DL forwarded data.
class gtpu_forwarding_pdcp_adapter : public gtpu_tunnel_pdcp_rx_lower_layer_notifier
{
public:
  gtpu_forwarding_pdcp_adapter() : logger(ocudulog::fetch_basic_logger("GTPU", false)) {}
  ~gtpu_forwarding_pdcp_adapter() override = default;

  void connect_pdcp(pdcp_tx_upper_data_interface& pdcp_handler_) { pdcp_handler = &pdcp_handler_; }

  // See interface for documentation.
  void on_new_sdu(byte_buffer tpdu, uint32_t pdcp_pdu_number) override
  {
    if (!pdcp_handler) {
      logger.warning("Dropped DL forwarded GTP-U SDU. PDCP DRB not connected.");
      return;
    }
#if 0
    // TODO: until buffering of new incoming SDUs is done correctly, we should
    // withhold passing the forwarded PDUs to the PDCP. This is to avoid re-ordering of SDUs without SN
    // forwarded and non-forwarded.
    // When the end-marker handling is correctly implemented, we can start forwarding PDUs.
    pdcp_handler->handle_sdu(std::move(tpdu), pdcp_pdu_number);
#endif
  }

  void on_end_marker_received() override
  {
    if (!pdcp_handler) {
      logger.warning("Dropped DL forwarded GTP-U SDU. PDCP DRB not connected.");
      return;
    }
    pdcp_handler->stop_target_dl_forwarding();
  }

private:
  pdcp_tx_upper_data_interface* pdcp_handler = nullptr;
  ocudulog::basic_logger&       logger;
};

} // namespace ocudu::ocuup

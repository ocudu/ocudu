// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/adt/byte_buffer.h"
#include "ocudu/ran/cu_types.h"
#include <optional>

struct sockaddr_storage;

/*
 * This file will hold the interfaces and notifiers for the GTP-U tunnel.
 * They follow the following nomenclature:
 *
 *   gtpu_tunnel[_DOMAIN]_{tx/rx}_{lower/upper}_layer_{interface/notifier}
 *
 * 1. TX/RX indicates whether the interface is intended for the
 *    TX or RX side of the tunnel. TX/RX terminology is used from the
 *    perspective of the GTP-U, i.e. are we receiving or sending packets to
 *    the socket gateway.
 * 2. Lower/Upper indicates whether the interface/notifier interacts
 *    with the upper or lower layers.
 * 3. Interface/Notifier: whether this is an interface the GTP-U tunnel will
 *    inherit or a notifier that the GTP-U will keep as a member.
 * 4. DOMAIN indicates the GTP-U specialization for a particular domain {NG-U (N3), F1-U, ...}
 *
 */

namespace ocudu {

/****************************************
 * Interfaces/notifiers for the gateway
 ****************************************/
/// This interface represents the data exit point of the receiving side of a GTP-U PSUP entity.
/// The GTP-U will use this notifier to pass GTP-U SDUs (i.e. NG-U PDUs) into the lower layers.
class gtpu_tunnel_psup_rx_lower_layer_notifier
{
public:
  gtpu_tunnel_psup_rx_lower_layer_notifier()                                                           = default;
  virtual ~gtpu_tunnel_psup_rx_lower_layer_notifier()                                                  = default;
  gtpu_tunnel_psup_rx_lower_layer_notifier(const gtpu_tunnel_psup_rx_lower_layer_notifier&)            = delete;
  gtpu_tunnel_psup_rx_lower_layer_notifier& operator=(const gtpu_tunnel_psup_rx_lower_layer_notifier&) = delete;
  gtpu_tunnel_psup_rx_lower_layer_notifier(gtpu_tunnel_psup_rx_lower_layer_notifier&&)                 = delete;
  gtpu_tunnel_psup_rx_lower_layer_notifier& operator=(gtpu_tunnel_psup_rx_lower_layer_notifier&&)      = delete;

  /// \brief Interface for the GTP-U to pass a SDU (i.e. NG-U PDU) into the lower layer.
  /// \param sdu SDU to be passed down.
  /// \param qfi QoS flow ID that is associated with the SDU.
  virtual void on_new_sdu(byte_buffer sdu, qos_flow_id_t qfi) = 0;

  /// \brief Interface for the GTP-U to notify the lower layers of the reception of the end-marker and the need to stop
  /// forwarding.
  /// \param qfi QoS flow ID or std::nullopt if the end-marker has no QFI.
  virtual void on_end_marker_received(std::optional<qos_flow_id_t> qfi) = 0;
};

} // namespace ocudu

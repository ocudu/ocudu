// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "sdap_session_logger.h"
#include "ocudu/sdap/sdap.h"

namespace ocudu {

namespace ocuup {

class sdap_entity_tx_impl
{
public:
  sdap_entity_tx_impl(uint32_t              ue_index,
                      pdu_session_id_t      psi,
                      qos_flow_id_t         qfi_,
                      drb_id_t              drb_id_,
                      sdap_tx_pdu_notifier& pdu_notifier_) :
    logger("SDAP", {ue_index, psi, qfi_, drb_id_, "DL"}), qfi(qfi_), drb_id(drb_id_), pdu_notifier(pdu_notifier_)
  {
  }

  void handle_sdu(byte_buffer sdu)
  {
    // pass through
    logger.log_debug("TX PDU. {} pdu_len={}", qfi, sdu.length());
    pdu_notifier.on_new_pdu(std::move(sdu));
  }

  void handle_end_marker_received()
  {
    logger.log_debug("DL forwarding stopping. Cause: end-marker received. {}", qfi);
    pdu_notifier.on_stop_dl_forwarding();
  }

  drb_id_t get_drb_id() const { return drb_id; }

private:
  sdap_session_trx_logger logger;
  qos_flow_id_t           qfi;
  drb_id_t                drb_id;
  sdap_tx_pdu_notifier&   pdu_notifier;
};

} // namespace ocuup

} // namespace ocudu

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "ocudu/adt/static_vector.h"
#include "ocudu/ran/slot_pdu_capacity_constants.h"
#include "ocudu/ran/slot_point.h"
#include "ocudu/support/shared_transport_block.h"

namespace ocudu {
namespace fapi {

/// Transmission data request PDU information.
struct tx_data_req_pdu {
  tx_data_req_pdu() = default;

  tx_data_req_pdu(uint8_t cw_index_, shared_transport_block pdu_) : cw_index(cw_index_), pdu(std::move(pdu_)) {}

  /// Codeword index within the PDSCH PDU.
  uint8_t cw_index;
  /// Transport block payload.
  shared_transport_block pdu;
};

/// Transmission request message.
struct tx_data_request {
  /// Slot of the message.
  slot_point slot;
  /// MAC PDUs, one per PDSCH codeword, in DL_TTI.request PDSCH PDU order as per SCF-222 v10.0 Section 3.4.6.
  static_vector<tx_data_req_pdu, MAX_PDSCH_PDUS_PER_SLOT * MAX_CODEWORDS_PER_PDSCH> pdus;
};

} // namespace fapi
} // namespace ocudu

namespace fmt {
template <>
struct formatter<ocudu::fapi::tx_data_request> {
  template <typename ParseContext>
  auto parse(ParseContext& ctx)
  {
    return ctx.begin();
  }

  template <typename FormatContext>
  auto format(const ocudu::fapi::tx_data_request& msg, FormatContext& ctx) const
  {
    return format_to(ctx.out(), "Tx_Data.request slot={} nof_pdus={}", msg.slot, msg.pdus.size());
  }
};
} // namespace fmt

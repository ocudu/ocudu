// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

namespace ocudu {

/// Default DRB receive window segment size.
constexpr unsigned rlc_drb_rx_window_seg_size = 256;
/// Default DRB receive window segment pool size.
constexpr unsigned rlc_drb_rx_window_seg_pool_size = 2048;
/// Default DRB transmit window segment size.
constexpr unsigned rlc_drb_tx_window_seg_size = 256;
/// Default DRB transmit window segment pool size.
constexpr unsigned rlc_drb_tx_window_seg_pool_size = 2048;

/// Default SRB receive window segment size.
constexpr unsigned rlc_srb_rx_window_seg_size = 8;
/// Default SRB receive window segment pool size.
constexpr unsigned rlc_srb_rx_window_seg_pool_size = 2048;
/// Default SRB transmit window segment size.
constexpr unsigned rlc_srb_tx_window_seg_size = 8;
/// Default SRB transmit window segment pool size.
constexpr unsigned rlc_srb_tx_window_seg_pool_size = 2048;

/// Default PDU recycler queue capacity: four times the maximum 18-bit AM window size (4 * 2^(18-1)).
constexpr unsigned rlc_pdu_recycler_size = 524288;

/// Default maximum number of SDU segments buffered per RX entity, summed over all incomplete SDUs.
constexpr unsigned rlc_rx_max_nof_stored_segments = 1024;

/// Default maximum number of visited SNs in the RX window when building a status report for 12-bit AM bearers.
/// The peer controls the distance between RX_Next and RX_Highest_Status; bounding the walk prevents a single UE from
/// stalling the DU's UE executor strand.
constexpr unsigned rlc_rx_am_max_sn_per_status_sn12 = 2048;
/// Default maximum number of visited SNs in the RX window when building a status report for 18-bit AM bearers.
constexpr unsigned rlc_rx_am_max_sn_per_status_sn18 = 8192;

} // namespace ocudu

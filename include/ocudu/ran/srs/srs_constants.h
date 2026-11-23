// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

namespace ocudu {

namespace srs_constants {

/// Maximum number of transmit ports that can transmit Sounding Reference Signals (SRS).
constexpr unsigned max_nof_tx_ports = 4;

/// Maximum number of receive ports that can be used to receive Sounding Reference Signals (SRS).
constexpr unsigned max_nof_rx_ports = 8;

/// Maximum value of the Slot Offset \c slotOffset, as per \c SRS-ResourceSet, \c SRS-Config, TS 38.331.
constexpr unsigned MAX_SRS_SLOT_OFFSET = 32;

/// Maximum number of OFDM symbols of a slot that the SRS resources can use, as the SRS can only be placed in the last
/// symbols of the slot. See TS 38.211, Section 6.4.1.4.1.
constexpr unsigned MAX_NOF_SRS_SYMBOLS_PER_SLOT = 6;

/// Default value of \c p0 of the SRS resource sets, in dBm. See \c SRS-ResourceSet, TS 38.331.
constexpr int DEFAULT_SRS_P0 = -84;

/// \brief Aperiodic SRS trigger that activates the SRS resource set 0 of a UE, in the DCI and in the \c
/// aperiodicSRS-ResourceTrigger of the SRS resource set. See Table 7.3.1.1.2-24, TS 38.212.
constexpr unsigned APERIODIC_SRS_RES_TRIGGER = 1;

} // namespace srs_constants

} // namespace ocudu

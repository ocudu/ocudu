// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/adt/bounded_integer.h"
#include "ocudu/ran/resource_allocation/ofdm_symbol_range.h"

namespace ocudu {

/// SRS resource of a cell. It only holds the parameters common to all the UEs that use the resource.
struct cell_srs_resource {
  /// Comb offset, as per \c transmissionComb, \c SRS-Resource, \c SRS-Config, TS 38.331.
  bounded_integer<uint8_t, 0, 4> tx_comb_offset;
  /// OFDM symbol range where the SRS resource is placed.
  ofdm_symbol_range symbols;
  /// \c freqDomainPosition, as per \c SRS-Resource, \c SRS-Config, TS 38.331.
  uint8_t freq_dom_position = 0;
  /// \c sequenceId, as per \c SRS-Resource, \c SRS-Config, TS 38.331.
  uint16_t sequence_id = 0;
  /// Cyclic shift, as per \c transmissionComb, \c SRS-Resource, \c SRS-Config, TS 38.331.
  uint8_t cs = 0;

  bool operator==(const cell_srs_resource& other) const
  {
    return tx_comb_offset == other.tx_comb_offset and symbols == other.symbols and
           freq_dom_position == other.freq_dom_position and sequence_id == other.sequence_id and cs == other.cs;
  }
};

} // namespace ocudu

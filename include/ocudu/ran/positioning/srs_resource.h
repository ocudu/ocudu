// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/srs/srs_properties.h"
#include <cstdint>
#include <optional>

namespace ocudu {

/// SRS resource ID.
enum srs_res_id : uint8_t {
  MIN_SRS_RES_ID          = 0,
  MAX_SRS_RES_ID          = 63,
  MAX_NOF_SRS_RES         = 64,
  MAX_NOF_SRS_RES_PER_SET = 16
};

/// Period and slot offset of a periodic or semi-persistent SRS resource.
struct srs_periodicity_and_offset {
  /// Period of the SRS resource, in slots.
  srs_periodicity period;
  /// Slot offset within the period. Values {0,...,period - 1}.
  uint16_t offset;

  bool operator==(const srs_periodicity_and_offset& rhs) const { return period == rhs.period && offset == rhs.offset; }
  bool operator!=(const srs_periodicity_and_offset& rhs) const { return !(rhs == *this); }
};

/// Position of an SRS resource in the slot, as per \c resourceMapping in TS 38.331, Section 6.3.2, \c SRS-Resource.
struct resource_mapping {
  /// Position of the first symbol, counted from the end of the slot: 0 is the last symbol and 1 is the one before it.
  /// Values {0,...,5}. Parameter \c startPosition.
  uint8_t start_pos;
  /// Number of consecutive symbols of the resource. Parameter \c nrofSymbols.
  srs_nof_symbols nof_symb;
  /// Number of symbols that repeat the same SRS transmission. It is at most \c nof_symb, as per TS 38.211,
  /// Section 6.4.1.4.3. Parameter \c repetitionFactor.
  srs_nof_symbols rept_factor;

  bool operator==(const resource_mapping& rhs) const
  {
    return start_pos == rhs.start_pos && nof_symb == rhs.nof_symb && rept_factor == rhs.rept_factor;
  }
  bool operator!=(const resource_mapping& rhs) const { return !(rhs == *this); }
};

/// \brief SRS resource carried by F1AP and NRPPa.
///
/// It corresponds to the \c SRS Resource IE of TS 38.473, Section 9.3.1.193, and of TS 38.455, Section 9.2.29. The
/// parameters are those of \c SRS-Resource in TS 38.331, Section 6.3.2.
struct srs_resource {
  /// Frequency hopping parameters of the resource, as per TS 38.211, Section 6.4.1.4.3.
  struct frequency_hopping {
    /// SRS bandwidth configuration index, \f$C_{SRS}\f$. Values {0,...,63}. Parameter \c c-SRS.
    uint8_t c_srs;
    /// SRS bandwidth index, \f$B_{SRS}\f$. Values {0,...,3}. Parameter \c b-SRS.
    uint8_t b_srs;
    /// Frequency hopping bandwidth index, \f$b_{hop}\f$. Values {0,...,3}. Parameter \c b-hop.
    uint8_t b_hop;

    bool operator==(const frequency_hopping& rhs) const
    {
      return c_srs == rhs.c_srs && b_srs == rhs.b_srs && b_hop == rhs.b_hop;
    }
    bool operator!=(const frequency_hopping& rhs) const { return !(rhs == *this); }
  };

  /// Transmission comb of the resource. Parameter \c transmissionComb.
  struct tx_comb_params {
    /// Comb spacing, in subcarriers.
    tx_comb_size size;
    /// Comb offset. Values {0,...,size - 1}. Parameter \c combOffset.
    uint8_t tx_comb_offset;
    /// Cyclic shift of the SRS sequence. Values {0,...,7} for a comb of size 2 and {0,...,11} for a comb of size 4.
    /// Parameter \c cyclicShift.
    uint8_t tx_comb_cyclic_shift;

    bool operator==(const tx_comb_params& rhs) const
    {
      return size == rhs.size and tx_comb_offset == rhs.tx_comb_offset and
             tx_comb_cyclic_shift == rhs.tx_comb_cyclic_shift;
    }
    bool operator!=(const tx_comb_params& rhs) const { return !(rhs == *this); }
  };

  /// ID of the resource. Parameter \c srs-ResourceId.
  srs_res_id id;
  /// Number of antenna ports of the resource. Parameter \c nrofSRS-Ports.
  srs_nof_ports nof_ports;
  /// Transmission comb of the resource.
  tx_comb_params tx_comb;
  /// Position of the resource in the slot.
  resource_mapping res_mapping;
  /// Frequency domain position, \f$n_{RRC}\f$, as per TS 38.211, Section 6.4.1.4.3. Values {0,...,67}. Parameter \c
  /// freqDomainPosition.
  uint8_t freq_domain_pos;
  /// Frequency domain shift, \f$n_{shift}\f$, as per TS 38.211, Section 6.4.1.4.3. Values {0,...,268}. Parameter \c
  /// freqDomainShift.
  uint16_t freq_domain_shift;
  /// Frequency hopping parameters of the resource.
  frequency_hopping freq_hop;
  /// Group or sequence hopping of the SRS sequence. Parameter \c groupOrSequenceHopping.
  srs_group_or_sequence_hopping grp_or_seq_hop;
  /// Time domain behavior of the resource. Parameter \c resourceType.
  srs_resource_type res_type;
  /// Period and slot offset of the resource. Set only for a periodic or a semi-persistent resource.
  std::optional<srs_periodicity_and_offset> periodicity_and_offset;
  /// Sequence ID that initializes the group and sequence hopping, \f$n_{ID}^{SRS}\f$. Values {0,...,1023}. Parameter \c
  /// sequenceId.
  uint16_t sequence_id;

  bool operator==(const srs_resource& rhs) const
  {
    return id == rhs.id && nof_ports == rhs.nof_ports && tx_comb == rhs.tx_comb && res_mapping == rhs.res_mapping &&
           freq_domain_pos == rhs.freq_domain_pos && freq_domain_shift == rhs.freq_domain_shift &&
           freq_hop == rhs.freq_hop && grp_or_seq_hop == rhs.grp_or_seq_hop && res_type == rhs.res_type &&
           periodicity_and_offset == rhs.periodicity_and_offset && sequence_id == rhs.sequence_id;
  }
  bool operator!=(const srs_resource& rhs) const { return !(rhs == *this); }
};

} // namespace ocudu

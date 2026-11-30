// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/pci.h"
#include "ocudu/ran/positioning/srs_resource.h"
#include "ocudu/ran/srs/srs_properties.h"
#include "ocudu/ran/ssb/ssb_configuration.h"
#include <optional>
#include <variant>

namespace ocudu {

/// Positioning SRS resource ID.
enum srs_pos_res_id : uint8_t {
  MIN_SRS_POS_RES_ID          = 0,
  MAX_SRS_POS_RES_ID          = 63,
  MAX_NOF_SRS_POS_RES         = 64,
  MAX_NOF_SRS_POS_RES_PER_SET = 16
};

/// \brief Positioning SRS resource carried by F1AP and NRPPa.
///
/// It corresponds to the \c Positioning SRS Resource IE of TS 38.473, Section 9.3.1.194, and of TS 38.455,
/// Section 9.2.30. The parameters are those of \c SRS-PosResource-r16 in TS 38.331, Section 6.3.2.
struct srs_pos_resource {
  /// Transmission comb of the resource. Parameter \c transmissionComb-r16.
  struct tx_comb_pos_params {
    /// Comb spacing, in subcarriers.
    tx_comb_pos_size size;
    /// Comb offset. Values {0,...,size - 1}. Parameter \c combOffset.
    uint8_t tx_comb_pos_offset;
    /// Cyclic shift of the SRS sequence. Values {0,...,7} for a comb of size 2, {0,...,11} for a comb of size 4 and
    /// {0,...,5} for a comb of size 8. Parameter \c cyclicShift.
    uint8_t tx_comb_pos_cyclic_shift;

    bool operator==(const tx_comb_pos_params& rhs) const
    {
      return size == rhs.size and tx_comb_pos_offset == rhs.tx_comb_pos_offset and
             tx_comb_pos_cyclic_shift == rhs.tx_comb_pos_cyclic_shift;
    }
    bool operator!=(const tx_comb_pos_params& rhs) const { return !(rhs == *this); }
  };

  /// Position of the resource in the slot. Parameter \c resourceMapping-r16.
  struct resource_mapping_pos {
    /// Position of the first symbol, counted from the end of the slot: 0 is the last symbol and 1 is the one before it.
    /// Values {0,...,13}. Parameter \c startPosition.
    uint8_t start_pos;
    /// Number of consecutive symbols of the resource. Values {1, 2, 4, 8, 12}. Parameter \c nrofSymbols.
    uint8_t nof_symb;

    bool operator==(const resource_mapping_pos& rhs) const
    {
      return start_pos == rhs.start_pos and nof_symb == rhs.nof_symb;
    }
    bool operator!=(const resource_mapping_pos& rhs) const { return !(rhs == *this); }
  };

  /// Reference signal that the resource has a spatial relation with. Parameter \c spatialRelationInfoPos-r16.
  struct srs_spatial_relation_pos {
    /// SS/PBCH block of a cell.
    struct ssb {
      /// Physical cell ID of the cell that transmits the SS/PBCH block.
      pci_t pci_nr;
      /// Index of the SS/PBCH block. Absent if the reference is the cell as a whole.
      std::optional<ssb_id_t> ssb_idx;

      bool operator==(const ssb& rhs) const { return pci_nr == rhs.pci_nr && ssb_idx == rhs.ssb_idx; }
      bool operator!=(const ssb& rhs) const { return !(rhs == *this); }
    };

    /// DL positioning reference signal. See TS 38.331, Section 6.3.2, \c NR-DL-PRS-ResourceID.
    struct prs {
      /// ID of the DL-PRS configuration. Values {0,...,255}.
      uint16_t id;
      /// ID of the DL-PRS resource set. Values {0,...,7}.
      uint8_t prs_res_set_id;
      /// ID of the DL-PRS resource in the set. Values {0,...,63}. Absent if the reference is the whole set.
      std::optional<uint8_t> prs_res_id;

      bool operator==(const prs& rhs) const
      {
        return id == rhs.id && prs_res_set_id == rhs.prs_res_set_id && prs_res_id == rhs.prs_res_id;
      }
      bool operator!=(const prs& rhs) const { return !(rhs == *this); }
    };

    /// Reference signal of the spatial relation.
    std::variant<ssb, prs> reference_signal;

    bool operator==(const srs_spatial_relation_pos& rhs) const { return reference_signal == rhs.reference_signal; }
    bool operator!=(const srs_spatial_relation_pos& rhs) const { return !(rhs == *this); }
  };

  /// ID of the resource. Parameter \c srs-PosResourceId-r16.
  srs_pos_res_id id;
  /// Transmission comb of the resource.
  tx_comb_pos_params tx_comb;
  /// Position of the resource in the slot.
  resource_mapping_pos res_mapping;
  /// Frequency domain shift, \f$n_{shift}\f$, as per TS 38.211, Section 6.4.1.4.3. Values {0,...,268}. Parameter \c
  /// freqDomainShift.
  uint16_t freq_domain_shift;
  /// SRS bandwidth configuration index, \f$C_{SRS}\f$. Values {0,...,63}. Parameter \c c-SRS.
  uint8_t c_srs;
  /// Group or sequence hopping of the SRS sequence. Parameter \c groupOrSequenceHopping.
  srs_group_or_sequence_hopping grp_or_seq_hop;
  /// Time domain behavior of the resource. Parameter \c resourceType-r16.
  srs_resource_type res_type;
  /// Period and slot offset of the resource. Set only for a periodic or a semi-persistent resource.
  std::optional<srs_periodicity_and_offset> periodicity_and_offset;
  /// Slot offset between the triggering DCI and the SRS. Values {0,...,32}. Set only for an aperiodic resource.
  std::optional<uint8_t> slot_offset;
  /// Sequence ID that initializes the group and sequence hopping. Values {0,...,65535}. Parameter \c sequenceId-r16.
  uint16_t sequence_id;
  /// Spatial relation of the resource. Absent if the resource has none.
  std::optional<srs_spatial_relation_pos> spatial_relation_info;

  bool operator==(const srs_pos_resource& rhs) const
  {
    return id == rhs.id && tx_comb == rhs.tx_comb && res_mapping == rhs.res_mapping &&
           freq_domain_shift == rhs.freq_domain_shift && c_srs == rhs.c_srs && grp_or_seq_hop == rhs.grp_or_seq_hop &&
           res_type == rhs.res_type && periodicity_and_offset == rhs.periodicity_and_offset &&
           slot_offset == rhs.slot_offset && sequence_id == rhs.sequence_id &&
           spatial_relation_info == rhs.spatial_relation_info;
  }
  bool operator!=(const srs_pos_resource& rhs) const { return !(rhs == *this); }
};

} // namespace ocudu

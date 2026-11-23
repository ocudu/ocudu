// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/bwp/bwp_id.h"
#include "ocudu/ran/csi_rs/csi_rs_id.h"
#include "ocudu/ran/du_types.h"
#include "ocudu/ran/srs/srs_properties.h"
#include "ocudu/ran/ssb/ssb_configuration.h"
#include <cstdint>
#include <optional>
#include <variant>

namespace ocudu {

enum srs_res_id : uint8_t {
  MIN_SRS_RES_ID          = 0,
  MAX_SRS_RES_ID          = 63,
  MAX_NOF_SRS_RES         = 64,
  MAX_NOF_SRS_RES_PER_SET = 16
};

struct srs_res_id_t {
  /// Resource ID within the cell. The UE doesn't care about this value.
  unsigned cell_res_id;
  /// Resource ID for the UE.
  srs_res_id ue_res_id;

  bool operator==(const srs_res_id_t& rhs) const
  {
    return cell_res_id == rhs.cell_res_id && ue_res_id == rhs.ue_res_id;
  }
};

/// \brief Periodicity and slot offset for a SRS resource, as per \c SRS-PeriodicityAndOffset, TS 38.331,
/// \c SRS-resource.
struct srs_periodicity_and_offset {
  /// SRS period, in slots.
  srs_periodicity period;
  /// Offset, Values {0,...,period_slots-1}.
  uint16_t offset;

  bool operator==(const srs_periodicity_and_offset& rhs) const { return period == rhs.period && offset == rhs.offset; }
  bool operator!=(const srs_periodicity_and_offset& rhs) const { return !(rhs == *this); }
};

/// \brief OFDM symbol location of the SRS resource.
struct resource_mapping {
  /// Values {0,...,5}. Value 0 refers to the last symbol, value 1 refers to the second last symbol.
  uint8_t         start_pos;
  srs_nof_symbols nof_symb;
  /// \c repetitionFactor, as per 3GPP TS 38.331, "SRS-Resource".
  /// \remark \ref The condition rept_factor <= \ref nof_symb must be verified, as per TS 38.211, Section 6.4.1.4.3.
  srs_nof_symbols rept_factor;

  bool operator==(const resource_mapping& rhs) const
  {
    return start_pos == rhs.start_pos && nof_symb == rhs.nof_symb && rept_factor == rhs.rept_factor;
  }
  bool operator!=(const resource_mapping& rhs) const { return !(rhs == *this); }
};

struct srs_resource {
  /// \brief Number of ports for SRS.
  enum class nof_srs_ports { port1 = 1, ports2 = 2, ports4 = 4 };

  /// \brief The PTRS port index for a SRS resource for non-codebook based UL MIMO.
  enum class ptrs_port_index { n0, n1, not_set };

  /// \brief Includes parameters capturing SRS frequency hopping.
  /// \remark See 3GPP TS 38.331, "SRS-Resource".
  struct frequency_hopping {
    /// Values {0,...,63}.
    uint8_t c_srs;
    /// Values {0,...,3}.
    uint8_t b_srs;
    /// Values {0,...,3}.
    uint8_t b_hop;

    bool operator==(const frequency_hopping& rhs) const
    {
      return c_srs == rhs.c_srs && b_srs == rhs.b_srs && b_hop == rhs.b_hop;
    }
    bool operator!=(const frequency_hopping& rhs) const { return !(rhs == *this); }
  };

  /// \brief Configuration of the spatial relation between a reference RS and the target SRS.
  struct srs_spatial_relation_info {
    std::optional<du_cell_index_t> serv_cell_id;

    struct srs_ref_signal {
      srs_res_id res_id;
      bwp_id_t   ul_bwp;

      bool operator==(const srs_ref_signal& rhs) const { return res_id == rhs.res_id && ul_bwp == rhs.ul_bwp; }
      bool operator!=(const srs_ref_signal& rhs) const { return !(rhs == *this); }
    };

    std::variant<ssb_id_t, nzp_csi_rs_res_id_t, srs_ref_signal> reference_signal;

    bool operator==(const srs_spatial_relation_info& rhs) const
    {
      return serv_cell_id == rhs.serv_cell_id && reference_signal == rhs.reference_signal;
    }
    bool operator!=(const srs_spatial_relation_info& rhs) const { return !(rhs == *this); }
  };

  srs_res_id_t    id;
  nof_srs_ports   nof_ports;
  ptrs_port_index ptrs_port{ptrs_port_index::not_set};

  struct tx_comb_params {
    tx_comb_size size;
    /// Values {0,...,tx_comb_size-1}. See 3GPP TS 38.331, "SRS-Resource".
    uint8_t tx_comb_offset;
    /// For Transmission Comb size:
    ///  2 => Cyclic shift configuration. Values {0,...,7}.
    ///  4 => Cyclic shift configuration. Values {0,...,11}.
    /// See 3GPP TS 38.331, "SRS-Resource".
    uint8_t tx_comb_cyclic_shift;

    bool operator==(const tx_comb_params& rhs) const
    {
      return size == rhs.size and tx_comb_offset == rhs.tx_comb_offset and
             tx_comb_cyclic_shift == rhs.tx_comb_cyclic_shift;
    }
    bool operator!=(const tx_comb_params& rhs) const { return !(rhs == *this); }
  };

  /// \c transmissionComb, as per TS 38.331, "SRS-Resource".
  tx_comb_params tx_comb;
  /// \c resourceMapping, as per TS 38.331, "SRS-Resource".
  resource_mapping res_mapping;
  /// \c freqDomainPosition, as per TS 38.331, "SRS-Resource", or \f$n_{RRC}\f$, as per TS 38.211, Section 6.4.1.4.3.
  /// Values {0,...,67}.
  uint8_t freq_domain_pos;
  /// \c freqDomainShift, as per TS 38.331, "SRS-Resource", or \f$n_{shift}\f$, as per TS 38.211, Section 6.4.1.4.3.
  /// Values {0,...,268}.
  uint16_t                      freq_domain_shift;
  frequency_hopping             freq_hop;
  srs_group_or_sequence_hopping grp_or_seq_hop;
  srs_resource_type             res_type;
  /// Set/Valid only if resource type is "semi-persistent" or "periodic".
  std::optional<srs_periodicity_and_offset> periodicity_and_offset;
  /// Sequence ID used to initialize pseudo random group and sequence hopping. Values {0,...,1023}.
  uint16_t                                 sequence_id;
  std::optional<srs_spatial_relation_info> spatial_relation_info;

  bool operator==(const srs_resource& rhs) const
  {
    return id == rhs.id && nof_ports == rhs.nof_ports && ptrs_port == rhs.ptrs_port && tx_comb == rhs.tx_comb &&
           res_mapping == rhs.res_mapping && freq_domain_pos == rhs.freq_domain_pos &&
           freq_domain_shift == rhs.freq_domain_shift && freq_hop == rhs.freq_hop &&
           grp_or_seq_hop == rhs.grp_or_seq_hop && res_type == rhs.res_type &&
           periodicity_and_offset == rhs.periodicity_and_offset && sequence_id == rhs.sequence_id &&
           spatial_relation_info == rhs.spatial_relation_info;
  }
  bool operator!=(const srs_resource& rhs) const { return !(rhs == *this); }
};
} // namespace ocudu

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/adt/static_vector.h"
#include "ocudu/ran/csi_rs/csi_rs_id.h"
#include "ocudu/ran/cyclic_prefix.h"
#include "ocudu/ran/pci.h"
#include "ocudu/ran/positioning/srs_pos_resource.h"
#include "ocudu/ran/positioning/srs_resource.h"
#include "ocudu/ran/scs_specific_carrier.h"
#include "ocudu/ran/ssb/ssb_properties.h"
#include "ocudu/ran/subcarrier_spacing.h"
#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

namespace ocudu {

enum class report_characteristics_t { on_demand, periodic };

enum class meas_periodicity_t : uint32_t {
  ms120   = 120,
  ms240   = 240,
  ms480   = 480,
  ms640   = 640,
  ms1024  = 1024,
  ms2048  = 2048,
  ms5120  = 5120,
  ms10240 = 10240,
  min1    = 1,
  min6    = 6,
  min12   = 12,
  min30   = 30,
  min60   = 60,
  ms20480 = 20480,
  ms40960 = 40960,
};

struct lcs_to_gcs_translation_t {
  uint16_t alpha;
  uint16_t beta;
  uint16_t gamma;
};

enum class latitude_sign_t { north, south };

enum class direction_of_altitude_t { height, depth };

/// The configured estimated geographical position of the antenna of the cell/TP.
struct ng_ran_access_point_position_t {
  latitude_sign_t         latitude_sign;
  uint32_t                latitude;
  int32_t                 longitude;
  direction_of_altitude_t direction_of_altitude;
  uint16_t                altitude;
  uint8_t                 uncertainty_semi_major;
  uint8_t                 uncertainty_semi_minor;
  uint8_t                 orientation_of_major_axis;
  uint8_t                 uncertainty_altitude;
  uint8_t                 confidence;
};

struct ssb_burst_position_t {
  enum class bitmap_type_t : uint8_t { /* uint8_t */ short_bitmap,
                                       /* uint8_t */ medium_bitmap,
                                       /* uint64_t */ long_bitmap };

  bitmap_type_t type;
  uint64_t      bitmap;
};

// Time in seconds relative to 00:00:00 on 1 January 1900 (calculated as continuous time without leap seconds and
// traceable to a common time reference) where binary encoding of the integer part is in the first 32 bits and binary
// encoding of the fraction part in the last 32 bits. The fraction part is expressed with a granularity of 1 /2**32
// second
using relative_time_1900_t = uint64_t;

struct tf_config_t {
  uint32_t                            ssb_freq;
  subcarrier_spacing                  ssb_subcarrier_spacing;
  int8_t                              ssb_tx_pwr;
  ssb_periodicity                     ssb_period;
  uint8_t                             ssb_half_frame_offset;
  uint8_t                             ssb_sfn_offset;
  std::optional<ssb_burst_position_t> ssb_burst_position;
  std::optional<relative_time_1900_t> sfn_initialization_time;
};

struct ssb_info_item_t {
  tf_config_t ssb_cfg;
  pci_t       pci_nr;
};

struct ssb_info_t {
  std::vector<ssb_info_item_t> list_of_ssb_info;
};

struct ssb_t {
  pci_t                  pci_nr;
  std::optional<uint8_t> ssb_idx;

  bool operator==(const ssb_t& rhs) const { return pci_nr == rhs.pci_nr && ssb_idx == rhs.ssb_idx; }
  bool operator!=(const ssb_t& rhs) const { return !(rhs == *this); }
};

struct time_stamp_slot_idx_t {
  enum class idx_type { scs15, scs30, scs60, scs120 };

  idx_type type;
  uint8_t  value;
};

struct time_stamp_t {
  uint16_t                sys_frame_num;
  time_stamp_slot_idx_t   slot_idx;
  std::optional<uint64_t> meas_time;
};

struct dl_prs_t {
  uint16_t               prs_id;
  uint8_t                dl_prs_res_set_id;
  std::optional<uint8_t> dl_prs_res_id;

  bool operator==(const dl_prs_t& rhs) const
  {
    return prs_id == rhs.prs_id && dl_prs_res_set_id == rhs.dl_prs_res_set_id && dl_prs_res_id == rhs.dl_prs_res_id;
  }
  bool operator!=(const dl_prs_t& rhs) const { return !(rhs == *this); }
};

struct spatial_relation_info_t {
  using reference_signal = std::variant<nzp_csi_rs_res_id_t, ssb_t, srs_res_id, srs_pos_res_id, dl_prs_t>;

  std::vector<reference_signal> reference_signals;

  bool operator==(const spatial_relation_info_t& rhs) const { return reference_signals == rhs.reference_signals; }
  bool operator!=(const spatial_relation_info_t& rhs) const { return !(rhs == *this); }
};

/// \brief SRS resource set carried by F1AP and NRPPa.
///
/// It corresponds to the \c SRS Resource Set IE (TS 38.473, Section 9.3.1.195, and TS 38.455, Section 9.2.31) and to
/// the
/// \c Positioning SRS Resource Set IE (TS 38.473, Section 9.3.1.196, and TS 38.455, Section 9.2.32). The parameters are
/// those of \c SRS-ResourceSet and \c SRS-PosResourceSet-r16 in TS 38.331, Section 6.3.2.
struct srs_resource_set_t {
  /// Time domain behavior of an aperiodic resource set.
  struct aperiodic_type {
    /// DCI code point that triggers the SRS transmission of the set. Values {1,...,3}. Parameter \c
    /// aperiodicSRS-ResourceTrigger.
    uint8_t srs_res_trigger;
    /// Slot offset between the triggering DCI and the SRS transmission. Values {0,...,32}. Parameter \c slotOffset.
    uint8_t slot_offset;

    bool operator==(const aperiodic_type& rhs) const
    {
      return srs_res_trigger == rhs.srs_res_trigger and slot_offset == rhs.slot_offset;
    }
    bool operator!=(const aperiodic_type& rhs) const { return !(rhs == *this); }
  };
  /// Time domain behavior of a semi-persistent resource set. It has no parameters.
  struct semi_persistent_type {
    bool operator==(const semi_persistent_type&) const { return true; }
    bool operator!=(const semi_persistent_type&) const { return false; }
  };
  /// Time domain behavior of a periodic resource set. It has no parameters.
  struct periodic_type {
    bool operator==(const periodic_type&) const { return true; }
    bool operator!=(const periodic_type&) const { return false; }
  };

  /// Maximum number of resources of a set.
  static constexpr unsigned max_nof_res_per_set = 16;

  /// ID of the set. Values {0,...,15}. Parameter \c srs-ResourceSetId.
  uint8_t id = 0;
  /// IDs of the resources of the set. Parameter \c srs-ResourceIdList.
  static_vector<srs_res_id, max_nof_res_per_set> srs_res_id_list;
  /// Time domain behavior of the set. Parameter \c resourceType.
  std::variant<aperiodic_type, semi_persistent_type, periodic_type> res_type;

  bool operator==(const srs_resource_set_t& rhs) const
  {
    return id == rhs.id and srs_res_id_list == rhs.srs_res_id_list and res_type == rhs.res_type;
  }
  bool operator!=(const srs_resource_set_t& rhs) const { return !(rhs == *this); }
};

/// \brief Positioning SRS resource set, as F1AP and NRPPa carry it.
///
/// \c Positioning SRS Resource Set IE (TS 38.473, Section 9.3.1.196, and TS 38.455, Section 9.2.32). The parameters are
/// those of \c SRS-PosResourceSet-r16 in TS 38.331, Section 6.3.2.
struct pos_srs_resource_set_t {
  /// Time domain behavior of an aperiodic resource set. The IE does not carry the slot offset.
  struct aperiodic_type {
    /// DCI code point that triggers the SRS transmission of the set. Values {1,...,3}. Parameter \c
    /// aperiodicSRS-ResourceTrigger.
    uint8_t srs_res_trigger;

    bool operator==(const aperiodic_type& rhs) const { return srs_res_trigger == rhs.srs_res_trigger; }
    bool operator!=(const aperiodic_type& rhs) const { return !(rhs == *this); }
  };
  using semi_persistent_type = srs_resource_set_t::semi_persistent_type;
  using periodic_type        = srs_resource_set_t::periodic_type;

  /// Maximum number of resources of a set.
  static constexpr unsigned max_nof_res_per_set = srs_resource_set_t::max_nof_res_per_set;

  /// ID of the set. Values {0,...,15}. Parameter \c srs-PosResourceSetId.
  uint8_t id = 0;
  /// IDs of the positioning SRS resources of the set. Parameter \c srs-PosResourceIdList.
  static_vector<srs_pos_res_id, max_nof_res_per_set> srs_res_id_list;
  /// Time domain behavior of the set. Parameter \c resourceType.
  std::variant<aperiodic_type, semi_persistent_type, periodic_type> res_type;

  bool operator==(const pos_srs_resource_set_t& rhs) const
  {
    return id == rhs.id and srs_res_id_list == rhs.srs_res_id_list and res_type == rhs.res_type;
  }
  bool operator!=(const pos_srs_resource_set_t& rhs) const { return !(rhs == *this); }
};

/// \brief SRS configuration of an uplink BWP carried by F1AP and NRPPa.
///
/// It corresponds to the \c SRS Config group of the \c SRS Configuration IE of TS 38.473, Section 9.3.1.192, and of
/// TS 38.455, Section 9.2.28. It holds the parts of \c SRS-Config in TS 38.331, Section 6.3.2, that the IE carries.
struct srs_config_t {
  /// Maximum number of resource sets.
  static constexpr unsigned max_nof_res_sets = 16;

  /// SRS resources of the BWP.
  static_vector<srs_resource, srs_res_id::MAX_NOF_SRS_RES> srs_res_list;
  /// Positioning SRS resources of the BWP.
  static_vector<srs_pos_resource, srs_pos_res_id::MAX_NOF_SRS_POS_RES> pos_srs_res_list;
  /// SRS resource sets of the BWP.
  static_vector<srs_resource_set_t, max_nof_res_sets> srs_res_set_list;
  /// Positioning SRS resource sets of the BWP.
  static_vector<pos_srs_resource_set_t, max_nof_res_sets> pos_srs_res_set_list;

  bool operator==(const srs_config_t& rhs) const
  {
    return srs_res_list == rhs.srs_res_list and pos_srs_res_list == rhs.pos_srs_res_list and
           srs_res_set_list == rhs.srs_res_set_list and pos_srs_res_set_list == rhs.pos_srs_res_set_list;
  }
  bool operator!=(const srs_config_t& rhs) const { return !(rhs == *this); }
};

struct active_ul_bwp_t {
  uint16_t            location_and_bw;
  subcarrier_spacing  scs;
  cyclic_prefix       cp;
  uint16_t            tx_direct_current_location;
  std::optional<bool> shift7dot5k_hz;
  srs_config_t        srs_cfg;

  bool operator==(const active_ul_bwp_t& rhs) const
  {
    return location_and_bw == rhs.location_and_bw && scs == rhs.scs && cp == rhs.cp &&
           tx_direct_current_location == rhs.tx_direct_current_location && shift7dot5k_hz == rhs.shift7dot5k_hz &&
           srs_cfg == rhs.srs_cfg;
  }
  bool operator!=(const active_ul_bwp_t& rhs) const { return !(rhs == *this); }
};

struct srs_carrier_list_item_t {
  uint32_t                          point_a;
  std::vector<scs_specific_carrier> ul_ch_bw_per_scs_list;
  active_ul_bwp_t                   active_ul_bwp;
  std::optional<pci_t>              pci_nr;

  bool operator==(const srs_carrier_list_item_t& rhs) const
  {
    return point_a == rhs.point_a && ul_ch_bw_per_scs_list == rhs.ul_ch_bw_per_scs_list &&
           active_ul_bwp == rhs.active_ul_bwp && pci_nr == rhs.pci_nr;
  }
  bool operator!=(const srs_carrier_list_item_t& rhs) const { return !(rhs == *this); }
};

struct srs_configuration_t {
  std::vector<srs_carrier_list_item_t> srs_carrier_list;

  bool operator==(const srs_configuration_t& rhs) const { return srs_carrier_list == rhs.srs_carrier_list; }
  bool operator!=(const srs_configuration_t& rhs) const { return !(rhs == *this); }
};

struct trp_tx_teg_info_t {
  uint8_t trp_tx_teg_id;
  uint8_t trp_tx_timing_error_margin;
};

} // namespace ocudu

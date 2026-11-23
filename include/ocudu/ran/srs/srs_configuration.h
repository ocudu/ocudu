// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/alpha.h"
#include "ocudu/ran/bwp/bwp_id.h"
#include "ocudu/ran/csi_rs/csi_rs_id.h"
#include "ocudu/ran/du_types.h"
#include "ocudu/ran/pci.h"
#include "ocudu/ran/srs/srs_properties.h"
#include "ocudu/ran/srs/srs_resource.h"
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

/// Used to configure Sounding Reference Signal transmissions or to configure Sounding Reference Signal
/// measurements for CLI.
/// \remark See TS 38.331, "SRS-Config".
struct srs_config {
  /// Maximum number of SRS trigger states minus 1, i.e., the largest code point.
  static constexpr unsigned max_nof_srs_trigger_states_minus_1 = 3;
  /// Maximum number of SRS trigger states minus 2.
  static constexpr unsigned max_nof_srs_trigger_states_minus_2 = 2;

  enum srs_res_set_id : uint8_t {
    MIN_SRS_RES_SET_ID   = 0,
    MAX_SRS_RES_SET_ID   = 15,
    MAX_NOF_SRS_RES_SETS = 16,
  };

  struct srs_resource_set {
    struct aperiodic_resource_type {
      /// The DCI "code point" upon which the UE shall transmit SRS according to this SRS resource set configuration.
      /// See TS 38.214, clause 6.1.1.2.
      /// Values {1,...,maxNrofSRS-TriggerStates-1}, \c max_nof_srs_trigger_states_minus_1.
      uint8_t aperiodic_srs_res_trigger;
      /// ID of CSI-RS resource associated with this SRS resource set.
      /// This field is optionally present, in case of non-codebook based transmission.
      std::optional<nzp_csi_rs_res_id_t> csi_rs;
      /// An offset in number of slots between the triggering DCI and the actual transmission of this SRS-ResourceSet.
      /// If the field is absent the UE applies no offset (value 0). Values {1,...,32}.
      std::optional<unsigned> slot_offset;
      /// An additional list of DCI "code points" upon which the UE shall transmit SRS according to this SRS resource
      /// set configuration. Values {1,...,maxNrofSRS-TriggerStates-1}, \c max_nof_srs_trigger_states_minus_1.
      static_vector<uint8_t, max_nof_srs_trigger_states_minus_2> aperiodic_srs_res_trigger_list;

      bool operator==(const aperiodic_resource_type& rhs) const
      {
        return aperiodic_srs_res_trigger == rhs.aperiodic_srs_res_trigger && csi_rs == rhs.csi_rs &&
               slot_offset == rhs.slot_offset && aperiodic_srs_res_trigger_list == rhs.aperiodic_srs_res_trigger_list;
      }
      bool operator!=(const aperiodic_resource_type& rhs) const { return !(rhs == *this); }
    };

    struct semi_persistent_resource_type {
      // This user provided constructor is added here to fix a Clang compilation error related to the use of nested
      // types with std::optional.
      semi_persistent_resource_type() {}

      /// This field is optionally present, in case of non-codebook based transmission.
      std::optional<nzp_csi_rs_res_id_t> associated_csi_rs;

      bool operator==(const semi_persistent_resource_type& rhs) const
      {
        return associated_csi_rs == rhs.associated_csi_rs;
      }
      bool operator!=(const semi_persistent_resource_type& rhs) const { return !(rhs == *this); }
    };

    struct periodic_resource_type {
      // This user provided constructor is added here to fix a Clang compilation error related to the use of nested
      // types with std::optional.
      periodic_resource_type() {}

      /// This field is optionally present, in case of non-codebook based transmission.
      std::optional<nzp_csi_rs_res_id_t> associated_csi_rs;

      bool operator==(const periodic_resource_type& rhs) const { return associated_csi_rs == rhs.associated_csi_rs; }
      bool operator!=(const periodic_resource_type& rhs) const { return !(rhs == *this); }
    };

    enum class srs_pwr_ctrl_adjustment_states { same_as_fci2, separate_closed_loop, not_set };

    /// The ID of this resource set. It is unique in the context of the BWP in which the parent SRS-Config is defined.
    srs_res_set_id id;
    /// The IDs of the SRS-Resources used in this SRS-ResourceSet. If this SRS-ResourceSet is configured with usage set
    /// to codebook, the srs-ResourceIdList contains at most 2 entries. If this SRS-ResourceSet is configured with usage
    /// set to nonCodebook, the srs-ResourceIdList contains at most 4 entries. This field is mandatory present upon
    /// configuration of SRS-ResourceSet or SRS-Resource and optionally present otherwise.
    static_vector<srs_res_id, srs_res_id::MAX_NOF_SRS_RES_PER_SET> srs_res_id_list;
    /// Time domain behavior of SRS resource configuration. The network configures SRS resources in the same resource
    /// set with the same time domain behavior on periodic, aperiodic and semi-persistent SRS.
    std::variant<aperiodic_resource_type, semi_persistent_resource_type, periodic_resource_type> res_type;
    /// Indicates if the SRS resource set is used for beam management, codebook based or non-codebook based
    /// transmission or antenna switching.
    srs_usage srs_res_set_usage;
    /// When the field is not set the UE applies the value 1.
    alpha srs_pwr_ctrl_alpha{alpha::not_set};
    /// P0 value for SRS power control. The value is in dBm. Only even values (step size 2) are allowed. Values
    /// {-202,...,24}. This field is mandatory present upon configuration of SRS-ResourceSet or SRS-Resource and
    /// optionally present otherwise.
    std::optional<int16_t> p0;
    /// Indicates whether hsrs,c(i) = fc(i,1) or hsrs,c(i) = fc(i,2) (if twoPUSCH-PC-AdjustmentStates are configured) or
    /// separate close loop is configured for SRS. This parameter is applicable only for Uls on which UE also transmits
    /// PUSCH. If not set, the UE applies the value sameAs-Fci1.
    srs_pwr_ctrl_adjustment_states pwr_ctrl_adj_states{srs_pwr_ctrl_adjustment_states::not_set};
    /// A reference signal (e.g. a CSI-RS config or a SS block) to be used for SRS path loss estimation.
    std::optional<std::variant<ssb_id_t, nzp_csi_rs_res_id_t>> pathloss_ref_rs;

    bool operator==(const srs_resource_set& rhs) const
    {
      return id == rhs.id && srs_res_id_list == rhs.srs_res_id_list && res_type == rhs.res_type &&
             srs_res_set_usage == rhs.srs_res_set_usage && srs_pwr_ctrl_alpha == rhs.srs_pwr_ctrl_alpha &&
             p0 == rhs.p0 && pwr_ctrl_adj_states == rhs.pwr_ctrl_adj_states && pathloss_ref_rs == rhs.pathloss_ref_rs;
    }
    bool operator!=(const srs_resource_set& rhs) const { return !(rhs == *this); }
  };

  struct srs_pos_resource {
    struct tx_comb_pos_params {
      tx_comb_pos_size size;
      /// Values {0,...,tx_comb_size-1}. See 3GPP TS 38.331, "SRS-Resource".
      uint8_t tx_comb_pos_offset;
      /// For Transmission Comb size:
      ///  2 => Cyclic shift configuration. Values {0,...,7}.
      ///  4 => Cyclic shift configuration. Values {0,...,11}.
      ///  8 => Cyclic shift configuration. Values {0,...,5}.
      /// See 3GPP TS 38.331, "SRS-Resource".
      uint8_t tx_comb_pos_cyclic_shift;

      bool operator==(const tx_comb_pos_params& rhs) const
      {
        return size == rhs.size and tx_comb_pos_offset == rhs.tx_comb_pos_offset and
               tx_comb_pos_cyclic_shift == rhs.tx_comb_pos_cyclic_shift;
      }
      bool operator!=(const tx_comb_pos_params& rhs) const { return !(rhs == *this); }
    };

    /// \brief Configuration of the spatial relation between a reference RS and the target SRS.
    struct srs_spatial_relation_pos {
      struct ssb {
        pci_t                   pci_nr;
        std::optional<ssb_id_t> ssb_idx;

        bool operator==(const ssb& rhs) const { return pci_nr == rhs.pci_nr && ssb_idx == rhs.ssb_idx; }
        bool operator!=(const ssb& rhs) const { return !(rhs == *this); }
      };

      struct prs {
        uint16_t               id;
        uint8_t                prs_res_set_id;
        std::optional<uint8_t> prs_res_id;

        bool operator==(const prs& rhs) const
        {
          return id == rhs.id && prs_res_set_id == rhs.prs_res_set_id && prs_res_id == rhs.prs_res_id;
        }
        bool operator!=(const prs& rhs) const { return !(rhs == *this); }
      };

      std::variant<ssb, prs> reference_signal;

      bool operator==(const srs_spatial_relation_pos& rhs) const { return reference_signal == rhs.reference_signal; }
      bool operator!=(const srs_spatial_relation_pos& rhs) const { return !(rhs == *this); }
    };

    srs_res_id_t id;
    /// \c transmissionComb, as per TS 38.331, "SRS-PosResource".
    tx_comb_pos_params tx_comb;
    /// \c resourceMapping, as per TS 38.331, "SRS-PosResource".
    resource_mapping res_mapping;
    /// \c freqDomainPosition, as per TS 38.331, "SRS-PosResource", or \f$n_{RRC}\f$, as per TS 38.211,
    /// Section 6.4.1.4.3. Values {0,...,67}.
    uint8_t freq_domain_pos;
    /// \c freqDomainShift, as per TS 38.331, "SRS-PosResource", or \f$n_{shift}\f$, as per TS 38.211,
    /// Section 6.4.1.4.3. Values {0,...,268}.
    uint16_t freq_domain_shift;
    /// Values {0,...,63}.
    uint8_t                       c_srs;
    srs_group_or_sequence_hopping grp_or_seq_hop;
    srs_resource_type             res_type;
    /// Set/Valid only if resource type is "semi-persistent" or "periodic".
    std::optional<srs_periodicity_and_offset> periodicity_and_offset;
    /// Set/Valid only if resource type is "aperiodic". Values {0,...,32}.
    std::optional<uint8_t> slot_offset;
    /// Sequence ID used to initialize pseudo random group and sequence hopping. Values {0,...,1023}.
    uint16_t                                sequence_id;
    std::optional<srs_spatial_relation_pos> spatial_relation_info;

    bool operator==(const srs_pos_resource& rhs) const
    {
      return id == rhs.id && tx_comb == rhs.tx_comb && res_mapping == rhs.res_mapping &&
             freq_domain_pos == rhs.freq_domain_pos && freq_domain_shift == rhs.freq_domain_shift &&
             c_srs == rhs.c_srs && grp_or_seq_hop == rhs.grp_or_seq_hop && res_type == rhs.res_type &&
             periodicity_and_offset == rhs.periodicity_and_offset && slot_offset == rhs.slot_offset &&
             sequence_id == rhs.sequence_id && spatial_relation_info == rhs.spatial_relation_info;
    }
    bool operator!=(const srs_pos_resource& rhs) const { return !(rhs == *this); }
  };

  static_vector<srs_resource_set, srs_res_set_id::MAX_NOF_SRS_RES_SETS> srs_res_set_list;
  static_vector<srs_resource, srs_res_id::MAX_NOF_SRS_RES>              srs_res_list;
  static_vector<srs_resource_set, srs_res_set_id::MAX_NOF_SRS_RES_SETS> pos_srs_res_set_list;
  static_vector<srs_pos_resource, srs_pos_res_id::MAX_NOF_SRS_POS_RES>  pos_srs_res_list;
  /// Mapping to NR RRC: If true, the field is present in NR RRC indicating value disabled and UE applies the TPC
  /// command without accumulation (this applies to SRS when a separate closed loop is configured for SRS). If false,
  /// the field is absent in NR RRC and UE applies TPC commands via accumulation.
  bool is_tpc_accum_disabled{false};

  bool operator==(const srs_config& rhs) const
  {
    return srs_res_set_list == rhs.srs_res_set_list && srs_res_list == rhs.srs_res_list &&
           pos_srs_res_set_list == rhs.pos_srs_res_set_list && pos_srs_res_list == rhs.pos_srs_res_list &&
           is_tpc_accum_disabled == rhs.is_tpc_accum_disabled;
  }
  bool operator!=(const srs_config& rhs) const { return !(rhs == *this); }
};

} // namespace ocudu

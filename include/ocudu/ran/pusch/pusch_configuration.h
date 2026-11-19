// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/alpha.h"
#include "ocudu/ran/csi_rs/csi_rs_id.h"
#include "ocudu/ran/ssb/ssb_configuration.h"
#include <optional>
#include <variant>
#include <vector>

namespace ocudu {

enum p0_pusch_alphaset_id : uint8_t {
  MIN_P0_PUSCH_ALPHASET_ID   = 0,
  MAX_P0_PUSCH_ALPHASET_ID   = 29,
  MAX_NOF_P0_PUSCH_ALPHASETS = 30
};

/// \brief Used to configure the UE specific PUSCH parameters applicable to a particular BWP.
/// \remark See TS 38.331, PUSCH-Config.
struct pusch_config {
  struct pusch_power_control {
    struct p0_pusch_alphaset {
      p0_pusch_alphaset_id id;
      /// P0 value for PUSCH with grant (except msg3) in steps of 1dB. When the field is absent the UE applies the value
      /// 0. See TS 38.213, clause 7.1. Values {-16,..,15}.
      std::optional<int8_t> p0;
      /// alpha value for PUSCH with grant (except msg3). When the field is not set the UE applies the value 1. See
      /// TS 38.213, clause 7.1.
      alpha p0_pusch_alpha{alpha::not_set};

      bool operator==(const p0_pusch_alphaset& rhs) const
      {
        return id == rhs.id && p0 == rhs.p0 && p0_pusch_alpha == rhs.p0_pusch_alpha;
      }
      bool operator!=(const p0_pusch_alphaset& rhs) const { return !(rhs == *this); }
    };

    enum pusch_pathloss_ref_rs_id : uint8_t {
      MIN_PUSCH_PATHLOSS_REF_RS_ID  = 0,
      MAX_PUSCH_PATHLOSS_REF_RS_ID  = 3,
      MAX_NOF_PUSCH_PATHLOSS_REF_RS = 4
    };

    /// \brief Reference Signals (e.g. a CSI-RS config or a SS block) to be used for PUSCH path loss estimation.
    /// \remark See TS 38.213, clause 7.1 and TS 38.331, "PUSCH-PathlossReferenceRS".
    struct pusch_pathloss_ref_rs {
      pusch_pathloss_ref_rs_id                    id;
      std::variant<nzp_csi_rs_res_id_t, ssb_id_t> rs;

      bool operator==(const pusch_pathloss_ref_rs& rhs) const { return id == rhs.id && rs == rhs.rs; }
      bool operator!=(const pusch_pathloss_ref_rs& rhs) const { return !(rhs == *this); }
    };

    enum sri_pusch_pwr_ctrl_id : uint8_t {
      MIN_SRI_PUSCH_PWR_CTRL_ID  = 0,
      MAX_SRI_PUSCH_PWR_CTRL_ID  = 15,
      MAX_NOF_SRI_PUSCH_MAPPINGS = 16
    };

    /// \brief SRI-PUSCH-PowerControl elements.
    /// \remark See TS 38.331, "SRI-PUSCH-PowerControl".
    struct sri_pusch_pwr_ctrl {
      /// \brief The index of the closed power control loop associated with this SRI-PUSCH-PowerControl.
      enum class sri_pusch_closed_loop_index : unsigned { i0, i1 };

      /// The ID of this SRI-PUSCH-PowerControl configuration. It is used as the codepoint (payload) in the SRI DCI
      /// field.
      sri_pusch_pwr_ctrl_id id;
      /// The ID of PUSCH-PathlossReferenceRS as configured in the pathlossReferenceRSToAddModList in
      /// PUSCH-PowerControl.
      pusch_pathloss_ref_rs_id sri_pusch_pathloss_ref_rs_id;
      /// The ID of a P0-PUSCH-AlphaSet as configured in p0-AlphaSets in PUSCH-PowerControl.
      p0_pusch_alphaset_id        sri_p0_pusch_alphaset_id;
      sri_pusch_closed_loop_index closed_loop_idx;

      bool operator==(const sri_pusch_pwr_ctrl& rhs) const
      {
        return id == rhs.id && sri_pusch_pathloss_ref_rs_id == rhs.sri_pusch_pathloss_ref_rs_id &&
               sri_p0_pusch_alphaset_id == rhs.sri_p0_pusch_alphaset_id && closed_loop_idx == rhs.closed_loop_idx;
      }
      bool operator!=(const sri_pusch_pwr_ctrl& rhs) const { return !(rhs == *this); }
    };

    /// If enabled, UE applies TPC commands via accumulation. If not enabled, UE applies the TPC command without
    /// accumulation.
    /// Mapping to NR RRC: If true, the field is present in NR RRC indicating value disabled to UE. If false, the field
    /// is absent in NR RRC and TPC accumulation is enabled.
    bool is_tpc_accumulation_disabled{false};
    /// Dedicated alpha value for msg3 PUSCH. When the field is not set the UE applies the value 1.
    alpha msg3_alpha{alpha::not_set};
    /// P0 value for UL grant-free/SPS based PUSCH. Value in dBm. Only even values (step size 2) allowed. See TS 38.213,
    /// clause 7.1. Values {-202,..,24}.
    std::optional<int16_t> p0_nominal_without_grant;
    /// Configuration {p0-pusch, alpha} sets for PUSCH (except msg3), i.e. { {p0,alpha,index1}, {p0,alpha,index2},...}.
    /// When no set is configured, the UE uses the P0-nominal for msg3 PUSCH, P0-UE is set to 0 and alpha is set
    /// according to msg3-Alpha configured for msg3 PUSCH.
    static_vector<p0_pusch_alphaset, p0_pusch_alphaset_id::MAX_NOF_P0_PUSCH_ALPHASETS> p0_alphasets;
    /// Set of Reference Signals (e.g. a CSI-RS config or a SS block) to be used for PUSCH path loss estimation.
    static_vector<pusch_pathloss_ref_rs, pusch_pathloss_ref_rs_id::MAX_NOF_PUSCH_PATHLOSS_REF_RS> pathloss_ref_rs;
    /// A list of SRI-PUSCH-PowerControl elements among which one is selected by the SRI field in DCI (see TS 38.213,
    /// clause 7.1).
    static_vector<sri_pusch_pwr_ctrl, sri_pusch_pwr_ctrl_id::MAX_NOF_SRI_PUSCH_MAPPINGS> sri_pusch_mapping;

    // TODO: Remaining.

    bool operator==(const pusch_power_control& rhs) const
    {
      return is_tpc_accumulation_disabled == rhs.is_tpc_accumulation_disabled && msg3_alpha == rhs.msg3_alpha &&
             p0_nominal_without_grant == rhs.p0_nominal_without_grant && p0_alphasets == rhs.p0_alphasets &&
             pathloss_ref_rs == rhs.pathloss_ref_rs && sri_pusch_mapping == rhs.sri_pusch_mapping;
    }
    bool operator!=(const pusch_power_control& rhs) const { return !(rhs == *this); }
  };

  /// \brief Power control of the PUSCH. The other \c PUSCH-Config parameters are in the RRM structures.
  std::optional<pusch_power_control> pusch_pwr_ctrl;

  bool operator==(const pusch_config& rhs) const { return pusch_pwr_ctrl == rhs.pusch_pwr_ctrl; }
  bool operator!=(const pusch_config& rhs) const { return !(rhs == *this); }
};

} // namespace ocudu

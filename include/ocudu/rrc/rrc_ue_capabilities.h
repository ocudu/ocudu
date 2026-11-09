// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/adt/byte_buffer.h"
#include "ocudu/adt/static_vector.h"
#include <optional>
#include <vector>

namespace ocudu::ocucp {

/// Maximum number of RAT containers in a UE-CapabilityRAT-ContainerList (TS 38.331 section 6.2.2).
constexpr size_t MAX_NOF_UE_CAP_RAT_CONTAINERS = 8;

/// RAT type of a UE capability container (TS 38.331 section 5.6.1.3).
enum class rat_type_t { nr, eutra_nr, eutra, utra_fdd_v1610, nulltype };

/// \brief UE capability container for a single RAT (UE-CapabilityRAT-Container in TS 38.331 section 6.2.2).
struct rrc_ue_cap_rat_container_t {
  rat_type_t  rat_type = rat_type_t::nulltype;
  byte_buffer ue_cap_rat_container;
};

/// List of per-RAT UE capability containers (UE-CapabilityRAT-ContainerList in TS 38.331 section 6.2.2).
using rrc_ue_cap_rat_container_list_t = static_vector<rrc_ue_cap_rat_container_t, MAX_NOF_UE_CAP_RAT_CONTAINERS>;

/// RedCap bearer capabilities, as per TS 38.306, Sections 4.2.21.2 and 4.2.21.3.
struct rrc_redcap_ue_capabilities {
  /// UE supports up to 16 DRBs instead of the RedCap baseline of 8.
  bool support_of_16_drb = false;
  /// UE supports 18-bit PDCP sequence numbers for DRBs instead of only 12-bit sequence numbers.
  bool pdcp_long_sn_supported = false;
};

struct rrc_ue_capabilities_t {
  bool rrc_inactive_supported = false;

  // TS 38.306 Section 4.2.7.2 - CHO capabilities are reported per-band but the spec mandates that a UE sets each value
  // consistently across all bands within the same band group (FDD-FR1, TDD-FR1, TDD-FR2-1, TDD-FR2-2). A single boolean
  // is therefore sufficient: the flag is set to true as soon as any band advertises support.

  /// UE supports CHO including execution condition, candidate cell configuration, and up to 8 candidate cells.
  bool conditional_handover_supported = false;

  /// UE supports 2 trigger events for the same execution condition. Mandatory if condHandover-r16 is supported.
  bool conditional_handover_two_trigger_events_supported = false;

  /// UE supports Event A4 based CHO (CondEvent-A4 per TS 38.331). A UE supporting this shall also indicate
  /// condHandover-r16 for NTN bands and nonTerrestrialNetwork-r17 support.
  bool conditional_handover_event_a4_supported = false;

  /// UE supports location-based CHO (CondEvent-D1 per TS 38.331). A UE supporting this shall also indicate
  /// condHandover-r16 for NTN bands and nonTerrestrialNetwork-r17 support.
  bool conditional_handover_location_based_supported = false;

  /// UE supports time-based CHO (CondEvent-T1 per TS 38.331). A UE supporting this shall also indicate condHandover-r16
  /// for NTN bands and nonTerrestrialNetwork-r17 support.
  bool conditional_handover_time_based_supported = false;

  /// RedCap capabilities, present when supportOfRedCap-r17 is reported.
  std::optional<rrc_redcap_ue_capabilities> redcap;

  /// E-UTRA bands that the UE supports (supportedBandListEUTRA, TS 38.306 section 4.2.10).
  std::vector<uint16_t> supported_eutra_bands;
};

/// Decodes an NR capability container, as per TS 38.331, Section 6.3.3.
std::optional<rrc_ue_capabilities_t> decode_ue_nr_capabilities(const byte_buffer& container);

} // namespace ocudu::ocucp

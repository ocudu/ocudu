// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "srs_cell_rrm_policy.h"

namespace ocudu {

/// \brief Aperiodic SRS policy.
///
/// The UEs of the cell share the cell SRS resources. All the UEs use the same \c slotOffset (as per TS 38.331,
/// \c SRS-ResourceSet).
class srs_aperiodic_rrm_policy final : public srs_cell_rrm_policy
{
public:
  /// Computes the \c slotOffset of the cell from \c cell_cfg, which the policy does not keep.
  srs_aperiodic_rrm_policy(srs_policy_common common_, const ran_cell_config& cell_cfg);

  /// The SRS resources are allocated according to the following policy:
  /// - Allocate an SRS resource that has not been allocated to any UE.
  /// - If all SRS resources have been allocated to at least a UE, allocate the one that has been assigned to the
  /// smallest number of UEs.
  bool alloc(srs_config& ue_srs_cfg) override;

  void dealloc(const srs_config& ue_srs_cfg) override;

  /// Returns the maximum number of UEs, as several UEs share each aperiodic SRS resource.
  unsigned nof_free() const override { return MAX_NOF_DU_UES; }

private:
  // Number of UEs that use each cell resource ID.
  std::vector<unsigned> res_usage;
  // \c slotOffset of the aperiodic SRS resource set, as per TS 38.331, \c SRS-ResourceSet.
  unsigned slot_offset = 0;
};

} // namespace ocudu

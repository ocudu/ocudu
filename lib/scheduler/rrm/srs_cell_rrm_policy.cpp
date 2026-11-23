// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "srs_cell_rrm_policy.h"
#include "srs_cell_rrm_policy_aperiodic.h"
#include "srs_cell_rrm_policy_periodic.h"

using namespace ocudu;

namespace {

/// SRS policy of a cell without SRS.
class srs_disabled_rrm_policy final : public srs_cell_rrm_policy
{
public:
  // The UE gets no SRS resource.
  bool alloc(ue_srs_rrm_config& /* ue_srs */) override { return true; }

  void dealloc(const ue_srs_rrm_config& /* ue_srs */) override {}

  // SRS does not limit the number of UEs of the cell.
  unsigned nof_free() const override { return MAX_NOF_DU_UES; }
};

} // namespace

std::unique_ptr<srs_cell_rrm_policy>
ocudu::create_srs_cell_rrm_policy(const ran_cell_config& cell_cfg, const std::optional<cell_srs_rrm_config>& cell_srs)
{
  if (not cell_srs.has_value()) {
    return std::make_unique<srs_disabled_rrm_policy>();
  }
  switch (cell_srs->type) {
    case srs_type::periodic:
      return std::make_unique<srs_periodic_rrm_policy>(cell_srs.value(), cell_cfg);
    case srs_type::aperiodic:
      return std::make_unique<srs_aperiodic_rrm_policy>(cell_srs.value());
  }
  ocudu_assertion_failure("Invalid SRS type");
  return nullptr;
}

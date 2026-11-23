// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "srs_cell_rrm_policy_aperiodic.h"
#include "ocudu/adt/format.h"

using namespace ocudu;

srs_aperiodic_rrm_policy::srs_aperiodic_rrm_policy(const cell_srs_rrm_config& cell_srs) :
  res_usage(cell_srs.res.size(), 0U)
{
  ocudu_assert(cell_srs.type == srs_type::aperiodic, "Invalid SRS type");
  ocudu_assert(not res_usage.empty(), "No aperiodic SRS resource fits in the cell");
}

bool srs_aperiodic_rrm_policy::alloc(ue_srs_rrm_config& ue_srs)
{
  // Find the best resource ID this UE, according to the class policy.
  const auto opt_srs_res_it = std::min_element(res_usage.begin(), res_usage.end());
  ocudu_assert(opt_srs_res_it != res_usage.end(), "No SRS resource returned from a non-empty set");

  ue_srs.cell_res_id = static_cast<uint16_t>(std::distance(res_usage.begin(), opt_srs_res_it));

  // Update the counter of UEs using this resource.
  ++*opt_srs_res_it;

  return true;
}

void srs_aperiodic_rrm_policy::dealloc(const ue_srs_rrm_config& ue_srs)
{
  ocudu_assert(ue_srs.cell_res_id < res_usage.size() and res_usage[ue_srs.cell_res_id] != 0,
               "The usage counter of SRS resource ID={} is expected to be non-zero",
               ue_srs.cell_res_id);
  --res_usage[ue_srs.cell_res_id];
}

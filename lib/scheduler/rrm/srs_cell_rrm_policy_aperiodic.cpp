// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "srs_cell_rrm_policy_aperiodic.h"
#include "srs_resource_manager_helpers.h"
#include "ocudu/adt/format.h"
#include "ocudu/ran/srs/srs_constants.h"
#include "ocudu/scheduler/config/pusch_td_resource_indices.h"

using namespace ocudu;

srs_aperiodic_rrm_policy::srs_aperiodic_rrm_policy(srs_policy_common common_, const ran_cell_config& cell_cfg) :
  srs_cell_rrm_policy(std::move(common_)), res_usage(common.cell_srs_res_list.size(), 0U)
{
  ocudu_assert(cell_cfg.init_bwp.srs_cfg.has_value() and cell_cfg.init_bwp.srs_cfg->srs_type_enabled == srs_type::aperiodic,
               "Invalid SRS type");
  ocudu_assert(cell_cfg.ul_cfg_common.init_ul_bwp.pusch_cfg_common.has_value(),
               "The SRS aperiodic configuration generation requires PUSCH Config Common and PUCCH parameters");
  ocudu_assert(not res_usage.empty(), "No aperiodic SRS resource fits in the cell");

  slot_offset = srs_res_mng_details::compute_aperiodic_slot_offset(cell_cfg);
}

bool srs_aperiodic_rrm_policy::alloc(srs_config& ue_srs_cfg)
{
  // Find the best resource ID this UE, according to the class policy.
  const auto opt_srs_res_it = std::min_element(res_usage.begin(), res_usage.end());
  ocudu_assert(opt_srs_res_it != res_usage.end(), "No SRS resource returned from a non-empty set");
  const auto cell_res_id = static_cast<unsigned>(std::distance(res_usage.begin(), opt_srs_res_it));

  // Update the SRS configuration with the parameters that are specific to this resource and for this UE.
  auto& only_ue_srs_res = ue_srs_cfg.srs_res_list.front();
  fill_ue_srs_resource(only_ue_srs_res, get_du_srs_res(cell_res_id));

  auto& srs_res_set = ue_srs_cfg.srs_res_set_list.front();
  srs_res_set.p0    = common.p0;
  srs_res_set.id    = static_cast<srs_config::srs_res_set_id>(0);
  // [Implementation-defined] Only 1 SRS resource per set.
  srs_res_set.srs_res_id_list.front() = only_ue_srs_res.id.ue_res_id;
  auto& aperiodic_set_type = std::get<srs_config::srs_resource_set::aperiodic_resource_type>(srs_res_set.res_type);
  aperiodic_set_type.slot_offset.emplace(slot_offset);
  // We use the following map to activate the SRS sets (ref to Table 7.3.1.1.2-24, TS 38.212).
  // SRS resource set 0 -> aperiodic_srs_res_trigger 1.
  aperiodic_set_type.aperiodic_srs_res_trigger = static_cast<uint8_t>(srs_res_set.id) + 1U;

  // Update the counter of UEs using this resource.
  ++*opt_srs_res_it;

  return true;
}

void srs_aperiodic_rrm_policy::dealloc(const srs_config& ue_srs_cfg)
{
  for (const auto& srs_res : ue_srs_cfg.srs_res_list) {
    const unsigned res_id_to_deallocate = srs_res.id.cell_res_id;
    ocudu_assert(res_id_to_deallocate < res_usage.size() and res_usage[res_id_to_deallocate] != 0,
                 "The usage counter of SRS resource ID={} is expected to be non-zero",
                 res_id_to_deallocate);
    --res_usage[res_id_to_deallocate];
  }
}

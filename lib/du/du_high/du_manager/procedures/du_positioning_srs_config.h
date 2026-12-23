// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/positioning/common.h"
#include "ocudu/ran/srs/srs_constants.h"
#include "ocudu/scheduler/rrm/cell_rrm_config.h"
#include "ocudu/scheduler/rrm/srs_resource_builder.h"
#include "ocudu/scheduler/rrm/ue_rrm_config.h"
#include "ocudu/support/ocudu_assert.h"
#include <optional>

namespace ocudu::odu {

/// Builds the SRS resource set of a UE. The set has the resource of the UE, with the same time domain behavior.
inline srs_resource_set_t make_ue_srs_resource_set(const cell_srs_rrm_config& cell)
{
  srs_resource_set_t set;
  set.id = 0;
  set.srs_res_id_list.push_back(MIN_SRS_RES_ID);
  if (cell.type == srs_type::periodic) {
    set.res_type = srs_resource_set_t::periodic_type{};
  } else {
    set.res_type = srs_resource_set_t::aperiodic_type{.srs_res_trigger = srs_constants::APERIODIC_SRS_RES_TRIGGER,
                                                      .slot_offset     = cell.aperiodic_slot_offset};
  }
  return set;
}

/// \brief Builds the SRS configuration of a UE, with one SRS resource and one SRS resource set.
///
/// \param[in] cell SRS of the cell. Absent if the cell has no SRS. In that case, the configuration has the placeholder
/// resource.
/// \param[in] ue SRS resource of the UE. It is absent if and only if the cell has no SRS.
inline srs_config_t make_ue_srs_config_t(const std::optional<cell_srs_rrm_config>& cell,
                                         const std::optional<ue_srs_rrm_config>&   ue)
{
  ocudu_assert(cell.has_value() == ue.has_value(), "The UE has an SRS resource if and only if the cell has SRS");

  const cell_srs_rrm_config cell_cfg = cell.has_value() ? *cell : make_placeholder_cell_srs_rrm_config();

  srs_config_t cfg;
  cfg.srs_res_list.push_back(make_ue_srs_resource(cell_cfg, ue.value_or(ue_srs_rrm_config{})));
  cfg.srs_res_set_list.push_back(make_ue_srs_resource_set(cell_cfg));
  return cfg;
}

} // namespace ocudu::odu

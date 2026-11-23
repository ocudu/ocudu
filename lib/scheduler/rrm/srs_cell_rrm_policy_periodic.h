// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "srs_cell_rrm_policy.h"
#include "ocudu/scheduler/sched_consts.h"

namespace ocudu {

/// \brief Periodic SRS policy that maximizes the UL throughput.
///
/// The SRS resources are allocated with the objective to minimize the number of slots and symbols that contain the SRS
/// resources, to reduce as much as possible the slots and symbols resources taken from the PUSCH. The drawback of this
/// policy is that it can increase the inter-slot SRS interference among different UEs.
class srs_periodic_rrm_policy final : public srs_cell_rrm_policy
{
public:
  /// Builds the SRS resource and slot offset pairs of the cell from \c cell_cfg, which the policy does not keep.
  srs_periodic_rrm_policy(const cell_srs_rrm_config& cell_srs, const ran_cell_config& cell_cfg);

  /// The SRS resources are allocated according to the following policy:
  /// - Give priority to resources that are placed on partially-UL slots, first.
  /// - Then, give priority to SRS resources that is placed on the symbol interval (i.e, the symbols interval used by an
  /// SRS resource) closest to the end of the slot.
  /// - If a symbol interval on a particular slot is already used and not completely full, then give priority to this
  /// symbol interval over any other symbol intervals on the same or on different slots.
  bool alloc(ue_srs_rrm_config& ue_srs) override;

  void dealloc(const ue_srs_rrm_config& ue_srs) override;

  unsigned nof_free() const override { return res_offset_free_list.size(); }

private:
  using pair_res_id_offset = std::pair<unsigned, unsigned>;

  // Returns the best SRS resource ID and offset for a new UE, according to the policy defined in this class.
  std::vector<pair_res_id_offset>::const_iterator find_optimal_ue_srs_resource() const;

  // Checks if the SRS offset has SRS resources allocated in a symbol interval that can still host more.
  bool offset_interval_used_not_full(unsigned offset) const;

  // SRS resources of the cell, indexed by cell resource ID.
  const std::vector<cell_srs_resource> cell_res;
  // Free pairs of cell resource ID and slot offset.
  std::vector<pair_res_id_offset> res_offset_free_list;
  // Number of SRS resources allocated in each slot offset.
  std::vector<unsigned> slot_resource_cnt;
  // Period of the SRS resources of the UEs.
  const srs_periodicity srs_period;
  // TDD configuration of the cell. Empty for an FDD cell.
  const std::optional<tdd_ul_dl_config_common> tdd_cfg;
  // Number of SRS resources that fit in one symbol interval of a slot.
  unsigned nof_res_per_symb_interval = 0;
};

} // namespace ocudu

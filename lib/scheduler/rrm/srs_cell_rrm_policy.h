// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/scheduler/config/ran_cell_config.h"
#include "ocudu/scheduler/config/serving_cell_config.h"
#include "ocudu/scheduler/rrm/du_srs_resource.h"
#include <memory>
#include <vector>

namespace ocudu {

/// SRS parameters of a cell that every SRS policy uses, derived from the cell configuration when the cell is added.
struct srs_policy_common {
  /// Default UE SRS configuration of the cell.
  srs_config default_srs_cfg;
  /// \c transmissionComb size of the SRS resources, as per TS 38.331, \c SRS-Resource.
  tx_comb_size tx_comb = tx_comb_size::n4;
  /// \c c-SRS, as per TS 38.331, \c SRS-Resource.
  unsigned c_srs = 0;
  /// \c freqDomainShift, as per TS 38.331, \c SRS-Resource.
  unsigned freq_shift = 0;
  /// \c p0, as per TS 38.331, \c SRS-ResourceSet.
  int p0 = 0;
  /// SRS resources of the cell, indexed by cell resource ID.
  std::vector<du_srs_resource> cell_srs_res_list;
};

/// Builds the SRS parameters of a cell that do not depend on the SRS policy.
srs_policy_common make_srs_policy_common(const ran_cell_config& cell_cfg);

/// Allocation policy of the SRS resources of one cell.
class srs_cell_rrm_policy
{
public:
  explicit srs_cell_rrm_policy(srs_policy_common common_) : common(std::move(common_)) {}
  virtual ~srs_cell_rrm_policy() = default;

  srs_cell_rrm_policy(const srs_cell_rrm_policy&)            = delete;
  srs_cell_rrm_policy& operator=(const srs_cell_rrm_policy&) = delete;

  /// Returns the SRS parameters of the cell.
  const srs_policy_common& get_common() const { return common; }

  /// \brief Gives the UE an SRS resource of the cell.
  ///
  /// \c ue_srs_cfg holds the default SRS configuration of the cell on entry.
  /// \return false if the cell has no SRS resource left for the UE.
  virtual bool alloc(srs_config& ue_srs_cfg) = 0;

  /// Returns the SRS resources of the UE to the cell.
  virtual void dealloc(const srs_config& ue_srs_cfg) = 0;

  /// Returns the number of UEs that can still get an SRS resource in the cell.
  virtual unsigned nof_free() const = 0;

protected:
  /// Returns the DU SRS resource with the given cell resource ID.
  const du_srs_resource& get_du_srs_res(unsigned cell_res_id) const;

  /// Fills the parameters of a UE SRS resource that do not depend on the SRS policy.
  void fill_ue_srs_resource(srs_config::srs_resource& res_out, const du_srs_resource& du_res) const;

  /// SRS parameters of the cell.
  const srs_policy_common common;
};

/// Creates the SRS policy of the cell's SRS type.
std::unique_ptr<srs_cell_rrm_policy> create_srs_cell_rrm_policy(const ran_cell_config& cell_cfg);

} // namespace ocudu

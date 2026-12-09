// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

namespace ocudu {
namespace odu {

/// \brief Tracks conditional mobility state for a UE in the DU.
class du_ue_cond_mobility_manager
{
public:
  /// Marks that an Access Success is expected for this UE upon its access to the cell.
  void set_success_access_required();

  /// \brief Indicates whether Access Success is currently expected for this UE.
  bool is_success_access_required() const;

  /// \brief Handles the access of the UE to the cell, detected by a C-RNTI CE or by the first UL PDU after a CFRA.
  ///
  /// Returns true and clears the flag if an Access Success was pending for this UE.
  /// Returns false without modifying state if no Access Success was expected.
  bool handle_access_detected();

private:
  bool success_access_required = false;
};

} // namespace odu
} // namespace ocudu

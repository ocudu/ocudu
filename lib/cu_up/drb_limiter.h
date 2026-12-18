// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include <cstdint>

namespace ocudu::ocuup {

/// \brief Limits the number of DRBs of all UEs of the CU-UP.
///
/// The PDCP entity of a DRB reserves its whole TX and RX windows on creation, so the DRB count bounds the memory of
/// the CU-UP. Not thread-safe: the CU-UP strand serializes the creation and removal of the DRBs of all UEs.
class drb_limiter
{
public:
  explicit drb_limiter(uint32_t max_nof_drbs_) : max_nof_drbs(max_nof_drbs_) {}

  /// Counts a new DRB. Returns false if the CU-UP already holds the maximum number of DRBs.
  bool add_drb()
  {
    if (nof_drbs >= max_nof_drbs) {
      return false;
    }
    ++nof_drbs;
    return true;
  }

  /// Stops counting a removed DRB.
  void remove_drb() { --nof_drbs; }

  uint32_t get_nof_drbs() const { return nof_drbs; }
  uint32_t get_max_nof_drbs() const { return max_nof_drbs; }

private:
  const uint32_t max_nof_drbs;
  uint32_t       nof_drbs = 0;
};

} // namespace ocudu::ocuup

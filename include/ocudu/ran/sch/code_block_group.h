// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include <cstdint>

namespace ocudu {

/// Maximum number of Code Block Groups (CBGs) per transport block.
/// \remark See TS 38.331, "maxCodeBlockGroupsPerTransportBlock".
constexpr unsigned MAX_NOF_CBGS_PER_TB = 8;

/// \brief Maximum number of Code Block Groups (CBGs) per transport block.
///
/// Given by \c maxCodeBlockGroupsPerTransportBlock in TS 38.331, or \c no_cbgs if CBG-based transmission is not
/// configured.
enum class max_cbgs_per_tb : uint8_t { no_cbgs = 0, n2 = 2, n4 = 4, n6 = 6, n8 = 8 };

/// Converts a maximum number of CBGs per transport block to a string.
inline const char* format_as(max_cbgs_per_tb value)
{
  switch (value) {
    case max_cbgs_per_tb::no_cbgs:
      return "no-CBGs";
    case max_cbgs_per_tb::n2:
      return "n2";
    case max_cbgs_per_tb::n4:
      return "n4";
    case max_cbgs_per_tb::n6:
      return "n6";
    case max_cbgs_per_tb::n8:
      break;
  }
  return "n8";
}

} // namespace ocudu

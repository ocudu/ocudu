// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/harq_id.h"
#include "ocudu/ran/nr_band.h"
#include "ocudu/scheduler/rrm/ue_capability_summary.h"
#include <cstdint>
#include <optional>

namespace ocudu {
namespace odu {

/// Direction of a HARQ process.
enum class harq_direction : uint8_t { dl, ul };

/// \brief Gets the maximum number of HARQ processes that the UE reports for a band.
///
/// Only a UE that supports NTN reports it. For any other UE, the DU assumes the default value.
///
/// \return The reported value, or \c std::nullopt if the UE does not report it.
std::optional<unsigned>
get_ue_reported_max_nof_harqs(const std::optional<ue_capability_summary>& ue_caps, nr_band band, harq_direction dir);

/// Selects the maximum number of HARQ processes of a UE.
///
/// \param[in] cell_max Maximum number of HARQ processes of the cell.
/// \param[in] is_test_ue Whether the UE is the test mode UE, which uses the value of the cell.
/// \param[in] ue_reported_max Value that the UE reports. See \ref get_ue_reported_max_nof_harqs.
unsigned select_max_nof_harqs(unsigned cell_max, bool is_test_ue, std::optional<unsigned> ue_reported_max);

/// Selects the size of the HARQ process number field of the DCI of a UE. The parameters are the same as in \ref
/// select_max_nof_harqs.
harq_process_num_field_size
select_dci_harq_field_size(unsigned cell_max, bool is_test_ue, std::optional<unsigned> ue_reported_max);

} // namespace odu
} // namespace ocudu

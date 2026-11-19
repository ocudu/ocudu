// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "du_harq_selection.h"
#include "ocudu/ran/band_helper.h"
#include "ocudu/support/math/math_utils.h"
#include <algorithm>

using namespace ocudu;
using namespace odu;

std::optional<unsigned> odu::get_ue_reported_max_nof_harqs(const std::optional<ue_capability_summary>& ue_caps,
                                                           nr_band                                     band,
                                                           harq_direction                              dir)
{
  // UE capabilities not decoded yet, band info not available, or UE does not support NTN.
  if (not band_helper::is_ntn_band(band) or not ue_caps.has_value() or ue_caps->bands.count(band) == 0 or
      not ue_caps->ntn_supported) {
    return std::nullopt;
  }

  const ue_capability_summary::supported_band& band_caps = ue_caps->bands.at(band);
  return dir == harq_direction::dl ? band_caps.max_dl_harq_process_num : band_caps.max_ul_harq_process_num;
}

unsigned odu::select_max_nof_harqs(unsigned cell_max, bool is_test_ue, std::optional<unsigned> ue_reported_max)
{
  if (is_test_ue) {
    return cell_max;
  }
  return std::min(cell_max, ue_reported_max.value_or(ue_capability_summary::default_max_harq_process_num));
}

harq_process_num_field_size
odu::select_dci_harq_field_size(unsigned cell_max, bool is_test_ue, std::optional<unsigned> ue_reported_max)
{
  const unsigned default_size = log2_ceil(ue_capability_summary::default_max_harq_process_num);
  if (is_test_ue or not ue_reported_max.has_value()) {
    return to_harq_process_num_field_size(default_size);
  }
  return to_harq_process_num_field_size(
      std::max(std::min(log2_ceil(cell_max), log2_ceil(*ue_reported_max)), default_size));
}

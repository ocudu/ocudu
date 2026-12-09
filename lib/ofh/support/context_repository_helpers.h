// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "ocudu/ran/slot_point.h"
#include "ocudu/support/math/math_utils.h"
#include <algorithm>

namespace ocudu {
namespace ofh {

/// System frame number maximum value in the Open Fronthaul repositories.
constexpr unsigned SFN_MAX_VALUE = 1U << 8;

/// \brief Calculates the size of the repository using the given parameters.
///
/// This function will find the minimum divisible value of the maximum number of slots that Open Fronthaul supports.
constexpr unsigned calculate_repository_size(subcarrier_spacing scs, unsigned minimum_repo_size)
{
  for (unsigned nof_slots = SFN_MAX_VALUE * get_nof_slots_per_subframe(scs) * NOF_SUBFRAMES_PER_FRAME;
       nof_slots % minimum_repo_size != 0;
       ++minimum_repo_size) {
  }

  return minimum_repo_size;
}

/// \brief Calculates the minimum size of the repositories using the given parameters.
///
/// A context is added up to the maximum processing delay before its slot. The PRACH context of a slot is kept until the
/// PRACH reception window closes in the following slots, so the repository must not wrap around before that.
///
/// \param[in] max_processing_delay_slots Maximum processing delay in slots.
/// \param[in] prach_rx_window_end_symbol Last symbol of the PRACH reception window.
/// \param[in] nof_symbols_per_slot       Number of OFDM symbols per slot.
/// \return The minimum repository size in slots.
constexpr unsigned calculate_minimum_repository_size(unsigned max_processing_delay_slots,
                                                     unsigned prach_rx_window_end_symbol,
                                                     unsigned nof_symbols_per_slot)
{
  unsigned nof_prach_rx_window_slots = divide_ceil(prach_rx_window_end_symbol + 1, nof_symbols_per_slot);
  return std::max(max_processing_delay_slots * 4, max_processing_delay_slots + nof_prach_rx_window_slots + 1);
}

/// Calculates the repository local index for the given slot and repository size.
constexpr unsigned calculate_repository_index(slot_point slot, unsigned repo_size)
{
  slot_point entry_slot(slot.numerology(), slot.sfn() % SFN_MAX_VALUE, slot.slot_index());
  return entry_slot.system_slot() % repo_size;
}

} // namespace ofh
} // namespace ocudu

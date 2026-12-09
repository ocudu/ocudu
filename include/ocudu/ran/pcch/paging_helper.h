// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/time/radio_frame.h"
#include "ocudu/support/math/bit_ops.h"
#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>

namespace ocudu {
namespace paging_helper {

namespace detail {

/// Helper to compute GF(2) polynomial division remainder.
inline uint64_t gf2_mod(uint64_t D, uint64_t N)
{
  const uint64_t n_msb1 = find_first_msb_one(N);
  for (uint64_t d_msb1 = find_first_msb_one(D); D && d_msb1 >= n_msb1; d_msb1 = find_first_msb_one(D)) {
    uint64_t shift = d_msb1 - n_msb1;
    D ^= (N << shift);
  }
  return D;
}

/// Computes Hashed ID as per TS 38.304, clause 7.4.
inline uint32_t compute_hashed_ID(uint64_t tmsi48)
{
  constexpr static uint64_t Y1     = 0xc704dd7bU;
  constexpr static uint64_t crc32c = 0x104c11db7U;
  const uint64_t            Y3     = (tmsi48 & (mask_lsb_ones<uint64_t>(32))) << static_cast<uint64_t>(32U);
  // 1<<32 + 1<<26 + 1<<23 + ... + 1.
  const uint64_t Y2 = gf2_mod(Y3, crc32c);
  // Ones complement of the sum (modulo 2) of Y1 and Y2.
  return static_cast<uint32_t>((~(Y1 ^ Y2)) & mask_lsb_ones<uint64_t>(32U));
}

} // namespace detail

/// Compute UE_ID_H according to TS 38.304, 7.4.
/// \param[in] tmsi48 5G-S-TMSI of 48 bits.
/// \return Value of UE_ID_H which contains the 13 MSBs of the Hashed ID.
inline uint32_t compute_UE_ID_H(uint64_t tmsi48)
{
  return detail::compute_hashed_ID(tmsi48) >> (32U - 13U);
}

/// Converts an eDRX cycle in hyperframes to radio frames.
inline radio_frames edrx_cycle_to_radio_frames(float edrx_cycle_hf)
{
  return radio_frames{static_cast<int64_t>(std::round(edrx_cycle_hf * radio_frame_constants::NOF_SFNS))};
}

/// Converts a PTW in multiples of 1.28 s to radio frames.
inline constexpr radio_frames edrx_ptw_to_radio_frames(uint8_t ptw_len)
{
  return std::chrono::duration_cast<radio_frames>(ptw_len * std::chrono::milliseconds{1280});
}

/// Returns true if the PTW is valid for the eDRX cycle, as per TS 38.304, Section 7.4.
inline constexpr bool is_edrx_ptw_valid(radio_frames cycle_idle, std::optional<radio_frames> ptw_len)
{
  return cycle_idle <= hyper_frames{1} or ptw_len.has_value();
}

} // namespace paging_helper
} // namespace ocudu

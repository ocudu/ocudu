// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// \brief NEON support for LDPC.
///
/// Builds upon \ref simd_support.h and specializes functions and templates for NEON registers.

#pragma once

#include "simd_support.h"

namespace ocudu {

namespace detail {

template <typename simdWrapper, typename storageType>
simd128_type simd_span<simdWrapper, storageType>::get_at(help_type<simd128_wrapper> /**/, unsigned pos) const
{
  ocudu_assert(pos < view_length, "Index {} out of bound.", pos);
  return vld1q_s8(array_ptr + pos * NEON_SIZE_BYTE);
}

template <typename simdWrapper, typename storageType>
void simd_span<simdWrapper, storageType>::set_at(unsigned pos, simd128_type val)
{
  ocudu_assert(pos < view_length, "Index {} out of bound.", pos);
  vst1q_s8(array_ptr + pos * NEON_SIZE_BYTE, val);
}

} // namespace detail

namespace neon {

using neon_span       = detail::simd_span<detail::simd128_wrapper, int8_t>;
using neon_const_span = detail::simd_span<detail::simd128_wrapper, const int8_t>;

} // namespace neon
} // namespace ocudu

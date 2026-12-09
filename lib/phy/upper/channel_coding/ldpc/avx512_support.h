// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// \brief AVX512 support for LDPC.
///
/// Builds upon \ref simd_support.h and specializes functions and templates for AVX512 registers.

#pragma once

#include "avx2_support.h"

namespace ocudu {

namespace detail {

template <typename simdWrapper, typename storageType>
simd512_type simd_span<simdWrapper, storageType>::get_at(help_type<simd512_wrapper> /**/, unsigned pos) const
{
  ocudu_assert(pos < view_length, "Index {} out of bound.", pos);
  return _mm512_loadu_si512(reinterpret_cast<const __m512i*>(array_ptr) + pos);
}

template <typename simdWrapper, typename storageType>
void simd_span<simdWrapper, storageType>::set_at(unsigned pos, simd512_type val)
{
  static_assert(SIMD_SIZE_BYTE == AVX512_SIZE_BYTE, "Cannot set an AVX2 vector with an AVX512 vector.");
  ocudu_assert(pos < view_length, "Index {} out of bound.", pos);
  _mm512_storeu_si512(reinterpret_cast<__m512i*>(array_ptr) + pos, val);
}

} // namespace detail

namespace mm512 {

using avx512_span       = detail::simd_span<detail::simd512_wrapper, int8_t>;
using avx512_const_span = detail::simd_span<detail::simd512_wrapper, const int8_t>;

} // namespace mm512
} // namespace ocudu

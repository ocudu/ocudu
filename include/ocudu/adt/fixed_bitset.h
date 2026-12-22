// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "ocudu/adt/detail/bitset_base.h"
#include "ocudu/support/ocudu_assert.h"
#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <type_traits>

namespace ocudu {

/// \brief Represents a bitset with a compile-time fixed size of N bits.
///
/// Contrary to \c bounded_bitset, this class does not store the current bitset size, which is always equal to N.
///
/// \tparam N Size of the bitset in number of bits.
/// \tparam LowestInfoBitIsMSB Bit index order in memory. If set to (false / true), the bit index 0 (Lowest Information
/// Bit) corresponds to either the LSB or MSB of the bitset. Note that this argument has an effect on the underlying
/// bitset memory layout.
template <size_t N, bool LowestInfoBitIsMSB = false>
class fixed_size_bitset : public detail::bitset_crtp<fixed_size_bitset<N, LowestInfoBitIsMSB>, N, LowestInfoBitIsMSB>
{
  using base_t = detail::bitset_crtp<fixed_size_bitset<N, LowestInfoBitIsMSB>, N, LowestInfoBitIsMSB>;

public:
  using base_t::bit_order;
  using base_t::bits_per_word;
  using base_t::empty;
  using base_t::max_size;

  constexpr fixed_size_bitset() = default;

  /// \brief Constructs a bitset using iterators.
  ///
  /// The iterator range must hold exactly N elements, which are mapped one to one starting from begin.
  ///
  /// \tparam Iterator Boolean forward iterator type.
  /// \param[in] begin Begin iterator.
  /// \param[in] end End iterator.
  template <typename Iterator,
            std::enable_if_t<std::is_convertible_v<typename std::iterator_traits<Iterator>::value_type, bool> and
                                 std::is_base_of_v<std::forward_iterator_tag,
                                                   typename std::iterator_traits<Iterator>::iterator_category>,
                             int> = 0>
  constexpr fixed_size_bitset(Iterator begin, Iterator end)
  {
    report_fatal_error_if_not(static_cast<size_t>(std::distance(begin, end)) == N,
                              "ERROR: the fixed_size_bitset iterator range must hold exactly '{}' elements",
                              N);
    this->assign_bits_(begin);
  }

  /// \brief Constructs a bitset from an initializer list.
  ///
  /// The initializer list must hold exactly N elements, which are mapped one to one.
  ///
  /// \param[in] values Boolean initializer list.
  constexpr fixed_size_bitset(std::initializer_list<bool> values) noexcept :
    fixed_size_bitset(values.begin(), values.end())
  {
  }

  /// Size of the fixed_size_bitset in bits.
  static constexpr size_t size() noexcept { return N; }
};

} // namespace ocudu

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "ocudu/adt/detail/bitset_base.h"
#include "ocudu/support/math/bit_ops.h"
#include "ocudu/support/ocudu_assert.h"
#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <type_traits>

namespace ocudu {

namespace detail {

struct default_bounded_bitset_tag {};

} // namespace detail

/// \brief Represents a dynamically-sized bitset with an upper bound capacity of N bits.
///
/// The bounded_bitset is represented internally via an array of uint64_t, with each integer storing a bitmap.
/// This class also offers many standard logic manipulation methods, like ::any(), operators &=, &, |=, |, etc. and
/// utility methods to convert the bitset into strings or integers.
///
/// Depending on the passed \c LowestInfoBitIsMSB template argument, this class can represent the bits of the bitset in
/// different orders. E.g.
///
/// bounded_bitset<6, false> a(5); // Bitset of 5 bits. LSB is Lowest Information Bit (bit 0).
/// a.set(1);
/// assert(a.to_uint64() == 0b00010);
/// bounded_bitset<6, true> b(5); // Bitset of 5 bits. MSB is Lowest Information Bit (bit 0).
/// b.set(1);
/// assert(b.to_uint64() == 0b01000);
///
/// The \c LowestInfoBitIsMSB template argument also affects the default string representation of the bitset. E.g.
/// fmt::print("{:b}", a); // prints "00010".
/// fmt::print("{:x}", a); // prints "2".
/// fmt::print("{:b}", b); // prints "01000".
/// fmt::print("{:x}", b); // prints "8".
///
/// However, it does not affect the information bit position string representation, e.g.
/// fmt::print("{:n}", a); // prints "0".
/// fmt::print("{:n}", b); // prints "1".
///
/// \tparam N Upper bound for bitset size in number of bits.
/// \tparam LowestInfoBitIsMSB Bit index order in memory. If set to (false / true), the bit index 0 (Lowest Information
/// Bit) corresponds to either the LSB or MSB of the bitset. Note that this argument has an effect on the underlying
/// bitset memory layout.
/// \tparam Tag Distinguishes otherwise identical bitset types, so that they cannot be mixed by accident.
template <size_t N, bool LowestInfoBitIsMSB = false, typename Tag = detail::default_bounded_bitset_tag>
class bounded_bitset : public detail::bitset_crtp<bounded_bitset<N, LowestInfoBitIsMSB, Tag>, N, LowestInfoBitIsMSB>
{
  using word_t = bitset_detail::word_type;
  using base_t = detail::bitset_crtp<bounded_bitset<N, LowestInfoBitIsMSB, Tag>, N, LowestInfoBitIsMSB>;

public:
  using base_t::bit_order;
  using base_t::bits_per_word;
  using base_t::empty;
  using base_t::max_size;

  constexpr bounded_bitset() = default;

  /// Constructs a bitset of \c cur_size_ bits, all set to zero.
  constexpr explicit bounded_bitset(size_t cur_size_) noexcept : cur_size(cur_size_)
  {
    report_fatal_error_if_not(
        cur_size_ <= max_size(), "ERROR: size='{}' exceeds bitset capacity='{}'", cur_size_, max_size());
  }

  /// \brief Constructs a bitset using iterators.
  ///
  /// The constructed bitset size is equal to <tt> std::distance(begin, end) </tt>. The values in the range are mapped
  /// one to one starting from begin.
  ///
  /// \tparam Iterator Boolean iterator type.
  /// \param[in] begin Begin iterator.
  /// \param[in] end End iterator.
  template <typename Iterator,
            std::enable_if_t<std::is_convertible_v<typename std::iterator_traits<Iterator>::value_type, bool>, int> = 0>
  constexpr bounded_bitset(Iterator begin, Iterator end)
  {
    resize(std::distance(begin, end));
    for (size_t count = 0; count != cur_size; ++count, ++begin) {
      this->set_(count, *begin);
    }
  }

  /// \brief Constructs a bitset from an initializer list.
  ///
  /// The constructed bitset size is equal to \c values size. The values in the list are mapped one to one.
  ///
  /// \param[in] values Boolean initializer list.
  constexpr bounded_bitset(std::initializer_list<bool> values) noexcept : bounded_bitset(values.begin(), values.end())
  {
  }

  /// Current size of the bounded_bitset in bits.
  OCUDU_FORCE_INLINE constexpr size_t size() const noexcept { return cur_size; }

  /// Converts to a bitset type that differs only in its tag.
  template <typename BoundedBitSet>
  constexpr BoundedBitSet convert_to() const noexcept
  {
    static_assert(BoundedBitSet::max_size() == max_size() and BoundedBitSet::bit_order() == bit_order(),
                  "Conversion only supported for same N and LowestInfoBitIsMSB");
    BoundedBitSet ret(size());
    ret.buffer = this->buffer;
    return ret;
  }

  /// \brief Resize of the bounded_bitset. If <tt> new_size > max_size() </tt>, an assertion is triggered. The newly
  /// created bits are set to zero.
  constexpr void resize(size_t new_size) noexcept
  {
    if (new_size == cur_size) {
      return;
    }
    report_fatal_error_if_not(
        new_size <= max_size(), "ERROR: new size='{}' exceeds bitset capacity='{}'", new_size, max_size());
    const size_t prev_size = size();
    cur_size               = new_size;
    if (new_size < prev_size) {
      // Shrinking case. Need to sanitize removed bits.
      this->sanitize_();
      // Note: the clamping to the buffer capacity is redundant (prev_size <= max_size() always holds), but it lets the
      // compiler statically bound the loop and avoid a spurious -Warray-bounds.
      const size_t prev_nof_words = std::min(bitset_detail::nof_words(prev_size), base_t::max_nof_words_());
      const size_t new_nof_words  = bitset_detail::nof_words(new_size);
      for (size_t i = new_nof_words; i < prev_nof_words; ++i) {
        this->buffer[i] = static_cast<word_t>(0);
      }
    }
  }

  /// \brief Appends a bit with value \c val to the set.
  ///
  /// Assertion is triggered if the resultant size exceeds the maximum size of the bitset.
  constexpr void push_back(bool val) noexcept
  {
    const size_t bitpos = size();
    resize(bitpos + 1);
    this->set_(bitpos, val);
  }

  /// \brief Appends \c nof_bits bits to the set.
  ///
  /// The least \c nof_bits significant bits of \c val are appended to the set, starting from the most significant bit
  /// and finishing with the least significant bit.
  ///
  /// Assertion is triggered if \c nof_bits exceeds the width of \c Integer or if the resultant size exceeds the maximum
  /// size of the bitset.
  template <typename Integer>
  void push_back(Integer val, size_t nof_bits) noexcept
  {
    static_assert(std::is_unsigned_v<Integer>, "push_back only works for unsigned integers");
    ocudu_assert(nof_bits <= std::numeric_limits<Integer>::digits,
                 "The number of bits (i.e., {}) exceeds the source bit-width (i.e., {}).",
                 nof_bits,
                 std::numeric_limits<Integer>::digits);
    const size_t bitpos = size();
    resize(bitpos + nof_bits);
    for (unsigned bit_index = 0; bit_index != nof_bits; ++bit_index) {
      this->set_(bitpos + bit_index, (val >> (nof_bits - 1 - bit_index)) & 1U);
    }
  }

  /// \brief Kronecker product of the bitset with another bitset.
  ///
  /// Expands the bitset by a factor of \c other.size() replacing every \c true bit with the contents of \c other and
  /// every \c false bit with \c other.size() \c false bits.
  ///
  /// \tparam Factor    Capacity of \c other, upper bound of the expansion factor.
  /// \param[in] other  Bitset used for expansion.
  /// \return The result of the bitset product.
  /// \remark The current implementation supports only a bitset containing one word.
  template <size_t Factor>
  bounded_bitset<Factor * N> kronecker_product(const bounded_bitset<Factor>& other) const noexcept
  {
    static_assert(Factor <= bits_per_word,
                  "The current algorithm does not support a filter containing more than one word.");

    const size_t               stride = other.size();
    bounded_bitset<Factor * N> result(size() * stride);

    if (other.all() and this->is_contiguous(true)) {
      const int lowest = this->find_lowest(true);
      if (lowest >= 0) {
        result.fill(lowest * stride, (this->find_highest(true) + 1) * stride);
      }
    } else {
      const word_t pattern = other.buffer[0];
      this->for_each(0, size(), [&result, stride, pattern](size_t bit_index) {
        const size_t bitpos     = bit_index * stride;
        const size_t word_index = bitpos / bits_per_word;
        const size_t bit_offset = bitpos % bits_per_word;
        result.buffer[word_index] |= pattern << bit_offset;
        if (bit_offset != 0 and bit_offset + stride > bits_per_word) {
          result.buffer[word_index + 1] |= pattern >> (bits_per_word - bit_offset);
        }
      });
    }

    ocudu_assert(this->count() * other.count() == result.count(),
                 "The resultant number of ones is not consistent with inputs. It expected {} but got {}.",
                 this->count() * other.count(),
                 result.count());
    return result;
  }

  /// \brief Returns bounded_bitset<> that represents a slice or subview of the original bounded_bitset. Unless
  /// specified with \c N2 and \c NewTag, the returned slice has the same capacity and tag as this bitset.
  ///
  /// \param[in] startpos The bit index where the subview starts.
  /// \param[in] endpos The bit index where the subview stops.
  /// \remark An assertion is triggered if <tt>[startpos, endpos)</tt> is not within the bitset.
  template <size_t N2 = N, typename NewTag = Tag>
  bounded_bitset<N2, LowestInfoBitIsMSB, NewTag> slice(size_t startpos, size_t endpos) const noexcept
  {
    this->assert_range_bounds_(startpos, endpos);
    bounded_bitset<N2, LowestInfoBitIsMSB, NewTag> sliced(endpos - startpos);
    const size_t                                   start_word = startpos / bits_per_word;
    const size_t                                   start_mod  = startpos % bits_per_word;
    const size_t                                   nwords     = this->nof_words_();

    for (size_t i = 0, sl_nw = sliced.nof_words_(); i != sl_nw; ++i) {
      sliced.buffer[i] = shift_down_(this->buffer[i + start_word], start_mod);
      if (start_mod != 0 and i + start_word + 1 < nwords) {
        sliced.buffer[i] |= shift_up_(this->buffer[i + start_word + 1], bits_per_word - start_mod);
      }
    }
    sliced.sanitize_();
    return sliced;
  }

  /// \brief Returns bounded_bitset<> of size \c new_size where bit \c i of this bitset is placed at position
  /// <tt>offset + i</tt>. Bits shifted beyond \c new_size are discarded.
  ///
  /// \param[in] offset Position of the first bit of this bitset in the returned bitset.
  /// \param[in] new_size Size of the returned bitset.
  /// \remark \c new_size must not exceed \c N2. Neither \c new_size nor \c offset is constrained by the size of this
  /// bitset. If <tt>offset >= new_size</tt>, the returned bitset has no bits set.
  template <size_t N2 = N, typename NewTag = Tag>
  bounded_bitset<N2, LowestInfoBitIsMSB, NewTag> shifted(size_t offset, size_t new_size) const noexcept
  {
    bounded_bitset<N2, LowestInfoBitIsMSB, NewTag> result(new_size);
    const size_t                                   word_offset = offset / bits_per_word;
    const size_t                                   bit_offset  = offset % bits_per_word;
    const size_t                                   res_nwords  = result.nof_words_();

    for (size_t i = 0, nw = this->nof_words_(); i != nw and i + word_offset < res_nwords; ++i) {
      // A word of this bitset spans two words of the result.
      result.buffer[i + word_offset] |= shift_up_(this->buffer[i], bit_offset);
      if (bit_offset != 0 and i + word_offset + 1 < res_nwords) {
        result.buffer[i + word_offset + 1] |= shift_down_(this->buffer[i], bits_per_word - bit_offset);
      }
    }
    result.sanitize_();
    return result;
  }

private:
  template <size_t N2, bool LowestInfoBitIsMSB2, typename Tag2>
  friend class bounded_bitset;

  // Moves the bits of a word towards lower bit indexes by n < bits_per_word positions.
  static constexpr word_t shift_down_(word_t word, size_t n) noexcept
  {
    if constexpr (LowestInfoBitIsMSB) {
      return word << n;
    } else {
      return word >> n;
    }
  }

  // Moves the bits of a word towards higher bit indexes by n < bits_per_word positions.
  static constexpr word_t shift_up_(word_t word, size_t n) noexcept
  {
    if constexpr (LowestInfoBitIsMSB) {
      return word >> n;
    } else {
      return word << n;
    }
  }

  /// Current size of the bitset in bits.
  size_t cur_size = 0;
};

/// \brief Flip bits from left to right.
/// \return new bounded_bitset that results from the fliplr operation.
template <size_t N, bool LowestInfoBitIsMSB, typename Tag>
inline bounded_bitset<N, LowestInfoBitIsMSB, Tag>
fliplr(const bounded_bitset<N, LowestInfoBitIsMSB, Tag>& other) noexcept
{
  const size_t                               size = other.size();
  bounded_bitset<N, LowestInfoBitIsMSB, Tag> ret(size);
  for (int pos = other.find_lowest(0, size, true); pos >= 0; pos = other.find_lowest(pos + 1, size, true)) {
    ret.set(size - 1 - pos);
  }
  return ret;
}

/// Iterate over bits set to 1 in the bitset, from begin() until \c predicate returns true.
/// \return The position of the first bit for which \c predicate returns true, or -1 if no such bit exists.
template <size_t N, bool LowestInfoBitIsMSB, typename Tag, typename FindPred>
int find_first(const bounded_bitset<N, LowestInfoBitIsMSB, Tag>& bitset, FindPred&& predicate)
{
  const size_t end = bitset.size();
  for (int pos = bitset.find_lowest(0, end, true); pos >= 0; pos = bitset.find_lowest(pos + 1, end, true)) {
    if (predicate(static_cast<size_t>(pos))) {
      return pos;
    }
  }
  return -1;
}

/// \brief Divides a bitset of size "S" into "M" smaller bitsets, where each bitset has length "L=S/M". A bitwise-or
/// operation is performed across bitsets. At the end, a slice with an offset "O" and length "K" is taken from the
/// bitset of length "L" that resulted from the bitwise-or operation.
/// This operation is equivalent to reshaping an array of bits of size "S" into a matrix of dimensions "(M, L)" and
/// applying an "or" operation across all bits of each column. The resulting array of "L" bits, is then sliced with
/// an offset "O" and length "K".
/// The operation asserts if "L == 0" or "S % L != 0".
/// E.g. Consider the bitset 1000 0100 0000 1001 (S=16), L=4, O=1, K=2. This function performs the following steps:
/// 1. Break the bitset into M=S/L=4 parts: {1000, 0100, 0000, 1001}.
/// 2. Bitwise-or all the M parts: 1101.
/// 3. Slice the bitset obtained in 2. with offset O=1 and slice length K=2: 10.
///
/// \tparam N2 maximum bitset size for returned bitset.
/// \param[in] other original bitset of length "S".
/// \param[in] fold_length length of each folded bitset "L".
/// \param[in] slice_offset offset from where to slice each fold "O".
/// \param[in] slice_length length of the slice taken from each fold "K".
/// \return bitset of size slice_length with the or-accumulated folds.
template <size_t N2, size_t N, bool LowestInfoBitIsMSB, typename Tag>
inline bounded_bitset<N2, LowestInfoBitIsMSB, Tag>
fold_and_accumulate(const bounded_bitset<N, LowestInfoBitIsMSB, Tag>& other,
                    size_t                                            fold_length,
                    size_t                                            slice_offset,
                    size_t                                            slice_length) noexcept
{
  ocudu_assert(fold_length != 0 and other.size() % fold_length == 0,
               "Invalid fold length={} for bitset of size={}",
               fold_length,
               other.size());
  ocudu_assert(slice_offset + slice_length <= fold_length,
               "Slice [{}, {}) exceeds fold length={}",
               slice_offset,
               slice_offset + slice_length,
               fold_length);
  bounded_bitset<N2, LowestInfoBitIsMSB, Tag> ret(slice_length);
  if (fold_length == 0) {
    return ret;
  }
  for (size_t i = 0; i != other.size(); i += fold_length) {
    ret |= other.template slice<N2>(i + slice_offset, i + slice_offset + slice_length);
  }
  return ret;
}

/// \brief Performs the fold and accumulate operation, but without slicing at the end.
///
/// \tparam N2 maximum bitset size for returned bitset.
/// \param[in] other original bitset from where folds are generated.
/// \param[in] fold_length length of each fold bitset.
/// \return bitset of size fold_length with the accumulated folds.
template <size_t N2, size_t N, bool LowestInfoBitIsMSB, typename Tag>
inline bounded_bitset<N2, LowestInfoBitIsMSB, Tag>
fold_and_accumulate(const bounded_bitset<N, LowestInfoBitIsMSB, Tag>& other, size_t fold_length) noexcept
{
  return fold_and_accumulate<N2>(other, fold_length, 0, fold_length);
}

/// \brief Executes a function for all \c true (or all \c false) intervals in the given bitset interval.
///
/// The method calls \c function for each interval, passing the first and last bit positions of the interval.
///
/// \param[in] startpos Smallest bit index considered for the function execution (included).
/// \param[in] endpos   Largest bit index considered for the function execution (excluded).
/// \param[in] function Function to execute - the signature should be compatible with <tt>void ()(size_t,size_t)</tt>.
/// \param[in] value    Bit value that triggers the function execution.
template <size_t N, bool LowestInfoBitIsMSB, typename Tag, class Func>
void for_each_interval(const bounded_bitset<N, LowestInfoBitIsMSB, Tag>& bitset,
                       size_t                                            startpos,
                       size_t                                            endpos,
                       Func&&                                            function,
                       bool                                              value = true)
{
  detail::for_each_bitset_interval(bitset, startpos, endpos, std::forward<Func>(function), value);
}

/// Executes a function for all \c true (or all \c false) intervals in the given bitset.
template <size_t N, bool LowestInfoBitIsMSB, typename Tag, class Func>
void for_each_interval(const bounded_bitset<N, LowestInfoBitIsMSB, Tag>& bitset, Func&& function, bool value = true)
{
  for_each_interval(bitset, 0, bitset.size(), std::forward<Func>(function), value);
}

/// Converts a list of bit positions to a bounded_bitset.
template <size_t N,
          bool   LowestInfoBitIsMSB = false,
          typename Tag              = detail::default_bounded_bitset_tag,
          typename RangeType>
bounded_bitset<N, LowestInfoBitIsMSB, Tag> bit_positions_to_bitset(const RangeType& bit_positions)
{
  bounded_bitset<N, LowestInfoBitIsMSB, Tag> result(N);
  int                                        max_pos = -1;
  for (const auto& pos : bit_positions) {
    result.set(static_cast<size_t>(pos));
    max_pos = std::max(max_pos, static_cast<int>(pos));
  }
  result.resize(max_pos + 1);
  return result;
}

} // namespace ocudu

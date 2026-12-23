// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "ocudu/adt/span.h"
#include "ocudu/adt/static_vector.h"
#include "ocudu/support/math/bit_ops.h"
#include "ocudu/support/ocudu_assert.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

namespace ocudu {

namespace bitset_detail {

/// Integer type of a single word of a bitset.
using word_type = uint64_t;

/// Number of bits held by a single word of a bitset, regardless of its template parameters.
inline constexpr size_t bits_per_word = 8U * sizeof(word_type);

/// Number of words required to hold \c size bits.
OCUDU_FORCE_INLINE constexpr size_t nof_words(size_t size) noexcept
{
  return (size + bits_per_word - 1) / bits_per_word;
}

/// Asserts that \c pos is a valid bit index of a bitset of size \c size.
constexpr void assert_within_bounds(size_t pos, size_t size) noexcept
{
  ocudu_assert(pos < size, "ERROR: index='{}' is out-of-bounds for bitset of size='{}'", pos, size);
}

/// Asserts that ['startpos', 'endpos') is a valid bit index range of a bitset of size \c size.
constexpr void assert_range_bounds(size_t startpos, size_t endpos, size_t size) noexcept
{
  ocudu_assert(startpos <= endpos and endpos <= size,
               "ERROR: range ['{}', '{}') out-of-bounds for bitset of size='{}'",
               startpos,
               endpos,
               size);
}

/// Information bit position, within its word, of the lowest information bit set in the non-zero word \c w.
template <bool LowestInfoBitIsMSB>
OCUDU_FORCE_INLINE unsigned first_info_bit(word_type w) noexcept
{
  if constexpr (LowestInfoBitIsMSB) {
    return bits_per_word - 1 - static_cast<unsigned>(find_first_msb_one(w));
  } else {
    return static_cast<unsigned>(find_first_lsb_one(w));
  }
}

/// Information bit position, within its word, of the highest information bit set in the non-zero word \c w.
template <bool LowestInfoBitIsMSB>
OCUDU_FORCE_INLINE unsigned last_info_bit(word_type w) noexcept
{
  if constexpr (LowestInfoBitIsMSB) {
    return bits_per_word - 1 - static_cast<unsigned>(find_first_lsb_one(w));
  } else {
    return static_cast<unsigned>(find_first_msb_one(w));
  }
}

/// Clears the lowest information bit set in the non-zero word \c w.
template <bool LowestInfoBitIsMSB>
OCUDU_FORCE_INLINE word_type clear_first_info_bit(word_type w) noexcept
{
  if constexpr (LowestInfoBitIsMSB) {
    return w ^ (static_cast<word_type>(1U) << find_first_msb_one(w));
  } else {
    return w & (w - 1);
  }
}

/// Mask of the bits of a word at information bit positions equal to or higher than \c pos < bits_per_word.
template <bool LowestInfoBitIsMSB>
constexpr word_type info_bits_from(size_t pos) noexcept
{
  if constexpr (LowestInfoBitIsMSB) {
    return mask_msb_zeros<word_type>(pos);
  } else {
    return mask_lsb_zeros<word_type>(pos);
  }
}

/// Mask of the bits of a word at information bit positions lower than \c pos <= bits_per_word.
template <bool LowestInfoBitIsMSB>
constexpr word_type info_bits_below(size_t pos) noexcept
{
  if constexpr (LowestInfoBitIsMSB) {
    return mask_msb_ones<word_type>(pos);
  } else {
    return mask_lsb_ones<word_type>(pos);
  }
}

} // namespace bitset_detail

namespace detail {

/// \brief CRTP base class holding the word buffer of a bitset with capacity \c N and the operations shared by
/// \c bounded_bitset and \c fixed_size_bitset.
///
/// \c Derived must expose a public <tt> size() const noexcept </tt> returning the current number of bits.
///
/// \tparam Derived            Concrete bitset type.
/// \tparam N                  Capacity of the bitset in bits.
/// \tparam LowestInfoBitIsMSB Bit index order in memory. See \c bounded_bitset for more details.
template <typename Derived, size_t N, bool LowestInfoBitIsMSB>
class bitset_crtp
{
protected:
  using word_t = bitset_detail::word_type;

public:
  /// Returns true if the lowest information bit is the MSB of each word.
  static constexpr bool bit_order() noexcept { return LowestInfoBitIsMSB; }

  /// Number of bits held by a single word of the bitset.
  static constexpr size_t bits_per_word = bitset_detail::bits_per_word;

  /// Capacity of the bitset in bits.
  static constexpr size_t max_size() noexcept { return N; }

  /// Returns true if the bitset size is 0.
  OCUDU_FORCE_INLINE constexpr bool empty() const noexcept { return size_() == 0; }

  /// \brief Set bit with provided index to either true or false. Assertion is triggered if pos >= size().
  /// \param[in] pos Position in bitset.
  /// \param[in] val Value to set the bit.
  constexpr void set(size_t pos, bool val) noexcept
  {
    assert_within_bounds_(pos);
    set_(pos, val);
  }

  /// \brief Set bit with provided index to true. Assertion is triggered if pos >= size().
  /// \param[in] pos Position in bitset.
  constexpr void set(size_t pos) noexcept
  {
    assert_within_bounds_(pos);
    set_(pos);
  }

  /// \brief Set bit with provided index to false. Assertion is triggered if pos >= size().
  /// \param[in] pos Position in bitset.
  constexpr void reset(size_t pos) noexcept
  {
    assert_within_bounds_(pos);
    reset_(pos);
  }

  /// Reset all bits in the bitset to false. The size of the bitset is maintained.
  constexpr void reset() noexcept
  {
    for (size_t i = 0, nw = nof_words_(); i != nw; ++i) {
      buffer[i] = static_cast<word_t>(0);
    }
  }

  /// \brief Sets all bits to \c val, keeping the size.
  /// \return Reference to this object.
  constexpr Derived& fill(bool val = true) noexcept
  {
    if (not val) {
      reset();
      return derived_();
    }
    for (size_t i = 0, nw = nof_words_(); i != nw; ++i) {
      buffer[i] = static_cast<word_t>(-1);
    }
    sanitize_();
    return derived_();
  }

  /// \brief Fills range of bits to either true or false.
  /// \param[in] startpos Starting bit index that will be set.
  /// \param[in] endpos End bit index (excluding) where the bits stop being set.
  /// \param[in] value Set bit range values to either true or false.
  /// \return Returns a reference to this object.
  constexpr Derived& fill(size_t startpos, size_t endpos, bool value = true) noexcept
  {
    find_word_in_range_(startpos, endpos, [this, value](size_t i, word_t mask) {
      if (value) {
        buffer[i] |= mask;
      } else {
        buffer[i] &= ~mask;
      }
      return false;
    });
    return derived_();
  }

  /// \brief Check if bit with provided index is set to true.
  /// \param[in] pos Position in bitset.
  /// \return Returns true if bit at position pos is set.
  [[nodiscard]] constexpr bool test(size_t pos) const noexcept
  {
    assert_within_bounds_(pos);
    return test_(pos);
  }

  /// Gets a pointer to the underlying array of raw words (i.e. \c bitset_detail::bits_per_word bits each).
  [[nodiscard]] constexpr const word_t* data() const noexcept { return buffer.data(); }

  /// \brief Toggle the value at position pos. Assertion is triggered if pos >= size().
  /// \param[in] pos Position in bitset.
  constexpr void flip(size_t pos) noexcept
  {
    assert_within_bounds_(pos);
    const size_t word_idx = pos / bits_per_word;
    ocudu_assume(word_idx < buffer.size());
    buffer[word_idx] ^= maskbit_(pos);
  }

  /// \brief Toggle values of bits in bitset.
  /// \return Returns this object.
  constexpr Derived& flip() noexcept
  {
    for (size_t i = 0, nw = nof_words_(); i != nw; ++i) {
      buffer[i] = ~buffer[i];
    }
    sanitize_();
    return derived_();
  }

  /// \brief Extracts \c nof_bits starting from \c startpos.
  ///
  /// \return An unsigned integer containing \c nof_bits of the set, starting with the most significant bit and
  /// finishing with the least significant bit.
  /// \remark An assertion is triggered if the bit range exceeds the set size.
  template <typename Integer = unsigned>
  Integer extract(size_t startpos, size_t nof_bits) const noexcept
  {
    static_assert(std::is_unsigned_v<Integer>, "Extract only works for unsigned integers");
    static_assert(std::numeric_limits<Integer>::digits <= bits_per_word, "Extract only works for up to one word");
    ocudu_assert(nof_bits <= std::numeric_limits<Integer>::digits,
                 "The number of bits (i.e., {}) exceeds the destination bit-width (i.e., {}).",
                 nof_bits,
                 std::numeric_limits<Integer>::digits);
    ocudu_assert(startpos <= size_() and nof_bits <= size_() - startpos,
                 "The start position (i.e., {}) plus the number of bits (i.e., {}) exceed the current size (i.e., {})",
                 startpos,
                 nof_bits,
                 size_());
    if (nof_bits == 0) {
      return 0;
    }

    const size_t word_idx = startpos / bits_per_word;
    const size_t offset   = startpos % bits_per_word;
    const bool   spans    = offset != 0 and offset + nof_bits > bits_per_word;
    // Information bits of the range, the first one at the MSB.
    word_t aligned;
    if constexpr (LowestInfoBitIsMSB) {
      aligned = buffer[word_idx] << offset;
      if (spans) {
        aligned |= buffer[word_idx + 1] >> (bits_per_word - offset);
      }
    } else {
      word_t raw = buffer[word_idx] >> offset;
      if (spans) {
        raw |= buffer[word_idx + 1] << (bits_per_word - offset);
      }
      aligned = bit_reverse(raw);
    }
    return static_cast<Integer>(aligned >> (bits_per_word - nof_bits));
  }

  /// \brief Finds the lowest bit with value set to the value passed as argument.
  /// \param[in] value The bit value to find, either true (1) or false (0).
  /// \return Returns the lowest found bit index or -1 in case no bit was found with the provided value argument.
  int find_lowest(bool value = true) const noexcept { return find_lowest(0, size_(), value); }

  /// \brief Finds, within a range of bit indexes, the lowest bit with value set to the value passed as argument.
  /// \param[in] startpos Starting bit index for the search.
  /// \param[in] endpos End bit index for the search.
  /// \param[in] value The bit value to find, either true (1) or false (0).
  /// \return Returns the lowest found bit index or -1 in case no bit was found with the provided value argument.
  int find_lowest(size_t startpos, size_t endpos, bool value = true) const noexcept
  {
    assert_range_bounds_(startpos, endpos);
    if (startpos == endpos) {
      return -1;
    }
    const word_t inv       = value_mask_(value);
    const size_t last_word = (endpos - 1) / bits_per_word;
    size_t       i         = startpos / bits_per_word;
    word_t       w = (buffer[i] ^ inv) & bitset_detail::info_bits_from<LowestInfoBitIsMSB>(startpos % bits_per_word);
    while (w == 0) {
      if (++i > last_word) {
        return -1;
      }
      w = buffer[i] ^ inv;
    }
    const size_t pos = i * bits_per_word + bitset_detail::first_info_bit<LowestInfoBitIsMSB>(w);
    return pos < endpos ? static_cast<int>(pos) : -1;
  }

  /// \brief Finds the highest bit with value set to the value passed as argument.
  /// \param[in] value The bit value to find, either true (1) or false (0).
  /// \return Returns the highest found bit index or -1 in case no bit was found with the provided value argument.
  int find_highest(bool value = true) const noexcept { return find_highest(0, size_(), value); }

  /// \brief Finds, within a range of bit indexes, the highest bit with value set to the value passed as argument.
  /// \param[in] startpos Starting bit index for the search.
  /// \param[in] endpos End bit index for the search.
  /// \param[in] value The bit value to find, either true (1) or false (0).
  /// \return Returns the highest found bit index or -1 in case no bit was found with the provided value argument.
  int find_highest(size_t startpos, size_t endpos, bool value = true) const noexcept
  {
    assert_range_bounds_(startpos, endpos);
    if (startpos == endpos) {
      return -1;
    }
    const word_t inv        = value_mask_(value);
    const size_t first_word = startpos / bits_per_word;
    size_t       i          = (endpos - 1) / bits_per_word;
    word_t w = (buffer[i] ^ inv) & bitset_detail::info_bits_below<LowestInfoBitIsMSB>((endpos - 1) % bits_per_word + 1);
    while (w == 0) {
      if (i-- == first_word) {
        return -1;
      }
      w = buffer[i] ^ inv;
    }
    const size_t pos = i * bits_per_word + bitset_detail::last_info_bit<LowestInfoBitIsMSB>(w);
    return pos >= startpos ? static_cast<int>(pos) : -1;
  }

  /// \brief Executes a function for all \c true (or all \c false) bits in the given bitset interval.
  ///
  /// \param[in] startpos Smallest bit index considered for the function execution (included).
  /// \param[in] endpos   Largest bit index considered for the function execution (excluded).
  /// \param[in] function Function compatible with <tt>void ()(size_t)</tt>, which receives each bit index.
  /// \param[in] value    Bit value that triggers the function execution.
  template <class T>
  void for_each(size_t startpos, size_t endpos, T&& function, bool value = true) const noexcept
  {
    static_assert(std::is_invocable_v<T&, size_t>, "The function must be invocable with a bit position.");
    assert_range_bounds_(startpos, endpos);
    if (startpos == endpos) {
      return;
    }
    // A range inside a partial word would otherwise be visited bit by bit.
    if (value ? all(startpos, endpos) : none(startpos, endpos)) {
      for (size_t pos = startpos; pos != endpos; ++pos) {
        function(pos);
      }
      return;
    }
    const word_t inv        = value_mask_(value);
    const size_t first_word = startpos / bits_per_word;
    const size_t last_word  = (endpos - 1) / bits_per_word;
    for (size_t i = first_word; i <= last_word; ++i) {
      word_t w = buffer[i] ^ inv;
      if (i == first_word) {
        w &= bitset_detail::info_bits_from<LowestInfoBitIsMSB>(startpos % bits_per_word);
      }
      if (i == last_word) {
        w &= bitset_detail::info_bits_below<LowestInfoBitIsMSB>((endpos - 1) % bits_per_word + 1);
      }
      const size_t base = i * bits_per_word;
      if (w == ~static_cast<word_t>(0)) {
        for (size_t b = 0; b != bits_per_word; ++b) {
          function(base + b);
        }
        continue;
      }
      while (w != 0) {
        function(base + bitset_detail::first_info_bit<LowestInfoBitIsMSB>(w));
        w = bitset_detail::clear_first_info_bit<LowestInfoBitIsMSB>(w);
      }
    }
  }

  /// \brief Checks if all bits in the bitset are set to 1.
  /// \return Returns true if all bits are 1.
  bool all() const noexcept
  {
    const size_t nw = nof_words_();
    if (nw == 0) {
      return true;
    }
    for (size_t i = 0; i != nw - 1; ++i) {
      if (buffer[i] != ~static_cast<word_t>(0)) {
        return false;
      }
    }
    return buffer[nw - 1] == bitset_detail::info_bits_below<LowestInfoBitIsMSB>((size_() - 1) % bits_per_word + 1);
  }

  /// \brief Checks if all bits within a bit index range are set to 1.
  /// \return Returns true if all the bits within the range are 1.
  bool all(size_t start, size_t stop) const noexcept
  {
    return not find_word_in_range_(start, stop, [this](size_t i, word_t mask) { return (buffer[i] & mask) != mask; });
  }

  /// \brief Checks if at least one bit in the bitset is set to 1.
  /// \return Returns true if at least one bit is 1.
  bool any() const noexcept
  {
    for (size_t i = 0, sz = nof_words_(); i != sz; ++i) {
      if (buffer[i] != static_cast<word_t>(0)) {
        return true;
      }
    }
    return false;
  }

  /// \brief Checks if at least one bit in the bitset is set to 1 within a bit index range.
  /// \return Returns true if at least one bit equal to 1 was found within the range.
  bool any(size_t start, size_t stop) const noexcept
  {
    return find_word_in_range_(
        start, stop, [this](size_t i, word_t mask) { return (buffer[i] & mask) != static_cast<word_t>(0); });
  }

  /// \brief Checks if no bit in the bitset is set to 1.
  /// \return Returns true if no bit equal to 1 was found.
  bool none() const noexcept { return !any(); }

  /// \brief Checks whether no bit is set within the given index range.
  /// \return True if no bit is equal to 1, false otherwise.
  bool none(size_t start, size_t stop) const noexcept { return !any(start, stop); }

  /// \brief Checks if all bits set to 1 in this bitset, within a bit index range, are also set to 1 in "other".
  /// \param[in] other Bitset to compare against. Must have the same size as this bitset.
  /// \param[in] start Starting bit index of the range (included).
  /// \param[in] stop End bit index of the range (excluded).
  /// \return Returns true if this bitset restricted to [start, stop) is a subset of "other", false otherwise.
  bool is_subset_of(const Derived& other, size_t start, size_t stop) const noexcept
  {
    ocudu_assert(other.size() == size_(),
                 "ERROR: is_subset_of called for bitsets of different sizes ('{}'!='{}')",
                 size_(),
                 other.size());
    // A bit set in "this" but not in "other" breaks the subset relation.
    return not find_word_in_range_(start, stop, [this, &other](size_t i, word_t mask) {
      return (buffer[i] & ~other.buffer[i] & mask) != static_cast<word_t>(0);
    });
  }

  /// \brief Determines whether all bits with value set to \c value are contiguous.
  ///
  /// Bits with the same value are contiguous if any of the following holds:
  /// 1. no bit with \c value is found,
  /// 2. only one bit with \c value is found, or
  /// 3. all bits with \c value are consecutive.
  ///
  /// \param[in] value The bit value to find, either true (1) or false (0).
  /// \return Returns true if all the bits set to \c value are contiguous.
  bool is_contiguous(bool value = true) const noexcept
  {
    const int run_start = find_lowest(0, size_(), value);
    return run_start < 0 or single_run_end_(run_start, value) >= 0;
  }

  /// \brief Counts the number of bits set to 1.
  /// \return Returns the number of bits set to 1.
  size_t count() const noexcept
  {
    size_t result = 0;
    for (size_t i = 0, nw = nof_words_(); i != nw; ++i) {
      result += count_ones(buffer[i]);
    }
    return result;
  }

  /// \brief Compares two bitsets.
  /// \return Returns true if both bitsets are equal in size and values of bits.
  bool operator==(const Derived& other) const noexcept
  {
    if (size_() != other.size()) {
      return false;
    }
    for (size_t i = 0, nw = nof_words_(); i != nw; ++i) {
      if (buffer[i] != other.buffer[i]) {
        return false;
      }
    }
    return true;
  }

  bool operator!=(const Derived& other) const noexcept { return not(*this == other); }

  /// \brief Applies bitwise OR operation lhs |= rhs.
  /// \param[in] other Bitset which corresponds to the rhs of the operation.
  /// \return This object updated after the bitwise OR operation.
  Derived& operator|=(const Derived& other) noexcept
  {
    ocudu_assert(other.size() == size_(),
                 "ERROR: operator|= called for bitsets of different sizes ('{}'!='{}')",
                 size_(),
                 other.size());
    for (size_t i = 0, nw = nof_words_(); i != nw; ++i) {
      buffer[i] |= other.buffer[i];
    }
    return derived_();
  }

  /// \brief Applies bitwise AND operation lhs &= rhs.
  /// \param[in] other Bitset which corresponds to the rhs of the operation.
  /// \return This object updated after the bitwise AND operation.
  Derived& operator&=(const Derived& other) noexcept
  {
    ocudu_assert(other.size() == size_(),
                 "ERROR: operator&= called for bitsets of different sizes ('{}'!='{}')",
                 size_(),
                 other.size());
    for (size_t i = 0, nw = nof_words_(); i != nw; ++i) {
      buffer[i] &= other.buffer[i];
    }
    return derived_();
  }

  /// Bitwise AND of two bitsets of the same size.
  friend Derived operator&(const Derived& lhs, const Derived& rhs) noexcept
  {
    Derived res(lhs);
    res &= rhs;
    return res;
  }

  /// Bitwise OR of two bitsets of the same size.
  friend Derived operator|(const Derived& lhs, const Derived& rhs) noexcept
  {
    Derived res(lhs);
    res |= rhs;
    return res;
  }

  /// \brief Executes a function for all \c true (or all \c false) intervals in the given bitset interval.
  ///
  /// \param[in] startpos Smallest bit index considered for the function execution (included).
  /// \param[in] endpos   Largest bit index considered for the function execution (excluded).
  /// \param[in] function Function to execute, compatible with <tt>void ()(size_t, size_t)</tt>, which receives the
  /// first bit index of each interval and the bit index past its end.
  /// \param[in] value    Bit value that triggers the function execution.
  template <class Func>
  friend void
  for_each_interval(const Derived& bitset, size_t startpos, size_t endpos, Func&& function, bool value = true)
  {
    bitset.for_each_interval_(startpos, endpos, function, value);
  }

  /// Executes a function for all \c true (or all \c false) intervals in the given bitset.
  template <class Func>
  friend void for_each_interval(const Derived& bitset, Func&& function, bool value = true)
  {
    bitset.for_each_interval_(0, bitset.size(), function, value);
  }

  /// \brief Iterates over the bits set to 1, from the lowest, until \c predicate returns true.
  /// \return The position of the first bit for which \c predicate returns true, or -1 if no such bit exists.
  template <typename FindPred>
  friend int find_first(const Derived& bitset, FindPred&& predicate)
  {
    for (size_t i = 0, nw = bitset.nof_words_(); i != nw; ++i) {
      for (word_t w = bitset.buffer[i]; w != 0; w = bitset_detail::clear_first_info_bit<LowestInfoBitIsMSB>(w)) {
        const size_t pos = i * bits_per_word + bitset_detail::first_info_bit<LowestInfoBitIsMSB>(w);
        if (predicate(pos)) {
          return static_cast<int>(pos);
        }
      }
    }
    return -1;
  }

  /// \brief Flips values of bits in the bitset.
  /// \return Returns a copy of this object, updated after the flip operation.
  Derived operator~() const noexcept
  {
    Derived ret(derived_());
    ret.flip();
    return ret;
  }

  /// \brief Conversion of the bitset to unsigned integer of 64 bits. If bitset size is larger than 64 bits, an
  /// assertion is triggered.
  /// \return Unsigned integer representation of the bitset.
  uint64_t to_uint64() const noexcept
  {
    ocudu_assert(size_() <= bits_per_word, "ERROR: cannot convert bitset of size='{}' to uint64_t", size_());
    if (size_() == 0) {
      return 0;
    }
    if constexpr (LowestInfoBitIsMSB) {
      const size_t rem = size_() % bits_per_word;
      return (rem == 0) ? buffer[0] : (buffer[0] >> (bits_per_word - rem));
    } else {
      return buffer[0];
    }
  }

  /// \brief Conversion of unsigned integer of 64 bits to the bitset. If passed bitmap doesn't fit in the bitset,
  /// a fatal error is reported.
  /// \param[in] v Integer bitmap stored in the bitset.
  void from_uint64(uint64_t v) noexcept
  {
    report_fatal_error_if_not(size_() <= bits_per_word and
                                  (size_() == bits_per_word or v < (static_cast<uint64_t>(1U) << size_())),
                              "ERROR: Provided mask='{}' does not fit in bitset of size='{}'",
                              v,
                              size_());
    if (size_() == 0) {
      return;
    }
    if constexpr (LowestInfoBitIsMSB) {
      const size_t rem = size_() % bits_per_word;
      buffer[0]        = (rem == 0) ? v : (v << (bits_per_word - rem));
    } else {
      buffer[0] = v;
    }
  }

  /// \brief Converts the bitset to an array of packed bits. Each element of the resulting array holds a bitmap.
  /// The LowestInfoBitIsMSB template parameter defines the order of bits in the resulting array.
  /// \tparam UnsignedInteger Value type of the array that receives the packed bits. It must be an unsigned integer.
  /// \param[in] packed_bits Array that receives the packed bits. Its size must be at least the bitset size divided
  /// by the number of bits per integer, rounded up.
  /// \return Number of positions of \c packed_bits written.
  template <typename UnsignedInteger>
  size_t to_packed_bits(span<UnsignedInteger> packed_bits) const noexcept
  {
    static_assert(sizeof(UnsignedInteger) <= sizeof(word_t), "ERROR: provided array type is too large");
    static_assert(std::is_unsigned_v<UnsignedInteger>, "Only unsigned integers are supported");
    static constexpr size_t steps_per_word   = sizeof(word_t) / sizeof(UnsignedInteger);
    static constexpr size_t bits_per_integer = sizeof(UnsignedInteger) * 8U;
    static constexpr auto   integer_mask     = mask_lsb_ones<word_t>(bits_per_integer);
    const size_t            nof_integers     = (size_() + bits_per_integer - 1) / bits_per_integer;
    ocudu_assert(
        packed_bits.size() >= nof_integers, "ERROR: provided array size='{}' is too small", packed_bits.size());

    for (size_t k = 0; k != nof_integers; ++k) {
      const word_t w    = buffer[k / steps_per_word];
      const size_t step = k % steps_per_word;
      if constexpr (LowestInfoBitIsMSB) {
        packed_bits[k] = (w >> (bits_per_word - (step + 1) * bits_per_integer)) & integer_mask;
      } else {
        packed_bits[k] = (w >> (step * bits_per_integer)) & integer_mask;
      }
    }
    return nof_integers;
  }

  /// \brief Converts the bitset to an array of unpacked bits, i.e. an array where each element represents a single
  /// boolean. The order of bits in the resulting array matches the bit information order in the bitset and the template
  /// parameter \c LowestInfoBitIsMSB has no effect. That means that \c unpacked_bits[i] is equal to \c
  /// bitset.test(i).
  ///
  /// \tparam UnsignedInteger Value type of the array that receives the unpacked bits. It must be an unsigned integer.
  /// \param[in] unpacked_bits Array that receives the unpacked bits. Its size must be equal to the bitset size.
  template <typename UnsignedInteger>
  void to_unpacked_bits(span<UnsignedInteger> unpacked_bits) const noexcept
  {
    static_assert(std::is_unsigned_v<UnsignedInteger>, "Only unsigned integers are supported");
    ocudu_assert(size_() == unpacked_bits.size(),
                 "ERROR: provided array size='{}' does not match bitset size='{}'",
                 unpacked_bits.size(),
                 size_());

    for (size_t base = 0, sz = size_(); base < sz; base += bits_per_word) {
      const word_t w = buffer[base / bits_per_word];
      for (size_t b = 0, nb = std::min(bits_per_word, sz - base); b != nb; ++b) {
        if constexpr (LowestInfoBitIsMSB) {
          unpacked_bits[base + b] = (w >> (bits_per_word - 1 - b)) & 1U;
        } else {
          unpacked_bits[base + b] = (w >> b) & 1U;
        }
      }
    }
  }

  /// \brief Generates a list of bit positions corresponding to the information bits set to one or zero.
  ///
  /// The bit positions correspond to the location of each bit within the information bit word stored in the bitset,
  /// regardless of the bit index order in memory given by \ref LowestInfoBitIsMSB.
  ///
  /// \param[in] value Selects the bits whose positions are returned. Set to \c true to find ones, \c false for zeros.
  /// \return A list containing the bit positions.
  static_vector<size_t, N> get_bit_positions(bool value = true) const noexcept
  {
    static_vector<size_t, N> positions;
    for_each(0, size_(), [&positions](size_t pos) { positions.push_back(pos); }, value);
    return positions;
  }

protected:
  /// Capacity of the underlying array in number of words.
  static constexpr size_t max_nof_words_() noexcept { return bitset_detail::nof_words(N); }

  /// Words holding the bits of the bitset.
  std::array<word_t, max_nof_words_()> buffer{};

  /// Number of words currently in use.
  OCUDU_FORCE_INLINE constexpr size_t nof_words_() const noexcept { return bitset_detail::nof_words(size_()); }

  /// Overwrites the bits of the bitset with the first size() booleans of the range starting at \c it.
  template <typename Iterator>
  constexpr void assign_bits_(Iterator it) noexcept
  {
    word_t word = 0;
    for (size_t i = 0, sz = size_(); i != sz; ++i, ++it) {
      if (*it) {
        word |= maskbit_(i);
      }
      if ((i + 1) % bits_per_word == 0 or i + 1 == sz) {
        buffer[i / bits_per_word] = word;
        word                      = 0;
      }
    }
  }

  constexpr void assert_within_bounds_(size_t pos) const noexcept { bitset_detail::assert_within_bounds(pos, size_()); }

  constexpr void assert_range_bounds_(size_t startpos, size_t endpos) const noexcept
  {
    bitset_detail::assert_range_bounds(startpos, endpos, size_());
  }

  /// \brief Calls \c pred(word_idx, mask) for the words intersecting [start, stop) until it returns true.
  ///
  /// \c mask selects the bits of the word that fall inside the range.
  /// \return True if \c pred returned true for any word.
  template <typename Pred>
  OCUDU_FORCE_INLINE constexpr bool find_word_in_range_(size_t start, size_t stop, Pred&& pred) const noexcept
  {
    assert_range_bounds_(start, stop);
    if (start == stop) {
      return false;
    }
    const size_t first_word = start / bits_per_word;
    const size_t last_word  = (stop - 1) / bits_per_word;
    const word_t first_mask = bitset_detail::info_bits_from<LowestInfoBitIsMSB>(start % bits_per_word);
    const word_t last_mask  = bitset_detail::info_bits_below<LowestInfoBitIsMSB>((stop - 1) % bits_per_word + 1);
    // The constant index avoids a spurious -Warray-bounds.
    if constexpr (max_nof_words_() == 1) {
      return pred(0, first_mask & last_mask);
    }
    if (first_word == last_word) {
      return pred(first_word, first_mask & last_mask);
    }
    if (pred(first_word, first_mask)) {
      return true;
    }
    for (size_t i = first_word + 1; i != last_word; ++i) {
      if (pred(i, ~static_cast<word_t>(0))) {
        return true;
      }
    }
    return pred(last_word, last_mask);
  }

  /// End of the run of bits equal to \c value starting at \c run_start, or -1 if another such run follows it.
  int single_run_end_(int run_start, bool value) const noexcept
  {
    const int run_stop = find_lowest(run_start, size_(), not value);
    if (run_stop < 0) {
      return static_cast<int>(size_());
    }
    return find_lowest(run_stop, size_(), value) < 0 ? run_stop : -1;
  }

  /// Mask that, XORed with a stored word, sets the bits equal to \c value and clears the others.
  OCUDU_FORCE_INLINE static constexpr word_t value_mask_(bool value) noexcept
  {
    return value ? static_cast<word_t>(0) : ~static_cast<word_t>(0);
  }

  OCUDU_FORCE_INLINE static constexpr word_t maskbit_(size_t pos) noexcept
  {
    if constexpr (LowestInfoBitIsMSB) {
      return static_cast<word_t>(1U) << (bits_per_word - 1 - (pos % bits_per_word));
    } else {
      return static_cast<word_t>(1U) << (pos % bits_per_word);
    }
  }

  constexpr void sanitize_() noexcept
  {
    const size_t n = size_() % bits_per_word;
    if (n != 0) {
      buffer[nof_words_() - 1] &= bitset_detail::info_bits_below<LowestInfoBitIsMSB>(n);
    }
  }

  OCUDU_FORCE_INLINE constexpr bool test_(size_t bitpos) const noexcept
  {
    const size_t word_idx = bitpos / bits_per_word;
    ocudu_assume(word_idx < buffer.size());
    const word_t bitmask = maskbit_(bitpos);
    return ((buffer[word_idx] & bitmask) != static_cast<word_t>(0));
  }

  constexpr void set_(size_t bitpos, bool val) noexcept
  {
    if (val) {
      set_(bitpos);
    } else {
      reset_(bitpos);
    }
  }

  constexpr void set_(size_t bitpos) noexcept
  {
    const size_t word_idx = bitpos / bits_per_word;
    ocudu_assume(word_idx < buffer.size());
    buffer[word_idx] |= maskbit_(bitpos);
  }

  constexpr void reset_(size_t bitpos) noexcept
  {
    const size_t word_idx = bitpos / bits_per_word;
    ocudu_assume(word_idx < buffer.size());
    buffer[word_idx] &= ~maskbit_(bitpos);
  }

private:
  OCUDU_FORCE_INLINE constexpr size_t size_() const noexcept { return static_cast<const Derived*>(this)->size(); }

  template <class Func>
  void for_each_interval_(size_t startpos, size_t endpos, Func& function, bool value) const noexcept
  {
    static_assert(std::is_invocable_v<Func&, size_t, size_t>,
                  "The function must be invocable with an interval start and end.");
    assert_range_bounds_(startpos, endpos);
    if (startpos == endpos) {
      return;
    }
    const word_t inv      = value_mask_(value);
    const size_t end_word = bitset_detail::nof_words(endpos);
    size_t       i        = startpos / bits_per_word;
    // Bits of word i, at or after the current position, that are equal to value.
    word_t w = (buffer[i] ^ inv) & bitset_detail::info_bits_from<LowestInfoBitIsMSB>(startpos % bits_per_word);

    while (true) {
      while (w == 0) {
        if (++i == end_word) {
          return;
        }
        w = buffer[i] ^ inv;
      }
      const size_t run_start = i * bits_per_word + bitset_detail::first_info_bit<LowestInfoBitIsMSB>(w);
      if (run_start >= endpos) {
        return;
      }

      if constexpr (LowestInfoBitIsMSB) {
        // Bits of word i, at or after the run start, that differ from value.
        word_t z = ~w & bitset_detail::info_bits_from<LowestInfoBitIsMSB>(run_start % bits_per_word);
        while (z == 0) {
          if (++i == end_word) {
            function(run_start, endpos);
            return;
          }
          z = ~(buffer[i] ^ inv);
        }
        const size_t end_bit = bitset_detail::first_info_bit<LowestInfoBitIsMSB>(z);
        const size_t run_end = i * bits_per_word + end_bit;
        if (run_end >= endpos) {
          function(run_start, endpos);
          return;
        }
        function(run_start, run_end);
        w = (buffer[i] ^ inv) & bitset_detail::info_bits_from<LowestInfoBitIsMSB>(end_bit);
      } else {
        // Bits below the run start set, so the first zero of t marks the run end.
        word_t t = w | (w - 1);
        while (t == ~static_cast<word_t>(0)) {
          if (++i == end_word) {
            function(run_start, endpos);
            return;
          }
          w = buffer[i] ^ inv;
          t = w;
        }
        const size_t run_end = i * bits_per_word + find_first_lsb_one(~t);
        if (run_end >= endpos) {
          function(run_start, endpos);
          return;
        }
        function(run_start, run_end);
        // Drops the bits of the run just reported.
        w &= t + 1;
      }
    }
  }

  OCUDU_FORCE_INLINE constexpr Derived& derived_() noexcept { return *static_cast<Derived*>(this); }

  OCUDU_FORCE_INLINE constexpr const Derived& derived_() const noexcept { return *static_cast<const Derived*>(this); }
};

} // namespace detail
} // namespace ocudu

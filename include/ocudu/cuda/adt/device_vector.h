// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "ocudu/cuda/adt/cuda_error.h"
#include <cstddef>
#include <limits>
#include <string>
#include <utility>

namespace ocudu {
namespace cuda {

namespace detail {

/// Allocates \c size bytes of device memory returning the pointer or a description of the error.
cuda_expected<void*> device_allocate(std::size_t size);

/// Releases device memory obtained from \ref device_allocate().
void device_deallocate(void* ptr);

/// \brief Copies \c size bytes between two device blocks, blocking until the copy completes.
///
/// \remark This waits for the work queued on every stream, before and after the copy, so that a
/// block a stream of this library is still writing is copied whole, and a kernel queued afterwards
/// reads what was copied. The copy itself runs on the default stream, which those streams are
/// exempt from ordering against.
cuda_result device_copy(void* dst, const void* src, std::size_t size);

} // namespace detail

/// \brief Owning (RAII) contiguous block of device memory.
///
/// The memory is only addressable by the device: the host cannot dereference \ref data(). Transfers
/// between host and device memory are performed with the helpers in \c cuda_copy.h.
///
/// The block is move-only, so a device allocation always has exactly one owner. It grows through
/// \ref reserve() and \ref resize(), which an accelerated path calls when a configuration needs
/// more than the block holds. Those paths reserve for the largest configuration they will process
/// and keep the block for their lifetime rather than reallocating per transmission.
template <typename T>
class device_vector
{
public:
  /// \brief Allocates a block holding \c size elements.
  ///
  /// \param[in] size Number of elements. A size of zero produces a valid empty block.
  /// \return The block or a description of the error.
  static cuda_expected<device_vector<T>> create(std::size_t size)
  {
    if (size == 0) {
      return device_vector<T>();
    }
    if (size > max_size()) {
      return make_unexpected(block_too_large(size));
    }

    cuda_expected<void*> ptr = detail::device_allocate(size * sizeof(T));
    if (!ptr.has_value()) {
      return make_unexpected(ptr.error());
    }

    return device_vector<T>(static_cast<T*>(ptr.value()), size, size);
  }

  device_vector() = default;

  ~device_vector() { detail::device_deallocate(ptr); }

  device_vector(const device_vector&)            = delete;
  device_vector& operator=(const device_vector&) = delete;

  device_vector(device_vector&& other) noexcept :
    ptr(std::exchange(other.ptr, nullptr)),
    nof_elements(std::exchange(other.nof_elements, 0)),
    nof_reserved(std::exchange(other.nof_reserved, 0))
  {
  }

  device_vector& operator=(device_vector&& other) noexcept
  {
    if (this != &other) {
      detail::device_deallocate(ptr);
      ptr          = std::exchange(other.ptr, nullptr);
      nof_elements = std::exchange(other.nof_elements, 0);
      nof_reserved = std::exchange(other.nof_reserved, 0);
    }
    return *this;
  }

  /// \brief Returns the device address of the block.
  ///
  /// \remark The address is only valid on the device. Dereferencing it on the host is undefined.
  T* data() { return ptr; }

  /// See the non-const overload.
  const T* data() const { return ptr; }

  /// Returns the number of elements in the block.
  std::size_t size() const { return nof_elements; }

  /// Returns the size of the block in bytes.
  std::size_t size_bytes() const { return nof_elements * sizeof(T); }

  /// Returns true if the block holds no elements.
  bool empty() const { return nof_elements == 0; }

  /// Returns the number of elements the block has room for without allocating again.
  std::size_t capacity() const { return nof_reserved; }

  /// \brief Returns the largest number of elements a block holds.
  ///
  /// The size of the block in bytes is this number of elements times the size of one, and that
  /// product is what the device allocator is asked for. A larger count wraps it, so \ref create()
  /// and \ref reserve() refuse one and leave the block as it is.
  static constexpr std::size_t max_size() { return std::numeric_limits<std::size_t>::max() / sizeof(T); }

  /// \brief Makes room for \c new_capacity elements, leaving \ref size() as it is.
  ///
  /// A block with room for \c new_capacity elements already is left alone. Making room allocates a
  /// second block, copies the elements \ref size() reports into it and releases the first, so
  /// \ref data() returns a different address afterwards and anything holding the previous one has
  /// to read it again.
  ///
  /// \param[in] new_capacity Number of elements the block is to have room for.
  /// \return A successful result, or a description of the error.
  cuda_result reserve(std::size_t new_capacity)
  {
    if (new_capacity <= nof_reserved) {
      return {};
    }
    if (new_capacity > max_size()) {
      return make_unexpected(block_too_large(new_capacity));
    }

    cuda_expected<void*> reserved = detail::device_allocate(new_capacity * sizeof(T));
    if (!reserved.has_value()) {
      return make_unexpected(reserved.error());
    }

    T* new_ptr = static_cast<T*>(reserved.value());
    if (nof_elements != 0) {
      cuda_result copied = detail::device_copy(new_ptr, ptr, nof_elements * sizeof(T));
      if (!copied.has_value()) {
        detail::device_deallocate(new_ptr);
        return copied;
      }
    }

    detail::device_deallocate(ptr);
    ptr          = new_ptr;
    nof_reserved = new_capacity;
    return {};
  }

  /// \brief Sets the number of elements the block holds to \c new_size.
  ///
  /// The elements already in the block are kept, and \ref reserve() makes the room a growth needs.
  /// Nothing is written to the elements a growth adds, so they hold whatever the device memory
  /// behind them holds until the caller writes them.
  ///
  /// \param[in] new_size Number of elements the block is to hold.
  /// \return A successful result, or a description of the error.
  cuda_result resize(std::size_t new_size)
  {
    cuda_result reserved = reserve(new_size);
    if (!reserved.has_value()) {
      return reserved;
    }

    nof_elements = new_size;
    return {};
  }

private:
  /// Describes a request for more elements than \ref max_size().
  static std::string block_too_large(std::size_t nof_requested)
  {
    return "Device block of " + std::to_string(nof_requested) + " elements is past the " + std::to_string(max_size()) +
           " a byte count holds";
  }

  device_vector(T* ptr_, std::size_t nof_elements_, std::size_t nof_reserved_) :
    ptr(ptr_), nof_elements(nof_elements_), nof_reserved(nof_reserved_)
  {
  }

  T*          ptr          = nullptr;
  std::size_t nof_elements = 0;
  std::size_t nof_reserved = 0;
};

} // namespace cuda
} // namespace ocudu

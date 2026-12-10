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

/// Allocates \c size bytes of page-locked host memory returning the pointer or the error description.
cuda_expected<void*> pinned_allocate(std::size_t size);

/// Releases page-locked host memory obtained from \ref pinned_allocate().
void pinned_deallocate(void* ptr);

} // namespace detail

/// \brief RAII-owning contiguous block of page-locked host memory.
///
/// An asynchronous copy that is queued between page-locked host memory and device memory runs on the stream that it is
/// queued in, and the call that queues it returns immediately. An asynchronous copy that is queued from pageable (not
/// page-locked) host memory behaves differently: the CUDA runtime first copies the data into an internal page-locked
/// buffer, and the call does not return until that internal copy has finished. The calling thread is blocked for that
/// time and the caller has no way to limit how long it lasts.
///
/// Host memory that an asynchronous copy reads or writes must therefore be page-locked. Pageable host memory must first
/// be copied into a page-locked block, and the asynchronous copy must then be queued from that block.
///
/// The block is move-only, so a page-locked allocation always has exactly one owner. It is not
/// resizable: an accelerated path allocates a block for the largest configuration that it processes
/// and keeps that block for its lifetime.
template <typename T>
class pinned_vector
{
public:
  /// \brief Allocates a block holding \c size elements.
  ///
  /// \param[in] size Number of elements. A size of zero produces a valid empty block.
  /// \return The block or a description of the error.
  static cuda_expected<pinned_vector<T>> create(std::size_t size)
  {
    if (size == 0) {
      return pinned_vector<T>();
    }
    if (size > max_size()) {
      return make_unexpected(block_too_large(size));
    }

    cuda_expected<void*> ptr = detail::pinned_allocate(size * sizeof(T));
    if (!ptr.has_value()) {
      return make_unexpected(ptr.error());
    }

    return pinned_vector<T>(static_cast<T*>(ptr.value()), size);
  }

  pinned_vector() = default;

  ~pinned_vector() { detail::pinned_deallocate(ptr); }

  pinned_vector(const pinned_vector&)            = delete;
  pinned_vector& operator=(const pinned_vector&) = delete;

  pinned_vector(pinned_vector&& other) noexcept :
    ptr(std::exchange(other.ptr, nullptr)), nof_elements(std::exchange(other.nof_elements, 0))
  {
  }

  pinned_vector& operator=(pinned_vector&& other) noexcept
  {
    if (this != &other) {
      detail::pinned_deallocate(ptr);
      ptr          = std::exchange(other.ptr, nullptr);
      nof_elements = std::exchange(other.nof_elements, 0);
    }
    return *this;
  }

  /// Returns the address of the block which the host and the device both address.
  T* data() { return ptr; }

  /// See the non-const overload.
  const T* data() const { return ptr; }

  /// Returns the number of elements in the block.
  std::size_t size() const { return nof_elements; }

  /// Returns the size of the block in bytes.
  std::size_t size_bytes() const { return nof_elements * sizeof(T); }

  /// Returns true if the block holds no elements.
  bool empty() const { return nof_elements == 0; }

  /// \brief Returns the largest number of elements that a block holds.
  ///
  /// The size of the block in bytes is this number of elements times the size of one, and that
  /// product is what the page-locked allocator is asked for. A larger count wraps it, so
  /// \ref create() refuses one.
  static constexpr std::size_t max_size() { return std::numeric_limits<std::size_t>::max() / sizeof(T); }

private:
  pinned_vector(T* ptr_, std::size_t nof_elements_) : ptr(ptr_), nof_elements(nof_elements_) {}

  /// Describes a request for more elements than \ref max_size().
  static std::string block_too_large(std::size_t nof_requested)
  {
    return "Page-locked block of " + std::to_string(nof_requested) + " elements is past the " +
           std::to_string(max_size()) + " a byte count holds";
  }

  T*          ptr          = nullptr;
  std::size_t nof_elements = 0;
};

} // namespace cuda
} // namespace ocudu

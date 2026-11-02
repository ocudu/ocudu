// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "ocudu/cuda/adt/cuda_error.h"
#include <chrono>

namespace ocudu {
namespace cuda {

class cuda_event;

/// \brief Outcome of a wait that gives up after a bound.
enum class cuda_wait_outcome {
  /// The work queued in the stream completed.
  completed,
  /// The work had not completed when the bound elapsed, and stays queued.
  timed_out
};

/// \brief Priority of the work submitted to a CUDA stream.
enum class cuda_stream_priority {
  /// Default priority.
  normal,
  /// Highest priority supported by the device (for work with a hard deadline).
  high
};

/// \brief Owning (RAII) handle of a CUDA stream.
///
/// The stream is created on construction through \ref create() and destroyed with the object. It is
/// move-only: a stream must have exactly one owner, as destroying it while work is queued is
/// undefined.
class cuda_stream
{
public:
  /// \brief Creates a stream.
  ///
  /// \param[in] priority Priority of the work submitted to the stream.
  /// \return The stream, or a description of the error.
  ///
  /// \remark The stream does not synchronize with the default stream, so
  /// unrelated work does not serialize against it.
  static cuda_expected<cuda_stream> create(cuda_stream_priority priority = cuda_stream_priority::normal);

  cuda_stream() = default;
  ~cuda_stream();

  cuda_stream(const cuda_stream&)            = delete;
  cuda_stream& operator=(const cuda_stream&) = delete;

  cuda_stream(cuda_stream&& other) noexcept;
  cuda_stream& operator=(cuda_stream&& other) noexcept;

  /// Returns true if the object owns a stream.
  bool is_valid() const { return handle != nullptr; }

  /// \brief Returns the underlying \c cudaStream_t.
  ///
  /// \remark The returned handle is owned by this object and must not be destroyed by the caller.
  void* native() const { return handle; }

  /// \brief Waits until all the work queued in the stream has completed.
  ///
  /// \return A successful result, or a description of the error.
  ///
  /// \remark This does not block inside the CUDA runtime. It checks whether the work has finished
  /// and hands the CPU to other threads in between checks, so a caller running at real-time
  /// priority cannot starve the driver threads that would report completion.
  cuda_result synchronize() const;

  /// \brief Queues a wait until the work recorded in an event has completed.
  ///
  /// \param[in] event Event the stream waits for. It must have been recorded in another stream.
  /// \return A successful result, or a description of the error.
  ///
  /// \remark The call returns as soon as the wait is queued. It holds back the work queued in this
  /// stream after it, and leaves the host and every other stream running.
  cuda_result wait_event(const cuda_event& event) const;

  /// \brief Waits until all the work queued in the stream has completed, or until \c timeout elapses.
  ///
  /// \param[in] timeout Longest the caller waits before treating the work as stuck.
  /// \return Whether the work completed or the wait gave up, or a description of the error.
  ///
  /// \remark This hands the CPU to other threads between checks, for the reason \ref synchronize()
  /// gives.
  ///
  /// \remark Giving up does not cancel the work. It stays queued and may still write the buffers it
  /// was given, so a caller that gives up must not hand those buffers to anything else until a later
  /// wait shows the stream has drained.
  cuda_expected<cuda_wait_outcome> synchronize_for(std::chrono::microseconds timeout) const;

  /// \brief Returns true if all the work queued in the stream has completed, without waiting.
  bool is_completed() const;

private:
  explicit cuda_stream(void* handle_) : handle(handle_) {}

  void* handle = nullptr;
};

} // namespace cuda
} // namespace ocudu

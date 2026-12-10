// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/cuda/adt/cuda_copy.h"
#include "ocudu/cuda/adt/cuda_event.h"
#include "ocudu/cuda/adt/cuda_stream.h"
#include "ocudu/cuda/adt/device_vector.h"
#include "ocudu/cuda/adt/managed_vector.h"
#include "ocudu/cuda/adt/pinned_vector.h"
#include "ocudu/cuda/support/cuda_device.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cuda_runtime.h>
#include <gtest/gtest.h>
#include <limits>
#include <mutex>
#include <numeric>
#include <vector>

using namespace ocudu;
using namespace ocudu::cuda;

namespace {

/// Returns true if a CUDA device is available to run the test.
bool has_cuda_device()
{
  int nof_devices = 0;
  return (cudaGetDeviceCount(&nof_devices) == cudaSuccess) && (nof_devices > 0);
}

class cuda_adt_test : public ::testing::Test
{
protected:
  void SetUp() override { ASSERT_TRUE(has_cuda_device()) << "No CUDA device available."; }
};

/// Holds a host function until the case that queued it lets it go.
class stream_gate
{
public:
  /// Returns once release() has been called, and at once after that.
  void wait()
  {
    std::unique_lock<std::mutex> lock(mutex);
    released_cvar.wait(lock, [this]() { return released; });
  }

  /// Lets every call to wait() return.
  void release()
  {
    {
      std::lock_guard<std::mutex> lock(mutex);
      released = true;
    }
    released_cvar.notify_all();
  }

private:
  std::mutex              mutex;
  std::condition_variable released_cvar;
  bool                    released = false;
};

/// Occupies the stream it is queued on until the gate it is given is released.
void CUDART_CB occupy_stream(void* gate)
{
  static_cast<stream_gate*>(gate)->wait();
}

} // namespace

TEST_F(cuda_adt_test, stream_is_created_and_synchronizes)
{
  cuda_expected<cuda_stream> stream = cuda_stream::create();
  ASSERT_TRUE(stream.has_value()) << stream.error();
  ASSERT_TRUE(stream.value().is_valid());
  ASSERT_NE(stream.value().native(), nullptr);

  cuda_result result = stream.value().synchronize();
  ASSERT_TRUE(result.has_value()) << result.error();
  ASSERT_TRUE(stream.value().is_completed());
}

TEST_F(cuda_adt_test, bounded_wait_returns_on_a_drained_stream)
{
  cuda_expected<cuda_stream> stream = cuda_stream::create();
  ASSERT_TRUE(stream.has_value()) << stream.error();

  cuda_expected<cuda_wait_outcome> outcome = stream.value().synchronize_for(std::chrono::seconds(10));
  ASSERT_TRUE(outcome.has_value()) << outcome.error();
  ASSERT_EQ(outcome.value(), cuda_wait_outcome::completed);
}

TEST_F(cuda_adt_test, bounded_wait_gives_up_on_work_that_outlasts_it)
{
  cuda_expected<cuda_stream> stream = cuda_stream::create();
  ASSERT_TRUE(stream.has_value()) << stream.error();

  // A host function holds the stream until this case releases it, so the wait has to give up
  // whatever the host scheduler does to the thread that waits.
  stream_gate gate;
  ASSERT_EQ(cudaLaunchHostFunc(static_cast<cudaStream_t>(stream.value().native()), occupy_stream, &gate), cudaSuccess);

  cuda_expected<cuda_wait_outcome> outcome = stream.value().synchronize_for(std::chrono::milliseconds(1));

  // The gate is released and the stream drained here rather than below, because the host function
  // reads the gate and nothing that reports a failure below would reach either.
  gate.release();
  cuda_result drained = stream.value().synchronize();

  ASSERT_TRUE(outcome.has_value()) << outcome.error();
  ASSERT_EQ(outcome.value(), cuda_wait_outcome::timed_out);
  ASSERT_TRUE(drained.has_value()) << drained.error();
}

TEST_F(cuda_adt_test, bounded_wait_on_a_stream_that_is_not_valid_reports_an_error)
{
  cuda_stream stream;
  ASSERT_FALSE(stream.is_valid());

  cuda_expected<cuda_wait_outcome> outcome = stream.synchronize_for(std::chrono::milliseconds(1));
  ASSERT_FALSE(outcome.has_value());
}

TEST_F(cuda_adt_test, high_priority_stream_is_created)
{
  // The priority is an optimization: a device that does not support it must still produce a stream.
  cuda_expected<cuda_stream> stream = cuda_stream::create(cuda_stream_priority::high);
  ASSERT_TRUE(stream.has_value()) << stream.error();
  ASSERT_TRUE(stream.value().is_valid());
}

TEST_F(cuda_adt_test, moved_from_stream_releases_ownership)
{
  cuda_expected<cuda_stream> stream = cuda_stream::create();
  ASSERT_TRUE(stream.has_value()) << stream.error();

  void*       native = stream.value().native();
  cuda_stream moved  = std::move(stream.value());

  ASSERT_TRUE(moved.is_valid());
  ASSERT_EQ(moved.native(), native);
  ASSERT_FALSE(stream.value().is_valid());
  // The moved-from object must not destroy the stream now owned by the destination.
  ASSERT_EQ(stream.value().native(), nullptr);
}

TEST_F(cuda_adt_test, event_records_and_synchronizes)
{
  cuda_expected<cuda_stream> stream = cuda_stream::create();
  ASSERT_TRUE(stream.has_value()) << stream.error();
  cuda_expected<cuda_event> event = cuda_event::create();
  ASSERT_TRUE(event.has_value()) << event.error();

  cuda_result recorded = event.value().record(stream.value());
  ASSERT_TRUE(recorded.has_value()) << recorded.error();

  cuda_result synchronized = event.value().synchronize();
  ASSERT_TRUE(synchronized.has_value()) << synchronized.error();
  ASSERT_TRUE(event.value().is_completed());
}

TEST_F(cuda_adt_test, a_stream_waits_for_an_event_recorded_in_another_stream)
{
  cuda_expected<cuda_stream> busy = cuda_stream::create();
  ASSERT_TRUE(busy.has_value()) << busy.error();
  cuda_expected<cuda_stream> waiting = cuda_stream::create();
  ASSERT_TRUE(waiting.has_value()) << waiting.error();
  cuda_expected<cuda_event> event = cuda_event::create();
  ASSERT_TRUE(event.has_value()) << event.error();

  // The host function holds the first stream until this case releases it, so the second one is
  // held back for as long as the case takes to look at it.
  stream_gate gate;
  ASSERT_EQ(cudaLaunchHostFunc(static_cast<cudaStream_t>(busy.value().native()), occupy_stream, &gate), cudaSuccess);

  cuda_result recorded = event.value().record(busy.value());
  cuda_result waited   = waiting.value().wait_event(event.value());
  bool        held     = !waiting.value().is_completed();

  // The gate is released and the second stream drained here rather than below, because the host
  // function reads the gate and nothing that reports a failure below would reach either.
  gate.release();
  cuda_result drained = waiting.value().synchronize();

  ASSERT_TRUE(recorded.has_value()) << recorded.error();
  ASSERT_TRUE(waited.has_value()) << waited.error();
  EXPECT_TRUE(held);
  ASSERT_TRUE(drained.has_value()) << drained.error();
  EXPECT_TRUE(busy.value().is_completed());
}

TEST_F(cuda_adt_test, waiting_on_an_event_that_is_not_valid_reports_an_error)
{
  cuda_expected<cuda_stream> stream = cuda_stream::create();
  ASSERT_TRUE(stream.has_value()) << stream.error();

  cuda_event  invalid;
  cuda_result waited = stream.value().wait_event(invalid);
  ASSERT_FALSE(waited.has_value());
}

TEST_F(cuda_adt_test, waiting_for_a_recorded_event_returns_once_it_completes)
{
  cuda_expected<cuda_stream> stream = cuda_stream::create();
  ASSERT_TRUE(stream.has_value()) << stream.error();
  cuda_expected<cuda_event> event = cuda_event::create();
  ASSERT_TRUE(event.has_value()) << event.error();

  cuda_result recorded = event.value().record(stream.value());
  ASSERT_TRUE(recorded.has_value()) << recorded.error();

  cuda_result waited = event.value().wait_for(std::chrono::milliseconds(500));
  ASSERT_TRUE(waited.has_value()) << waited.error();
  ASSERT_TRUE(event.value().is_completed());
}

TEST_F(cuda_adt_test, waiting_for_an_invalid_event_reports_an_error)
{
  cuda_event invalid;
  ASSERT_FALSE(invalid.wait_for(std::chrono::milliseconds(1)).has_value());
}

TEST_F(cuda_adt_test, event_on_an_invalid_stream_reports_an_error)
{
  cuda_expected<cuda_event> event = cuda_event::create();
  ASSERT_TRUE(event.has_value()) << event.error();

  cuda_stream invalid;
  cuda_result recorded = event.value().record(invalid);
  ASSERT_FALSE(recorded.has_value());
}

TEST_F(cuda_adt_test, device_vector_allocates_the_requested_size)
{
  cuda_expected<device_vector<float>> block = device_vector<float>::create(1024);
  ASSERT_TRUE(block.has_value()) << block.error();
  ASSERT_EQ(block.value().size(), 1024);
  ASSERT_EQ(block.value().size_bytes(), 1024 * sizeof(float));
  ASSERT_NE(block.value().data(), nullptr);
  ASSERT_FALSE(block.value().empty());
}

TEST_F(cuda_adt_test, empty_device_vector_is_valid)
{
  cuda_expected<device_vector<float>> block = device_vector<float>::create(0);
  ASSERT_TRUE(block.has_value()) << block.error();
  ASSERT_TRUE(block.value().empty());
  ASSERT_EQ(block.value().data(), nullptr);
}

TEST_F(cuda_adt_test, moved_from_device_vector_releases_ownership)
{
  cuda_expected<device_vector<int>> block = device_vector<int>::create(256);
  ASSERT_TRUE(block.has_value()) << block.error();

  int*               data  = block.value().data();
  device_vector<int> moved = std::move(block.value());

  ASSERT_EQ(moved.data(), data);
  ASSERT_EQ(moved.size(), 256);
  // Releasing the same allocation twice would be a double free.
  ASSERT_EQ(block.value().data(), nullptr);
  ASSERT_EQ(block.value().size(), 0);
}

TEST_F(cuda_adt_test, data_survives_a_round_trip_through_device_memory)
{
  std::vector<int> source(512);
  std::iota(source.begin(), source.end(), 0);

  cuda_expected<device_vector<int>> block = device_vector<int>::create(source.size());
  ASSERT_TRUE(block.has_value()) << block.error();

  cuda_result written = copy_to_device(block.value(), span<const int>(source));
  ASSERT_TRUE(written.has_value()) << written.error();

  std::vector<int> destination(source.size(), -1);
  cuda_result      read = copy_to_host(span<int>(destination), block.value());
  ASSERT_TRUE(read.has_value()) << read.error();

  ASSERT_EQ(source, destination);
}

TEST_F(cuda_adt_test, reserve_makes_room_and_keeps_the_elements)
{
  std::vector<int> source(128);
  std::iota(source.begin(), source.end(), 1);

  cuda_expected<device_vector<int>> block = device_vector<int>::create(source.size());
  ASSERT_TRUE(block.has_value()) << block.error();
  cuda_result written = copy_to_device(block.value(), span<const int>(source));
  ASSERT_TRUE(written.has_value()) << written.error();

  cuda_result reserved = block.value().reserve(4 * source.size());
  ASSERT_TRUE(reserved.has_value()) << reserved.error();
  ASSERT_EQ(block.value().capacity(), 4 * source.size());
  ASSERT_EQ(block.value().size(), source.size());

  std::vector<int> destination(source.size(), -1);
  cuda_result      read = copy_to_host(span<int>(destination), block.value());
  ASSERT_TRUE(read.has_value()) << read.error();
  ASSERT_EQ(source, destination);
}

TEST_F(cuda_adt_test, reserve_within_the_capacity_leaves_the_block_where_it_is)
{
  cuda_expected<device_vector<int>> block = device_vector<int>::create(64);
  ASSERT_TRUE(block.has_value()) << block.error();

  int*        data     = block.value().data();
  cuda_result reserved = block.value().reserve(32);
  ASSERT_TRUE(reserved.has_value()) << reserved.error();

  ASSERT_EQ(block.value().data(), data);
  ASSERT_EQ(block.value().capacity(), 64);
  ASSERT_EQ(block.value().size(), 64);
}

TEST_F(cuda_adt_test, resize_grows_the_block_and_keeps_what_was_there)
{
  std::vector<int> source(64);
  std::iota(source.begin(), source.end(), 1);

  cuda_expected<device_vector<int>> block = device_vector<int>::create(source.size());
  ASSERT_TRUE(block.has_value()) << block.error();
  cuda_result written = copy_to_device(block.value(), span<const int>(source));
  ASSERT_TRUE(written.has_value()) << written.error();

  cuda_result resized = block.value().resize(256);
  ASSERT_TRUE(resized.has_value()) << resized.error();
  ASSERT_EQ(block.value().size(), 256);
  ASSERT_GE(block.value().capacity(), 256);

  std::vector<int> destination(256, -1);
  cuda_result      read = copy_to_host(span<int>(destination), block.value());
  ASSERT_TRUE(read.has_value()) << read.error();
  ASSERT_TRUE(std::equal(source.begin(), source.end(), destination.begin()));
}

TEST_F(cuda_adt_test, resize_below_the_capacity_keeps_the_allocation)
{
  cuda_expected<device_vector<int>> block = device_vector<int>::create(256);
  ASSERT_TRUE(block.has_value()) << block.error();

  int*        data    = block.value().data();
  cuda_result resized = block.value().resize(16);
  ASSERT_TRUE(resized.has_value()) << resized.error();

  ASSERT_EQ(block.value().data(), data);
  ASSERT_EQ(block.value().size(), 16);
  ASSERT_EQ(block.value().capacity(), 256);
}

TEST_F(cuda_adt_test, a_block_whose_byte_count_would_wrap_is_refused)
{
  using element = std::uint64_t;

  // The block asks the allocator for its element count times the size of one element. A count
  // past this one wraps that product, and the block would answer for far more memory than the
  // allocator gave it.
  std::size_t max_size = std::numeric_limits<std::size_t>::max() / sizeof(element);
  ASSERT_EQ(device_vector<element>::max_size(), max_size);

  EXPECT_FALSE(device_vector<element>::create(max_size + 1).has_value());
  // This count wraps to a product of 8 bytes, which an allocator grants.
  EXPECT_FALSE(device_vector<element>::create(max_size + 2).has_value());

  // An empty block copies nothing when it grows, so the refusal is all that stands between the
  // request and a block answering for max_size + 2 elements over an allocation of 8 bytes.
  cuda_expected<device_vector<element>> empty = device_vector<element>::create(0);
  ASSERT_TRUE(empty.has_value()) << empty.error();

  EXPECT_FALSE(empty.value().reserve(max_size + 2).has_value());
  EXPECT_FALSE(empty.value().resize(max_size + 2).has_value());
  EXPECT_EQ(empty.value().capacity(), 0);
  EXPECT_EQ(empty.value().size(), 0);

  // A block holding elements is left holding them.
  cuda_expected<device_vector<element>> block = device_vector<element>::create(4);
  ASSERT_TRUE(block.has_value()) << block.error();

  EXPECT_FALSE(block.value().reserve(max_size + 2).has_value());
  EXPECT_FALSE(block.value().resize(max_size + 2).has_value());
  EXPECT_EQ(block.value().size(), 4);
  EXPECT_EQ(block.value().capacity(), 4);
  EXPECT_EQ(block.value().size_bytes(), 4 * sizeof(element));
}

TEST_F(cuda_adt_test, a_page_locked_block_whose_byte_count_would_wrap_is_refused)
{
  using element = std::uint64_t;

  // The page-locked block asks its allocator for the same product as the device block above, and
  // wraps it the same way.
  std::size_t max_size = std::numeric_limits<std::size_t>::max() / sizeof(element);
  ASSERT_EQ(pinned_vector<element>::max_size(), max_size);

  EXPECT_FALSE(pinned_vector<element>::create(max_size + 1).has_value());
  // This count wraps to a product of 8 bytes, which an allocator grants.
  EXPECT_FALSE(pinned_vector<element>::create(max_size + 2).has_value());

  // A block of no elements stays valid and empty.
  cuda_expected<pinned_vector<element>> empty = pinned_vector<element>::create(0);
  ASSERT_TRUE(empty.has_value()) << empty.error();
  EXPECT_TRUE(empty.value().empty());
  EXPECT_EQ(empty.value().size(), 0);
}

TEST_F(cuda_adt_test, asynchronous_round_trip_completes_after_synchronization)
{
  cuda_expected<cuda_stream> stream = cuda_stream::create();
  ASSERT_TRUE(stream.has_value()) << stream.error();

  std::vector<int> source(512);
  std::iota(source.begin(), source.end(), 1000);

  cuda_expected<device_vector<int>> block = device_vector<int>::create(source.size());
  ASSERT_TRUE(block.has_value()) << block.error();

  cuda_result written = copy_to_device_async(block.value(), span<const int>(source), stream.value());
  ASSERT_TRUE(written.has_value()) << written.error();

  std::vector<int> destination(source.size(), -1);
  cuda_result      read = copy_to_host_async(span<int>(destination), block.value(), stream.value());
  ASSERT_TRUE(read.has_value()) << read.error();

  cuda_result synchronized = stream.value().synchronize();
  ASSERT_TRUE(synchronized.has_value()) << synchronized.error();

  ASSERT_EQ(source, destination);
}

TEST_F(cuda_adt_test, copy_larger_than_the_destination_reports_an_error)
{
  std::vector<int> source(64, 7);

  cuda_expected<device_vector<int>> block = device_vector<int>::create(32);
  ASSERT_TRUE(block.has_value()) << block.error();

  cuda_result written = copy_to_device(block.value(), span<const int>(source));
  ASSERT_FALSE(written.has_value());
}

TEST_F(cuda_adt_test, zeroing_a_view_leaves_the_rest_of_the_block_alone)
{
  cuda_expected<cuda_stream> stream = cuda_stream::create();
  ASSERT_TRUE(stream.has_value()) << stream.error();

  std::vector<int> source(16, 7);

  cuda_expected<device_vector<int>> block = device_vector<int>::create(source.size());
  ASSERT_TRUE(block.has_value()) << block.error();
  cuda_result written = copy_to_device(block.value(), span<const int>(source));
  ASSERT_TRUE(written.has_value()) << written.error();

  cuda_result cleared = device_zero_async(span<int>(block.value()).first(4), stream.value());
  ASSERT_TRUE(cleared.has_value()) << cleared.error();
  cuda_result synchronized = stream.value().synchronize();
  ASSERT_TRUE(synchronized.has_value()) << synchronized.error();

  std::vector<int> destination(source.size(), -1);
  cuda_result      read = copy_to_host(span<int>(destination), block.value());
  ASSERT_TRUE(read.has_value()) << read.error();

  std::vector<int> expected(source.size(), 7);
  std::fill(expected.begin(), expected.begin() + 4, 0);
  ASSERT_EQ(destination, expected);
}

TEST_F(cuda_adt_test, a_view_of_a_device_block_is_copied_to_the_host)
{
  std::vector<int> source(64);
  std::iota(source.begin(), source.end(), 100);

  cuda_expected<device_vector<int>> block = device_vector<int>::create(source.size());
  ASSERT_TRUE(block.has_value()) << block.error();
  cuda_result written = copy_to_device(block.value(), span<const int>(source));
  ASSERT_TRUE(written.has_value()) << written.error();

  std::vector<int> destination(8, -1);
  cuda_result      read = copy_to_host(span<int>(destination), span<const int>(block.value()).subspan(16, 8));
  ASSERT_TRUE(read.has_value()) << read.error();

  ASSERT_EQ(destination, std::vector<int>(source.begin() + 16, source.begin() + 24));
}

TEST_F(cuda_adt_test, a_view_larger_than_the_destination_reports_an_error)
{
  cuda_expected<device_vector<int>> block = device_vector<int>::create(64);
  ASSERT_TRUE(block.has_value()) << block.error();

  std::vector<int> destination(8, -1);
  cuda_result      read = copy_to_host(span<int>(destination), span<const int>(block.value()));
  ASSERT_FALSE(read.has_value());
}

TEST_F(cuda_adt_test, pinned_vector_allocates_the_requested_size)
{
  cuda_expected<pinned_vector<int>> data = pinned_vector<int>::create(64);
  ASSERT_TRUE(data.has_value()) << data.error();
  ASSERT_NE(data.value().data(), nullptr);
  ASSERT_EQ(data.value().size(), 64);
  ASSERT_EQ(data.value().size_bytes(), 64 * sizeof(int));
  ASSERT_FALSE(data.value().empty());
}

TEST_F(cuda_adt_test, empty_pinned_vector_is_valid)
{
  cuda_expected<pinned_vector<int>> data = pinned_vector<int>::create(0);
  ASSERT_TRUE(data.has_value()) << data.error();
  ASSERT_EQ(data.value().data(), nullptr);
  ASSERT_TRUE(data.value().empty());
}

TEST_F(cuda_adt_test, moved_from_pinned_vector_releases_ownership)
{
  cuda_expected<pinned_vector<int>> data = pinned_vector<int>::create(16);
  ASSERT_TRUE(data.has_value()) << data.error();

  pinned_vector<int> moved = std::move(data.value());
  ASSERT_NE(moved.data(), nullptr);
  ASSERT_EQ(moved.size(), 16);
  ASSERT_EQ(data.value().data(), nullptr);
  ASSERT_TRUE(data.value().empty());
}

TEST_F(cuda_adt_test, pinned_memory_is_addressable_from_the_host)
{
  cuda_expected<pinned_vector<int>> data = pinned_vector<int>::create(32);
  ASSERT_TRUE(data.has_value()) << data.error();

  std::iota(data.value().data(), data.value().data() + data.value().size(), 0);
  for (std::size_t i = 0; i != data.value().size(); ++i) {
    ASSERT_EQ(data.value().data()[i], static_cast<int>(i));
  }
}

TEST_F(cuda_adt_test, an_asynchronous_copy_out_of_pinned_memory_reaches_the_device)
{
  cuda_expected<cuda_stream> stream = cuda_stream::create();
  ASSERT_TRUE(stream.has_value()) << stream.error();

  cuda_expected<pinned_vector<int>> source = pinned_vector<int>::create(128);
  ASSERT_TRUE(source.has_value()) << source.error();
  std::iota(source.value().data(), source.value().data() + source.value().size(), 1);

  cuda_expected<device_vector<int>> destination = device_vector<int>::create(128);
  ASSERT_TRUE(destination.has_value()) << destination.error();

  cuda_result queued = copy_to_device_async(
      destination.value(), span<const int>(source.value().data(), source.value().size()), stream.value());
  ASSERT_TRUE(queued.has_value()) << queued.error();
  ASSERT_TRUE(stream.value().synchronize().has_value());

  std::vector<int> read_back(128);
  cuda_result      copied = copy_to_host(span<int>(read_back), destination.value());
  ASSERT_TRUE(copied.has_value()) << copied.error();
  for (std::size_t i = 0; i != read_back.size(); ++i) {
    ASSERT_EQ(read_back[i], static_cast<int>(i) + 1);
  }
}

TEST_F(cuda_adt_test, managed_vector_allocates_the_requested_size)
{
  cuda_expected<managed_vector<float>> block = managed_vector<float>::create(128);
  ASSERT_TRUE(block.has_value());
  EXPECT_EQ(block.value().size(), 128);
  EXPECT_EQ(block.value().size_bytes(), 128 * sizeof(float));
  EXPECT_NE(block.value().data(), nullptr);
  EXPECT_FALSE(block.value().empty());
}

TEST_F(cuda_adt_test, empty_managed_vector_is_valid)
{
  cuda_expected<managed_vector<float>> block = managed_vector<float>::create(0);
  ASSERT_TRUE(block.has_value());
  EXPECT_TRUE(block.value().empty());
  EXPECT_EQ(block.value().data(), nullptr);
}

TEST_F(cuda_adt_test, moved_from_managed_vector_releases_ownership)
{
  cuda_expected<managed_vector<int>> block = managed_vector<int>::create(16);
  ASSERT_TRUE(block.has_value());

  managed_vector<int> moved(std::move(block.value()));
  EXPECT_EQ(moved.size(), 16);
  EXPECT_NE(moved.data(), nullptr);
  EXPECT_TRUE(block.value().empty());
  EXPECT_EQ(block.value().data(), nullptr);
}

TEST_F(cuda_adt_test, managed_memory_is_addressable_from_the_host)
{
  cuda_expected<managed_vector<int>> block = managed_vector<int>::create(64);
  ASSERT_TRUE(block.has_value());

  // The point of a managed allocation: the host writes through the same pointer the device reads.
  std::iota(block.value().data(), block.value().data() + block.value().size(), 0);
  EXPECT_EQ(block.value().data()[0], 0);
  EXPECT_EQ(block.value().data()[63], 63);
}

TEST_F(cuda_adt_test, managed_memory_survives_a_prefetch_round_trip)
{
  cuda_expected<cuda_stream> stream = cuda_stream::create();
  ASSERT_TRUE(stream.has_value());
  cuda_expected<managed_vector<int>> block = managed_vector<int>::create(256);
  ASSERT_TRUE(block.has_value());

  std::iota(block.value().data(), block.value().data() + block.value().size(), 1);

  ASSERT_TRUE(block.value().prefetch(memory_location::device, 0, stream.value()).has_value());
  ASSERT_TRUE(block.value().prefetch(memory_location::host, 0, stream.value()).has_value());
  ASSERT_TRUE(stream.value().synchronize().has_value());

  EXPECT_EQ(block.value().data()[0], 1);
  EXPECT_EQ(block.value().data()[255], 256);
}

TEST_F(cuda_adt_test, managed_memory_advice_is_accepted)
{
  cuda_expected<managed_vector<int>> block = managed_vector<int>::create(64);
  ASSERT_TRUE(block.has_value());

  EXPECT_TRUE(block.value().advise_preferred_location(memory_location::device, 0).has_value());
  EXPECT_TRUE(block.value().advise_accessed_by(memory_location::host, 0).has_value());
}

TEST_F(cuda_adt_test, prefetching_an_empty_block_succeeds)
{
  cuda_expected<cuda_stream> stream = cuda_stream::create();
  ASSERT_TRUE(stream.has_value());
  managed_vector<int> block;

  EXPECT_TRUE(block.prefetch(memory_location::device, 0, stream.value()).has_value());
  EXPECT_TRUE(block.advise_accessed_by(memory_location::device, 0).has_value());
}

TEST_F(cuda_adt_test, device_properties_are_queried)
{
  cuda_device_properties properties = get_cuda_device_properties(0);

  // The values depend on the part the tests run on, so only their consistency is checked: an
  // integrated device shares its memory with the host and therefore reads managed pages directly.
  if (properties.integrated) {
    EXPECT_TRUE(properties.concurrent_managed_access);
  }
}

TEST_F(cuda_adt_test, unqueried_properties_are_all_false)
{
  // The conservative default matters: every property answers "assume nothing", so a backend that
  // never queried the device migrates the pages explicitly rather than reading them in place.
  //
  // The failed-query path is not exercised with an out-of-range device on purpose. The CUDA API
  // call it needs fails by design, and compute-sanitizer counts each such failure as an error,
  // which would hide real findings behind expected ones.
  cuda_device_properties properties;

  EXPECT_FALSE(properties.direct_managed_access_from_host);
  EXPECT_FALSE(properties.concurrent_managed_access);
  EXPECT_FALSE(properties.pageable_memory_uses_host_page_tables);
  EXPECT_FALSE(properties.integrated);
}

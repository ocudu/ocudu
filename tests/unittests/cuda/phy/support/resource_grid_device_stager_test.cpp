// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/cuda/adt/cuda_copy.h"
#include "ocudu/cuda/adt/cuda_stream.h"
#include "ocudu/cuda/phy/support/resource_grid_device_stager.h"
#include "ocudu/phy/support/resource_grid.h"
#include "ocudu/phy/support/support_factories.h"
#include <array>
#include <atomic>
#include <cuda_runtime.h>
#include <future>
#include <gtest/gtest.h>
#include <string>
#include <vector>

using namespace ocudu;
using namespace ocudu::cuda;

namespace {

constexpr unsigned nof_ports       = 2;
constexpr unsigned nof_symbols     = 14;
constexpr unsigned nof_subcarriers = 12 * 51;

constexpr std::chrono::microseconds wait_timeout{2000};

/// Returns true if a CUDA device is available to run the test.
bool has_cuda_device()
{
  int nof_devices = 0;
  return (cudaGetDeviceCount(&nof_devices) == cudaSuccess) && (nof_devices > 0);
}

/// \brief Holds a stream until the test lets it go.
///
/// The gate is a host function queued in the stream. CUDA runs it when the work queued before it
/// has finished, and the work queued after it waits until it returns, which is when \ref release()
/// is called. A test that needs work to stay outstanding while it asserts therefore does not have
/// to queue enough of it to outlast the assertion.
class stream_gate
{
public:
  ~stream_gate() { release(); }

  /// Queues the gate in \c stream. Work queued after this call waits for \ref release().
  bool hold(const cuda_stream& stream)
  {
    held = static_cast<cudaStream_t>(stream.native());
    if (cudaLaunchHostFunc(held, wait_for_release, this) != cudaSuccess) {
      held = nullptr;
      return false;
    }
    return true;
  }

  /// \brief Lets the stream go and waits until the gate has returned.
  ///
  /// Calling this more than once is allowed, so that a test that fails an assertion still leaves
  /// the stream running through the destructor.
  void release()
  {
    if (held == nullptr) {
      return;
    }
    if (!let_go.exchange(true)) {
      opened.set_value();
    }
    // The gate reads this object, so it must have returned before this object goes away.
    static_cast<void>(cudaStreamSynchronize(held));
    held = nullptr;
  }

private:
  static void CUDART_CB wait_for_release(void* data) { static_cast<stream_gate*>(data)->waiter.wait(); }

  std::promise<void>       opened;
  std::shared_future<void> waiter = opened.get_future();
  std::atomic<bool>        let_go{false};
  cudaStream_t             held = nullptr;
};

/// Returns the resource element a test grid holds at the given position.
cf_t test_value(unsigned port, unsigned symbol, unsigned subcarrier)
{
  float real = static_cast<float>((port * 31 + symbol * 7 + subcarrier) % 23) - 11.0F;
  float imag = static_cast<float>((port * 17 + symbol * 5 + subcarrier) % 19) - 9.0F;
  return {real, imag};
}

class resource_grid_device_stager_test : public ::testing::Test
{
protected:
  void SetUp() override
  {
    ASSERT_TRUE(has_cuda_device()) << "No CUDA device available";

    std::shared_ptr<resource_grid_factory> factory = create_resource_grid_factory();
    ASSERT_NE(factory, nullptr);

    grid = factory->create(nof_ports, nof_symbols, nof_subcarriers);
    ASSERT_NE(grid, nullptr);

    std::vector<cf_t> symbol_values(nof_subcarriers);
    for (unsigned port = 0; port != nof_ports; ++port) {
      for (unsigned symbol = 0; symbol != nof_symbols; ++symbol) {
        for (unsigned subcarrier = 0; subcarrier != nof_subcarriers; ++subcarrier) {
          symbol_values[subcarrier] = test_value(port, symbol, subcarrier);
        }
        grid->get_writer().put(port, symbol, 0, symbol_values);
      }
    }

    cuda_expected<cuda_stream> created_stream = cuda_stream::create();
    ASSERT_TRUE(created_stream.has_value()) << created_stream.error();
    stream = std::move(created_stream.value());
  }

  /// \brief Returns the device block of the stager read back into host memory.
  ///
  /// The staged grid occupies the first elements of the block, packed with the dimensions of the
  /// grid it was given.
  std::vector<cbf16_t> read_back(const resource_grid_device_stager& stager)
  {
    std::vector<cbf16_t> block(stager.get_grid().size());
    cuda_result          copied = copy_to_host(span<cbf16_t>(block), stager.get_grid());
    EXPECT_TRUE(copied.has_value()) << copied.error();
    return block;
  }

  std::unique_ptr<resource_grid> grid;
  cuda_stream                    stream;
};

} // namespace

TEST_F(resource_grid_device_stager_test, zero_dimensions_are_rejected)
{
  EXPECT_FALSE(resource_grid_device_stager::create(0, nof_symbols, nof_subcarriers).has_value());
  EXPECT_FALSE(resource_grid_device_stager::create(nof_ports, 0, nof_subcarriers).has_value());
  EXPECT_FALSE(resource_grid_device_stager::create(nof_ports, nof_symbols, 0).has_value());
}

TEST_F(resource_grid_device_stager_test, a_grid_larger_than_the_stager_is_rejected)
{
  // Each dimension is checked before anything is written, so the error names the stager rather
  // than coming from the copy that would have run past the end of the blocks.
  for (const std::array<unsigned, 3>& dimensions :
       {std::array<unsigned, 3>{nof_ports - 1, nof_symbols, nof_subcarriers},
        std::array<unsigned, 3>{nof_ports, nof_symbols - 1, nof_subcarriers},
        std::array<unsigned, 3>{nof_ports, nof_symbols, nof_subcarriers - 1}}) {
    cuda_expected<resource_grid_device_stager> stager =
        resource_grid_device_stager::create(dimensions[0], dimensions[1], dimensions[2]);
    ASSERT_TRUE(stager.has_value()) << stager.error();

    cuda_result staged = stager.value().stage(grid->get_reader(), stream, wait_timeout);
    ASSERT_FALSE(staged.has_value());
    EXPECT_NE(staged.error().find("larger than the stager"), std::string::npos) << staged.error();
  }
}

TEST_F(resource_grid_device_stager_test, the_staged_grid_holds_every_resource_element)
{
  cuda_expected<resource_grid_device_stager> stager =
      resource_grid_device_stager::create(nof_ports, nof_symbols, nof_subcarriers);
  ASSERT_TRUE(stager.has_value()) << stager.error();

  cuda_result staged = stager.value().stage(grid->get_reader(), stream, wait_timeout);
  ASSERT_TRUE(staged.has_value()) << staged.error();

  cuda_result synchronized = stream.synchronize();
  ASSERT_TRUE(synchronized.has_value()) << synchronized.error();

  EXPECT_EQ(stager.value().get_nof_ports(), nof_ports);
  EXPECT_EQ(stager.value().get_nof_symbols(), nof_symbols);
  EXPECT_EQ(stager.value().get_nof_subcarriers(), nof_subcarriers);

  // The resource elements are packed as [port][symbol][subcarrier], which is the layout the
  // kernels index.
  std::vector<cbf16_t> device_grid = read_back(stager.value());
  ASSERT_EQ(device_grid.size(), static_cast<std::size_t>(nof_ports) * nof_symbols * nof_subcarriers);

  for (unsigned port = 0; port != nof_ports; ++port) {
    for (unsigned symbol = 0; symbol != nof_symbols; ++symbol) {
      std::size_t offset = (static_cast<std::size_t>(port) * nof_symbols + symbol) * nof_subcarriers;
      for (unsigned subcarrier = 0; subcarrier != nof_subcarriers; ++subcarrier) {
        cf_t expected     = test_value(port, symbol, subcarrier);
        cf_t staged_value = to_cf(device_grid[offset + subcarrier]);
        ASSERT_NEAR(staged_value.real(), expected.real(), 0.5F)
            << "port " << port << " symbol " << symbol << " subcarrier " << subcarrier;
        ASSERT_NEAR(staged_value.imag(), expected.imag(), 0.5F)
            << "port " << port << " symbol " << symbol << " subcarrier " << subcarrier;
      }
    }
  }
}

TEST_F(resource_grid_device_stager_test, a_stager_holding_room_to_spare_packs_the_grid_it_is_given)
{
  // The blocks are allocated for the largest grid, so a smaller grid is packed with its own
  // dimensions rather than with the ones the blocks hold room for.
  cuda_expected<resource_grid_device_stager> stager =
      resource_grid_device_stager::create(nof_ports + 2, nof_symbols + 4, nof_subcarriers + 24);
  ASSERT_TRUE(stager.has_value()) << stager.error();

  cuda_result staged = stager.value().stage(grid->get_reader(), stream, wait_timeout);
  ASSERT_TRUE(staged.has_value()) << staged.error();
  ASSERT_TRUE(stream.synchronize().has_value());

  EXPECT_EQ(stager.value().get_nof_subcarriers(), nof_subcarriers);

  std::vector<cbf16_t> device_grid = read_back(stager.value());
  ASSERT_GT(device_grid.size(), static_cast<std::size_t>(nof_ports) * nof_symbols * nof_subcarriers);

  // The first element of the last port and symbol lands at the end of the packed grid.
  std::size_t offset   = (static_cast<std::size_t>(nof_ports - 1) * nof_symbols + (nof_symbols - 1)) * nof_subcarriers;
  cf_t        expected = test_value(nof_ports - 1, nof_symbols - 1, 0);
  EXPECT_NEAR(to_cf(device_grid[offset]).real(), expected.real(), 0.5F);
  EXPECT_NEAR(to_cf(device_grid[offset]).imag(), expected.imag(), 0.5F);
}

TEST_F(resource_grid_device_stager_test, dimensions_whose_product_would_wrap_are_refused)
{
  // The dimensions multiply into the number of resource elements the blocks are allocated for. A
  // product that wraps would allocate blocks smaller than the grid, and a later stage() would
  // write past them.
  constexpr unsigned half = 1U << 16;
  constexpr unsigned full = 1U << 31;

  EXPECT_FALSE(resource_grid_device_stager::create(full, full, full).has_value());
  EXPECT_FALSE(resource_grid_device_stager::create(half, half, full).has_value());
  EXPECT_FALSE(resource_grid_device_stager::create(1, full, full).has_value());

  // The dimensions must not be zero either.
  EXPECT_FALSE(resource_grid_device_stager::create(0, nof_symbols, nof_subcarriers).has_value());
}

TEST_F(resource_grid_device_stager_test, a_stream_that_does_not_drain_within_the_bound_is_given_up_on)
{
  cuda_expected<resource_grid_device_stager> stager =
      resource_grid_device_stager::create(nof_ports, nof_symbols, nof_subcarriers);
  ASSERT_TRUE(stager.has_value()) << stager.error();

  // The gate holds the stream for as long as this test needs, so the copy of the first grid stays
  // outstanding however fast the device is and however long the host is kept from running.
  stream_gate gate;
  ASSERT_TRUE(gate.hold(stream));

  // The copy of this grid is queued behind the gate, so the event recorded after it stays
  // outstanding until the gate is released.
  cuda_result staged = stager.value().stage(grid->get_reader(), stream, wait_timeout);
  ASSERT_TRUE(staged.has_value()) << staged.error();

  // The page-locked block is still waiting to be read, so the stager reports the wait rather than
  // overwriting it.
  cuda_result given_up = stager.value().stage(grid->get_reader(), stream, std::chrono::microseconds(1000));
  ASSERT_FALSE(given_up.has_value());

  // Once the gate lets the stream drain the block is free and the stager stages again.
  gate.release();
  ASSERT_TRUE(stream.synchronize().has_value());
  cuda_result retried = stager.value().stage(grid->get_reader(), stream, wait_timeout);
  EXPECT_TRUE(retried.has_value()) << retried.error();
}

TEST_F(resource_grid_device_stager_test, consecutive_stages_reuse_the_page_locked_block)
{
  cuda_expected<resource_grid_device_stager> stager =
      resource_grid_device_stager::create(nof_ports, nof_symbols, nof_subcarriers);
  ASSERT_TRUE(stager.has_value()) << stager.error();

  // The second call waits for the first copy to release the page-locked block before it writes it
  // again, so it neither fails nor corrupts what the first copy carried.
  for (unsigned repetition = 0; repetition != 8; ++repetition) {
    cuda_result staged = stager.value().stage(grid->get_reader(), stream, wait_timeout);
    ASSERT_TRUE(staged.has_value()) << "repetition " << repetition << ": " << staged.error();
  }
  ASSERT_TRUE(stream.synchronize().has_value());

  std::vector<cbf16_t> device_grid = read_back(stager.value());
  for (unsigned subcarrier = 0; subcarrier != nof_subcarriers; ++subcarrier) {
    cf_t expected = test_value(0, 0, subcarrier);
    ASSERT_NEAR(to_cf(device_grid[subcarrier]).real(), expected.real(), 0.5F) << "subcarrier " << subcarrier;
  }
}

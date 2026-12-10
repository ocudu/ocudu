// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/cuda/phy/support/resource_grid_device_stager.h"
#include "ocudu/cuda/adt/cuda_copy.h"
#include "ocudu/cuda/adt/cuda_stream.h"
#include "ocudu/phy/support/resource_grid_reader.h"
#include <algorithm>
#include <cstring>
#include <limits>

using namespace ocudu;
using namespace ocudu::cuda;

resource_grid_device_stager::resource_grid_device_stager(device_vector<cbf16_t> d_grid_,
                                                         pinned_vector<cbf16_t> staging_,
                                                         cuda_event             staged_,
                                                         unsigned               max_nof_ports_,
                                                         unsigned               max_nof_symbols_,
                                                         unsigned               max_nof_subcarriers_) :
  d_grid(std::move(d_grid_)),
  staging(std::move(staging_)),
  staged(std::move(staged_)),
  max_nof_ports(max_nof_ports_),
  max_nof_symbols(max_nof_symbols_),
  max_nof_subcarriers(max_nof_subcarriers_)
{
}

cuda_expected<resource_grid_device_stager>
resource_grid_device_stager::create(unsigned max_nof_ports, unsigned max_nof_symbols, unsigned max_nof_subcarriers)
{
  if ((max_nof_ports == 0) || (max_nof_symbols == 0) || (max_nof_subcarriers == 0)) {
    return make_unexpected(std::string("Resource grid device stager creation failed: the dimensions must not be zero"));
  }

  // The 3 dimensions multiply into a number of resource elements, and that product is what the
  // blocks are allocated for. A product that wraps asks for a block smaller than the grid, so the
  // dimensions that reach it are the ones whose product holds.
  std::size_t nof_re = static_cast<std::size_t>(max_nof_ports) * max_nof_symbols;
  if ((nof_re / max_nof_ports != max_nof_symbols) ||
      (nof_re > std::numeric_limits<std::size_t>::max() / max_nof_subcarriers)) {
    return make_unexpected(
        std::string("Resource grid device stager creation failed: the dimensions do not fit a resource element count"));
  }
  nof_re *= max_nof_subcarriers;

  cuda_expected<device_vector<cbf16_t>> d_grid = device_vector<cbf16_t>::create(nof_re);
  if (!d_grid.has_value()) {
    return make_unexpected(d_grid.error());
  }

  cuda_expected<pinned_vector<cbf16_t>> staging = pinned_vector<cbf16_t>::create(nof_re);
  if (!staging.has_value()) {
    return make_unexpected(staging.error());
  }

  cuda_expected<cuda_event> staged = cuda_event::create();
  if (!staged.has_value()) {
    return make_unexpected(staged.error());
  }

  return resource_grid_device_stager(std::move(d_grid.value()),
                                     std::move(staging.value()),
                                     std::move(staged.value()),
                                     max_nof_ports,
                                     max_nof_symbols,
                                     max_nof_subcarriers);
}

cuda_result resource_grid_device_stager::stage(const resource_grid_reader& grid,
                                               const cuda_stream&          stream,
                                               std::chrono::microseconds   wait_timeout)
{
  unsigned grid_nof_ports       = grid.get_nof_ports();
  unsigned grid_nof_symbols     = grid.get_nof_symbols();
  unsigned grid_nof_subcarriers = grid.get_nof_subc();

  if ((grid_nof_ports > max_nof_ports) || (grid_nof_symbols > max_nof_symbols) ||
      (grid_nof_subcarriers > max_nof_subcarriers)) {
    return make_unexpected(std::string("Resource grid device staging failed: the grid is larger than the stager"));
  }

  // The copy that the previous call queued reads the page-locked block, so that copy must finish
  // before this call writes the block again. The wait has a bound because the calling thread has a
  // deadline to meet: if the stream is stuck, this call gives up rather than wait for it.
  if (staged_recorded) {
    cuda_result ready = staged.wait_for(wait_timeout);
    if (!ready.has_value()) {
      // The copy has not finished, so it is still reading the page-locked block. The block must
      // not be written until a later check reports that the copy has finished. The next call to
      // this function makes that check.
      return ready;
    }
    staged_recorded = false;
  }

  // A record that failed left the copy of an earlier call reading the page-locked block with no
  // event to report when it stops. The block stays out of use until the stream drains, and this
  // wait is bounded for the reason the wait above is.
  if (drain_pending) {
    if (stream.native() != drain_stream) {
      return make_unexpected(
          std::string("Resource grid device staging failed: another stream still holds the page-locked block"));
    }

    cuda_expected<cuda_wait_outcome> drained = stream.synchronize_for(wait_timeout);
    if (!drained.has_value()) {
      return make_unexpected(drained.error());
    }
    if (drained.value() == cuda_wait_outcome::timed_out) {
      return make_unexpected(std::string("Resource grid device staging failed: the stream has not drained"));
    }
    drain_pending = false;
    drain_stream  = nullptr;
  }

  std::size_t port_stride = static_cast<std::size_t>(grid_nof_symbols) * grid_nof_subcarriers;
  for (unsigned port = 0; port != grid_nof_ports; ++port) {
    for (unsigned symbol = 0; symbol != grid_nof_symbols; ++symbol) {
      span<const cbf16_t> source = grid.get_view(port, symbol);
      unsigned            nof_re = std::min<unsigned>(grid_nof_subcarriers, source.size());
      std::memcpy(
          staging.data() + port * port_stride + symbol * grid_nof_subcarriers, source.data(), nof_re * sizeof(cbf16_t));
    }
  }

  std::size_t nof_re = static_cast<std::size_t>(grid_nof_ports) * port_stride;
  cuda_result queued = copy_to_device_async(d_grid, span<const cbf16_t>(staging.data(), nof_re), stream);
  if (!queued.has_value()) {
    return queued;
  }

  cuda_result recorded = staged.record(stream);
  if (!recorded.has_value()) {
    // The copy was queued, but the event that would report when it finishes was not recorded.
    // There is no longer any way to tell when the copy stops reading the page-locked block, so
    // this call waits for the whole stream instead. The wait is bounded because the calling thread
    // carries a deadline, and a wait that gives up leaves the block out of use for the next call.
    cuda_expected<cuda_wait_outcome> drained = stream.synchronize_for(wait_timeout);
    if (!drained.has_value() || (drained.value() == cuda_wait_outcome::timed_out)) {
      drain_pending = true;
      drain_stream  = stream.native();
    }
    return recorded;
  }

  staged_recorded = true;
  nof_ports       = grid_nof_ports;
  nof_symbols     = grid_nof_symbols;
  nof_subcarriers = grid_nof_subcarriers;

  return {};
}

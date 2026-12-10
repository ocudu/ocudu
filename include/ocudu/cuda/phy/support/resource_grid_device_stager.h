// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/adt/complex.h"
#include "ocudu/cuda/adt/cuda_error.h"
#include "ocudu/cuda/adt/cuda_event.h"
#include "ocudu/cuda/adt/device_vector.h"
#include "ocudu/cuda/adt/pinned_vector.h"
#include <chrono>

namespace ocudu {

class resource_grid_reader;

namespace cuda {

class cuda_stream;

/// \brief Device-resident copy of a resource grid.
///
/// A CUDA kernel reads resource elements only from memory that the device can address. A resource
/// grid is normally held in host memory, which the device cannot address, so its resource elements
/// are copied into device memory before the kernel runs. The copy is made from a page-locked block,
/// so that it can be queued on a stream instead of blocking the calling thread.
///
/// The device block and the page-locked block are both allocated once, for the largest grid that
/// the caller declares, and are kept for the lifetime of the stager.
class resource_grid_device_stager
{
public:
  /// \brief Allocates the blocks for a grid of up to the given dimensions.
  ///
  /// \param[in] max_nof_ports       Largest number of ports that the stager accepts.
  /// \param[in] max_nof_symbols     Largest number of OFDM symbols that the stager accepts.
  /// \param[in] max_nof_subcarriers Largest number of subcarriers that the stager accepts.
  /// \return The stager or a description of the error.
  static cuda_expected<resource_grid_device_stager>
  create(unsigned max_nof_ports, unsigned max_nof_symbols, unsigned max_nof_subcarriers);

  resource_grid_device_stager() = default;

  /// \brief Queues the copy of \c grid into device memory.
  ///
  /// \param[in] grid         Grid that is read on the host.
  /// \param[in] stream       Stream that the copy is queued in.
  /// \param[in] wait_timeout Longest time that the caller waits for the previous copy to release
  ///                         the page-locked block before giving up.
  /// \return A successful result, or a description of the error.
  ///
  /// \remark The call returns before the copy has reached the device. Work that reads the block
  /// returned by \ref get_grid() must be queued in \c stream which orders that work after the
  /// copy.
  ///
  /// \remark The block that \ref get_grid() returns is the same one on every call, and this call
  /// waits only for the copy that it queued itself. Work that still reads the grid of an earlier
  /// call must therefore be ordered before this one, by queueing this call in the stream that work
  /// runs in or by making \c stream wait for an event recorded after it. Otherwise the copy
  /// overwrites a grid that is still being read.
  ///
  /// \remark A call that gives up leaves the page-locked block in use by the copy that is still
  /// queued. The next call waits for that copy again, within \c wait_timeout, before it writes the
  /// block. While that copy is the one of a call whose event was not recorded, only \c stream of
  /// that call can report when it ends, so a call that arrives with another stream is refused.
  cuda_result
  stage(const resource_grid_reader& grid, const cuda_stream& stream, std::chrono::microseconds wait_timeout);

  /// \brief Returns the device block that holds the staged grid.
  ///
  /// The resource elements are packed as <tt>[port][symbol][subcarrier]</tt>. The packing uses the
  /// dimensions of the grid that was passed to the most recent \ref stage(), not the dimensions
  /// that the block has room for, so the staged grid occupies the first
  /// <tt>get_nof_ports() * get_nof_symbols() * get_nof_subcarriers()</tt> elements of the block.
  const device_vector<cbf16_t>& get_grid() const { return d_grid; }

  /// Returns the number of ports of the most recently staged grid.
  unsigned get_nof_ports() const { return nof_ports; }

  /// Returns the number of OFDM symbols of the most recently staged grid.
  unsigned get_nof_symbols() const { return nof_symbols; }

  /// Returns the number of subcarriers of the most recently staged grid.
  unsigned get_nof_subcarriers() const { return nof_subcarriers; }

private:
  resource_grid_device_stager(device_vector<cbf16_t> d_grid_,
                              pinned_vector<cbf16_t> staging_,
                              cuda_event             staged_,
                              unsigned               max_nof_ports_,
                              unsigned               max_nof_symbols_,
                              unsigned               max_nof_subcarriers_);

  /// Device block that holds the staged grid.
  device_vector<cbf16_t> d_grid;
  /// Page-locked block that the grid is copied into before the copy to the device is queued.
  pinned_vector<cbf16_t> staging;
  /// Event that is recorded after the copy that reads the page-locked block.
  cuda_event staged;
  /// True once \ref staged has been recorded at least once.
  bool staged_recorded = false;
  /// True while a copy may still be reading the page-locked block and no event reports when it
  /// stops, which is what recording \ref staged failing leaves behind.
  bool drain_pending = false;
  /// Stream that queued the copy \ref drain_pending stands for, as \c cuda_stream::native()
  /// reports it, and the only stream that can report when that copy ends.
  const void* drain_stream = nullptr;
  /// Largest number of ports that the blocks have room for.
  unsigned max_nof_ports = 0;
  /// Largest number of OFDM symbols that the blocks have room for.
  unsigned max_nof_symbols = 0;
  /// Largest number of subcarriers that the blocks have room for.
  unsigned max_nof_subcarriers = 0;
  /// Number of ports of the most recently staged grid.
  unsigned nof_ports = 0;
  /// Number of OFDM symbols of the most recently staged grid.
  unsigned nof_symbols = 0;
  /// Number of subcarriers of the most recently staged grid.
  unsigned nof_subcarriers = 0;
};

} // namespace cuda
} // namespace ocudu

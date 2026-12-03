// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "ocudu/adt/expected.h"
#include <string>

namespace ocudu {
namespace cuda {

/// \brief Properties of a CUDA device that decide how managed memory has to be handled.
///
/// The differences below are not performance tuning: reading device-resident managed pages from the
/// host is coherent on some GPUs and unsupported on others, so the same code either works or
/// returns wrong data depending on where it runs. A backend queries the device once and keeps the
/// answer.
struct cuda_device_properties {
  /// \brief True when the host may read managed pages that live in device memory.
  ///
  /// Reported by \c cudaDevAttrDirectManagedMemAccessFromHost. Where it is false, the pages have to
  /// be migrated back before the host touches them.
  bool direct_managed_access_from_host = false;
  /// \brief True when host and device may access a managed allocation at the same time.
  ///
  /// Reported by \c cudaDevAttrConcurrentManagedAccess.
  bool concurrent_managed_access = false;
  /// \brief True when the device walks the host page tables to reach pageable memory.
  ///
  /// Reported by \c cudaDevAttrPageableMemoryAccessUsesHostPageTables.
  bool pageable_memory_uses_host_page_tables = false;
  /// \brief True when the device shares its memory with the host.
  ///
  /// Reported by \c cudaDevAttrIntegrated, which is set on the Tegra devices.
  bool integrated = false;
};

/// \brief Queries the managed memory properties of a device.
///
/// \param[in] device_id Device to query.
/// \return The properties of the device, or all of them false when the query fails, which is the
/// conservative answer: it makes every caller migrate the pages explicitly.
cuda_device_properties get_cuda_device_properties(int device_id);

/// \brief Returns true if a CUDA device is present and usable.
///
/// \return True when the runtime reports at least one device, false when it reports none or the
/// query itself fails.
bool is_cuda_device_available();

/// Identity of the CUDA device the upper PHY would run on.
struct cuda_device_description {
  /// Index the CUDA runtime gives the device.
  int device_id = 0;
  /// Name the CUDA runtime reports for the device.
  std::string name;
  /// Major number of the compute capability of the device.
  int compute_capability_major = 0;
  /// Minor number of the compute capability of the device.
  int compute_capability_minor = 0;
};

/// \brief Describes the CUDA device the upper PHY would run on, or says what prevents it.
///
/// A build without CUDA support defines this function as well, where it reports that the build has
/// none. A caller can therefore tell the user what stops the acceleration in either build, instead
/// of leaving a configuration that asks for a device to fail somewhere further on.
///
/// The query creates no CUDA context, so it leaves the state of the device alone.
///
/// The query is not cheap timewise: the 1st call made after the driver has been idle enumerates the
/// devices and takes on the order of 1 second, and a call after that one takes tens of
/// milliseconds. A caller that asks on a start-up path, or asks more than once, should cache the
/// answer rather than ask again.
///
/// A failed query latches an error on the CUDA context, and this function reads that error away so
/// that it does not surface at an unrelated call. The CUDA runtime keeps 1 error per thread, so
/// that read takes an error the caller latched earlier and has not read with it.
///
/// A query that succeeds reads nothing away and leaves such an error where it was. A caller that
/// reads cudaGetLastError() itself therefore reads it before asking, rather than counting on this
/// function to leave it or to take it.
///
/// \return A description of the device or a phrase naming what prevents CUDA from being used,
/// written to read after "but".
expected<cuda_device_description, std::string> get_cuda_device();

} // namespace cuda
} // namespace ocudu

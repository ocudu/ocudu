// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/cuda/adt/pinned_vector.h"
#include <cuda_runtime.h>

using namespace ocudu;
using namespace ocudu::cuda;

cuda_expected<void*> ocudu::cuda::detail::pinned_allocate(std::size_t size)
{
  void*       ptr    = nullptr;
  cuda_result status = check_cuda_error(::cudaHostAlloc(&ptr, size, cudaHostAllocDefault), "page-locked allocation");
  if (!status.has_value()) {
    return make_unexpected(status.error());
  }

  return ptr;
}

void ocudu::cuda::detail::pinned_deallocate(void* ptr)
{
  if (ptr != nullptr) {
    // The caller is a destructor and has no way to report a failure.
    static_cast<void>(::cudaFreeHost(ptr));
  }
}

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/cuda/adt/device_vector.h"
#include <cuda_runtime.h>

using namespace ocudu;
using namespace ocudu::cuda;

cuda_expected<void*> ocudu::cuda::detail::device_allocate(std::size_t size)
{
  void*       ptr    = nullptr;
  cuda_result result = check_cuda_error(::cudaMalloc(&ptr, size), "device allocation");
  if (!result.has_value()) {
    return make_unexpected(result.error());
  }

  return ptr;
}

cuda_result ocudu::cuda::detail::device_copy(void* dst, const void* src, std::size_t size)
{
  // Whatever the streams of this library still hold queued may be writing the source block, and the
  // copy below would not wait for it: it runs on the default stream, which those streams are exempt
  // from ordering against.
  cuda_result status = check_cuda_error(::cudaDeviceSynchronize(), "device to device copy");
  if (!status.has_value()) {
    return status;
  }

  status = check_cuda_error(::cudaMemcpy(dst, src, size, cudaMemcpyDeviceToDevice), "device to device copy");
  if (!status.has_value()) {
    return status;
  }

  // Waiting here is what lets a kernel queued afterwards on any stream read what was copied.
  return check_cuda_error(::cudaDeviceSynchronize(), "device to device copy");
}

void ocudu::cuda::detail::device_deallocate(void* ptr)
{
  if (ptr == nullptr) {
    return;
  }

  // The result of cudaFree() is ignored on purpose: this runs from a destructor which has no way
  // to report an error, and a failure here means the CUDA context is already unusable.
  ::cudaFree(ptr);
}

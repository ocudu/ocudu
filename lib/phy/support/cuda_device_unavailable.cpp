// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

// Definition used when the build has no CUDA support. It reports that the build has none, so a
// caller can ask for the device unconditionally and tell the user why the acceleration is not
// there, instead of guarding the call with #ifdef and leaving the user without an explanation.

#include "ocudu/cuda/support/cuda_device.h"

using namespace ocudu;

expected<cuda::cuda_device_description, std::string> cuda::get_cuda_device()
{
  return make_unexpected(std::string("the build has no CUDA support"));
}

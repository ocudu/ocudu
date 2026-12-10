// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/scheduler/rrm/srs_resource_manager_factory.h"
#include "srs_resource_manager_impl.h"

using namespace ocudu;

std::unique_ptr<srs_resource_manager> ocudu::create_srs_resource_manager()
{
  return std::make_unique<srs_resource_manager_impl>();
}

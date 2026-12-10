// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/scheduler/rrm/srs_resource_manager.h"
#include <memory>

namespace ocudu {

/// Creates an SRS resource manager that applies to each cell the SRS policy of the cell's SRS type.
std::unique_ptr<srs_resource_manager> create_srs_resource_manager();

} // namespace ocudu

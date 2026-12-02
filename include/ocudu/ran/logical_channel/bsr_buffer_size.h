// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/adt/span.h"
#include "ocudu/ran/logical_channel/bsr_format.h"
#include <cstdint>

namespace ocudu {

/// \brief Gets the buffer size levels in bytes of a BSR format, as per TS 38.321, Tables 6.1.3.1-1 and 6.1.3.1-2.
///
/// Each level is the upper bound of its Buffer Size field, except the first, which is exact, and the last, which is
/// exceeded.
span<const uint32_t> get_buffer_size_levels(bsr_format format);

/// \brief Gets the Buffer Size field of a BSR that reports a number of bytes, as per TS 38.321, Section 6.1.3.1.
///
/// The field is the index of the lowest buffer size level that holds the number of bytes.
uint8_t bytes_to_buff_size_field(uint32_t nof_bytes, bsr_format format);

} // namespace ocudu

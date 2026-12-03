// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/adt/expected.h"
#include <chrono>
#include <cstdint>
#include <string>

namespace ocudu {

/// Accepted formats of a time string.
inline constexpr const char* ntn_timestamp_format = "YYYY-MM-DDTHH:MM:SS[.mmm][Z]";

/// \brief Parses a UTC date-time into milliseconds since the Unix epoch.
///
/// The only zone designator accepted is Z, and a zone offset is rejected. Fraction digits after the third are dropped.
expected<int64_t, std::string> parse_ntn_timestamp_ms(const std::string& datetime);

/// Parses a UTC date-time into a time point, as \c parse_ntn_timestamp_ms does.
expected<std::chrono::system_clock::time_point, std::string> parse_ntn_timestamp(const std::string& datetime);

} // namespace ocudu

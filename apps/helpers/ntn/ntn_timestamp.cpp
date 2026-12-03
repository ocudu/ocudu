// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ntn_timestamp.h"
#include "fmt/format.h"
#include <cctype>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <string_view>

ocudu::expected<int64_t, std::string> ocudu::parse_ntn_timestamp_ms(const std::string& datetime)
{
  const auto format_error = [&]() {
    return make_unexpected(fmt::format("Invalid datetime format (expected {})", ntn_timestamp_format));
  };
  const auto is_digit = [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; };

  // The fraction or the zone follows the seconds, so the search for them starts after the date.
  size_t             base_end = datetime.find_first_of(".Zz", 10);
  std::tm            tm       = {};
  std::istringstream ss(datetime.substr(0, base_end));
  ss >> std::get_time(&tm, "%Y-%m-%dT%H:%M:%S");
  if (ss.fail() or ss.peek() != std::istringstream::traits_type::eof()) {
    return format_error();
  }
  std::string_view rest =
      base_end == std::string::npos ? std::string_view{} : std::string_view(datetime).substr(base_end);

  int64_t milliseconds = 0;
  if (not rest.empty() and rest.front() == '.') {
    rest.remove_prefix(1);
    size_t nof_digits = 0;
    while (nof_digits < rest.size() and is_digit(rest[nof_digits])) {
      ++nof_digits;
    }
    if (nof_digits == 0) {
      return format_error();
    }
    for (size_t i = 0; i != 3; ++i) {
      milliseconds = milliseconds * 10 + (i < nof_digits ? rest[i] - '0' : 0);
    }
    rest.remove_prefix(nof_digits);
  }

  if (not rest.empty() and rest != "Z" and rest != "z") {
    return format_error();
  }
  return static_cast<int64_t>(timegm(&tm)) * 1000 + milliseconds;
}

ocudu::expected<std::chrono::system_clock::time_point, std::string>
ocudu::parse_ntn_timestamp(const std::string& datetime)
{
  auto ms = parse_ntn_timestamp_ms(datetime);
  if (not ms) {
    return make_unexpected(ms.error());
  }
  return std::chrono::system_clock::time_point(std::chrono::milliseconds(*ms));
}

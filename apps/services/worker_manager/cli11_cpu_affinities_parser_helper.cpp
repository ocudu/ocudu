// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "cli11_cpu_affinities_parser_helper.h"
#include "os_sched_affinity_manager.h"
#include "ocudu/adt/expected.h"
#include "ocudu/adt/interval.h"
#include "ocudu/support/string_parsing_utils.h"
#include <sstream>

using namespace ocudu;

static error_type<std::string> is_valid_cpu_index(unsigned cpu_idx)
{
  std::string error_message =
      fmt::format("Invalid CPU core selected '{}'. Valid CPU ids: {}",
                  cpu_idx,
                  span<const size_t>(os_sched_affinity_bitmask::available_cpus().get_cpu_ids()));

  os_sched_affinity_bitmask one_cpu_mask;
  if (cpu_idx >= one_cpu_mask.size()) {
    return make_unexpected(error_message);
  }
  one_cpu_mask.set(cpu_idx);
  if (not one_cpu_mask.subtract(os_sched_affinity_bitmask::available_cpus()).empty()) {
    return make_unexpected(error_message);
  }
  return default_success_t();
}

/// Returns the given string without leading and trailing whitespace.
static std::string_view trim_whitespace(std::string_view value)
{
  auto first = value.find_first_not_of(" \t");
  if (first == std::string_view::npos) {
    return {};
  }
  auto last = value.find_last_not_of(" \t");
  return value.substr(first, last - first + 1);
}

static expected<unsigned, std::string> parse_one_cpu(const std::string& value)
{
  expected<int, std::string> result = parse_int<int>(trim_whitespace(value));

  if (not result.has_value()) {
    return make_unexpected(fmt::format("Could not parse '{}' string as a CPU index", value));
  }

  error_type<std::string> validation_result = is_valid_cpu_index(result.value());
  if (not validation_result.has_value()) {
    return make_unexpected(validation_result.error());
  }

  return result.value();
}

static expected<interval<unsigned, true>, std::string> parse_cpu_range(const std::string& value)
{
  std::vector<unsigned> range;
  std::stringstream     ss(value);
  while (ss.good()) {
    std::string str;
    getline(ss, str, '-');
    auto parse_result = parse_one_cpu(str);
    if (not parse_result.has_value()) {
      return make_unexpected(fmt::format("{}. Could not parse '{}' as a range", parse_result.error(), value));
    }

    range.push_back(parse_result.value());
  }

  // A range is defined by two numbers.
  if (range.size() != 2) {
    return make_unexpected(fmt::format("Could not parse '{}' as a range", value));
  }

  if (range[1] <= range[0]) {
    return make_unexpected(fmt::format("Invalid CPU core range detected [{}-{}]", range[0], range[1]));
  }

  // The endpoints are already validated, ensure all the CPUs in between are available too.
  os_sched_affinity_bitmask range_mask;
  // Add 1 to the stop value as the fill method excludes the end position.
  range_mask.fill(range[0], range[1] + 1);
  auto invalid_cpus = range_mask.subtract(os_sched_affinity_bitmask::available_cpus());
  if (not invalid_cpus.empty()) {
    return make_unexpected(fmt::format("Invalid CPU cores selected {}. Valid CPU ids: {}",
                                       span<const size_t>(invalid_cpus),
                                       span<const size_t>(os_sched_affinity_bitmask::available_cpus().get_cpu_ids())));
  }

  return interval<unsigned, true>(range[0], range[1]);
}

void ocudu::parse_affinity_mask(os_sched_affinity_bitmask& mask,
                                const std::string&         value,
                                const std::string&         property_name)
{
  std::stringstream ss(value);

  while (ss.good()) {
    std::string str;
    getline(ss, str, ',');
    if (str.find('-') != std::string::npos) {
      auto range = parse_cpu_range(str);
      if (not range.has_value()) {
        report_error("{} in the '{}' property", range.error(), property_name);
      }

      // Add 1 to the stop value as the fill method excludes the end position.
      mask.fill(range.value().start(), range.value().stop() + 1);
    } else {
      auto cpu_idx = parse_one_cpu(str);
      if (not cpu_idx.has_value()) {
        report_error("{} in the '{}' property", cpu_idx.error(), property_name);
      }

      mask.set(cpu_idx.value());
    }
  }
}

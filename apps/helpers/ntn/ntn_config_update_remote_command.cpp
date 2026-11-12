// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ntn_config_update_remote_command.h"
#include "nlohmann/json.hpp"
#include "ocudu/adt/expected.h"
#include "ocudu/ran/ntn.h"
#include "ocudu/support/json_utils.h"
#include <cctype>
#include <ctime>
#include <initializer_list>
#include <iomanip>
#include <sstream>
#include <string_view>

using namespace ocudu;
using namespace ocudu_ntn;

namespace ocudu {

OCUDU_JSON_DEFINE_TYPE_STRUCT(feeder_link_info_t,
                              (enable_doppler_compensation, "enable_doppler_compensation"),
                              (dl_freq, "dl_freq"),
                              (ul_freq, "ul_freq"))

OCUDU_JSON_DEFINE_TYPE_STRUCT(geodetic_coordinates_t,
                              (latitude, "latitude"),
                              (longitude, "longitude"),
                              (altitude, "altitude"))

OCUDU_JSON_DEFINE_TYPE_STRUCT(ecef_coordinates_t,
                              (position_x, "position_x"),
                              (position_y, "position_y"),
                              (position_z, "position_z"),
                              (velocity_vx, "velocity_vx"),
                              (velocity_vy, "velocity_vy"),
                              (velocity_vz, "velocity_vz"))

OCUDU_JSON_DEFINE_TYPE_STRUCT(orbital_coordinates_t,
                              (semi_major_axis, "semi_major_axis"),
                              (eccentricity, "eccentricity"),
                              (periapsis, "periapsis"),
                              (longitude, "longitude"),
                              (inclination, "inclination"),
                              (mean_anomaly, "mean_anomaly"))
} // namespace ocudu

static expected<plmn_identity, std::string> parse_plmn(const nlohmann::json& json)
{
  auto plmn_result = validate_json<std::string>(json, "plmn");
  if (!plmn_result) {
    return make_unexpected(plmn_result.error());
  }
  auto plmn = plmn_identity::parse(plmn_result->get_ref<const nlohmann::json::string_t&>());
  if (!plmn) {
    return make_unexpected("Invalid PLMN identity value");
  }
  return *plmn;
}

static expected<nr_cell_identity, std::string> parse_nci(const nlohmann::json& json)
{
  auto nci_result = validate_json<uint64_t>(json, "nci");
  if (!nci_result) {
    return make_unexpected(nci_result.error());
  }
  auto nci = nr_cell_identity::create(nci_result->get<uint64_t>());
  if (!nci) {
    return make_unexpected("Invalid NR cell identity value");
  }
  return *nci;
}

/// Accepted formats of a time string, quoted in error messages.
static constexpr const char* timestamp_format = "YYYY-MM-DDTHH:MM:SS[.mmm][Z]";

/// Parses a UTC date-time into milliseconds since the Unix epoch. The only zone designator accepted is Z: an offset is
/// rejected rather than ignored. Fraction digits after the third are dropped.
static expected<int64_t, std::string> parse_timestamp_ms(const std::string& datetime)
{
  const auto format_error = [&]() {
    return make_unexpected(fmt::format("Invalid datetime format (expected {})", timestamp_format));
  };
  const auto is_digit = [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; };

  // The fraction or the zone follows the seconds, so the search for them starts after the date.
  size_t             base_end = datetime.find_first_of(".Zz", 10);
  std::tm            tm       = {};
  std::istringstream ss(datetime.substr(0, base_end));
  ss >> std::get_time(&tm, "%Y-%m-%dT%H:%M:%S");
  if (ss.fail() || ss.peek() != std::istringstream::traits_type::eof()) {
    return format_error();
  }
  std::string_view rest =
      base_end == std::string::npos ? std::string_view{} : std::string_view(datetime).substr(base_end);

  int64_t milliseconds = 0;
  if (!rest.empty() && rest.front() == '.') {
    rest.remove_prefix(1);
    size_t nof_digits = 0;
    while (nof_digits < rest.size() && is_digit(rest[nof_digits])) {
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

  if (!rest.empty() && rest != "Z" && rest != "z") {
    return format_error();
  }
  return static_cast<int64_t>(timegm(&tm)) * 1000 + milliseconds;
}

/// \brief Largest count of milliseconds since the Unix epoch that a system clock time point holds.
///
/// The clock counts nanoseconds, so converting a larger count overflows the multiplication instead of saturating.
static constexpr int64_t max_timestamp_ms =
    std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::duration::max()).count();

/// \brief Parses json, given as milliseconds since the Unix epoch or as a UTC string, into a time point.
///
/// \param key Name of the field json came from, used in error messages.
static expected<std::chrono::system_clock::time_point, std::string> parse_time_value(const nlohmann::json& json,
                                                                                     std::string_view      key)
{
  const auto range_error = [&]() {
    return make_unexpected(
        fmt::format("'{}' must be in range [{}, {}] milliseconds", key, -max_timestamp_ms, max_timestamp_ms));
  };

  int64_t ms;
  if (json.is_number_unsigned()) {
    // Read as 64 bits unsigned so that a value above the signed range fails the check instead of wrapping around.
    if (json.get<uint64_t>() > static_cast<uint64_t>(max_timestamp_ms)) {
      return range_error();
    }
    ms = static_cast<int64_t>(json.get<uint64_t>());
  } else if (json.is_number_integer()) {
    ms = json.get<int64_t>();
  } else if (json.is_string()) {
    auto ms_result = parse_timestamp_ms(json.get<std::string>());
    if (!ms_result) {
      return make_unexpected(fmt::format("Failed to parse '{}': {}", key, ms_result.error()));
    }
    ms = *ms_result;
  } else {
    // A fractional number lands here: reading one as an integer is undefined once it leaves the integer range.
    return make_unexpected(
        fmt::format("'{}' must be either a number (milliseconds) or a string ({})", key, timestamp_format));
  }
  if (ms > max_timestamp_ms or ms < -max_timestamp_ms) {
    return range_error();
  }
  return std::chrono::system_clock::time_point(std::chrono::milliseconds(ms));
}

/// Parses the time field key of json, given as milliseconds since the Unix epoch or as a UTC string.
static expected<std::chrono::system_clock::time_point, std::string> parse_time_field(const nlohmann::json& json,
                                                                                     const char*           key)
{
  auto it = json.find(key);
  if (it == json.end()) {
    return make_unexpected(fmt::format("'{}' is required", key));
  }
  return parse_time_value(*it, key);
}

/// Parses the satellite index field key of json.
static expected<unsigned, std::string> parse_satellite_idx(const nlohmann::json& json, const char* key)
{
  // Read as 64 bits so that a value above 32 bits fails the range check instead of wrapping around.
  auto result = validate_json<uint64_t>(json, key);
  if (!result) {
    return make_unexpected(result.error());
  }
  const uint64_t satellite_idx = result->get<uint64_t>();
  if (satellite_idx > ocudu_ntn::MAX_NTN_SATELLITE_IDX) {
    return make_unexpected(
        fmt::format("'{}' must be in range [0, {}]", key, static_cast<unsigned>(ocudu_ntn::MAX_NTN_SATELLITE_IDX)));
  }
  return static_cast<unsigned>(satellite_idx);
}

/// \brief Fails if the object json carries a field that keys does not list.
///
/// The parser reads the fields it knows and would otherwise drop the rest without a word, so that a misspelled or
/// obsolete field looks like an update that worked and changed nothing.
/// \param path Location of json in the request, used in error messages.
static error_type<std::string>
reject_unknown_fields(const nlohmann::json& json, std::string_view path, std::initializer_list<const char*> keys)
{
  for (auto it = json.begin(); it != json.end(); ++it) {
    bool known = false;
    for (const char* key : keys) {
      known = known or it.key() == key;
    }
    if (not known) {
      return make_unexpected(fmt::format("'{}.{}' is not a supported field", path, it.key()));
    }
  }
  return {};
}

static expected<std::chrono::system_clock::time_point, std::string> parse_epoch_time(const nlohmann::json& json)
{
  auto epoch_field = json.find("epoch_timestamp");
  if (epoch_field == json.end()) {
    return make_unexpected("'epoch_timestamp' field is required");
  }

  // Parse epoch_timestamp as milliseconds (number or ISO string).
  int64_t epoch_ms;

  if (epoch_field->is_number()) {
    // Parse as milliseconds (Unix timestamp).
    auto epoch_ms_result = validate_json<uint64_t>(json, "epoch_timestamp");
    if (!epoch_ms_result) {
      return make_unexpected(epoch_ms_result.error());
    }
    // Check the range before narrowing, as a count above the signed range wraps around when read as int64.
    if (epoch_ms_result->get<uint64_t>() > static_cast<uint64_t>(max_timestamp_ms)) {
      return make_unexpected(
          fmt::format("'epoch_timestamp' must be at most {} milliseconds", static_cast<uint64_t>(max_timestamp_ms)));
    }
    epoch_ms = static_cast<int64_t>(epoch_ms_result->get<uint64_t>());
  } else if (epoch_field->is_string()) {
    // Parse as a UTC time string.
    auto epoch_ms_result = parse_timestamp_ms(epoch_field->get<std::string>());
    if (!epoch_ms_result) {
      return make_unexpected(fmt::format("Failed to parse 'epoch_timestamp': {}", epoch_ms_result.error()));
    }
    epoch_ms = *epoch_ms_result;
  } else {
    return make_unexpected(
        fmt::format("'epoch_timestamp' must be either a number (milliseconds) or a string ({})", timestamp_format));
  }
  if (epoch_ms > max_timestamp_ms) {
    return make_unexpected(
        fmt::format("'epoch_timestamp' must be at most {} milliseconds", static_cast<uint64_t>(max_timestamp_ms)));
  }

  // The epoch may lie in the past: the orbit is propagated from it.
  return std::chrono::system_clock::time_point(std::chrono::milliseconds(epoch_ms));
}

static expected<std::optional<feeder_link_info_t>, std::string> parse_feeder_link_info(const nlohmann::json& json)
{
  if (json.contains("feeder_link_info")) {
    auto feeder_link_result = validate_json<feeder_link_info_t>(json, "feeder_link_info");
    if (!feeder_link_result) {
      return make_unexpected(feeder_link_result.error());
    }
    auto unknown = reject_unknown_fields(
        json.at("feeder_link_info"), "feeder_link_info", {"enable_doppler_compensation", "dl_freq", "ul_freq"});
    if (!unknown) {
      return make_unexpected(unknown.error());
    }
    return *feeder_link_result;
  }
  return std::nullopt;
}

static expected<ntn_polarization_t::polarization_type, std::string> parse_polarization_type(const std::string& s)
{
  if (s == to_string(ntn_polarization_t::polarization_type::rhcp)) {
    return ntn_polarization_t::polarization_type::rhcp;
  }
  if (s == to_string(ntn_polarization_t::polarization_type::lhcp)) {
    return ntn_polarization_t::polarization_type::lhcp;
  }
  if (s == to_string(ntn_polarization_t::polarization_type::linear)) {
    return ntn_polarization_t::polarization_type::linear;
  }
  return make_unexpected(fmt::format("Invalid polarization type '{}' (expected 'rhcp', 'lhcp', or 'linear')", s));
}

static expected<std::optional<ntn_polarization_t>, std::string> parse_polarization(const nlohmann::json& json)
{
  if (!json.contains("polarization")) {
    return std::nullopt;
  }
  const auto& pol_json = json["polarization"];
  if (!pol_json.is_object()) {
    return make_unexpected("'polarization' must be an object");
  }
  auto unknown = reject_unknown_fields(pol_json, "polarization", {"dl", "ul"});
  if (!unknown) {
    return make_unexpected(unknown.error());
  }
  ntn_polarization_t pol;
  if (pol_json.contains("dl")) {
    auto dl_json = validate_json<std::string>(pol_json, "dl");
    if (!dl_json) {
      return make_unexpected(fmt::format("'polarization.dl': {}", dl_json.error()));
    }
    auto dl_result = parse_polarization_type(dl_json->get<std::string>());
    if (!dl_result) {
      return make_unexpected(fmt::format("Invalid 'polarization.dl': {}", dl_result.error()));
    }
    pol.dl = *dl_result;
  }
  if (pol_json.contains("ul")) {
    auto ul_json = validate_json<std::string>(pol_json, "ul");
    if (!ul_json) {
      return make_unexpected(fmt::format("'polarization.ul': {}", ul_json.error()));
    }
    auto ul_result = parse_polarization_type(ul_json->get<std::string>());
    if (!ul_result) {
      return make_unexpected(fmt::format("Invalid 'polarization.ul': {}", ul_result.error()));
    }
    pol.ul = *ul_result;
  }
  return pol;
}

static expected<std::optional<std::chrono::system_clock::time_point>, std::string>
parse_t_service(const nlohmann::json& json)
{
  if (!json.contains("t_service")) {
    return std::nullopt;
  }
  auto result = parse_time_value(json["t_service"], "t_service");
  if (!result) {
    return make_unexpected(result.error());
  }
  return *result;
}

static expected<std::optional<std::vector<ntn_neighbor_cell_update_info>>, std::string>
parse_ncells(const nlohmann::json& json)
{
  if (!json.contains("ncells")) {
    return std::nullopt;
  }

  const auto& ncells_json = json["ncells"];
  // A null removes the neighbours, as an empty list does.
  if (ncells_json.is_null()) {
    return std::vector<ntn_neighbor_cell_update_info>{};
  }
  if (!ncells_json.is_array()) {
    return make_unexpected("'ncells' must be an array");
  }

  if (ncells_json.size() > MAX_NOF_NTN_NEIGHBORS) {
    return make_unexpected(
        fmt::format("'ncells' supports at most {} entries", static_cast<unsigned>(MAX_NOF_NTN_NEIGHBORS)));
  }

  std::vector<ntn_neighbor_cell_update_info> ncells;
  ncells.reserve(ncells_json.size());

  for (size_t i = 0; i != ncells_json.size(); ++i) {
    const auto& entry = ncells_json[i];
    if (!entry.is_object()) {
      return make_unexpected(fmt::format("'ncells[{}]' must be an object", i));
    }

    auto unknown = reject_unknown_fields(entry, fmt::format("ncells[{}]", i), {"pci", "carrier_freq", "satellite_idx"});
    if (!unknown) {
      return make_unexpected(unknown.error());
    }

    ntn_neighbor_cell_update_info neigh;
    if (entry.contains("satellite_idx")) {
      auto result = parse_satellite_idx(entry, "satellite_idx");
      if (!result) {
        return make_unexpected(fmt::format("'ncells[{}].satellite_idx': {}", i, result.error()));
      }
      neigh.satellite_idx = *result;
    }
    if (entry.contains("pci")) {
      auto result = validate_json<unsigned>(entry, "pci");
      if (!result) {
        return make_unexpected(fmt::format("'ncells[{}].pci': {}", i, result.error()));
      }
      unsigned pci_val = result->get<unsigned>();
      if (pci_val > MAX_PCI) {
        return make_unexpected(fmt::format("'ncells[{}].pci' must be in range [0, {}]", i, MAX_PCI));
      }
      neigh.phys_cell_id = static_cast<pci_t>(pci_val);
    }

    if (entry.contains("carrier_freq")) {
      auto result = validate_json<unsigned>(entry, "carrier_freq");
      if (!result) {
        return make_unexpected(fmt::format("'ncells[{}].carrier_freq': {}", i, result.error()));
      }
      unsigned arfcn = result->get<unsigned>();
      if (arfcn > 3279165U) {
        return make_unexpected(fmt::format("'ncells[{}].carrier_freq' must be in range [0, 3279165]", i));
      }
      neigh.carrier_freq = arfcn_t{arfcn};
    }

    ncells.push_back(neigh);
  }

  return ncells;
}

static expected<ntn_ephemeris_info_t, std::string> parse_ephemeris_info(const nlohmann::json& json)
{
  auto ephemeris_info_it = json.find("ephemeris_info");
  if (ephemeris_info_it == json.end()) {
    return make_unexpected("'ephemeris_info' object is missing and it is mandatory");
  }
  // Exactly one of the position_velocity and orbital choices, in physical units. Naming the choice comes first, so
  // that a misspelled or renamed key is reported as the missing choice it is.
  const bool has_state_vector = ephemeris_info_it->contains("position_velocity");
  if (has_state_vector == ephemeris_info_it->contains("orbital")) {
    return make_unexpected("'ephemeris_info' must hold exactly one of 'position_velocity' and 'orbital'");
  }
  auto unknown = reject_unknown_fields(*ephemeris_info_it, "ephemeris_info", {"position_velocity", "orbital"});
  if (!unknown) {
    return make_unexpected(unknown.error());
  }
  if (has_state_vector) {
    auto result = validate_json<ecef_coordinates_t>(*ephemeris_info_it, "position_velocity");
    if (!result) {
      return make_unexpected(result.error());
    }
    auto unknown_state_vector =
        reject_unknown_fields((*ephemeris_info_it)["position_velocity"],
                              "ephemeris_info.position_velocity",
                              {"position_x", "position_y", "position_z", "velocity_vx", "velocity_vy", "velocity_vz"});
    if (!unknown_state_vector) {
      return make_unexpected(unknown_state_vector.error());
    }
    return result->get<ecef_coordinates_t>();
  }
  auto result = validate_json<orbital_coordinates_t>(*ephemeris_info_it, "orbital");
  if (!result) {
    return make_unexpected(result.error());
  }
  auto unknown_orbital = reject_unknown_fields(
      (*ephemeris_info_it)["orbital"],
      "ephemeris_info.orbital",
      {"semi_major_axis", "eccentricity", "periapsis", "longitude", "inclination", "mean_anomaly"});
  if (!unknown_orbital) {
    return make_unexpected(unknown_orbital.error());
  }
  return result->get<orbital_coordinates_t>();
}

static expected<ntn_config, std::string> parse_sat_switch_ntn_cfg(const nlohmann::json& json)
{
  if (!json.is_object()) {
    return make_unexpected("'sat_switch_with_resync.ntn_cfg' must be an object");
  }
  auto unknown = reject_unknown_fields(
      json,
      "sat_switch_with_resync.ntn_cfg",
      {"cell_specific_koffset", "k_mac", "ntn_ul_sync_validity_dur", "ta_report", "polarization"});
  if (!unknown) {
    return make_unexpected(unknown.error());
  }

  ntn_config cfg;

  if (json.contains("cell_specific_koffset")) {
    auto result = validate_json<unsigned>(json, "cell_specific_koffset");
    if (!result) {
      return make_unexpected(result.error());
    }
    cfg.cell_specific_koffset = std::chrono::milliseconds(result->get<unsigned>());
  }

  if (json.contains("k_mac")) {
    auto result = validate_json<unsigned>(json, "k_mac");
    if (!result) {
      return make_unexpected(result.error());
    }
    cfg.k_mac = std::chrono::milliseconds(result->get<unsigned>());
  }

  if (json.contains("ntn_ul_sync_validity_dur")) {
    auto result = validate_json<unsigned>(json, "ntn_ul_sync_validity_dur");
    if (!result) {
      return make_unexpected(result.error());
    }
    cfg.ntn_ul_sync_validity_dur = result->get<unsigned>();
  }

  if (json.contains("ta_report")) {
    auto result = validate_json<bool>(json, "ta_report");
    if (!result) {
      return make_unexpected(result.error());
    }
    cfg.ta_report = result->get<bool>();
  }

  auto pol_result = parse_polarization(json);
  if (!pol_result) {
    return make_unexpected(pol_result.error());
  }
  cfg.polarization = *pol_result;

  return cfg;
}

static expected<std::optional<ntn_sat_switch_update_info>, std::string>
parse_sat_switch_with_resync(const nlohmann::json& json)
{
  if (!json.contains("sat_switch_with_resync")) {
    return std::nullopt;
  }

  const auto& sat_json = json["sat_switch_with_resync"];
  if (!sat_json.is_object()) {
    return make_unexpected("'sat_switch_with_resync' must be an object");
  }
  auto unknown = reject_unknown_fields(
      sat_json, "sat_switch_with_resync", {"satellite_idx", "t_service_start", "ssb_time_offset_sf", "ntn_cfg"});
  if (!unknown) {
    return make_unexpected(unknown.error());
  }

  ntn_sat_switch_update_info sat;

  if (!sat_json.contains("satellite_idx")) {
    return make_unexpected("'sat_switch_with_resync.satellite_idx' is required");
  }
  auto sat_idx_result = parse_satellite_idx(sat_json, "satellite_idx");
  if (!sat_idx_result) {
    return make_unexpected(fmt::format("'sat_switch_with_resync.satellite_idx': {}", sat_idx_result.error()));
  }
  sat.satellite_idx = *sat_idx_result;

  if (sat_json.contains("t_service_start")) {
    auto result = parse_time_field(sat_json, "t_service_start");
    if (!result) {
      return make_unexpected(fmt::format("Failed to parse 'sat_switch_with_resync': {}", result.error()));
    }
    sat.t_service_start = *result;
  }

  if (sat_json.contains("ssb_time_offset_sf")) {
    auto result = validate_json<unsigned>(sat_json, "ssb_time_offset_sf");
    if (!result) {
      return make_unexpected(result.error());
    }
    unsigned val = result->get<unsigned>();
    if (val > 159) {
      return make_unexpected("'sat_switch_with_resync.ssb_time_offset_sf' must be in range [0, 159]");
    }
    sat.ssb_time_offset_sf = sat_switch_with_resync_t::ssb_time_offset_t{static_cast<uint8_t>(val)};
  }

  if (!sat_json.contains("ntn_cfg")) {
    return make_unexpected("'sat_switch_with_resync.ntn_cfg' is required when sat_switch_with_resync is present");
  }

  auto ntn_cfg_result = parse_sat_switch_ntn_cfg(sat_json["ntn_cfg"]);
  if (!ntn_cfg_result) {
    return make_unexpected(fmt::format("Failed to parse 'sat_switch_with_resync.ntn_cfg': {}", ntn_cfg_result.error()));
  }
  sat.ntn_cfg = *ntn_cfg_result;

  return sat;
}

/// Parses the time window of a cell update.
static expected<ntn_time_window, std::string> parse_time_window(const nlohmann::json& json)
{
  if (!json.is_object()) {
    return make_unexpected("'time_window' must be an object");
  }
  auto unknown = reject_unknown_fields(json, "time_window", {"start_time", "end_time"});
  if (!unknown) {
    return make_unexpected(unknown.error());
  }
  auto start = parse_time_field(json, "start_time");
  if (!start) {
    return make_unexpected(fmt::format("'time_window': {}", start.error()));
  }
  auto end = parse_time_field(json, "end_time");
  if (!end) {
    return make_unexpected(fmt::format("'time_window': {}", end.error()));
  }
  if (*end <= *start) {
    return make_unexpected("'time_window.end_time' must be later than 'time_window.start_time'");
  }
  if (*end < std::chrono::system_clock::now()) {
    return make_unexpected("'time_window.end_time' value is in past");
  }
  return ntn_time_window{*start, *end};
}

/// Parses one entry of the satellites list.
static expected<ntn_satellite_update_info, std::string> parse_satellite(const nlohmann::json& json, size_t index)
{
  if (!json.is_object()) {
    return make_unexpected(fmt::format("'satellites[{}]' must be an object", index));
  }
  auto unknown = reject_unknown_fields(json,
                                       fmt::format("satellites[{}]", index),
                                       {"satellite_idx", "epoch_timestamp", "ephemeris_info", "gateway_location"});
  if (!unknown) {
    return make_unexpected(unknown.error());
  }
  ntn_satellite_update_info sat;

  auto sat_idx_result = parse_satellite_idx(json, "satellite_idx");
  if (!sat_idx_result) {
    return make_unexpected(fmt::format("'satellites[{}]': {}", index, sat_idx_result.error()));
  }
  sat.satellite_idx = *sat_idx_result;

  auto epoch_result = parse_epoch_time(json);
  if (!epoch_result) {
    return make_unexpected(fmt::format("'satellites[{}]': {}", index, epoch_result.error()));
  }
  sat.epoch_time = *epoch_result;

  auto ephemeris_result = parse_ephemeris_info(json);
  if (!ephemeris_result) {
    return make_unexpected(fmt::format("'satellites[{}]': {}", index, ephemeris_result.error()));
  }
  sat.ephemeris_info = *ephemeris_result;

  if (json.contains("gateway_location")) {
    auto result = validate_json<geodetic_coordinates_t>(json, "gateway_location");
    if (!result) {
      return make_unexpected(fmt::format("'satellites[{}].gateway_location': {}", index, result.error()));
    }
    auto unknown_gateway = reject_unknown_fields(json.at("gateway_location"),
                                                 fmt::format("satellites[{}].gateway_location", index),
                                                 {"latitude", "longitude", "altitude"});
    if (!unknown_gateway) {
      return make_unexpected(unknown_gateway.error());
    }
    sat.gateway_location = result->get<geodetic_coordinates_t>();
  }
  return sat;
}

/// \brief Parses the NTN config update of a cell.
///
/// Every field is optional and only changes what it carries. If base_config is provided (common_ntn_config), the cell
/// fields override it.
/// \param path Location of json in the request, used in error messages.
static expected<ntn_cell_config_update_info, std::string>
parse_cell_ntn_config(const nlohmann::json&                    json,
                      std::string_view                         path,
                      const plmn_identity&                     plmn,
                      const nr_cell_identity&                  nci,
                      const ntn_cell_config_update_info* const base_config = nullptr)
{
  if (!json.is_object()) {
    return make_unexpected(fmt::format("'{}' must be an object", path));
  }
  auto unknown = reject_unknown_fields(json,
                                       path,
                                       {"plmn",
                                        "nci",
                                        "time_window",
                                        "satellite_idx",
                                        "ntn_ul_sync_validity_duration",
                                        "feeder_link_info",
                                        "reference_location",
                                        "distance_threshold",
                                        "t_service",
                                        "polarization",
                                        "ta_report",
                                        "ncells",
                                        "moving_ref_location",
                                        "sat_switch_with_resync"});
  if (!unknown) {
    return make_unexpected(unknown.error());
  }

  ntn_cell_config_update_info cell_req;

  // If base_config is provided, start with it; otherwise start fresh.
  if (base_config) {
    cell_req = *base_config;
  }

  // Set cell identity.
  cell_req.nr_cgi.plmn_id = plmn;
  cell_req.nr_cgi.nci     = nci;

  if (json.contains("time_window")) {
    auto result = parse_time_window(json["time_window"]);
    if (!result) {
      return make_unexpected(result.error());
    }
    cell_req.time_window = *result;
  }

  if (json.contains("satellite_idx")) {
    auto result = parse_satellite_idx(json, "satellite_idx");
    if (!result) {
      return make_unexpected(result.error());
    }
    cell_req.satellite_idx = *result;
  }

  if (json.contains("ntn_ul_sync_validity_duration")) {
    auto ul_sync_duration_result = validate_json<int>(json, "ntn_ul_sync_validity_duration");
    if (!ul_sync_duration_result) {
      return make_unexpected(ul_sync_duration_result.error());
    }
    int duration_val = ul_sync_duration_result->get<int>();
    if (duration_val < 0) {
      return make_unexpected("ntn_ul_sync_validity_duration must be non-negative");
    }
    cell_req.ntn_ul_sync_validity_duration = static_cast<unsigned>(duration_val);
  }

  if (json.contains("feeder_link_info")) {
    auto feeder_link_result = parse_feeder_link_info(json);
    if (!feeder_link_result) {
      return make_unexpected(feeder_link_result.error());
    }
    if (feeder_link_result->has_value()) {
      cell_req.feeder_link_info = *feeder_link_result;
    }
  }

  if (json.contains("reference_location")) {
    const auto& ref_loc_json = json["reference_location"];
    if (!ref_loc_json.is_object()) {
      return make_unexpected("'reference_location' must be an object");
    }
    auto unknown_loc = reject_unknown_fields(ref_loc_json, "reference_location", {"latitude", "longitude"});
    if (!unknown_loc) {
      return make_unexpected(unknown_loc.error());
    }
    auto lat_result = validate_json<double>(ref_loc_json, "latitude");
    if (!lat_result) {
      return make_unexpected(fmt::format("'reference_location.latitude': {}", lat_result.error()));
    }
    auto lon_result = validate_json<double>(ref_loc_json, "longitude");
    if (!lon_result) {
      return make_unexpected(fmt::format("'reference_location.longitude': {}", lon_result.error()));
    }
    geodetic_coordinates_t ref_loc{};
    ref_loc.latitude            = lat_result->get<double>();
    ref_loc.longitude           = lon_result->get<double>();
    cell_req.reference_location = ref_loc;
  }

  if (json.contains("distance_threshold")) {
    auto result = validate_json<unsigned>(json, "distance_threshold");
    if (!result) {
      return make_unexpected(result.error());
    }
    cell_req.distance_threshold = result->get<unsigned>();
  }

  if (json.contains("t_service") and json["t_service"].is_null()) {
    // A null removes t_service, where an absent field leaves the one the cell already has.
    cell_req.t_service.reset();
    cell_req.remove_t_service = true;
  } else {
    auto t_service_result = parse_t_service(json);
    if (!t_service_result) {
      return make_unexpected(t_service_result.error());
    }
    if (t_service_result->has_value()) {
      cell_req.t_service        = *t_service_result;
      cell_req.remove_t_service = false;
    }
  }

  auto pol_result = parse_polarization(json);
  if (!pol_result) {
    return make_unexpected(pol_result.error());
  }
  if (pol_result->has_value()) {
    cell_req.polarization = *pol_result;
  }

  if (json.contains("ta_report")) {
    auto result = validate_json<bool>(json, "ta_report");
    if (!result) {
      return make_unexpected(result.error());
    }
    cell_req.ta_report = result->get<bool>();
  }

  auto ncells_result = parse_ncells(json);
  if (!ncells_result) {
    return make_unexpected(ncells_result.error());
  }
  if (ncells_result->has_value()) {
    cell_req.ncells = *ncells_result;
  }

  if (json.contains("sat_switch_with_resync") and json["sat_switch_with_resync"].is_null()) {
    // A null removes the switch, where an absent field leaves the one the cell already has.
    cell_req.sat_switch_with_resync.reset();
    cell_req.remove_sat_switch = true;
  } else {
    auto sat_switch_result = parse_sat_switch_with_resync(json);
    if (!sat_switch_result) {
      return make_unexpected(sat_switch_result.error());
    }
    if (sat_switch_result->has_value()) {
      cell_req.sat_switch_with_resync = *sat_switch_result;
      cell_req.remove_sat_switch      = false;
    }
  }

  if (json.contains("moving_ref_location")) {
    const auto& mov_json = json["moving_ref_location"];
    if (!mov_json.is_object()) {
      return make_unexpected("'moving_ref_location' must be an object");
    }
    auto unknown_loc = reject_unknown_fields(mov_json, "moving_ref_location", {"latitude", "longitude"});
    if (!unknown_loc) {
      return make_unexpected(unknown_loc.error());
    }
    auto lat_result = validate_json<double>(mov_json, "latitude");
    if (!lat_result) {
      return make_unexpected(fmt::format("'moving_ref_location.latitude': {}", lat_result.error()));
    }
    auto lon_result = validate_json<double>(mov_json, "longitude");
    if (!lon_result) {
      return make_unexpected(fmt::format("'moving_ref_location.longitude': {}", lon_result.error()));
    }
    geodetic_coordinates_t mov_loc{};
    mov_loc.latitude             = lat_result->get<double>();
    mov_loc.longitude            = lon_result->get<double>();
    cell_req.moving_ref_location = mov_loc;
  }

  return cell_req;
}

expected<nlohmann::json, std::string> ntn_config_update_remote_command::execute(const nlohmann::json& json)
{
  if (!json.is_object()) {
    return make_unexpected("the request must be an object");
  }
  // The remote server selects the command by the cmd field and hands over the whole request, so cmd and the optional
  // version reach the update as fields of their own.
  auto unknown = reject_unknown_fields(json, "request", {"cmd", "version", "satellites", "cells", "common_ntn_config"});
  if (!unknown) {
    return make_unexpected(unknown.error());
  }

  ntn_config_update_info req;

  if (auto sats_it = json.find("satellites"); sats_it != json.end()) {
    if (!sats_it->is_array()) {
      return make_unexpected("'satellites' must be an array");
    }
    req.satellites.reserve(sats_it->size());
    for (size_t i = 0; i != sats_it->size(); ++i) {
      auto sat_result = parse_satellite((*sats_it)[i], i);
      if (!sat_result) {
        return make_unexpected(sat_result.error());
      }
      req.satellites.push_back(*sat_result);
    }
  }

  auto cells_it = json.find("cells");
  if (cells_it != json.end() and !cells_it->is_array()) {
    return make_unexpected("'cells' must be an array");
  }
  if (json.contains("common_ntn_config") and (cells_it == json.end() or cells_it->empty())) {
    return make_unexpected("'common_ntn_config' requires a non-empty 'cells' array");
  }

  // Check if common config is provided.
  std::optional<ntn_cell_config_update_info> common_config;
  auto                                       common_it = json.find("common_ntn_config");
  if (common_it != json.end()) {
    // Parse common config using unified parser with dummy plmn/nci (will be overridden per cell).
    plmn_identity    dummy_plmn    = plmn_identity::test_value();
    nr_cell_identity dummy_nci     = nr_cell_identity::max();
    auto             common_result = parse_cell_ntn_config(*common_it, "common_ntn_config", dummy_plmn, dummy_nci);
    if (!common_result) {
      return make_unexpected(fmt::format("Failed to parse common_ntn_config: {}", common_result.error()));
    }
    common_config = *common_result;
  }

  // If any cell fails parsing, reject the entire request.
  if (cells_it != json.end()) {
    req.cells.reserve(cells_it->size());
    for (size_t i = 0; i != cells_it->size(); ++i) {
      const auto& cell_json = (*cells_it)[i];

      auto plmn_result = parse_plmn(cell_json);
      if (!plmn_result) {
        return make_unexpected(fmt::format("Failed to parse cell identity: {}", plmn_result.error()));
      }

      auto nci_result = parse_nci(cell_json);
      if (!nci_result) {
        return make_unexpected(fmt::format("Failed to parse cell NCI: {}", nci_result.error()));
      }

      const ntn_cell_config_update_info* base_config_ptr = common_config.has_value() ? &(*common_config) : nullptr;
      auto                               cell_req_result =
          parse_cell_ntn_config(cell_json, fmt::format("cells[{}]", i), *plmn_result, *nci_result, base_config_ptr);
      if (!cell_req_result) {
        return make_unexpected(
            fmt::format("Failed to parse config for cell NCI={}: {}", nci_result->value(), cell_req_result.error()));
      }

      req.cells.push_back(*cell_req_result);
    }
  }

  if (req.satellites.empty() and req.cells.empty()) {
    return make_unexpected("At least one of 'satellites' or 'cells' must be non-empty");
  }

  auto result = ntn_cfgr.handle_ntn_config_update(req);

  if (!result.error.empty()) {
    return make_unexpected(result.error);
  }

  if (!result.failed.empty() or !result.failed_satellites.empty()) {
    std::vector<std::string> failed_cells_str;
    failed_cells_str.reserve(result.failed.size());
    for (const auto& cell : result.failed) {
      failed_cells_str.push_back(fmt::format("PLMN={}, NCI={}", cell.plmn_id, cell.nci));
    }

    return make_unexpected(
        fmt::format("NTN update command procedure failed for {} cell(s): [{}] and {} satellite(s): [{}]",
                    result.failed.size(),
                    fmt::join(failed_cells_str, ", "),
                    result.failed_satellites.size(),
                    fmt::join(result.failed_satellites, ", ")));
  }

  return {};
}

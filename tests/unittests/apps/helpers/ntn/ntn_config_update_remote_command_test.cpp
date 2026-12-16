// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "apps/helpers/ntn/ntn_config_update_remote_command.h"
#include "nlohmann/json.hpp"
#include "tests/ocudu_test_requirements.h"
#include "ocudu/ntn/ntn_configuration_manager.h"
#include "ocudu/ocudulog/logger.h"
#include "ocudu/support/async/async_no_op_task.h"
#include "fmt/format.h"
#include <ctime>
#include <gtest/gtest.h>
#include <limits>
#include <utility>

using namespace ocudu;
using namespace ocudu_ntn;

class dummy_ntn_configuration_manager : public ntn_configuration_manager
{
public:
  async_task<ntn_config_update_result> handle_ntn_config_update(ntn_config_update_info req,
                                                                task_executor& /*continuation_exec*/) override
  {
    last_request = std::move(req);
    return launch_no_op_task(result_to_return);
  }

  // The remote command does not drive the manager lifecycle, so these are no-ops.
  async_task<void> start(task_executor& /*continuation_exec*/) override { return launch_no_op_task(); }

  async_task<void> stop(task_executor& /*continuation_exec*/) override { return launch_no_op_task(); }

  ntn_config_update_info   last_request;
  ntn_config_update_result result_to_return;
};

/// Returns the milliseconds since the Unix epoch of the current time plus offset_ms.
static int64_t now_ms_plus(int64_t offset_ms)
{
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
             .count() +
         offset_ms;
}

static int64_t to_ms(std::chrono::system_clock::time_point t)
{
  return std::chrono::duration_cast<std::chrono::milliseconds>(t.time_since_epoch()).count();
}

/// Builds a satellite entry with an ECEF ephemeris.
static nlohmann::json make_satellite(unsigned satellite_idx, int64_t epoch_ms)
{
  nlohmann::json sat;
  sat["satellite_idx"]                                      = satellite_idx;
  sat["epoch_timestamp"]                                    = static_cast<uint64_t>(epoch_ms);
  sat["ephemeris_info"]["position_velocity"]["position_x"]  = 3578630.0;
  sat["ephemeris_info"]["position_velocity"]["position_y"]  = 1234567.0;
  sat["ephemeris_info"]["position_velocity"]["position_z"]  = 5432109.0;
  sat["ephemeris_info"]["position_velocity"]["velocity_vx"] = 1500.0;
  sat["ephemeris_info"]["position_velocity"]["velocity_vy"] = 3073.0;
  sat["ephemeris_info"]["position_velocity"]["velocity_vz"] = -2500.0;
  return sat;
}

/// Builds a cell entry of PLMN 00101 that changes nothing.
static nlohmann::json make_cell(uint64_t nci = 1)
{
  nlohmann::json cell;
  cell["plmn"] = "00101";
  cell["nci"]  = nci;
  return cell;
}

static nr_cell_global_id_t make_cgi(uint64_t nci)
{
  nr_cell_global_id_t cgi;
  cgi.plmn_id = plmn_identity::parse("00101").value();
  cgi.nci     = nr_cell_identity::create(nci).value();
  return cgi;
}

/// Test fixture for NTN config update remote command tests.
class ntn_config_update_remote_command_test : public ::testing::Test
{
protected:
  void SetUp() override
  {
    logger.set_level(ocudulog::basic_levels::debug);
    ocudulog::init();
  }

  void TearDown() override
  {
    // flush logger after each test
    ocudulog::flush();
  }

  /// Runs the command with req, expecting it to fail with an error containing text.
  void expect_error(const nlohmann::json& req, const std::string& text)
  {
    expected<nlohmann::json, std::string> result = cmd.execute(req);
    ASSERT_FALSE(result.has_value());
    logger.info("Received error: {}", result.error());
    EXPECT_NE(result.error().find(text), std::string::npos)
        << "Expected error containing '" << text << "', got: " << result.error();
  }

  /// Runs the command with req, expecting it to succeed.
  void expect_success(const nlohmann::json& req)
  {
    expected<nlohmann::json, std::string> result = cmd.execute(req);
    ASSERT_TRUE(result.has_value()) << "Command failed: " << result.error();
  }

  /// Builds a request with one satellite and one cell.
  nlohmann::json make_request(const nlohmann::json& cell) const
  {
    nlohmann::json req;
    req["satellites"] = nlohmann::json::array({make_satellite(1, future_ms)});
    req["cells"]      = nlohmann::json::array({cell});
    return req;
  }

  dummy_ntn_configuration_manager  ntn_cfg_manager;
  ntn_config_update_remote_command cmd{ntn_cfg_manager};
  ocudulog::basic_logger&          logger    = ocudulog::fetch_basic_logger("TEST");
  const int64_t                    future_ms = now_ms_plus(10000);
};

TEST_F(ntn_config_update_remote_command_test, single_cell_update_succeeds)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json sat                                      = make_satellite(1, future_ms);
  sat["gateway_location"]["latitude"]                     = 45.0;
  sat["gateway_location"]["longitude"]                    = 15.0;
  sat["gateway_location"]["altitude"]                     = 100.0;
  nlohmann::json cell                                     = make_cell();
  cell["satellite_idx"]                                   = 1U;
  cell["ntn_ul_sync_validity_duration"]                   = 5;
  cell["feeder_link_info"]["enable_doppler_compensation"] = true;
  cell["feeder_link_info"]["dl_freq"]                     = 2185000000.0;
  cell["feeder_link_info"]["ul_freq"]                     = 1995000000.0;
  nlohmann::json req;
  req["satellites"] = nlohmann::json::array({sat});
  req["cells"]      = nlohmann::json::array({cell});
  ntn_cfg_manager.result_to_return.succeeded.push_back(make_cgi(1));

  ASSERT_NO_FATAL_FAILURE(expect_success(req));

  const ntn_config_update_info& last = ntn_cfg_manager.last_request;
  ASSERT_EQ(last.satellites.size(), 1);
  EXPECT_EQ(last.satellites[0].satellite_idx, 1U);
  EXPECT_EQ(to_ms(last.satellites[0].epoch_time), future_ms);
  ASSERT_TRUE(std::holds_alternative<ecef_coordinates_t>(last.satellites[0].ephemeris_info));
  const auto& ecef = std::get<ecef_coordinates_t>(last.satellites[0].ephemeris_info);
  EXPECT_DOUBLE_EQ(ecef.position_x, 3578630.0);
  EXPECT_DOUBLE_EQ(ecef.position_y, 1234567.0);
  EXPECT_DOUBLE_EQ(ecef.position_z, 5432109.0);
  EXPECT_DOUBLE_EQ(ecef.velocity_vx, 1500.0);
  EXPECT_DOUBLE_EQ(ecef.velocity_vy, 3073.0);
  EXPECT_DOUBLE_EQ(ecef.velocity_vz, -2500.0);
  ASSERT_TRUE(last.satellites[0].gateway_location.has_value());
  EXPECT_DOUBLE_EQ(last.satellites[0].gateway_location->latitude, 45.0);
  EXPECT_DOUBLE_EQ(last.satellites[0].gateway_location->longitude, 15.0);
  EXPECT_DOUBLE_EQ(last.satellites[0].gateway_location->altitude, 100.0);

  ASSERT_EQ(last.cells.size(), 1);
  const ntn_cell_config_update_info& c = last.cells[0];
  EXPECT_EQ(c.nr_cgi.nci.value(), 1);
  EXPECT_FALSE(c.time_window.has_value());
  EXPECT_EQ(c.satellite_idx, 1U);
  EXPECT_EQ(c.ntn_ul_sync_validity_duration, 5U);
  ASSERT_TRUE(c.feeder_link_info.has_value());
  EXPECT_TRUE(c.feeder_link_info->enable_doppler_compensation);
  EXPECT_DOUBLE_EQ(c.feeder_link_info->dl_freq, 2185000000.0);
  EXPECT_DOUBLE_EQ(c.feeder_link_info->ul_freq, 1995000000.0);
}

TEST_F(ntn_config_update_remote_command_test, multi_cell_with_complete_config)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell1                   = make_cell(1);
  cell1["satellite_idx"]                 = 1U;
  cell1["ntn_ul_sync_validity_duration"] = 5;
  nlohmann::json cell2                   = make_cell(2);
  cell2["satellite_idx"]                 = 2U;
  cell2["ntn_ul_sync_validity_duration"] = 10;
  nlohmann::json req;
  req["satellites"] = nlohmann::json::array({make_satellite(1, future_ms), make_satellite(2, future_ms + 1000)});
  req["cells"]      = nlohmann::json::array({cell1, cell2});

  ASSERT_NO_FATAL_FAILURE(expect_success(req));

  const ntn_config_update_info& last = ntn_cfg_manager.last_request;
  ASSERT_EQ(last.satellites.size(), 2);
  EXPECT_EQ(last.satellites[1].satellite_idx, 2U);
  EXPECT_EQ(to_ms(last.satellites[1].epoch_time), future_ms + 1000);
  ASSERT_EQ(last.cells.size(), 2);
  EXPECT_EQ(last.cells[0].satellite_idx, 1U);
  EXPECT_EQ(last.cells[0].ntn_ul_sync_validity_duration, 5U);
  EXPECT_EQ(last.cells[1].nr_cgi.nci.value(), 2);
  EXPECT_EQ(last.cells[1].satellite_idx, 2U);
  EXPECT_EQ(last.cells[1].ntn_ul_sync_validity_duration, 10U);
}

TEST_F(ntn_config_update_remote_command_test, common_config_with_overrides)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json req;
  req["common_ntn_config"]["ntn_ul_sync_validity_duration"] = 5;
  req["common_ntn_config"]["time_window"]["start_time"]     = future_ms;
  req["common_ntn_config"]["time_window"]["end_time"]       = future_ms + 5000;
  nlohmann::json cell2                                      = make_cell(2);
  cell2["ntn_ul_sync_validity_duration"]                    = 10;
  nlohmann::json cell3                                      = make_cell(3);
  cell3["satellite_idx"]                                    = 4U;
  req["cells"]                                              = nlohmann::json::array({make_cell(1), cell2, cell3});

  ASSERT_NO_FATAL_FAILURE(expect_success(req));

  const auto& cells = ntn_cfg_manager.last_request.cells;
  ASSERT_EQ(cells.size(), 3);
  for (const auto& c : cells) {
    ASSERT_TRUE(c.time_window.has_value());
    EXPECT_EQ(to_ms(c.time_window->start_time), future_ms);
    EXPECT_EQ(to_ms(c.time_window->end_time), future_ms + 5000);
  }
  EXPECT_EQ(cells[0].ntn_ul_sync_validity_duration, 5U);
  EXPECT_FALSE(cells[0].satellite_idx.has_value());
  EXPECT_EQ(cells[1].ntn_ul_sync_validity_duration, 10U);
  EXPECT_EQ(cells[2].ntn_ul_sync_validity_duration, 5U);
  EXPECT_EQ(cells[2].satellite_idx, 4U);
}

TEST_F(ntn_config_update_remote_command_test, common_config_without_cells_fails)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json req;
  req["satellites"]                                         = nlohmann::json::array({make_satellite(1, future_ms)});
  req["common_ntn_config"]["ntn_ul_sync_validity_duration"] = 5;
  expect_error(req, "common_ntn_config");
}

TEST_F(ntn_config_update_remote_command_test, when_cells_array_is_empty_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json req;
  req["cells"] = nlohmann::json::array();
  expect_error(req, "At least one of");
}

TEST_F(ntn_config_update_remote_command_test, when_some_cells_fail_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  ntn_cfg_manager.result_to_return.failed.push_back(make_cgi(1));
  expect_error(make_request(make_cell()), "failed for 1 cell(s)");
}

TEST_F(ntn_config_update_remote_command_test, when_invalid_format_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json req;
  req["epoch_timestamp"] = 1706000000000ULL;
  expect_error(req, "'request.epoch_timestamp' is not a supported field");
}

TEST_F(ntn_config_update_remote_command_test, when_request_has_invalid_field_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell = make_cell();
  // Not one of rhcp/lhcp/linear.
  cell["polarization"]["dl"] = "circular";
  expect_error(make_request(cell), "polarization");
}

TEST_F(ntn_config_update_remote_command_test, when_one_cell_has_invalid_config_then_entire_request_is_rejected)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell2 = make_cell(2);
  // Not an integer.
  cell2["satellite_idx"] = "one";
  nlohmann::json req     = make_request(make_cell(1));
  req["cells"].push_back(cell2);
  expect_error(req, "Failed to parse config for cell NCI=2");
}

TEST_F(ntn_config_update_remote_command_test,
       when_common_config_with_one_invalid_cell_override_then_entire_request_is_rejected)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json req;
  req["common_ntn_config"]["ntn_ul_sync_validity_duration"] = 5;
  nlohmann::json cell2                                      = make_cell(2);
  cell2["plmn"]                                             = "invalid_plmn";
  req["cells"]                                              = nlohmann::json::array({make_cell(1), cell2});
  expect_error(req, "Failed to parse");
}

TEST_F(ntn_config_update_remote_command_test, single_cell_update_from_json_string)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  // Every field the WebSocket update supports.
  std::string json_str = fmt::format(R"json(
{{
  "satellites": [
    {{
      "satellite_idx": 1,
      "epoch_timestamp": {0},
      "ephemeris_info": {{
        "orbital": {{
          "semi_major_axis": 6917000.0, "eccentricity": 0.001, "periapsis": 0.5236,
          "longitude": 1.0472, "inclination": 1.5708, "mean_anomaly": 0.7854
        }}
      }},
      "gateway_location": {{ "latitude": 45.0, "longitude": 15.0, "altitude": 100.0 }}
    }},
    {{
      "satellite_idx": 2,
      "epoch_timestamp": {0},
      "ephemeris_info": {{
        "position_velocity": {{
          "position_x": 1.0, "position_y": 2.0, "position_z": 3.0,
          "velocity_vx": 4.0, "velocity_vy": 5.0, "velocity_vz": 6.0
        }}
      }}
    }}
  ],
  "cells": [
    {{
      "plmn": "00101",
      "nci": 1,
      "time_window": {{ "start_time": {1}, "end_time": {2} }},
      "satellite_idx": 1,
      "ntn_ul_sync_validity_duration": 5,
      "feeder_link_info": {{ "enable_doppler_compensation": true, "dl_freq": 2185000000.0, "ul_freq": 1995000000.0 }},
      "reference_location": {{ "latitude": 46.0, "longitude": 16.0 }},
      "distance_threshold": 10,
      "t_service": {3},
      "polarization": {{ "dl": "rhcp", "ul": "lhcp" }},
      "ta_report": true,
      "moving_ref_location": {{ "latitude": 47.0, "longitude": 17.0 }},
      "ncells": [ {{ "pci": 2, "carrier_freq": 650000, "satellite_idx": 2 }} ],
      "sat_switch_with_resync": {{
        "satellite_idx": 2,
        "t_service_start": {4},
        "ssb_time_offset_sf": 60,
        "ntn_cfg": {{ "cell_specific_koffset": 16, "k_mac": 32, "ntn_ul_sync_validity_dur": 10, "ta_report": true }}
      }}
    }}
  ]
}}
)json",
                                     future_ms,
                                     future_ms + 1000,
                                     future_ms + 6000,
                                     future_ms + 2000,
                                     future_ms + 5000);

  ASSERT_NO_FATAL_FAILURE(expect_success(nlohmann::json::parse(json_str)));

  const ntn_config_update_info& last = ntn_cfg_manager.last_request;
  ASSERT_EQ(last.satellites.size(), 2);
  ASSERT_TRUE(std::holds_alternative<orbital_coordinates_t>(last.satellites[0].ephemeris_info));
  const auto& orbital = std::get<orbital_coordinates_t>(last.satellites[0].ephemeris_info);
  EXPECT_DOUBLE_EQ(orbital.semi_major_axis, 6917000.0);
  EXPECT_DOUBLE_EQ(orbital.eccentricity, 0.001);
  EXPECT_DOUBLE_EQ(orbital.periapsis, 0.5236);
  EXPECT_DOUBLE_EQ(orbital.longitude, 1.0472);
  EXPECT_DOUBLE_EQ(orbital.inclination, 1.5708);
  EXPECT_DOUBLE_EQ(orbital.mean_anomaly, 0.7854);
  EXPECT_TRUE(last.satellites[0].gateway_location.has_value());
  EXPECT_TRUE(std::holds_alternative<ecef_coordinates_t>(last.satellites[1].ephemeris_info));
  EXPECT_FALSE(last.satellites[1].gateway_location.has_value());

  ASSERT_EQ(last.cells.size(), 1);
  const ntn_cell_config_update_info& c = last.cells[0];
  ASSERT_TRUE(c.time_window.has_value());
  EXPECT_EQ(to_ms(c.time_window->start_time), future_ms + 1000);
  EXPECT_EQ(to_ms(c.time_window->end_time), future_ms + 6000);
  EXPECT_EQ(c.satellite_idx, 1U);
  EXPECT_EQ(c.ntn_ul_sync_validity_duration, 5U);
  ASSERT_TRUE(c.reference_location.has_value());
  EXPECT_DOUBLE_EQ(c.reference_location->latitude, 46.0);
  EXPECT_EQ(c.distance_threshold, 10U);
  ASSERT_TRUE(c.t_service.has_value());
  EXPECT_EQ(to_ms(*c.t_service), future_ms + 2000);
  ASSERT_TRUE(c.polarization.has_value());
  EXPECT_EQ(c.polarization->dl, ntn_polarization_t::polarization_type::rhcp);
  EXPECT_EQ(c.polarization->ul, ntn_polarization_t::polarization_type::lhcp);
  EXPECT_EQ(c.ta_report, true);
  ASSERT_TRUE(c.moving_ref_location.has_value());
  EXPECT_DOUBLE_EQ(c.moving_ref_location->longitude, 17.0);
  ASSERT_TRUE(c.ncells.has_value());
  ASSERT_EQ(c.ncells->size(), 1);
  EXPECT_EQ((*c.ncells)[0].satellite_idx, 2U);
  EXPECT_EQ((*c.ncells)[0].phys_cell_id, 2);
  ASSERT_TRUE(c.sat_switch_with_resync.has_value());
  EXPECT_EQ(c.sat_switch_with_resync->satellite_idx, 2U);
  ASSERT_TRUE(c.sat_switch_with_resync->t_service_start.has_value());
  EXPECT_EQ(to_ms(*c.sat_switch_with_resync->t_service_start), future_ms + 5000);
}

TEST_F(ntn_config_update_remote_command_test, satellite_update_with_iso_timestamp_string)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  // ISO timestamp string without milliseconds.
  auto        future_time       = std::chrono::system_clock::now() + std::chrono::seconds(10);
  std::time_t time_t_future     = std::chrono::system_clock::to_time_t(future_time);
  int64_t     expected_epoch_ms = static_cast<int64_t>(time_t_future) * 1000;
  std::tm     tm_future         = *std::gmtime(&time_t_future);
  char        iso_buffer[32];
  std::strftime(iso_buffer, sizeof(iso_buffer), "%Y-%m-%dT%H:%M:%S", &tm_future);

  nlohmann::json req;
  nlohmann::json sat     = make_satellite(1, 0);
  sat["epoch_timestamp"] = std::string(iso_buffer);
  req["satellites"]      = nlohmann::json::array({sat});

  ASSERT_NO_FATAL_FAILURE(expect_success(req));

  ASSERT_EQ(ntn_cfg_manager.last_request.satellites.size(), 1);
  EXPECT_EQ(to_ms(ntn_cfg_manager.last_request.satellites[0].epoch_time), expected_epoch_ms);
}

/// 2099-08-19T14:00:00Z in milliseconds since the Unix epoch.
static constexpr int64_t utc_reference_ms = 4090831200000;

TEST_F(ntn_config_update_remote_command_test, utc_epoch_timestamps_are_accepted)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  const std::pair<const char*, int64_t> cases[] = {
      {"2099-08-19T14:00:00", utc_reference_ms},
      {"2099-08-19T14:00:00Z", utc_reference_ms},
      {"2099-08-19T14:00:00z", utc_reference_ms},
      {"2099-08-19T14:00:00.5Z", utc_reference_ms + 500},
      {"2099-08-19T14:00:00.123456Z", utc_reference_ms + 123},
      {"2099-08-19T14:00:00.750", utc_reference_ms + 750},
  };
  for (const auto& [text, expected_ms] : cases) {
    nlohmann::json sat     = make_satellite(1, 0);
    sat["epoch_timestamp"] = text;
    nlohmann::json req;
    req["satellites"] = nlohmann::json::array({sat});

    ASSERT_NO_FATAL_FAILURE(expect_success(req));
    ASSERT_EQ(ntn_cfg_manager.last_request.satellites.size(), 1) << text;
    EXPECT_EQ(to_ms(ntn_cfg_manager.last_request.satellites[0].epoch_time), expected_ms) << text;
  }
}

TEST_F(ntn_config_update_remote_command_test,
       when_epoch_timestamp_has_a_zone_offset_or_malformed_suffix_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  for (const char* text : {"2099-08-19T14:00:00 UTC",
                           "2099-08-19T14:00:00+00:00",
                           "2099-08-19T16:00:00+02:00",
                           "2099-08-19T09:30:00-04:30",
                           "2099-08-19T14:00:00.25+00:00",
                           "2099-08-19T14:00:00.Z",
                           "2099-08-19T14:00:00.5x",
                           "2099-08-19T14:00:00ZZ"}) {
    nlohmann::json sat     = make_satellite(1, 0);
    sat["epoch_timestamp"] = text;
    nlohmann::json req;
    req["satellites"] = nlohmann::json::array({sat});
    SCOPED_TRACE(text);
    expect_error(req, "Failed to parse 'epoch_timestamp'");
  }
}

TEST_F(ntn_config_update_remote_command_test, utc_time_window_strings_are_accepted)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell               = make_cell();
  cell["time_window"]["start_time"] = "2099-08-19T14:00:00Z";
  cell["time_window"]["end_time"]   = "2099-08-19T14:00:01Z";
  ASSERT_NO_FATAL_FAILURE(expect_success(make_request(cell)));

  const auto& window = ntn_cfg_manager.last_request.cells[0].time_window;
  ASSERT_TRUE(window.has_value());
  EXPECT_EQ(to_ms(window->start_time), utc_reference_ms);
  EXPECT_EQ(to_ms(window->end_time), utc_reference_ms + 1000);
}

TEST_F(ntn_config_update_remote_command_test, single_cell_update_with_ncells_pci_and_carrier_freq)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell = make_cell();
  cell["ncells"] =
      nlohmann::json::array({{{"pci", 2U}, {"carrier_freq", 650000U}}, {{"pci", 3U}, {"carrier_freq", 650001U}}});
  ASSERT_NO_FATAL_FAILURE(expect_success(make_request(cell)));

  const auto& ncells = ntn_cfg_manager.last_request.cells[0].ncells;
  ASSERT_TRUE(ncells.has_value());
  ASSERT_EQ(ncells->size(), 2);
  EXPECT_EQ((*ncells)[0].phys_cell_id, 2);
  ASSERT_TRUE((*ncells)[0].carrier_freq.has_value());
  EXPECT_EQ((*ncells)[0].carrier_freq->value(), 650000);
  EXPECT_FALSE((*ncells)[0].satellite_idx.has_value());
  EXPECT_EQ((*ncells)[1].phys_cell_id, 3);
  ASSERT_TRUE((*ncells)[1].carrier_freq.has_value());
  EXPECT_EQ((*ncells)[1].carrier_freq->value(), 650001);
}

TEST_F(ntn_config_update_remote_command_test, single_cell_update_with_ncells_partial_entries)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell = make_cell();
  cell["ncells"]      = nlohmann::json::array({{{"pci", 7U}}, {{"carrier_freq", 700123U}}});
  ASSERT_NO_FATAL_FAILURE(expect_success(make_request(cell)));

  const auto& ncells = ntn_cfg_manager.last_request.cells[0].ncells;
  ASSERT_TRUE(ncells.has_value());
  ASSERT_EQ(ncells->size(), 2);
  EXPECT_EQ((*ncells)[0].phys_cell_id, 7);
  EXPECT_FALSE((*ncells)[0].carrier_freq.has_value());
  EXPECT_FALSE((*ncells)[1].phys_cell_id.has_value());
  ASSERT_TRUE((*ncells)[1].carrier_freq.has_value());
  EXPECT_EQ((*ncells)[1].carrier_freq->value(), 700123);
}

TEST_F(ntn_config_update_remote_command_test, single_cell_update_with_sat_switch_ntn_cfg_fields)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell                                                   = make_cell();
  cell["sat_switch_with_resync"]["satellite_idx"]                       = 2U;
  cell["sat_switch_with_resync"]["t_service_start"]                     = future_ms + 5000;
  cell["sat_switch_with_resync"]["ssb_time_offset_sf"]                  = 60U;
  cell["sat_switch_with_resync"]["ntn_cfg"]["cell_specific_koffset"]    = 16U;
  cell["sat_switch_with_resync"]["ntn_cfg"]["k_mac"]                    = 32U;
  cell["sat_switch_with_resync"]["ntn_cfg"]["ntn_ul_sync_validity_dur"] = 10U;
  cell["sat_switch_with_resync"]["ntn_cfg"]["ta_report"]                = true;
  ASSERT_NO_FATAL_FAILURE(expect_success(make_request(cell)));

  ASSERT_TRUE(ntn_cfg_manager.last_request.cells[0].sat_switch_with_resync.has_value());
  const ntn_sat_switch_update_info& sat_sw = *ntn_cfg_manager.last_request.cells[0].sat_switch_with_resync;
  EXPECT_EQ(sat_sw.satellite_idx, 2U);
  ASSERT_TRUE(sat_sw.t_service_start.has_value());
  EXPECT_EQ(to_ms(*sat_sw.t_service_start), future_ms + 5000);
  ASSERT_TRUE(sat_sw.ssb_time_offset_sf.has_value());
  EXPECT_EQ(sat_sw.ssb_time_offset_sf->value(), 60);
  ASSERT_TRUE(sat_sw.ntn_cfg.cell_specific_koffset.has_value());
  EXPECT_EQ(sat_sw.ntn_cfg.cell_specific_koffset->count(), 16);
  ASSERT_TRUE(sat_sw.ntn_cfg.k_mac.has_value());
  EXPECT_EQ(sat_sw.ntn_cfg.k_mac->count(), 32);
  EXPECT_EQ(sat_sw.ntn_cfg.ntn_ul_sync_validity_dur, 10U);
  EXPECT_EQ(sat_sw.ntn_cfg.ta_report, true);
  EXPECT_FALSE(sat_sw.promote_to_serving.has_value());
  EXPECT_FALSE(sat_sw.promote_neighbors.has_value());
}

TEST_F(ntn_config_update_remote_command_test, single_cell_update_with_sat_switch_promotion)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell                                  = make_cell();
  cell["sat_switch_with_resync"]["satellite_idx"]      = 2U;
  cell["sat_switch_with_resync"]["promote_to_serving"] = true;
  cell["sat_switch_with_resync"]["promote_neighbors"]  = true;
  cell["sat_switch_with_resync"]["ntn_cfg"]            = nlohmann::json::object();
  ASSERT_NO_FATAL_FAILURE(expect_success(make_request(cell)));

  ASSERT_TRUE(ntn_cfg_manager.last_request.cells[0].sat_switch_with_resync.has_value());
  const ntn_sat_switch_update_info& sat_sw = *ntn_cfg_manager.last_request.cells[0].sat_switch_with_resync;
  ASSERT_TRUE(sat_sw.promote_to_serving.has_value());
  EXPECT_TRUE(*sat_sw.promote_to_serving);
  ASSERT_TRUE(sat_sw.promote_neighbors.has_value());
  EXPECT_TRUE(*sat_sw.promote_neighbors);
}

TEST_F(ntn_config_update_remote_command_test, when_sat_switch_promotion_is_not_a_bool_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell                                  = make_cell();
  cell["sat_switch_with_resync"]["satellite_idx"]      = 2U;
  cell["sat_switch_with_resync"]["promote_to_serving"] = 1U;
  cell["sat_switch_with_resync"]["ntn_cfg"]            = nlohmann::json::object();
  expect_error(make_request(cell), "promote_to_serving");
}

// An epoch may lie in the past, as the gNB propagates the orbit from it.
TEST_F(ntn_config_update_remote_command_test, epoch_timestamp_in_the_past_is_accepted)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  const int64_t  past_ms = now_ms_plus(-10000);
  nlohmann::json req;
  req["satellites"] = nlohmann::json::array({make_satellite(1, past_ms)});
  ASSERT_NO_FATAL_FAILURE(expect_success(req));

  ASSERT_EQ(ntn_cfg_manager.last_request.satellites.size(), 1);
  EXPECT_EQ(to_ms(ntn_cfg_manager.last_request.satellites[0].epoch_time), past_ms);
}

TEST_F(ntn_config_update_remote_command_test, when_ephemeris_info_has_no_known_subkey_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json sat    = make_satellite(1, future_ms);
  sat["ephemeris_info"] = {{"unknown", {{"x", 1.0}}}};
  nlohmann::json req;
  req["satellites"] = nlohmann::json::array({sat});
  expect_error(req, "'ephemeris_info' must hold exactly one of 'position_velocity' and 'orbital'");
}

TEST_F(ntn_config_update_remote_command_test, when_ephemeris_info_uses_the_former_ecef_key_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json sat            = make_satellite(1, future_ms);
  sat["ephemeris_info"]["ecef"] = sat["ephemeris_info"]["position_velocity"];
  sat["ephemeris_info"].erase("position_velocity");
  nlohmann::json req;
  req["satellites"] = nlohmann::json::array({sat});
  expect_error(req, "'ephemeris_info' must hold exactly one of 'position_velocity' and 'orbital'");
}

TEST_F(ntn_config_update_remote_command_test, when_ephemeris_info_holds_both_formats_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json sat                                  = make_satellite(1, future_ms);
  sat["ephemeris_info"]["orbital"]["semi_major_axis"] = 7000000.0;
  sat["ephemeris_info"]["orbital"]["eccentricity"]    = 0.001;
  sat["ephemeris_info"]["orbital"]["periapsis"]       = 1.0;
  sat["ephemeris_info"]["orbital"]["longitude"]       = 2.0;
  sat["ephemeris_info"]["orbital"]["inclination"]     = 0.9;
  sat["ephemeris_info"]["orbital"]["mean_anomaly"]    = 0.5;
  nlohmann::json req;
  req["satellites"] = nlohmann::json::array({sat});
  expect_error(req, "'ephemeris_info' must hold exactly one of 'position_velocity' and 'orbital'");
}

TEST_F(ntn_config_update_remote_command_test, when_sat_switch_with_resync_has_no_ntn_cfg_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell                             = make_cell();
  cell["sat_switch_with_resync"]["satellite_idx"] = 2U;
  // ntn_cfg is absent.
  cell["sat_switch_with_resync"]["ssb_time_offset_sf"] = 60U;
  expect_error(make_request(cell), "ntn_cfg");
}

TEST_F(ntn_config_update_remote_command_test, when_ncells_entry_has_unsupported_field_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell = make_cell();
  // "arfcn" is not a supported field in ncells entries.
  cell["ncells"] = nlohmann::json::array({{{"pci", 2U}, {"carrier_freq", 650000U}, {"arfcn", 700000U}}});
  expect_error(make_request(cell), "arfcn");
}

TEST_F(ntn_config_update_remote_command_test, when_ssb_time_offset_sf_is_out_of_range_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell                             = make_cell();
  cell["sat_switch_with_resync"]["satellite_idx"] = 2U;
  // Max is 159.
  cell["sat_switch_with_resync"]["ssb_time_offset_sf"]               = 160U;
  cell["sat_switch_with_resync"]["ntn_cfg"]["cell_specific_koffset"] = 16U;
  expect_error(make_request(cell), "ssb_time_offset_sf");
}

TEST_F(ntn_config_update_remote_command_test, when_ncells_pci_is_out_of_range_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell = make_cell();
  // MAX_PCI is 1007.
  cell["ncells"] = nlohmann::json::array({{{"pci", 1008U}}});
  expect_error(make_request(cell), "pci");
}

TEST_F(ntn_config_update_remote_command_test, when_ncells_carrier_freq_is_out_of_range_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell = make_cell();
  // Max is 3279165.
  cell["ncells"] = nlohmann::json::array({{{"carrier_freq", 3279166U}}});
  expect_error(make_request(cell), "carrier_freq");
}

TEST_F(ntn_config_update_remote_command_test, when_ncells_exceeds_max_count_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell = make_cell();
  cell["ncells"]      = nlohmann::json::array();
  for (unsigned i = 0; i < 9; ++i) {
    cell["ncells"].push_back({{"pci", i}});
  }
  expect_error(make_request(cell), "ncells");
}

TEST_F(ntn_config_update_remote_command_test, single_cell_update_with_linear_polarization)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell        = make_cell();
  cell["polarization"]["dl"] = "linear";
  cell["polarization"]["ul"] = "linear";
  ASSERT_NO_FATAL_FAILURE(expect_success(make_request(cell)));

  const auto& pol = ntn_cfg_manager.last_request.cells[0].polarization;
  ASSERT_TRUE(pol.has_value());
  EXPECT_EQ(pol->dl, ntn_polarization_t::polarization_type::linear);
  EXPECT_EQ(pol->ul, ntn_polarization_t::polarization_type::linear);
}

// The gNB computes ta-Info from the satellite ephemeris and gateway location, so a cell cannot set it.
TEST_F(ntn_config_update_remote_command_test, when_cell_carries_ta_info_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell          = make_cell();
  cell["ta_info"]["ta_common"] = 5000.0;
  expect_error(make_request(cell), "'cells[0].ta_info' is not a supported field");
}

TEST_F(ntn_config_update_remote_command_test, when_sat_switch_ntn_cfg_carries_ta_info_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell                                               = make_cell();
  cell["sat_switch_with_resync"]["satellite_idx"]                   = 2U;
  cell["sat_switch_with_resync"]["ntn_cfg"]["ta_info"]["ta_common"] = 5000.0;
  expect_error(make_request(cell), "'sat_switch_with_resync.ntn_cfg.ta_info' is not a supported field");
}

TEST_F(ntn_config_update_remote_command_test, satellites_only_request_succeeds)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json req;
  req["satellites"] = nlohmann::json::array({make_satellite(7, future_ms)});
  ASSERT_NO_FATAL_FAILURE(expect_success(req));

  EXPECT_TRUE(ntn_cfg_manager.last_request.cells.empty());
  ASSERT_EQ(ntn_cfg_manager.last_request.satellites.size(), 1);
  EXPECT_EQ(ntn_cfg_manager.last_request.satellites[0].satellite_idx, 7U);
}

TEST_F(ntn_config_update_remote_command_test, empty_request_fails)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  expect_error(nlohmann::json::object(), "At least one of");
}

TEST_F(ntn_config_update_remote_command_test, cell_time_window_is_parsed)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell               = make_cell();
  cell["time_window"]["start_time"] = future_ms + 1000;
  cell["time_window"]["end_time"]   = future_ms + 2000;
  ASSERT_NO_FATAL_FAILURE(expect_success(make_request(cell)));

  const auto& window = ntn_cfg_manager.last_request.cells[0].time_window;
  ASSERT_TRUE(window.has_value());
  EXPECT_EQ(to_ms(window->start_time), future_ms + 1000);
  EXPECT_EQ(to_ms(window->end_time), future_ms + 2000);
}

TEST_F(ntn_config_update_remote_command_test, when_time_window_end_is_not_after_start_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell               = make_cell();
  cell["time_window"]["start_time"] = future_ms + 1000;
  cell["time_window"]["end_time"]   = future_ms + 1000;
  expect_error(make_request(cell), "end_time' must be later");
}

TEST_F(ntn_config_update_remote_command_test, when_time_window_end_is_in_past_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell               = make_cell();
  cell["time_window"]["start_time"] = now_ms_plus(-20000);
  cell["time_window"]["end_time"]   = now_ms_plus(-10000);
  expect_error(make_request(cell), "past");
}

TEST_F(ntn_config_update_remote_command_test, when_time_window_lacks_end_time_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell               = make_cell();
  cell["time_window"]["start_time"] = future_ms;
  expect_error(make_request(cell), "'end_time' is required");
}

TEST_F(ntn_config_update_remote_command_test, ncells_satellite_idx_is_parsed)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell = make_cell();
  cell["ncells"]      = nlohmann::json::array({{{"pci", 2U}, {"satellite_idx", 2U}}});
  ASSERT_NO_FATAL_FAILURE(expect_success(make_request(cell)));

  EXPECT_EQ((*ntn_cfg_manager.last_request.cells[0].ncells)[0].satellite_idx, 2U);
}

TEST_F(ntn_config_update_remote_command_test, sat_switch_satellite_idx_is_parsed)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell                                    = make_cell();
  cell["sat_switch_with_resync"]["satellite_idx"]        = 9U;
  cell["sat_switch_with_resync"]["ntn_cfg"]["ta_report"] = true;
  ASSERT_NO_FATAL_FAILURE(expect_success(make_request(cell)));

  ASSERT_TRUE(ntn_cfg_manager.last_request.cells[0].sat_switch_with_resync.has_value());
  EXPECT_EQ(ntn_cfg_manager.last_request.cells[0].sat_switch_with_resync->satellite_idx, 9U);
}

TEST_F(ntn_config_update_remote_command_test, when_sat_switch_lacks_satellite_idx_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell                                    = make_cell();
  cell["sat_switch_with_resync"]["ntn_cfg"]["ta_report"] = true;
  expect_error(make_request(cell), "'sat_switch_with_resync.satellite_idx' is required");
}

TEST_F(ntn_config_update_remote_command_test, when_cell_carries_an_unknown_field_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell                                       = make_cell();
  cell["ephemeris_info"]["position_velocity"]["position_x"] = 1.0;
  expect_error(make_request(cell), "'cells[0].ephemeris_info' is not a supported field");
}

TEST_F(ntn_config_update_remote_command_test, when_a_cell_field_is_misspelled_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell       = make_cell();
  cell["distance_treshold"] = 10U;
  expect_error(make_request(cell), "'cells[0].distance_treshold' is not a supported field");
}

TEST_F(ntn_config_update_remote_command_test, when_common_config_carries_an_unknown_field_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json req                          = make_request(make_cell());
  req["common_ntn_config"]["epoch_timestamp"] = future_ms;
  expect_error(req, "'common_ntn_config.epoch_timestamp' is not a supported field");
}

TEST_F(ntn_config_update_remote_command_test, when_sat_switch_carries_an_unknown_field_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell                                    = make_cell();
  cell["sat_switch_with_resync"]["satellite_idx"]        = 2U;
  cell["sat_switch_with_resync"]["epoch_timestamp"]      = future_ms;
  cell["sat_switch_with_resync"]["ntn_cfg"]["ta_report"] = true;
  expect_error(make_request(cell), "'sat_switch_with_resync.epoch_timestamp' is not a supported field");
}

TEST_F(ntn_config_update_remote_command_test, when_sat_switch_ntn_cfg_carries_an_unknown_field_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell                                                                            = make_cell();
  cell["sat_switch_with_resync"]["satellite_idx"]                                                = 2U;
  cell["sat_switch_with_resync"]["ntn_cfg"]["ephemeris_info"]["position_velocity"]["position_x"] = 1.0;
  expect_error(make_request(cell), "'sat_switch_with_resync.ntn_cfg.ephemeris_info' is not a supported field");
}

TEST_F(ntn_config_update_remote_command_test, when_satellite_carries_an_unknown_field_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json sat          = make_satellite(1, future_ms);
  sat["ntn_gateway_location"] = nlohmann::json::object();
  nlohmann::json req;
  req["satellites"] = nlohmann::json::array({sat});
  expect_error(req, "'satellites[0].ntn_gateway_location' is not a supported field");
}

TEST_F(ntn_config_update_remote_command_test, when_gateway_location_carries_an_unknown_field_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json sat                   = make_satellite(1, future_ms);
  sat["gateway_location"]["latitude"]  = 45.0;
  sat["gateway_location"]["longitude"] = 15.0;
  sat["gateway_location"]["altitude"]  = 100.0;
  sat["gateway_location"]["height"]    = 100.0;
  nlohmann::json req;
  req["satellites"] = nlohmann::json::array({sat});
  expect_error(req, "'satellites[0].gateway_location.height' is not a supported field");
}

TEST_F(ntn_config_update_remote_command_test, when_feeder_link_info_carries_an_unknown_field_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell                                     = make_cell();
  cell["feeder_link_info"]["enable_doppler_compensation"] = true;
  cell["feeder_link_info"]["dl_freq"]                     = 2185000000.0;
  cell["feeder_link_info"]["ul_freq"]                     = 1995000000.0;
  cell["feeder_link_info"]["ul_frequency"]                = 1995000000.0;
  expect_error(make_request(cell), "'feeder_link_info.ul_frequency' is not a supported field");
}

TEST_F(ntn_config_update_remote_command_test, when_ephemeris_info_carries_an_unknown_field_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json sat                    = make_satellite(1, future_ms);
  sat["ephemeris_info"]["state_vector"] = nlohmann::json::object();
  nlohmann::json req;
  req["satellites"] = nlohmann::json::array({sat});
  expect_error(req, "'ephemeris_info.state_vector' is not a supported field");
}

TEST_F(ntn_config_update_remote_command_test, when_the_request_carries_an_unknown_field_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json req = make_request(make_cell());
  req["cellz"]       = nlohmann::json::array();
  expect_error(req, "'request.cellz' is not a supported field");
}

TEST_F(ntn_config_update_remote_command_test, when_a_top_level_field_is_misspelled_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json req;
  req["cells"]     = nlohmann::json::array({make_cell()});
  req["satelites"] = nlohmann::json::array({make_satellite(1, future_ms)});
  expect_error(req, "'request.satelites' is not a supported field");
}

TEST_F(ntn_config_update_remote_command_test, request_carrying_the_fields_of_the_remote_server_succeeds)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json req = make_request(make_cell());
  req["cmd"]         = "ntn_config_update";
  req["version"]     = "1.0";
  expect_success(req);
}

TEST_F(ntn_config_update_remote_command_test, when_satellite_idx_exceeds_99999_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json req;
  req["satellites"] = nlohmann::json::array({make_satellite(100000, future_ms)});
  expect_error(req, "satellite_idx");
}

TEST_F(ntn_config_update_remote_command_test, when_satellite_idx_exceeds_32_bits_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  // 2^32 must not wrap around to satellite 0.
  nlohmann::json sat   = make_satellite(0, future_ms);
  sat["satellite_idx"] = uint64_t{4294967296};
  nlohmann::json req;
  req["satellites"] = nlohmann::json::array({sat});
  expect_error(req, "'satellite_idx' must be in range");
}

TEST_F(ntn_config_update_remote_command_test, when_manager_reports_error_then_it_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  ntn_cfg_manager.result_to_return.error = "cell=0x1 uses unknown satellite_idx 1";
  expect_error(make_request(make_cell()), "cell=0x1 uses unknown satellite_idx 1");
}

TEST_F(ntn_config_update_remote_command_test, null_sat_switch_removes_it)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell            = make_cell();
  cell["sat_switch_with_resync"] = nullptr;
  ASSERT_NO_FATAL_FAILURE(expect_success(make_request(cell)));

  EXPECT_TRUE(ntn_cfg_manager.last_request.cells[0].remove_sat_switch);
  EXPECT_FALSE(ntn_cfg_manager.last_request.cells[0].sat_switch_with_resync.has_value());
}

TEST_F(ntn_config_update_remote_command_test, absent_sat_switch_leaves_it_alone)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  ASSERT_NO_FATAL_FAILURE(expect_success(make_request(make_cell())));

  EXPECT_FALSE(ntn_cfg_manager.last_request.cells[0].remove_sat_switch);
  EXPECT_FALSE(ntn_cfg_manager.last_request.cells[0].sat_switch_with_resync.has_value());
}

TEST_F(ntn_config_update_remote_command_test, null_t_service_removes_it)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell = make_cell();
  cell["t_service"]   = nullptr;
  ASSERT_NO_FATAL_FAILURE(expect_success(make_request(cell)));

  EXPECT_TRUE(ntn_cfg_manager.last_request.cells[0].remove_t_service);
  EXPECT_FALSE(ntn_cfg_manager.last_request.cells[0].t_service.has_value());
}

TEST_F(ntn_config_update_remote_command_test, absent_t_service_leaves_it_alone)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  ASSERT_NO_FATAL_FAILURE(expect_success(make_request(make_cell())));

  EXPECT_FALSE(ntn_cfg_manager.last_request.cells[0].remove_t_service);
  EXPECT_FALSE(ntn_cfg_manager.last_request.cells[0].t_service.has_value());
}

// A cell that sets t_service overrides a null one in common_ntn_config, as it does any other common field.
TEST_F(ntn_config_update_remote_command_test, cell_t_service_overrides_a_null_common_t_service)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell                   = make_cell();
  cell["t_service"]                     = future_ms + 2000;
  nlohmann::json req                    = make_request(cell);
  req["common_ntn_config"]["t_service"] = nullptr;
  ASSERT_NO_FATAL_FAILURE(expect_success(req));

  EXPECT_FALSE(ntn_cfg_manager.last_request.cells[0].remove_t_service);
  ASSERT_TRUE(ntn_cfg_manager.last_request.cells[0].t_service.has_value());
  EXPECT_EQ(to_ms(*ntn_cfg_manager.last_request.cells[0].t_service), future_ms + 2000);
}

// A null removes the neighbours, as an empty list does.
TEST_F(ntn_config_update_remote_command_test, null_ncells_removes_them)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell = make_cell();
  cell["ncells"]      = nullptr;
  ASSERT_NO_FATAL_FAILURE(expect_success(make_request(cell)));

  ASSERT_TRUE(ntn_cfg_manager.last_request.cells[0].ncells.has_value());
  EXPECT_TRUE(ntn_cfg_manager.last_request.cells[0].ncells->empty());
}

TEST_F(ntn_config_update_remote_command_test, absent_ncells_leaves_them_alone)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  ASSERT_NO_FATAL_FAILURE(expect_success(make_request(make_cell())));

  EXPECT_FALSE(ntn_cfg_manager.last_request.cells[0].ncells.has_value());
}

TEST_F(ntn_config_update_remote_command_test, null_ncells_of_a_cell_overrides_common_ncells)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json cell                = make_cell();
  cell["ncells"]                     = nullptr;
  nlohmann::json req                 = make_request(cell);
  req["common_ntn_config"]["ncells"] = nlohmann::json::array({{{"pci", 1U}}});
  ASSERT_NO_FATAL_FAILURE(expect_success(req));

  ASSERT_TRUE(ntn_cfg_manager.last_request.cells[0].ncells.has_value());
  EXPECT_TRUE(ntn_cfg_manager.last_request.cells[0].ncells->empty());
}

TEST_F(ntn_config_update_remote_command_test, when_a_time_is_beyond_the_clock_range_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  // The system clock counts nanoseconds, so these overflow the conversion rather than naming a far away instant.
  for (const nlohmann::json& start : {nlohmann::json(99999999999999LL), nlohmann::json("9999-01-01T00:00:00Z")}) {
    nlohmann::json cell               = make_cell();
    cell["time_window"]["start_time"] = start;
    cell["time_window"]["end_time"]   = future_ms + 2000;
    SCOPED_TRACE(start.dump());
    expect_error(make_request(cell), "'start_time' must be in range");
  }
}

TEST_F(ntn_config_update_remote_command_test, when_a_time_exceeds_the_signed_range_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  // Read as a signed count this wraps around to an instant in the past, which would pass the window checks.
  nlohmann::json cell               = make_cell();
  cell["time_window"]["start_time"] = std::numeric_limits<uint64_t>::max();
  cell["time_window"]["end_time"]   = future_ms + 2000;
  expect_error(make_request(cell), "'start_time' must be in range");
}

TEST_F(ntn_config_update_remote_command_test, when_an_epoch_is_beyond_the_clock_range_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json req                      = make_request(make_cell());
  req["satellites"]                       = nlohmann::json::array({make_satellite(1, 0)});
  req["satellites"][0]["epoch_timestamp"] = 99999999999999ULL;
  expect_error(req, "'epoch_timestamp' must be in range");
}

TEST_F(ntn_config_update_remote_command_test, when_t_service_is_fractional_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  // Reading a fractional number as an integer count is undefined once it leaves the integer range.
  nlohmann::json cell = make_cell();
  cell["t_service"]   = 1e300;
  expect_error(make_request(cell), "'t_service' must be either a number");
}

TEST_F(ntn_config_update_remote_command_test, when_position_velocity_carries_an_unknown_field_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json req                                                          = make_request(make_cell());
  req["satellites"][0]["ephemeris_info"]["position_velocity"]["velocity_vz_"] = 1.0;
  expect_error(req, "'ephemeris_info.position_velocity.velocity_vz_' is not a supported field");
}

TEST_F(ntn_config_update_remote_command_test, when_orbital_carries_an_unknown_field_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json sat                                  = make_satellite(1, future_ms);
  sat["ephemeris_info"]                               = nlohmann::json::object();
  sat["ephemeris_info"]["orbital"]["semi_major_axis"] = 6917000.0;
  sat["ephemeris_info"]["orbital"]["eccentricity"]    = 0.001;
  sat["ephemeris_info"]["orbital"]["periapsis"]       = 0.5236;
  sat["ephemeris_info"]["orbital"]["longitude"]       = 1.0472;
  sat["ephemeris_info"]["orbital"]["inclination"]     = 1.5708;
  sat["ephemeris_info"]["orbital"]["mean_anomaly"]    = 0.7854;
  sat["ephemeris_info"]["orbital"]["apoapsis"]        = 1.0;
  nlohmann::json req                                  = make_request(make_cell());
  req["satellites"]                                   = nlohmann::json::array({sat});
  expect_error(req, "'ephemeris_info.orbital.apoapsis' is not a supported field");
}

TEST_F(ntn_config_update_remote_command_test, when_some_satellites_fail_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  ntn_cfg_manager.result_to_return.failed_satellites.push_back(7);
  expect_error(make_request(make_cell()), "1 satellite(s): [7]");
}

TEST_F(ntn_config_update_remote_command_test, when_satellites_is_not_an_array_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json req;
  req["satellites"] = make_satellite(1, future_ms);
  expect_error(req, "'satellites' must be an array");
}

TEST_F(ntn_config_update_remote_command_test, when_a_satellite_entry_is_not_an_object_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  nlohmann::json req;
  req["satellites"] = nlohmann::json::array({3});
  expect_error(req, "'satellites[0]' must be an object");
}

TEST_F(ntn_config_update_remote_command_test, when_a_satellite_lacks_a_required_field_then_error_is_returned)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-OAM-1");

  for (const char* field : {"satellite_idx", "epoch_timestamp", "ephemeris_info"}) {
    nlohmann::json sat = make_satellite(1, future_ms);
    sat.erase(field);
    nlohmann::json req;
    req["satellites"] = nlohmann::json::array({sat});
    SCOPED_TRACE(field);
    expect_error(req, "'satellites[0]'");
    expect_error(req, field);
  }
}

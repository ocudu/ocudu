// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "tests/ocudu_test_requirements.h"
#include "ocudu/ntn/ntn_configuration_manager.h"
#include "ocudu/ntn/ntn_configuration_manager_config.h"
#include "ocudu/ntn/ntn_configuration_manager_dependencies.h"
#include "ocudu/ntn/ntn_configuration_manager_factory.h"
#include "ocudu/ntn/ntn_meas_info_update_handler.h"
#include "ocudu/ntn/ntn_sib19_update_handler.h"
#include "ocudu/ntn/ntn_time_provider.h"
#include "ocudu/support/async/sync_wait.h"
#include "ocudu/support/executors/manual_task_worker.h"
#include "ocudu/support/timers.h"
#include <atomic>
#include <gtest/gtest.h>
#include <thread>

using namespace ocudu;
using namespace ocudu_ntn;

namespace {

/// Time provider returning a configurable time-slot mapping.
class fake_ntn_time_provider : public ntn_time_provider
{
public:
  std::optional<ntn_time_slot_mapping> mapping;
  subcarrier_spacing                   last_requested_scs = subcarrier_spacing::kHz15;

  std::optional<ntn_time_slot_mapping> get_last_mapping(const nr_cell_global_id_t& nr_cgi,
                                                        subcarrier_spacing         scs) override
  {
    last_requested_scs = scs;
    if (!mapping) {
      return std::nullopt;
    }
    // Mirror the real mapper: re-express the reference slot in the requested numerology, preserving the SFN and
    // subframe, so a manager that asks for the wrong SCS gets the wrong slots-per-frame and a test at a non-zero
    // subframe is not collapsed to slot 0.
    const slot_point ref = mapping->slot_tx;
    return ntn_time_slot_mapping{slot_point{to_numerology_value(scs), ref.sfn(), ref.subframe_index(), 0},
                                 mapping->time_point};
  }
};

/// Meas info update handler capturing all received requests.
class meas_info_capture : public ntn_meas_info_update_handler
{
public:
  std::vector<ntn_meas_info_update_request> reqs;

  void handle_ntn_meas_info_update(const ntn_meas_info_update_request& req) override { reqs.push_back(req); }
};

/// SIB19 update handler capturing all received requests.
class sib19_capture : public ntn_sib19_update_handler
{
public:
  std::vector<ntn_sib19_update_request> reqs;

  void handle_sib19_msg_update(const ntn_sib19_update_request& req) override { reqs.push_back(req); }
};

} // namespace

class ntn_configuration_manager_test : public ::testing::Test
{
protected:
  using time_point = std::chrono::system_clock::time_point;

  static constexpr unsigned update_period_ms = 32;

  /// Reference time used as satellite epoch and current time. Taken from the host clock, against which the manager
  /// measures the age of an ephemeris, truncated to a second so a slot mapping lands on a subframe boundary.
  const time_point t0 = std::chrono::time_point_cast<std::chrono::seconds>(std::chrono::system_clock::now());

  void create_manager(const ntn_configuration_manager_config& cfg)
  {
    auto tp       = std::make_unique<fake_ntn_time_provider>();
    time_provider = tp.get();
    auto mh       = std::make_unique<meas_info_capture>();
    meas_handler  = mh.get();
    auto sh       = std::make_unique<sib19_capture>();
    sib19_handler = sh.get();

    ntn_configuration_manager_dependencies deps{std::move(sh),
                                                std::move(tp),
                                                std::move(mh),
                                                /*doppler_handler=*/nullptr,
                                                timers,
                                                worker};
    manager = create_ntn_configuration_manager(cfg, std::move(deps));

    // The periodic update timers are only armed by start().
    sync_wait([this](task_executor& exec) { return manager->start(exec); }, [this]() { worker.run_pending_tasks(); });
  }

  /// Advances time by the given number of milliseconds, running expired timers.
  void tick(unsigned nof_ms)
  {
    for (unsigned i = 0; i != nof_ms; ++i) {
      timers.tick();
      worker.run_pending_tasks();
    }
  }

  /// Builds a manager config with one measurement-driven cell (update_period) and one NTN neighbour cell.
  ntn_configuration_manager_config make_meas_cell_config()
  {
    ntn_configuration_manager_config cfg;

    ntn_satellite_config& sat = cfg.satellites.emplace_back();
    sat.satellite_index       = 0;
    sat.epoch_timestamp       = t0;
    ecef_coordinates_t ecef;
    ecef.position_x    = -3621225.25;
    ecef.position_y    = -5839350.24;
    ecef.position_z    = 101120.52;
    ecef.velocity_vx   = 3498.87;
    ecef.velocity_vy   = -2055.89;
    ecef.velocity_vz   = 6104.62;
    sat.ephemeris_info = ecef;

    ntn_cell_config& cell = cfg.cells.emplace_back();
    cell.nr_cgi.plmn_id   = plmn_identity::test_value();
    cell.nr_cgi.nci       = nr_cell_identity::create(0x19b0).value();
    cell.common_scs       = subcarrier_spacing::kHz15;
    cell.update_period    = std::chrono::milliseconds(update_period_ms);

    ntn_neighbor_cell_config& ncell = cell.ncells.emplace_back();
    ncell.satellite_index           = 0;
    ncell.nci                       = nr_cell_identity::create(0x19b1).value();
    ncell.use_state_vector          = true;
    geodetic_coordinates_t ref_loc;
    ref_loc.latitude         = 12.0;
    ref_loc.longitude        = 45.0;
    ref_loc.altitude         = 0.0;
    ncell.reference_location = ref_loc;

    return cfg;
  }

  /// Builds a manager config with one SIB19-broadcasting serving cell (si_sched, no update_period) and its satellite.
  ntn_configuration_manager_config make_sib19_cell_config(const ntn_si_scheduling_info& si_sched)
  {
    ntn_configuration_manager_config cfg;

    ntn_satellite_config& sat = cfg.satellites.emplace_back();
    sat.satellite_index       = 0;
    sat.epoch_timestamp       = t0;
    ecef_coordinates_t ecef;
    ecef.position_x    = -3621225.25;
    ecef.position_y    = -5839350.24;
    ecef.position_z    = 101120.52;
    ecef.velocity_vx   = 3498.87;
    ecef.velocity_vy   = -2055.89;
    ecef.velocity_vz   = 6104.62;
    sat.ephemeris_info = ecef;

    ntn_cell_config& cell = cfg.cells.emplace_back();
    cell.nr_cgi.plmn_id   = plmn_identity::test_value();
    cell.nr_cgi.nci       = nr_cell_identity::create(0x19b0).value();
    cell.common_scs       = subcarrier_spacing::kHz15;
    cell.si_sched         = si_sched;

    ntn_serving_cell_config serving{};
    serving.satellite_index          = 0;
    serving.cell_specific_koffset    = std::chrono::milliseconds{20};
    serving.ntn_ul_sync_validity_dur = 30U;
    serving.use_state_vector         = true;
    serving.reference_location       = geodetic_coordinates_t{1.0, 2.0, 3.0};
    cell.ntn_cfg                     = serving;

    return cfg;
  }

  ntn_time_slot_mapping make_mapping(unsigned sfn = 100) const
  {
    return ntn_time_slot_mapping{slot_point{subcarrier_spacing::kHz15, sfn, 0}, t0};
  }

  /// Mapping of SFN 0, slot 0 to the time point t.
  ntn_time_slot_mapping make_mapping_at(time_point t) const
  {
    return ntn_time_slot_mapping{slot_point{subcarrier_spacing::kHz15, 0, 0}, t};
  }

  /// Ticks one update period of a SIB19 cell scheduled with si_period_rf = 1, with the node timeline mapped to t.
  void tick_sib19_at(time_point t)
  {
    time_provider->mapping = make_mapping_at(t);
    tick(10);
  }

  /// Ephemeris of the fixture satellite, west of the Greenwich meridian (negative ECEF x).
  static ecef_coordinates_t sat_a_ecef() { return {-3621225.25, -5839350.24, 101120.52, 3498.87, -2055.89, 6104.62}; }

  /// Ephemeris of another satellite, mirrored to positive ECEF x.
  static ecef_coordinates_t sat_b_ecef() { return {3621225.25, -5839350.24, 101120.52, -3498.87, -2055.89, 6104.62}; }

  /// Adds to cfg a second satellite, 1, with the ephemeris of sat_b_ecef.
  void add_second_satellite(ntn_configuration_manager_config& cfg) const
  {
    ntn_satellite_config& sat = cfg.satellites.emplace_back();
    sat.satellite_index       = 1;
    sat.epoch_timestamp       = t0;
    sat.ephemeris_info        = sat_b_ecef();
  }

  static ntn_satellite_update_info
  make_satellite(unsigned satellite_idx, const ecef_coordinates_t& ecef, time_point epoch)
  {
    return ntn_satellite_update_info{satellite_idx, epoch, ecef, std::nullopt};
  }

  /// Update of the single cell of the fixture configs, changing nothing.
  ntn_cell_config_update_info make_cell_update() const
  {
    ntn_cell_config_update_info update;
    update.nr_cgi.plmn_id = plmn_identity::test_value();
    update.nr_cgi.nci     = nr_cell_identity::create(0x19b0).value();
    return update;
  }

  ntn_time_window window_ms(unsigned start_ms, unsigned end_ms) const
  {
    return ntn_time_window{t0 + std::chrono::milliseconds(start_ms), t0 + std::chrono::milliseconds(end_ms)};
  }

  /// Returns the ECEF x position of the serving satellite in the last SIB19 sent.
  std::optional<double> last_serving_position_x() const
  {
    if (sib19_handler->reqs.empty() or not sib19_handler->reqs.back().sib19.ntn_cfg or
        not sib19_handler->reqs.back().sib19.ntn_cfg->ephemeris_info) {
      return std::nullopt;
    }
    const auto* ecef = std::get_if<ecef_coordinates_t>(&*sib19_handler->reqs.back().sib19.ntn_cfg->ephemeris_info);
    return ecef != nullptr ? std::optional<double>{ecef->position_x} : std::nullopt;
  }

  /// Returns the distance threshold of the last SIB19 sent.
  std::optional<unsigned> last_distance_threshold() const
  {
    return sib19_handler->reqs.empty() ? std::nullopt : sib19_handler->reqs.back().sib19.distance_thres;
  }

  manual_task_worker                         worker{64};
  timer_manager                              timers;
  fake_ntn_time_provider*                    time_provider = nullptr;
  meas_info_capture*                         meas_handler  = nullptr;
  sib19_capture*                             sib19_handler = nullptr;
  std::unique_ptr<ntn_configuration_manager> manager;
};

TEST_F(ntn_configuration_manager_test, meas_cell_publishes_ntn_neighbour_info_with_epoch_in_serving_sfn)
{
  OCUDU_TEST_REQUIREMENTS("CU-NTN-MOB-1");

  ntn_configuration_manager_config cfg = make_meas_cell_config();
  create_manager(cfg);
  time_provider->mapping = make_mapping(100);

  tick(update_period_ms);

  ASSERT_EQ(meas_handler->reqs.size(), 1);
  const ntn_meas_info_update_request& req = meas_handler->reqs.front();
  EXPECT_EQ(req.serving_cgi.nci, cfg.cells.front().nr_cgi.nci);
  ASSERT_EQ(req.ncells.size(), 1);

  const ntn_neighbour_meas_info& info = req.ncells.front();
  EXPECT_EQ(info.nci, *cfg.cells.front().ncells.front().nci);
  // Without SIB19 the epoch is anchored to the current slot (sfn=100, slot=0), not an update period ahead.
  EXPECT_EQ(info.epoch_time.sfn, 100U);
  EXPECT_EQ(info.epoch_time.subframe_number, 0U);
  // The neighbour requested the state vector ephemeris format.
  EXPECT_TRUE(std::holds_alternative<ecef_coordinates_t>(info.ephemeris));
  ASSERT_TRUE(info.ref_location.has_value());
  EXPECT_DOUBLE_EQ(info.ref_location->latitude, 12.0);
  EXPECT_DOUBLE_EQ(info.ref_location->longitude, 45.0);
}

TEST_F(ntn_configuration_manager_test, no_publication_until_time_mapping_is_available)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-SI-2");

  create_manager(make_meas_cell_config());

  // No time-slot mapping available yet (no reference time report received).
  tick(update_period_ms);
  EXPECT_TRUE(meas_handler->reqs.empty());

  // Once the mapping becomes available, the next period publishes.
  time_provider->mapping = make_mapping();
  tick(update_period_ms);
  EXPECT_EQ(meas_handler->reqs.size(), 1);
}

TEST_F(ntn_configuration_manager_test, ncell_without_nci_is_not_published)
{
  OCUDU_TEST_REQUIREMENTS("CU-NTN-MOB-1");

  ntn_configuration_manager_config cfg = make_meas_cell_config();
  // Add a second neighbour without NCI (SIB19-only neighbour).
  ntn_neighbor_cell_config& ncell = cfg.cells.front().ncells.emplace_back();
  ncell.satellite_index           = 0;
  create_manager(cfg);
  time_provider->mapping = make_mapping();

  tick(update_period_ms);

  ASSERT_EQ(meas_handler->reqs.size(), 1);
  ASSERT_EQ(meas_handler->reqs.front().ncells.size(), 1);
  EXPECT_EQ(meas_handler->reqs.front().ncells.front().nci, *cfg.cells.front().ncells.front().nci);
}

// Regression guard for the previously hard-coded subcarrier_spacing::kHz15 mapping lookup: the periodic update must
// request the current slot in the cell's own common SCS, because the slots-per-frame and slot duration used by the
// SI-window and epoch derivation depend on the numerology. On the pre-fix code this requested kHz15 for every cell.
TEST_F(ntn_configuration_manager_test, periodic_update_requests_the_cell_common_scs)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-SI-2");

  ntn_configuration_manager_config cfg = make_meas_cell_config();
  cfg.cells.front().common_scs         = subcarrier_spacing::kHz30;
  create_manager(cfg);
  time_provider->mapping = make_mapping(0);

  tick(update_period_ms);

  ASSERT_EQ(meas_handler->reqs.size(), 1);
  EXPECT_EQ(time_provider->last_requested_scs, subcarrier_spacing::kHz30);
}

// Regression for get_next_si_win_start() with si-WindowPosition > 1. TS 38.331: the window starts at slot a = x mod N
// in the radio frame where SFN mod T = floor(x/N), x = (position - 1) * len. At 15 kHz with T=8, len=5, position=2 and
// the current slot at SFN 0 slot 0, x = 5, so the next window starts at SFN 0 slot 5. The previous derivation advanced
// a whole period and returned SFN 7. ntn_sib19_update_request.slot carries next_si_win_start, so capture the SIB19
// update and check it.
TEST_F(ntn_configuration_manager_test, si_window_start_is_correct_for_window_position_above_one)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-SI-2");

  ntn_configuration_manager_config cfg = make_sib19_cell_config(
      ntn_si_scheduling_info{/*si_period_rf=*/8, /*si_window_len_slots=*/5, /*si_window_position=*/2});
  create_manager(cfg);
  time_provider->mapping = make_mapping(0); // current slot: SFN 0, slot 0

  tick(8 * 10); // si_period_rf * 10 ms

  ASSERT_EQ(sib19_handler->reqs.size(), 1);
  const slot_point win_start = sib19_handler->reqs.front().slot;
  EXPECT_EQ(win_start.sfn(), 0U); // the previous code returned SFN 7
  EXPECT_EQ(win_start.slot_index(), 5U);
}

// The WebSocket server calls the manager from its own thread, while the periodic updates run on the manager executor.
// The update must run on that executor too, or the two race on the per-cell and per-satellite state.
TEST_F(ntn_configuration_manager_test, config_update_from_another_thread_waits_for_the_manager_executor)
{
  create_manager(make_meas_cell_config());

  // An update for an unknown cell, so that its outcome is visible in the result.
  ntn_config_update_info       req;
  ntn_cell_config_update_info& cell = req.cells.emplace_back();
  cell.nr_cgi.plmn_id               = plmn_identity::test_value();
  cell.nr_cgi.nci                   = nr_cell_identity::create(0x1).value();

  std::atomic<bool>        done{false};
  ntn_config_update_result result;
  std::thread              caller([&]() {
    result = manager->handle_ntn_config_update(req);
    done   = true;
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_FALSE(done) << "the update must run on the manager executor, not on the caller thread";
  while (not done) {
    worker.run_pending_tasks();
  }
  caller.join();
  EXPECT_EQ(result.failed.size(), 1U);
}

// A cell update takes effect at its start time, whatever the order in which the updates arrive.
TEST_F(ntn_configuration_manager_test, pending_updates_apply_in_start_time_order)
{
  ntn_configuration_manager_config cfg = make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1});
  create_manager(cfg);

  auto make_update = [&](time_point start, unsigned distance_threshold) {
    ntn_config_update_info       req;
    ntn_cell_config_update_info& cell = req.cells.emplace_back();
    cell.nr_cgi                       = cfg.cells.front().nr_cgi;
    cell.time_window                  = ntn_time_window{start, start + std::chrono::seconds(1)};
    cell.distance_threshold           = distance_threshold;
    return req;
  };
  ASSERT_TRUE(manager->handle_ntn_config_update(make_update(t0 + std::chrono::milliseconds(200), 10)).failed.empty());
  ASSERT_TRUE(manager->handle_ntn_config_update(make_update(t0 + std::chrono::milliseconds(100), 20)).failed.empty());

  tick_sib19_at(t0 + std::chrono::milliseconds(150));
  EXPECT_EQ(last_distance_threshold(), 20U);

  tick_sib19_at(t0 + std::chrono::milliseconds(250));
  EXPECT_EQ(last_distance_threshold(), 10U);
}

TEST_F(ntn_configuration_manager_test, satellite_refresh_changes_the_broadcast_ephemeris)
{
  create_manager(make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1}));

  ntn_config_update_info req;
  req.satellites.push_back(make_satellite(0, sat_b_ecef(), t0 + std::chrono::milliseconds(100)));
  ntn_config_update_result result = manager->handle_ntn_config_update(req);
  EXPECT_TRUE(result.error.empty()) << result.error;
  EXPECT_EQ(result.succeeded_satellites, std::vector<unsigned>{0});

  tick_sib19_at(t0 + std::chrono::milliseconds(200));
  ASSERT_TRUE(last_serving_position_x().has_value());
  EXPECT_GT(*last_serving_position_x(), 0.0);
}

TEST_F(ntn_configuration_manager_test, cell_rebound_to_another_satellite_broadcasts_its_ephemeris)
{
  ntn_configuration_manager_config cfg = make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1});
  add_second_satellite(cfg);
  create_manager(cfg);

  ntn_config_update_info rebind;
  rebind.cells.push_back(make_cell_update());
  rebind.cells.back().satellite_idx = 1;
  ntn_config_update_result result   = manager->handle_ntn_config_update(rebind);
  EXPECT_TRUE(result.error.empty()) << result.error;
  EXPECT_EQ(result.succeeded.size(), 1U);

  tick_sib19_at(t0 + std::chrono::milliseconds(10));
  ASSERT_TRUE(last_serving_position_x().has_value());
  EXPECT_GT(*last_serving_position_x(), 0.0);
}

TEST_F(ntn_configuration_manager_test, unknown_satellite_reference_rejects_the_whole_request)
{
  create_manager(make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1}));

  ntn_config_update_info req;
  // A valid refresh, which the unknown reference of the cell update must keep from being applied.
  req.satellites.push_back(make_satellite(0, sat_b_ecef(), t0 + std::chrono::milliseconds(1)));
  req.cells.push_back(make_cell_update());
  req.cells.back().satellite_idx = 7;
  EXPECT_FALSE(manager->handle_ntn_config_update(req).error.empty());

  // Satellite 0 was not refreshed either.
  tick_sib19_at(t0 + std::chrono::milliseconds(10));
  ASSERT_TRUE(last_serving_position_x().has_value());
  EXPECT_LT(*last_serving_position_x(), 0.0);
}

TEST_F(ntn_configuration_manager_test, update_of_an_unknown_satellite_is_rejected)
{
  create_manager(make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1}));

  ntn_config_update_info req;
  req.satellites.push_back(make_satellite(1, sat_b_ecef(), t0));
  ntn_config_update_result result = manager->handle_ntn_config_update(req);
  EXPECT_FALSE(result.error.empty());
  EXPECT_EQ(result.failed_satellites, std::vector<unsigned>{1});
}

TEST_F(ntn_configuration_manager_test, sat_switch_targets_the_requested_satellite)
{
  ntn_configuration_manager_config cfg = make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1});
  add_second_satellite(cfg);
  create_manager(cfg);

  ntn_config_update_info add_switch;
  add_switch.cells.push_back(make_cell_update());
  add_switch.cells.back().sat_switch_with_resync.emplace().satellite_idx = 1;
  ntn_config_update_result result = manager->handle_ntn_config_update(add_switch);
  EXPECT_TRUE(result.error.empty()) << result.error;

  tick_sib19_at(t0 + std::chrono::milliseconds(10));
  ASSERT_FALSE(sib19_handler->reqs.empty());
  EXPECT_TRUE(sib19_handler->reqs.back().sib19.sat_switch_with_resync.has_value());
}

TEST_F(ntn_configuration_manager_test, update_without_window_applies_while_another_is_pending)
{
  create_manager(make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1}));

  ntn_config_update_info scheduled;
  scheduled.cells.push_back(make_cell_update());
  scheduled.cells.back().time_window        = window_ms(500, 1000);
  scheduled.cells.back().distance_threshold = 10;
  ASSERT_TRUE(manager->handle_ntn_config_update(scheduled).error.empty());

  ntn_config_update_info immediate;
  immediate.cells.push_back(make_cell_update());
  immediate.cells.back().distance_threshold = 20;
  ASSERT_TRUE(manager->handle_ntn_config_update(immediate).error.empty());

  tick_sib19_at(t0 + std::chrono::milliseconds(100));
  EXPECT_EQ(last_distance_threshold(), 20U);

  tick_sib19_at(t0 + std::chrono::milliseconds(600));
  EXPECT_EQ(last_distance_threshold(), 10U);
}

TEST_F(ntn_configuration_manager_test, satellite_idx_out_of_range_is_rejected)
{
  create_manager(make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1}));

  ntn_config_update_info req;
  req.satellites.push_back(make_satellite(MAX_NTN_SATELLITE_IDX + 1, sat_b_ecef(), t0));
  EXPECT_FALSE(manager->handle_ntn_config_update(req).error.empty());
}

TEST_F(ntn_configuration_manager_test, ninth_pending_update_is_rejected)
{
  create_manager(make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1}));

  ntn_config_update_info req;
  for (unsigned i = 0; i != 9; ++i) {
    req.cells.push_back(make_cell_update());
    req.cells.back().time_window        = window_ms((i + 1) * 100, 5000);
    req.cells.back().distance_threshold = i + 1;
  }
  EXPECT_FALSE(manager->handle_ntn_config_update(req).error.empty());

  tick_sib19_at(t0 + std::chrono::milliseconds(2000));
  EXPECT_FALSE(last_distance_threshold().has_value());
}

TEST_F(ntn_configuration_manager_test, tn_cell_neighbour_without_satellite_is_rejected)
{
  create_manager(make_meas_cell_config());

  ntn_config_update_info req;
  req.cells.push_back(make_cell_update());
  req.cells.back().ncells.emplace().emplace_back().phys_cell_id = 5;
  EXPECT_FALSE(manager->handle_ntn_config_update(req).error.empty());
}

TEST_F(ntn_configuration_manager_test, tn_cell_satellite_idx_is_rejected)
{
  create_manager(make_meas_cell_config());

  ntn_config_update_info req;
  req.cells.push_back(make_cell_update());
  req.cells.back().satellite_idx = 0;
  EXPECT_FALSE(manager->handle_ntn_config_update(req).error.empty());
}

// A refresh the ephemeris queue cannot take is rejected whole, rather than applied for the cells only.
TEST_F(ntn_configuration_manager_test, satellite_refresh_beyond_the_queue_depth_leaves_the_cells_untouched)
{
  create_manager(make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1}));

  // Fill the ephemeris queue of satellite 0 with entries that stay valid in the future, so none is ever superseded.
  std::string error;
  for (unsigned i = 1; error.empty(); ++i) {
    ASSERT_LT(i, 1000U) << "the ephemeris queue never filled up";
    ntn_config_update_info refresh;
    refresh.satellites.push_back(make_satellite(0, sat_b_ecef(), t0 + std::chrono::seconds(i)));
    refresh.cells.push_back(make_cell_update());
    refresh.cells.back().distance_threshold = i;
    error                                   = manager->handle_ntn_config_update(refresh).error;
    if (error.empty()) {
      tick_sib19_at(t0);
      EXPECT_EQ(last_distance_threshold(), i) << "the accepted cell update did not take effect";
    }
  }

  // The rejected request carried a cell update too, which must not have been applied.
  const std::optional<unsigned> before = last_distance_threshold();
  tick_sib19_at(t0);
  EXPECT_EQ(last_distance_threshold(), before);
}

// An update that has not taken effect by its end time is dropped, so that a late update is not applied long after the
// geometry that motivated it.
TEST_F(ntn_configuration_manager_test, pending_update_missed_by_its_end_time_is_dropped)
{
  create_manager(make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1}));

  ntn_config_update_info req;
  req.cells.push_back(make_cell_update());
  req.cells.back().time_window        = window_ms(100, 150);
  req.cells.back().distance_threshold = 10;
  ASSERT_TRUE(manager->handle_ntn_config_update(req).error.empty());

  // The threshold is read from the last SIB19 ever sent, so check that this period sent one of its own.
  const size_t nof_reqs = sib19_handler->reqs.size();
  tick_sib19_at(t0 + std::chrono::milliseconds(200));
  ASSERT_GT(sib19_handler->reqs.size(), nof_reqs);
  EXPECT_FALSE(last_distance_threshold().has_value());
}

// The end time bounds when an update may take effect, not how long it lasts.
TEST_F(ntn_configuration_manager_test, applied_update_is_not_reverted_at_its_end_time)
{
  create_manager(make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1}));

  ntn_config_update_info req;
  req.cells.push_back(make_cell_update());
  req.cells.back().time_window        = window_ms(100, 150);
  req.cells.back().distance_threshold = 10;
  ASSERT_TRUE(manager->handle_ntn_config_update(req).error.empty());

  tick_sib19_at(t0 + std::chrono::milliseconds(120));
  EXPECT_EQ(last_distance_threshold(), 10U);

  // The threshold is read from the last SIB19 ever sent, so check that this period sent one of its own.
  const size_t nof_reqs = sib19_handler->reqs.size();
  tick_sib19_at(t0 + std::chrono::milliseconds(300));
  ASSERT_GT(sib19_handler->reqs.size(), nof_reqs);
  EXPECT_EQ(last_distance_threshold(), 10U);
}

// A sat-switch promotion configured at startup must survive a cell update that does not mention the sat-switch.
TEST_F(ntn_configuration_manager_test, startup_sat_switch_promotion_survives_a_cell_update_without_sat_switch)
{
  ntn_configuration_manager_config cfg = make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1});
  ntn_satellite_config&            sat = cfg.satellites.emplace_back();
  sat.satellite_index                  = 1;
  sat.epoch_timestamp                  = t0;
  sat.ephemeris_info                   = sat_b_ecef();
  cfg.cells.front().ntn_cfg->t_service = t0 + std::chrono::milliseconds(100);
  ntn_sat_switch_config sat_switch{};
  sat_switch.satellite_index    = 1;
  sat_switch.promote_to_serving = true;
  cfg.cells.front().sat_switch  = sat_switch;
  create_manager(cfg);

  ntn_config_update_info req;
  req.cells.push_back(make_cell_update());
  req.cells.back().distance_threshold = 5;
  ASSERT_TRUE(manager->handle_ntn_config_update(req).error.empty());

  tick_sib19_at(t0 + std::chrono::milliseconds(50));
  ASSERT_FALSE(sib19_handler->reqs.empty());
  EXPECT_TRUE(sib19_handler->reqs.back().sib19.sat_switch_with_resync.has_value());

  tick_sib19_at(t0 + std::chrono::milliseconds(150));
  EXPECT_FALSE(sib19_handler->reqs.back().sib19.t_service.has_value()) << "the switch must have been promoted";
  ASSERT_TRUE(last_serving_position_x().has_value());
  EXPECT_GT(*last_serving_position_x(), 0.0);
  EXPECT_EQ(last_distance_threshold(), 5U);
}

// A sat-switch of an update carries its own promotion, which a cell without a sat-switch of its own cannot inherit.
TEST_F(ntn_configuration_manager_test, sat_switch_of_an_update_arms_the_promotion)
{
  ntn_configuration_manager_config cfg = make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1});
  ntn_satellite_config&            sat = cfg.satellites.emplace_back();
  sat.satellite_index                  = 1;
  sat.epoch_timestamp                  = t0;
  sat.ephemeris_info                   = sat_b_ecef();
  create_manager(cfg);

  ntn_config_update_info req;
  req.cells.push_back(make_cell_update());
  req.cells.back().t_service = t0 + std::chrono::milliseconds(100);
  ntn_sat_switch_update_info sat_switch;
  sat_switch.satellite_idx                = 1;
  sat_switch.promote_to_serving           = true;
  req.cells.back().sat_switch_with_resync = sat_switch;
  ASSERT_TRUE(manager->handle_ntn_config_update(req).error.empty());

  tick_sib19_at(t0 + std::chrono::milliseconds(50));
  ASSERT_FALSE(sib19_handler->reqs.empty());
  EXPECT_TRUE(sib19_handler->reqs.back().sib19.sat_switch_with_resync.has_value());

  tick_sib19_at(t0 + std::chrono::milliseconds(150));
  EXPECT_FALSE(sib19_handler->reqs.back().sib19.t_service.has_value()) << "the switch must have been promoted";
  ASSERT_TRUE(last_serving_position_x().has_value());
  EXPECT_GT(*last_serving_position_x(), 0.0);
}

// Without a promotion of its own, a sat-switch of an update is advertised but never promoted.
TEST_F(ntn_configuration_manager_test, sat_switch_of_an_update_without_promotion_is_not_promoted)
{
  ntn_configuration_manager_config cfg = make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1});
  ntn_satellite_config&            sat = cfg.satellites.emplace_back();
  sat.satellite_index                  = 1;
  sat.epoch_timestamp                  = t0;
  sat.ephemeris_info                   = sat_b_ecef();
  create_manager(cfg);

  ntn_config_update_info req;
  req.cells.push_back(make_cell_update());
  req.cells.back().t_service = t0 + std::chrono::milliseconds(100);
  ntn_sat_switch_update_info sat_switch;
  sat_switch.satellite_idx                = 1;
  req.cells.back().sat_switch_with_resync = sat_switch;
  ASSERT_TRUE(manager->handle_ntn_config_update(req).error.empty());

  tick_sib19_at(t0 + std::chrono::milliseconds(150));
  ASSERT_FALSE(sib19_handler->reqs.empty());
  ASSERT_TRUE(last_serving_position_x().has_value());
  EXPECT_LT(*last_serving_position_x(), 0.0) << "the cell must still be served by its own satellite";
}

// An update applied at once lands on top of the updates already due, even if no periodic update has applied them yet.
TEST_F(ntn_configuration_manager_test, immediate_update_overrides_a_due_pending_update_not_yet_applied)
{
  create_manager(make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1}));

  ntn_config_update_info scheduled;
  scheduled.cells.push_back(make_cell_update());
  scheduled.cells.back().time_window        = window_ms(100, 1000);
  scheduled.cells.back().distance_threshold = 10;
  ASSERT_TRUE(manager->handle_ntn_config_update(scheduled).error.empty());

  // The node timeline is past the scheduled start, but no periodic update has run since.
  time_provider->mapping = make_mapping_at(t0 + std::chrono::milliseconds(200));

  ntn_config_update_info immediate;
  immediate.cells.push_back(make_cell_update());
  immediate.cells.back().distance_threshold = 20;
  ASSERT_TRUE(manager->handle_ntn_config_update(immediate).error.empty());

  tick_sib19_at(t0 + std::chrono::milliseconds(250));
  EXPECT_EQ(last_distance_threshold(), 20U);
}

// A switch in preparation outlives the updates that do not mention it, so removing it takes an explicit request.
TEST_F(ntn_configuration_manager_test, sat_switch_is_removed_on_request)
{
  ntn_configuration_manager_config cfg = make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1});
  add_second_satellite(cfg);
  create_manager(cfg);

  ntn_config_update_info add_switch;
  add_switch.cells.push_back(make_cell_update());
  add_switch.cells.back().sat_switch_with_resync.emplace().satellite_idx = 1;
  ASSERT_TRUE(manager->handle_ntn_config_update(add_switch).error.empty());

  tick_sib19_at(t0 + std::chrono::milliseconds(10));
  ASSERT_FALSE(sib19_handler->reqs.empty());
  ASSERT_TRUE(sib19_handler->reqs.back().sib19.sat_switch_with_resync.has_value());

  ntn_config_update_info remove_switch;
  remove_switch.cells.push_back(make_cell_update());
  remove_switch.cells.back().remove_sat_switch = true;
  ntn_config_update_result result              = manager->handle_ntn_config_update(remove_switch);
  EXPECT_TRUE(result.error.empty()) << result.error;

  tick_sib19_at(t0 + std::chrono::milliseconds(20));
  EXPECT_FALSE(sib19_handler->reqs.back().sib19.sat_switch_with_resync.has_value());
}

TEST_F(ntn_configuration_manager_test, setting_and_removing_the_same_sat_switch_is_rejected)
{
  ntn_configuration_manager_config cfg = make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1});
  add_second_satellite(cfg);
  create_manager(cfg);

  ntn_config_update_info req;
  req.cells.push_back(make_cell_update());
  req.cells.back().sat_switch_with_resync.emplace().satellite_idx = 1;
  req.cells.back().remove_sat_switch                              = true;
  EXPECT_FALSE(manager->handle_ntn_config_update(req).error.empty());
}

TEST_F(ntn_configuration_manager_test, ul_sync_validity_duration_outside_the_spec_values_is_rejected)
{
  ntn_configuration_manager_config cfg = make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1});
  add_second_satellite(cfg);
  create_manager(cfg);

  ntn_config_update_info cell;
  cell.cells.push_back(make_cell_update());
  cell.cells.back().ntn_ul_sync_validity_duration = 7;
  EXPECT_FALSE(manager->handle_ntn_config_update(cell).error.empty());

  ntn_config_update_info sat_switch;
  sat_switch.cells.push_back(make_cell_update());
  sat_switch.cells.back().t_service   = t0 + std::chrono::seconds(10);
  ntn_sat_switch_update_info& sw      = sat_switch.cells.back().sat_switch_with_resync.emplace();
  sw.satellite_idx                    = 1;
  sw.ntn_cfg.ntn_ul_sync_validity_dur = 100;
  EXPECT_FALSE(manager->handle_ntn_config_update(sat_switch).error.empty());

  ntn_config_update_info ncell;
  ncell.cells.push_back(make_cell_update());
  ncell.cells.back().ncells.emplace().emplace_back().ntn_cfg.emplace().ntn_ul_sync_validity_dur = 0;
  EXPECT_FALSE(manager->handle_ntn_config_update(ncell).error.empty());

  cell.cells.back().ntn_ul_sync_validity_duration = 900;
  const ntn_config_update_result result           = manager->handle_ntn_config_update(cell);
  EXPECT_TRUE(result.error.empty()) << result.error;
}

TEST_F(ntn_configuration_manager_test, koffset_and_k_mac_outside_the_spec_range_are_rejected)
{
  ntn_configuration_manager_config cfg = make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1});
  add_second_satellite(cfg);
  create_manager(cfg);

  ntn_config_update_info req;
  req.cells.push_back(make_cell_update());
  req.cells.back().t_service     = t0 + std::chrono::seconds(10);
  ntn_sat_switch_update_info& sw = req.cells.back().sat_switch_with_resync.emplace();
  sw.satellite_idx               = 1;

  sw.ntn_cfg.cell_specific_koffset = std::chrono::milliseconds(0);
  EXPECT_FALSE(manager->handle_ntn_config_update(req).error.empty());
  sw.ntn_cfg.cell_specific_koffset = std::chrono::milliseconds(1024);
  EXPECT_FALSE(manager->handle_ntn_config_update(req).error.empty());
  sw.ntn_cfg.cell_specific_koffset = std::chrono::milliseconds(1023);
  sw.ntn_cfg.k_mac                 = std::chrono::milliseconds(513);
  EXPECT_FALSE(manager->handle_ntn_config_update(req).error.empty());

  ntn_config_update_info ncell;
  ncell.cells.push_back(make_cell_update());
  ncell.cells.back().ncells.emplace().emplace_back().ntn_cfg.emplace().k_mac = std::chrono::milliseconds(0);
  EXPECT_FALSE(manager->handle_ntn_config_update(ncell).error.empty());

  sw.ntn_cfg.k_mac                      = std::chrono::milliseconds(512);
  const ntn_config_update_result result = manager->handle_ntn_config_update(req);
  EXPECT_TRUE(result.error.empty()) << result.error;
}

TEST_F(ntn_configuration_manager_test, t_service_outside_the_sib19_range_is_rejected)
{
  ntn_configuration_manager_config cfg = make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1});
  add_second_satellite(cfg);
  create_manager(cfg);

  // SIB19 counts t-Service in 10 ms from 1900-01-01 on 39 bits, i.e. up to early 2074.
  const time_point before_1900 = time_point(std::chrono::seconds(-2208988800)) - std::chrono::milliseconds(10);
  const time_point after_2074  = time_point(std::chrono::seconds(3288758400));
  for (const time_point t : {before_1900, after_2074}) {
    ntn_config_update_info req;
    req.cells.push_back(make_cell_update());
    req.cells.back().t_service = t;
    EXPECT_FALSE(manager->handle_ntn_config_update(req).error.empty());
  }

  ntn_config_update_info req;
  req.cells.push_back(make_cell_update());
  req.cells.back().t_service     = t0 + std::chrono::seconds(10);
  ntn_sat_switch_update_info& sw = req.cells.back().sat_switch_with_resync.emplace();
  sw.satellite_idx               = 1;
  sw.t_service_start             = before_1900;
  EXPECT_FALSE(manager->handle_ntn_config_update(req).error.empty());
}

TEST_F(ntn_configuration_manager_test, distance_threshold_outside_the_sib19_range_is_rejected)
{
  create_manager(make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1}));

  ntn_config_update_info req;
  req.cells.push_back(make_cell_update());
  req.cells.back().distance_threshold = 65525 * 50 + 1;
  EXPECT_FALSE(manager->handle_ntn_config_update(req).error.empty());

  req.cells.back().distance_threshold   = 65525 * 50;
  const ntn_config_update_result result = manager->handle_ntn_config_update(req);
  EXPECT_TRUE(result.error.empty()) << result.error;
}

TEST_F(ntn_configuration_manager_test, ephemeris_outside_the_sib19_range_is_rejected)
{
  ntn_configuration_manager_config cfg          = make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1});
  cfg.satellites.emplace_back().satellite_index = 1;
  create_manager(cfg);

  ecef_coordinates_t far = sat_b_ecef();
  far.position_x         = 5e7;
  ntn_config_update_info state_vector;
  state_vector.satellites.push_back(make_satellite(1, far, t0));
  EXPECT_FALSE(manager->handle_ntn_config_update(state_vector).error.empty());

  // A LEO orbit, apart from an eccentricity above the largest SIB19 can carry.
  ntn_config_update_info orbital;
  orbital.satellites.push_back(make_satellite(1, sat_b_ecef(), t0));
  orbital.satellites.back().ephemeris_info = orbital_coordinates_t{7000000.0, 0.1, 1.0, 1.0, 1.0, 1.0};
  EXPECT_FALSE(manager->handle_ntn_config_update(orbital).error.empty());

  const ntn_config_update_result result =
      manager->handle_ntn_config_update(ntn_config_update_info{{make_satellite(1, sat_b_ecef(), t0)}, {}});
  EXPECT_TRUE(result.error.empty()) << result.error;
}

// t_service outlives the updates that do not mention it, so clearing it takes an explicit request.
TEST_F(ntn_configuration_manager_test, t_service_is_removed_on_request)
{
  create_manager(make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1}));

  ntn_config_update_info set;
  set.cells.push_back(make_cell_update());
  set.cells.back().t_service = t0 + std::chrono::seconds(10);
  ASSERT_TRUE(manager->handle_ntn_config_update(set).error.empty());
  tick_sib19_at(t0 + std::chrono::milliseconds(10));
  ASSERT_FALSE(sib19_handler->reqs.empty());
  ASSERT_TRUE(sib19_handler->reqs.back().sib19.t_service.has_value());

  ntn_config_update_info other;
  other.cells.push_back(make_cell_update());
  other.cells.back().distance_threshold = 5;
  ASSERT_TRUE(manager->handle_ntn_config_update(other).error.empty());
  tick_sib19_at(t0 + std::chrono::milliseconds(20));
  ASSERT_TRUE(sib19_handler->reqs.back().sib19.t_service.has_value());

  ntn_config_update_info remove;
  remove.cells.push_back(make_cell_update());
  remove.cells.back().remove_t_service = true;
  ntn_config_update_result result      = manager->handle_ntn_config_update(remove);
  EXPECT_TRUE(result.error.empty()) << result.error;
  tick_sib19_at(t0 + std::chrono::milliseconds(30));
  EXPECT_FALSE(sib19_handler->reqs.back().sib19.t_service.has_value());
}

TEST_F(ntn_configuration_manager_test, setting_and_removing_t_service_is_rejected)
{
  create_manager(make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1}));

  ntn_config_update_info req;
  req.cells.push_back(make_cell_update());
  req.cells.back().t_service        = t0 + std::chrono::seconds(10);
  req.cells.back().remove_t_service = true;
  EXPECT_FALSE(manager->handle_ntn_config_update(req).error.empty());
}

// The ephemeris queue of a satellite is kept in epoch order, so a refresh may not reach back to or before the last one.
TEST_F(ntn_configuration_manager_test, ephemeris_not_newer_than_the_last_is_rejected)
{
  create_manager(make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1}));

  // The fixture satellite 0 has its epoch at t0.
  for (const time_point epoch : {t0, t0 - std::chrono::seconds(1)}) {
    ntn_config_update_info req;
    req.satellites.push_back(make_satellite(0, sat_b_ecef(), epoch));
    ntn_config_update_result result = manager->handle_ntn_config_update(req);
    EXPECT_FALSE(result.error.empty());
    EXPECT_EQ(result.failed_satellites, std::vector<unsigned>{0});
  }

  ntn_config_update_info newer;
  newer.satellites.push_back(make_satellite(0, sat_b_ecef(), t0 + std::chrono::milliseconds(1)));
  ntn_config_update_result result = manager->handle_ntn_config_update(newer);
  EXPECT_TRUE(result.error.empty()) << result.error;
}

// An ephemeris older than MAX_NTN_EPHEMERIS_AGE no longer describes the orbit, and the orbit is propagated from the
// epoch in fixed steps, so accepting one would hold the manager execution context for as long as its age takes to
// step through.
TEST_F(ntn_configuration_manager_test, ephemeris_older_than_the_age_limit_is_rejected)
{
  ntn_configuration_manager_config cfg = make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1});
  // Satellite 1 starts without an ephemeris, so that any epoch within the limit is later than its last one.
  cfg.satellites.emplace_back().satellite_index = 1;
  create_manager(cfg);

  ntn_config_update_info stale;
  stale.satellites.push_back(make_satellite(1, sat_b_ecef(), t0 - MAX_NTN_EPHEMERIS_AGE - std::chrono::minutes(1)));
  ntn_config_update_result result = manager->handle_ntn_config_update(stale);
  EXPECT_FALSE(result.error.empty());
  EXPECT_EQ(result.failed_satellites, std::vector<unsigned>{1});

  // An epoch within the limit is accepted, as is one in the future, which costs no propagation until a cell uses it.
  for (const time_point epoch : {t0 - MAX_NTN_EPHEMERIS_AGE + std::chrono::minutes(1), t0 + std::chrono::hours(6)}) {
    ntn_config_update_info req;
    req.satellites.push_back(make_satellite(1, sat_b_ecef(), epoch));
    ntn_config_update_result accepted = manager->handle_ntn_config_update(req);
    EXPECT_TRUE(accepted.error.empty()) << accepted.error;
    EXPECT_EQ(accepted.succeeded_satellites, std::vector<unsigned>{1});
  }
}

TEST_F(ntn_configuration_manager_test, ncells_update_keeps_the_statically_configured_neighbour_fields)
{
  OCUDU_TEST_REQUIREMENTS("CU-NTN-MOB-1");

  // An update names a neighbour by its pci and carrier frequency only. The nci, reference location, state vector
  // choice and feeder link flag come from the static configuration, so an update that leaves them out must keep them
  // rather than reset them, or the neighbour silently stops being published.
  ntn_configuration_manager_config cfg = make_meas_cell_config();
  create_manager(cfg);
  time_provider->mapping = make_mapping();

  ntn_config_update_info update;
  update.cells.push_back(make_cell_update());
  ntn_neighbor_cell_update_info& ncell = update.cells.back().ncells.emplace().emplace_back();
  ncell.satellite_idx                  = 0;
  ASSERT_TRUE(manager->handle_ntn_config_update(update).error.empty());

  tick(update_period_ms);

  ASSERT_FALSE(meas_handler->reqs.empty());
  ASSERT_EQ(meas_handler->reqs.back().ncells.size(), 1);
  const ntn_neighbour_meas_info& info = meas_handler->reqs.back().ncells.front();
  EXPECT_EQ(info.nci, *cfg.cells.front().ncells.front().nci);
  EXPECT_TRUE(std::holds_alternative<ecef_coordinates_t>(info.ephemeris));
  ASSERT_TRUE(info.ref_location.has_value());
  EXPECT_DOUBLE_EQ(info.ref_location->latitude, 12.0);
  EXPECT_DOUBLE_EQ(info.ref_location->longitude, 45.0);
}

TEST_F(ntn_configuration_manager_test, ncells_update_keeps_the_ntn_parameters_of_the_neighbour_in_the_sib19)
{
  OCUDU_TEST_REQUIREMENTS("CU-NTN-MOB-1");

  // SIB19 counterpart of ncells_update_keeps_the_statically_configured_neighbour_fields, which sees only the
  // measurement info: a cell produces one of the two. The ntn_config_update command cannot carry the NTN parameters of
  // a neighbour, so an ncells update must keep the configured ones.
  ntn_configuration_manager_config cfg   = make_sib19_cell_config(ntn_si_scheduling_info{1, 1, 1});
  ntn_neighbor_cell_config&        ncell = cfg.cells.front().ncells.emplace_back();
  ncell.satellite_index                  = 0;
  ncell.phys_cell_id                     = 7;
  ncell.k_mac                            = std::chrono::milliseconds{12};
  ncell.cell_specific_koffset            = std::chrono::milliseconds{40};
  ncell.ta_report                        = true;
  ncell.ntn_ul_sync_validity_dur         = 60U;
  ncell.polarization = ntn_polarization_t{ntn_polarization_t::polarization_type::rhcp, std::nullopt};
  // SIB19 leaves out a neighbour validity equal to the serving one, which would hide a dropped value.
  ASSERT_NE(cfg.cells.front().ntn_cfg->ntn_ul_sync_validity_dur, ncell.ntn_ul_sync_validity_dur);
  create_manager(cfg);

  ntn_config_update_info update;
  update.cells.push_back(make_cell_update());
  update.cells.back().ncells.emplace().emplace_back().phys_cell_id = 7;
  ASSERT_TRUE(manager->handle_ntn_config_update(update).error.empty());

  tick_sib19_at(t0);
  ASSERT_FALSE(sib19_handler->reqs.empty());
  const sib19_info& sib19 = sib19_handler->reqs.back().sib19;
  ASSERT_EQ(sib19.ncells.size(), 1);
  ASSERT_TRUE(sib19.ncells.front().ntn_cfg.has_value());
  const ntn_config& ntn_cfg = *sib19.ncells.front().ntn_cfg;
  EXPECT_EQ(ntn_cfg.k_mac, std::chrono::milliseconds{12});
  EXPECT_EQ(ntn_cfg.cell_specific_koffset, std::chrono::milliseconds{40});
  EXPECT_EQ(ntn_cfg.ta_report, true);
  EXPECT_EQ(ntn_cfg.ntn_ul_sync_validity_dur, 60U);
  ASSERT_TRUE(ntn_cfg.polarization.has_value());
  EXPECT_EQ(ntn_cfg.polarization->dl, ntn_polarization_t::polarization_type::rhcp);
}

TEST_F(ntn_configuration_manager_test, ncells_update_does_not_guess_between_two_indistinguishable_neighbours)
{
  OCUDU_TEST_REQUIREMENTS("CU-NTN-MOB-1");

  // Two neighbours configured without a pci or a carrier frequency cannot be told apart by an update, so neither of
  // them lends its nci to the entries that replace them.
  ntn_configuration_manager_config cfg    = make_meas_cell_config();
  ntn_neighbor_cell_config&        second = cfg.cells.front().ncells.emplace_back();
  second.satellite_index                  = 0;
  second.nci                              = nr_cell_identity::create(0x19b2).value();
  create_manager(cfg);
  time_provider->mapping = make_mapping();

  ntn_config_update_info update;
  update.cells.push_back(make_cell_update());
  update.cells.back().ncells.emplace().emplace_back().satellite_idx = 0;
  ASSERT_TRUE(manager->handle_ntn_config_update(update).error.empty());

  tick(update_period_ms);

  // A neighbour that kept no nci is left out of the request, and a request without neighbours is not published.
  EXPECT_TRUE(meas_handler->reqs.empty());
}

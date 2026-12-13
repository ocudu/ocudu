// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ntn_configuration_manager_impl.h"
#include "ntn_log_helpers.h"
#include "ntn_sat_switch_helpers.h"
#include "ntn_sib19_helpers.h"
#include "ocudu/ntn/ntn_doppler_compensation_handler.h"
#include "ocudu/ntn/ntn_meas_info_update_handler.h"
#include "ocudu/ntn/ntn_sib19_update_handler.h"
#include "ocudu/ran/sib/system_info_config.h"
#include "ocudu/support/ocudu_assert.h"
#include "ocudu/support/synchronization/sync_event.h"
#include "fmt/chrono.h"
#include "fmt/format.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <thread>

using namespace ocudu;
using namespace ocudu_ntn;

/// \brief Compute current Doppler shift in Hz based on TA drift.
/// \param ta_common_drift_us_per_s Timing advance drift [us/s]
/// \param carrier_freq_hz Carrier frequency [Hz]
/// \return Doppler shift in Hz
static double compute_doppler_hz(double ta_common_drift_us_per_s, double carrier_freq_hz)
{
  return (ta_common_drift_us_per_s / 2.0) * 1e-6 * carrier_freq_hz;
}

/// \brief Doppler shift rate in Hz/s based on TA drift derivative.
/// \param ta_common_drift_variant_us_per_s2 Timing advance drift rate [us/s^2]
/// \param carrier_freq_hz Carrier frequency [Hz]
/// \return Doppler frequency rate (derivative) in Hz/s
static double compute_doppler_shift_rate_hz_per_s(double ta_common_drift_variant_us_per_s2, double carrier_freq_hz)
{
  return ta_common_drift_variant_us_per_s2 * 1e-6 * carrier_freq_hz;
}

/// \brief Computes the uplink timing advance T_TA of a UE at the cell reference location.
///
/// Per TS 38.211, Section 4.3.1, uplink frame i starts T_TA before downlink frame i at the UE, where
///
///   T_TA = (N_TA + N_TA_offset + N_TA_adj_common + N_TA_adj_UE) * Tc
///
/// The NTN-specific terms are N_TA_adj_common and N_TA_adj_UE (TS 38.213, Section 4.2):
///   - N_TA_adj_common is the feeder link round trip, i.e. ta-Common including ta-CommonOffset, which this gNB computes
///     and broadcasts. Zero without a feeder link (regenerative payload).
///   - N_TA_adj_UE is the service link round trip. Each UE derives it from the broadcast ephemeris and its own
///     position, so the gNB can only approximate it at the cell reference location; the error is the differential delay
///     across the cell footprint.
///
/// The two are not treated alike. Without a feeder link nothing broadcasts ta-Info and N_TA_adj_common is genuinely
/// zero, so it contributes nothing. An absent service link round trip means the opposite: the gNB could not estimate a
/// term the UE does apply, so reporting the partial sum would claim a T_TA that is wrong by the whole service link.
///
/// N_TA and N_TA_offset are left out. An NTN UE pre-compensates the propagation delay through the two terms above, so
/// the closed-loop N_TA only corrects residual error and stays at a few tens of microseconds; N_TA_offset is at most
/// 39936 Tc, i.e. ~20us. Both are well inside the one-slot margin that \c is_inside_ul_meas_gap applies anyway.
///
/// \return The reference location T_TA, or std::nullopt when the service link round trip is unavailable (no reference
/// location).
static std::optional<std::chrono::microseconds> compute_ref_location_ul_ta(const ntn_orbital_state& state,
                                                                           const ntn_cell_config&   cell_cfg)
{
  if (not cell_cfg.ntn_cfg) {
    return std::nullopt;
  }
  // A cell carries only the location matching its type: referenceLocation for a (quasi-)Earth fixed cell,
  // movingReferenceLocation for an Earth-moving one (TS 38.331, SIB19 field descriptions).
  const std::optional<geodetic_coordinates_t>& ref_location = cell_cfg.ntn_cfg->reference_location.has_value()
                                                                  ? cell_cfg.ntn_cfg->reference_location
                                                                  : cell_cfg.ntn_cfg->moving_reference_location;
  if (not ref_location.has_value()) {
    return std::nullopt;
  }
  const std::optional<std::chrono::microseconds> service_link_rtt = compute_service_link_rtt(state, *ref_location);
  if (not service_link_rtt.has_value()) {
    return std::nullopt;
  }

  std::chrono::microseconds ul_ta = *service_link_rtt;
  // Only add N_TA_adj_common where SIB19 actually broadcasts ta-Info, and with the offset it folds into taCommon-r17:
  // the cell-level one, falling back to the satellite TA-info override. The OCM computes ta-Info per satellite, so it
  // is also present for a cell without a feeder link, whose UE applies no N_TA_adj_common at all.
  if (cell_cfg.ntn_cfg->feeder_link_info.has_value() and state.ta_info.has_value()) {
    const double ta_common_offset_us =
        cell_cfg.ntn_cfg->ta_common_offset.value_or(state.ta_info->ta_common_offset.value_or(0.0));
    const double k_mac_us =
        cell_cfg.ntn_cfg->k_mac.has_value()
            ? static_cast<double>(
                  std::chrono::duration_cast<std::chrono::microseconds>(*cell_cfg.ntn_cfg->k_mac).count())
            : 0.0;
    const double ta_common_us = std::max(0.0, state.ta_info->ta_common - k_mac_us) + ta_common_offset_us;
    ul_ta += std::chrono::microseconds{static_cast<int64_t>(std::lround(ta_common_us))};
  }
  return ul_ta;
}

/// \brief Merges a sparse cell config update into a full cell config.
///
/// ntn_cell_config_update_info uses optional fields as a patch: only the fields present in the update are applied;
/// absent fields leave the existing values in cfg unchanged. This allows O&M to send partial updates, e.g. only a
/// new feeder_link_info without repeating unchanged parameters. A sat-switch to the target the cell already switches to
/// keeps the settings of that switch an update does not carry. The sat-switch itself goes away only on
/// an explicit remove_sat_switch, so that an update about something else does not cancel a switch in preparation.
static void merge_cell_config_update(ntn_cell_config& cfg, const ntn_cell_config_update_info& update)
{
  if (cfg.ntn_cfg) {
    if (update.satellite_idx) {
      cfg.ntn_cfg->satellite_index = *update.satellite_idx;
    }
    if (update.ntn_ul_sync_validity_duration) {
      cfg.ntn_cfg->ntn_ul_sync_validity_dur = *update.ntn_ul_sync_validity_duration;
    }
    if (update.reference_location) {
      cfg.ntn_cfg->reference_location = update.reference_location;
    }
    if (update.distance_threshold) {
      cfg.ntn_cfg->distance_threshold = update.distance_threshold;
    }
    if (update.t_service) {
      cfg.ntn_cfg->t_service = update.t_service;
    }
    if (update.remove_t_service) {
      cfg.ntn_cfg->t_service.reset();
    }
    if (update.polarization) {
      cfg.ntn_cfg->polarization = update.polarization;
    }
    if (update.ta_report) {
      cfg.ntn_cfg->ta_report = update.ta_report;
    }
    if (update.moving_ref_location) {
      cfg.ntn_cfg->moving_reference_location = update.moving_ref_location;
    }
    if (update.feeder_link_info) {
      cfg.ntn_cfg->feeder_link_info = update.feeder_link_info;
    }
  }
  if (update.ncells) {
    // An update does not carry the static fields of a neighbour, so keep them from the neighbour with the same PCI and
    // carrier, if exactly one matches. Resetting them would stop the neighbour being published.
    const static_vector<ntn_neighbor_cell_config, MAX_NOF_NTN_NEIGHBORS> prev_ncells = cfg.ncells;
    cfg.ncells.clear();
    for (const auto& ncell : *update.ncells) {
      auto& nc_cfg = cfg.ncells.emplace_back();
      // A neighbour without its own satellite only exists in an NTN cell, see validate_config_update.
      nc_cfg.satellite_index                = ncell.satellite_idx ? *ncell.satellite_idx : cfg.ntn_cfg->satellite_index;
      nc_cfg.carrier_freq                   = ncell.carrier_freq;
      nc_cfg.phys_cell_id                   = ncell.phys_cell_id;
      const ntn_neighbor_cell_config* match = nullptr;
      for (const auto& prev : prev_ncells) {
        if (prev.phys_cell_id == ncell.phys_cell_id and prev.carrier_freq == ncell.carrier_freq) {
          if (match != nullptr) {
            match = nullptr;
            break;
          }
          match = &prev;
        }
      }
      if (match != nullptr) {
        nc_cfg.nci                      = match->nci;
        nc_cfg.reference_location       = match->reference_location;
        nc_cfg.use_state_vector         = match->use_state_vector;
        nc_cfg.has_feeder_link          = match->has_feeder_link;
        nc_cfg.cell_specific_koffset    = match->cell_specific_koffset;
        nc_cfg.ntn_ul_sync_validity_dur = match->ntn_ul_sync_validity_dur;
        nc_cfg.k_mac                    = match->k_mac;
        nc_cfg.polarization             = match->polarization;
        nc_cfg.ta_report                = match->ta_report;
      }
      if (ncell.ntn_cfg) {
        nc_cfg.cell_specific_koffset    = ncell.ntn_cfg->cell_specific_koffset;
        nc_cfg.ntn_ul_sync_validity_dur = ncell.ntn_cfg->ntn_ul_sync_validity_dur;
        nc_cfg.k_mac                    = ncell.ntn_cfg->k_mac;
        nc_cfg.polarization             = ncell.ntn_cfg->polarization;
        nc_cfg.ta_report                = ncell.ntn_cfg->ta_report;
      }
    }
  }
  if (update.sat_switch_with_resync) {
    const ntn_sat_switch_update_info& sat_sw = *update.sat_switch_with_resync;
    ntn_sat_switch_config             new_sw{sat_sw.satellite_idx,
                                 sat_sw.t_service_start,
                                 sat_sw.ssb_time_offset_sf,
                                 sat_sw.ntn_cfg.ntn_ul_sync_validity_dur,
                                 sat_sw.ntn_cfg.cell_specific_koffset,
                                 sat_sw.ntn_cfg.k_mac,
                                 sat_sw.ntn_cfg.polarization,
                                 sat_sw.ntn_cfg.ta_report};
    if (cfg.sat_switch and cfg.sat_switch->satellite_index == sat_sw.satellite_idx) {
      new_sw.use_state_vector   = cfg.sat_switch->use_state_vector;
      new_sw.promote_to_serving = cfg.sat_switch->promote_to_serving;
      new_sw.promote_neighbors  = cfg.sat_switch->promote_neighbors;
    }
    // What the update carries wins over the switch the cell already has, so that a switch to a new target arms the
    // promotion too, which it could otherwise only inherit.
    if (sat_sw.promote_to_serving) {
      new_sw.promote_to_serving = *sat_sw.promote_to_serving;
    }
    if (sat_sw.promote_neighbors) {
      new_sw.promote_neighbors = *sat_sw.promote_neighbors;
    }
    cfg.sat_switch = new_sw;
  }
  if (update.remove_sat_switch) {
    cfg.sat_switch.reset();
  }
}

/// Adds to refs the satellites that a cell update names.
static void add_satellite_refs(const ntn_cell_config_update_info& update, std::set<unsigned>& refs)
{
  if (update.satellite_idx) {
    refs.insert(*update.satellite_idx);
  }
  if (update.sat_switch_with_resync) {
    refs.insert(update.sat_switch_with_resync->satellite_idx);
  }
  if (update.ncells) {
    for (const auto& ncell : *update.ncells) {
      if (ncell.satellite_idx) {
        refs.insert(*ncell.satellite_idx);
      }
    }
  }
}

/// Returns the start slot of the next SI window for the given SI scheduling info, strictly after cur_sl.
/// Range of cellSpecificKoffset-r17, as per TS 38.331. The field counts slots of 15 kHz, i.e. milliseconds.
static constexpr std::chrono::milliseconds min_cell_specific_koffset{1};
static constexpr std::chrono::milliseconds max_cell_specific_koffset{1023};
/// Range of kmac-r17, as per TS 38.331. The field counts slots of 15 kHz, i.e. milliseconds.
static constexpr std::chrono::milliseconds min_k_mac{1};
static constexpr std::chrono::milliseconds max_k_mac{512};

/// Range of t-Service-r17 and t-ServiceStart-r18, counted in 10 ms from 1900-01-01, as per TS 38.331.
static constexpr std::chrono::system_clock::time_point min_t_service{std::chrono::seconds(-2208988800)};
static constexpr std::chrono::system_clock::time_point max_t_service =
    min_t_service + std::chrono::milliseconds(549755813887LL * 10);

/// Largest distanceThresh-r17 in meters, i.e. 65525 steps of 50 m, as per TS 38.331.
static constexpr unsigned max_distance_threshold_m = 65525 * 50;

/// Returns whether t can be encoded as t-Service-r17 or t-ServiceStart-r18.
static bool is_valid_t_service(std::chrono::system_clock::time_point t)
{
  return t >= min_t_service and t <= max_t_service;
}

/// Returns whether v lies in [lo, hi]. NaN does not.
static bool is_in_range(double v, double lo, double hi)
{
  return v >= lo and v <= hi;
}

/// Returns whether the ephemeris fits the EphemerisInfo-r17 fields of TS 38.331.
static bool is_valid_ephemeris(const ntn_ephemeris_info_t& ephemeris)
{
  if (const auto* sv = std::get_if<ecef_coordinates_t>(&ephemeris)) {
    return is_in_range(sv->position_x, -43620761.6, 43620759.3) and
           is_in_range(sv->position_y, -43620761.6, 43620759.3) and
           is_in_range(sv->position_z, -43620761.6, 43620759.3) and is_in_range(sv->velocity_vx, -7864.32, 7864.26) and
           is_in_range(sv->velocity_vy, -7864.32, 7864.26) and is_in_range(sv->velocity_vz, -7864.32, 7864.26);
  }
  const auto& oe = std::get<orbital_coordinates_t>(ephemeris);
  return is_in_range(oe.semi_major_axis, 6500000.0, 42998632.07) and
         is_in_range(oe.eccentricity, 0.0, 0.01500510825) and is_in_range(oe.periapsis, 0.0, 6.28407400155) and
         is_in_range(oe.longitude, 0.0, 6.28407400155) and
         is_in_range(oe.inclination, -1.57101850624, 1.57101848283) and
         is_in_range(oe.mean_anomaly, 0.0, 6.28407400155);
}

/// Returns whether seconds is a value of ntn-UlSyncValidityDuration-r17, as per TS 38.331.
static bool is_valid_ul_sync_validity_dur(unsigned seconds)
{
  switch (seconds) {
    case 5:
    case 10:
    case 15:
    case 20:
    case 25:
    case 30:
    case 35:
    case 40:
    case 45:
    case 50:
    case 55:
    case 60:
    case 120:
    case 180:
    case 240:
    case 900:
      return true;
    default:
      return false;
  }
}

/// Returns why the NTN parameters cfg of an update are invalid, or an empty string if they are valid.
static std::string check_ntn_params(const ntn_config& cfg, std::string_view what)
{
  if (cfg.ntn_ul_sync_validity_dur and not is_valid_ul_sync_validity_dur(*cfg.ntn_ul_sync_validity_dur)) {
    return fmt::format("{} has an invalid ntn_ul_sync_validity_dur {}", what, *cfg.ntn_ul_sync_validity_dur);
  }
  if (cfg.cell_specific_koffset and (*cfg.cell_specific_koffset < min_cell_specific_koffset or
                                     *cfg.cell_specific_koffset > max_cell_specific_koffset)) {
    return fmt::format("{} has a cell_specific_koffset {} out of range [{}, {}]",
                       what,
                       *cfg.cell_specific_koffset,
                       min_cell_specific_koffset,
                       max_cell_specific_koffset);
  }
  if (cfg.k_mac and (*cfg.k_mac < min_k_mac or *cfg.k_mac > max_k_mac)) {
    return fmt::format("{} has a k_mac {} out of range [{}, {}]", what, *cfg.k_mac, min_k_mac, max_k_mac);
  }
  return {};
}

static slot_point get_next_si_win_start(const ntn_si_scheduling_info& si_sched, slot_point cur_sl)
{
  // TS 38.331 (schedulingInfoList2): the SI window starts at slot a = x mod N in the radio frame for which
  // SFN mod T = floor(x/N), i.e. at offset x within the T-frame SI period, where x = (si-WindowPosition - 1) *
  // si-WindowLength, N is the number of slots per radio frame and T the si-Periodicity. Compute the gap to that
  // offset in a single T*N-slot period so a window later in the current frame is not pushed a whole period ahead.
  const unsigned N            = cur_sl.nof_slots_per_frame();
  const unsigned T            = si_sched.si_period_rf;
  const unsigned period_slots = T * N;

  const unsigned target_offset  = ((si_sched.si_window_position - 1) * si_sched.si_window_len_slots) % period_slots;
  const unsigned current_offset = (cur_sl.sfn() % T) * N + cur_sl.slot_index();

  // Strictly after cur_sl: a zero gap means the window is at the current slot, so advance one full period.
  unsigned delta = (period_slots + target_offset - current_offset) % period_slots;
  if (delta == 0) {
    delta = period_slots;
  }
  return cur_sl + delta;
}

ntn_configuration_manager_impl::ntn_configuration_manager_impl(const ntn_configuration_manager_config& config,
                                                               ntn_configuration_manager_dependencies  dependencies) :
  logger(ocudulog::fetch_basic_logger("NTN")),
  sib19_pdu_update_handler(std::move(dependencies.sib19_msg_update_handler)),
  time_provider(std::move(dependencies.time_provider)),
  meas_info_update_handler(std::move(dependencies.meas_info_update_handler)),
  doppler_handler(dependencies.doppler_handler),
  timers(dependencies.timers),
  executor(dependencies.executor)
{
  if (config.cells.empty()) {
    logger.error("NTN configuration manager initialized with empty cells vector");
    return;
  }

  // Create per-satellite contexts and seed their generators.
  for (const auto& sat_config : config.satellites) {
    auto [sat_it, inserted] = satellite_contexts.try_emplace(sat_config.satellite_index, sat_config.propagator_type);
    if (!inserted) {
      logger.error("Duplicate satellite_index {} in NTN configuration, skipping", sat_config.satellite_index);
      continue;
    }
    auto& sat_ctx = sat_it->second;
    sat_ctx.ocm.set_ta_info_override(sat_config.ta_info);

    if (sat_config.epoch_timestamp) {
      sat_ctx.ocm.enqueue_ephemeris_info(ephemeris_info_update{*sat_config.epoch_timestamp, sat_config.ephemeris_info});

      if (sat_config.ntn_gateway_location) {
        ntn_gateway_location_info gw_location{
            *sat_config.epoch_timestamp, std::nullopt, *sat_config.ntn_gateway_location, std::nullopt};
        sat_ctx.ocm.enqueue_ntn_gw_location(gw_location);
      }
    }
  }

  for (const auto& cell_config : config.cells) {
    // Enforced at config creation (see generate_ntn_configuration_manager_config).
    ocudu_assert(cell_config.si_sched.has_value() != cell_config.update_period.has_value(),
                 "Cell={:#x} must configure exactly one of SI scheduling info or update period",
                 cell_config.nr_cgi.nci);
    auto [it, inserted] = cells.try_emplace(cell_config.nr_cgi);
    if (!inserted) {
      logger.error("Duplicate cell={:#x} in NTN configuration, skipping", cell_config.nr_cgi.nci);
      continue;
    }
    auto& ctx  = it->second;
    ctx.active = cell_config;

    if (derive_post_switch_config(cell_config)) {
      logger.info("Sat-switch promotion scheduled, cell={:#x} serving satellite {} -> {} at t_service={:%T}",
                  cell_config.nr_cgi.nci,
                  cell_config.ntn_cfg->satellite_index,
                  cell_config.sat_switch->satellite_index,
                  *cell_config.ntn_cfg->t_service);
    }

    // Create per-cell timer for the periodic update task, aligned to the SI period when SIB19 is scheduled.
    auto period_ms = cell_config.si_sched ? std::chrono::milliseconds(cell_config.si_sched->si_period_rf * 10)
                                          : *cell_config.update_period;
    ctx.common_scs = cell_config.common_scs;
    ctx.timer      = timers.create_unique_timer(executor);
    ctx.timer.set(period_ms, [this, nr_cgi = cell_config.nr_cgi]() {
      // Check if cell context still exists before processing.
      auto ctx_it = cells.find(nr_cgi);
      if (ctx_it == cells.end()) {
        // Cell was removed, do not re-run timer.
        return;
      }

      run_cell_update(nr_cgi, ctx_it->second);

      ctx_it->second.timer.run();
    });
  }

  // The timers are armed by start(), not here: until the node accepts configuration updates they would only produce
  // work that is discarded.
}

void ntn_configuration_manager_impl::run_cell_update(const nr_cell_global_id_t& nr_cgi, per_cell_context& ctx)
{
  const auto cur_tp_sl = time_provider->get_last_mapping(nr_cgi, ctx.common_scs);
  if (cur_tp_sl and cur_tp_sl->slot_tx.valid()) {
    logger.debug("Run periodic config update task cell={:#x} slot={} time={:%T}",
                 nr_cgi.nci,
                 cur_tp_sl->slot_tx,
                 cur_tp_sl->time_point);
    periodic_ntn_config_update_task(nr_cgi, cur_tp_sl->time_point, cur_tp_sl->slot_tx);
  }
}

const ntn_cell_config& ntn_configuration_manager_impl::advance_cell_config(per_cell_context& ctx, time_point t)
{
  ntn_cell_config& active = ctx.active;
  while (true) {
    const pending_cell_update* next =
        (not ctx.pending.empty() and ctx.pending.front().start_time <= t) ? &ctx.pending.front() : nullptr;
    // The promotion is due at t_service, see derive_post_switch_config.
    std::optional<ntn_cell_config> promoted;
    if (active.ntn_cfg and active.ntn_cfg->t_service and *active.ntn_cfg->t_service <= t) {
      promoted = derive_post_switch_config(active);
    }

    if (next != nullptr and (not promoted or next->start_time <= *active.ntn_cfg->t_service)) {
      if (next->end_time and *next->end_time < t) {
        // Not applied in its time window: drop it rather than apply it late. See ntn_time_window.
        logger.warning("Dropping config update not applied in its time window, cell={:#x} start={:%T} end={:%T} "
                       "time={:%T}",
                       active.nr_cgi.nci,
                       next->start_time,
                       *next->end_time,
                       t);
      } else {
        merge_cell_config_update(active, next->update);
      }
      ctx.pending.erase(ctx.pending.begin());
      continue;
    }
    if (promoted) {
      logger.info("Sat-switch promotion applied, cell={:#x} serving satellite {} -> {} time={:%T}",
                  active.nr_cgi.nci,
                  active.ntn_cfg->satellite_index,
                  promoted->ntn_cfg->satellite_index,
                  t);
      active = std::move(*promoted);
      continue;
    }
    return active;
  }
}

ntn_configuration_manager_impl::per_satellite_context*
ntn_configuration_manager_impl::find_satellite_context(unsigned satellite_index)
{
  auto it = satellite_contexts.find(satellite_index);
  return it != satellite_contexts.end() ? &it->second : nullptr;
}

void ntn_configuration_manager_impl::start()
{
  if (std::exchange(running, true)) {
    return;
  }

  // Same contract as stop(): the timers are used from the manager execution context, so arm them from there and block
  // until it is done.
  sync_event ev;
  while (not executor.execute([this, tk = ev.get_token()]() mutable {
    for (auto& [cgi, ctx] : cells) {
      // Run one update before arming the timer so the first SIB19 refresh and Doppler compensation do not wait a
      // whole update period. It is a no-op until the node timeline produces its first slot mapping.
      run_cell_update(cgi, ctx);
      ctx.timer.run();
    }
  })) {
    logger.warning("Unable to dispatch NTN configuration manager start. Retrying...");
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  ev.wait();

  logger.info("NTN configuration manager started");
}

void ntn_configuration_manager_impl::stop()
{
  if (not std::exchange(running, false)) {
    // Never started, or already stopped: no timer can be armed.
    return;
  }

  // The timers are used from the manager execution context and, per the timer_manager contract, must not be touched
  // concurrently from another thread. Stop them from that context and block until it is done, so that once this
  // returns no update task is running or pending and no reference held by this manager is dereferenced again.
  sync_event ev;
  while (not executor.execute([this, tk = ev.get_token()]() mutable {
    for (auto& [cgi, ctx] : cells) {
      ctx.timer.stop();
    }
  })) {
    logger.warning("Unable to dispatch NTN configuration manager stop. Retrying...");
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  ev.wait();

  logger.info("NTN configuration manager stopped");
}

ntn_config_update_result ntn_configuration_manager_impl::handle_ntn_config_update(const ntn_config_update_info& req)
{
  // The periodic updates read the per-cell and per-satellite state from the manager execution context. Apply the
  // update from that context too and block until it is done, as start() and stop() do.
  ntn_config_update_result result;
  sync_event               ev;
  while (not executor.execute(
      [this, &req, &result, tk = ev.get_token()]() mutable { result = apply_ntn_config_update(req); })) {
    logger.warning("Unable to dispatch NTN configuration update. Retrying...");
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  ev.wait();
  return result;
}

std::string ntn_configuration_manager_impl::validate_config_update(const ntn_config_update_info& req) const
{
  if (req.satellites.empty() and req.cells.empty()) {
    return "the update is empty";
  }

  const time_point now = std::chrono::system_clock::now();

  std::set<unsigned> updated;
  for (const auto& sat : req.satellites) {
    if (sat.satellite_idx > MAX_NTN_SATELLITE_IDX) {
      return fmt::format("satellite_idx {} is out of range [0, {}]", sat.satellite_idx, MAX_NTN_SATELLITE_IDX);
    }
    if (not updated.insert(sat.satellite_idx).second) {
      return fmt::format("satellite_idx {} is listed more than once", sat.satellite_idx);
    }
    const auto sat_ctx = satellite_contexts.find(sat.satellite_idx);
    if (sat.epoch_time < now - MAX_NTN_EPHEMERIS_AGE) {
      return fmt::format("satellite_idx {} epoch is more than {} old", sat.satellite_idx, MAX_NTN_EPHEMERIS_AGE);
    }
    if (sat_ctx == satellite_contexts.end()) {
      return fmt::format("satellite_idx {} does not exist", sat.satellite_idx);
    }
    if (not is_valid_ephemeris(sat.ephemeris_info)) {
      return fmt::format("satellite_idx {} has an ephemeris outside the range of SIB19", sat.satellite_idx);
    }
    // The ephemeris queue is kept in epoch order, so a refresh may not reach back to or before the last epoch.
    if (const auto last_epoch = sat_ctx->second.ocm.last_ephemeris_epoch();
        last_epoch and sat.epoch_time <= *last_epoch) {
      return fmt::format("satellite_idx {} epoch is not later than the epoch of its last ephemeris", sat.satellite_idx);
    }
    // Reject what would not fit rather than let the enqueue fail once part of the update has been applied.
    if (sat_ctx->second.ocm.ephemeris_queue_full()) {
      return fmt::format("satellite_idx {} holds no room for another ephemeris", sat.satellite_idx);
    }
    if (sat.gateway_location and sat_ctx->second.ocm.gateway_queue_full()) {
      return fmt::format("satellite_idx {} holds no room for another gateway location", sat.satellite_idx);
    }
  }

  // Number of updates of this request that each cell keeps pending.
  std::map<nr_cell_global_id_t, unsigned> nof_new_pending;
  for (const auto& cell_req : req.cells) {
    const auto it = cells.find(cell_req.nr_cgi);
    if (it == cells.end()) {
      return fmt::format("cell={:#x} does not exist", cell_req.nr_cgi.nci);
    }
    const per_cell_context& ctx    = it->second;
    const bool              is_ntn = ctx.active.ntn_cfg.has_value();

    if (cell_req.time_window) {
      if (cell_req.time_window->end_time <= cell_req.time_window->start_time) {
        return fmt::format("cell={:#x} time_window end_time is not later than its start_time", cell_req.nr_cgi.nci);
      }
      if (ctx.pending.size() + nof_new_pending[cell_req.nr_cgi]++ >= max_nof_pending_cell_updates) {
        return fmt::format(
            "cell={:#x} has more than {} pending updates", cell_req.nr_cgi.nci, max_nof_pending_cell_updates);
      }
    }
    if (not is_ntn and cell_req.satellite_idx) {
      return fmt::format("cell={:#x} is a TN cell and has no serving satellite", cell_req.nr_cgi.nci);
    }
    if (not is_ntn and cell_req.sat_switch_with_resync) {
      return fmt::format("cell={:#x} is a TN cell and has no satellite switch", cell_req.nr_cgi.nci);
    }
    if (cell_req.ntn_ul_sync_validity_duration and
        not is_valid_ul_sync_validity_dur(*cell_req.ntn_ul_sync_validity_duration)) {
      return fmt::format("cell={:#x} has an invalid ntn_ul_sync_validity_duration {}",
                         cell_req.nr_cgi.nci,
                         *cell_req.ntn_ul_sync_validity_duration);
    }
    if (cell_req.sat_switch_with_resync) {
      const std::string error = check_ntn_params(cell_req.sat_switch_with_resync->ntn_cfg,
                                                 fmt::format("cell={:#x} satellite switch", cell_req.nr_cgi.nci));
      if (not error.empty()) {
        return error;
      }
    }
    if (cell_req.sat_switch_with_resync and cell_req.remove_sat_switch) {
      return fmt::format("cell={:#x} both sets and removes its satellite switch", cell_req.nr_cgi.nci);
    }
    if (cell_req.distance_threshold and *cell_req.distance_threshold > max_distance_threshold_m) {
      return fmt::format("cell={:#x} has a distance_threshold {} out of range [0, {}] meters",
                         cell_req.nr_cgi.nci,
                         *cell_req.distance_threshold,
                         max_distance_threshold_m);
    }
    if (cell_req.t_service and not is_valid_t_service(*cell_req.t_service)) {
      return fmt::format("cell={:#x} has a t_service outside the range of SIB19", cell_req.nr_cgi.nci);
    }
    if (cell_req.sat_switch_with_resync and cell_req.sat_switch_with_resync->t_service_start and
        not is_valid_t_service(*cell_req.sat_switch_with_resync->t_service_start)) {
      return fmt::format("cell={:#x} has a t_service_start outside the range of SIB19", cell_req.nr_cgi.nci);
    }
    if (cell_req.t_service and cell_req.remove_t_service) {
      return fmt::format("cell={:#x} both sets and removes its t_service", cell_req.nr_cgi.nci);
    }
    if (cell_req.ncells) {
      if (cell_req.ncells->size() > MAX_NOF_NTN_NEIGHBORS) {
        return fmt::format("cell={:#x} has more than {} neighbours", cell_req.nr_cgi.nci, MAX_NOF_NTN_NEIGHBORS);
      }
      for (const auto& ncell : *cell_req.ncells) {
        if (not is_ntn and not ncell.satellite_idx) {
          return fmt::format("cell={:#x} is a TN cell, so each neighbour needs a satellite_idx", cell_req.nr_cgi.nci);
        }
        if (ncell.ntn_cfg) {
          const std::string error =
              check_ntn_params(*ncell.ntn_cfg, fmt::format("cell={:#x} neighbour", cell_req.nr_cgi.nci));
          if (not error.empty()) {
            return error;
          }
        }
      }
    }

    // Every satellite the update uses must exist.
    std::set<unsigned> refs;
    add_satellite_refs(cell_req, refs);
    for (unsigned satellite_idx : refs) {
      if (satellite_contexts.count(satellite_idx) == 0) {
        return fmt::format("cell={:#x} uses unknown satellite_idx {}", cell_req.nr_cgi.nci, satellite_idx);
      }
    }
  }

  return {};
}

ntn_config_update_result ntn_configuration_manager_impl::apply_ntn_config_update(const ntn_config_update_info& req)
{
  ntn_config_update_result result;

  result.error = validate_config_update(req);
  if (not result.error.empty()) {
    logger.warning("Rejected NTN config update: {}", result.error);
    for (const auto& cell_req : req.cells) {
      result.failed.push_back(cell_req.nr_cgi);
    }
    for (const auto& sat : req.satellites) {
      result.failed_satellites.push_back(sat.satellite_idx);
    }
    return result;
  }

  for (const auto& sat : req.satellites) {
    // validate_config_update checked that the satellite exists.
    auto it      = satellite_contexts.find(sat.satellite_idx);
    bool success = it->second.ocm.enqueue_ephemeris_info(ephemeris_info_update{sat.epoch_time, sat.ephemeris_info});
    if (success and sat.gateway_location) {
      ntn_gateway_location_info gw_location{sat.epoch_time, std::nullopt, *sat.gateway_location, std::nullopt};
      success = it->second.ocm.enqueue_ntn_gw_location(gw_location);
    }
    if (not success) {
      // validate_config_update checked that both queues hold room, so the enqueue only fails if the state changed
      // underneath. Stop before the cells, which the caller would otherwise see applied behind a failed update.
      result.error = fmt::format("failed to enqueue the ephemeris of satellite_idx {}", sat.satellite_idx);
      logger.error("Rejected NTN config update: {}", result.error);
      result.failed_satellites.push_back(sat.satellite_idx);
      for (const auto& cell_req : req.cells) {
        result.failed.push_back(cell_req.nr_cgi);
      }
      return result;
    }
    result.succeeded_satellites.push_back(sat.satellite_idx);
  }

  for (const auto& cell_req : req.cells) {
    if (handle_ntn_cell_config_update(cell_req)) {
      result.succeeded.push_back(cell_req.nr_cgi);
    } else {
      result.failed.push_back(cell_req.nr_cgi);
    }
  }

  return result;
}

bool ntn_configuration_manager_impl::handle_ntn_cell_config_update(const ntn_cell_config_update_info& cell_req)
{
  per_cell_context& ctx = cells.at(cell_req.nr_cgi);

  if (not cell_req.time_window) {
    logger.debug("Applying config update cell={:#x}", cell_req.nr_cgi.nci);
    // Apply first what is already due, so that it does not override this update at the next periodic update.
    if (const auto mapping = time_provider->get_last_mapping(cell_req.nr_cgi, ctx.common_scs)) {
      advance_cell_config(ctx, mapping->time_point);
    }
    merge_cell_config_update(ctx.active, cell_req);
    return true;
  }

  logger.debug("Scheduling config update cell={:#x} start_time={:%T} end_time={:%T}",
               cell_req.nr_cgi.nci,
               cell_req.time_window->start_time,
               cell_req.time_window->end_time);
  if (ctx.pending.full()) {
    logger.warning("Cell config queue full, cell={:#x}, dropping update", cell_req.nr_cgi.nci);
    return false;
  }
  // Keep the update until its start time, after the pending updates that start no later.
  auto pos = std::upper_bound(ctx.pending.begin(),
                              ctx.pending.end(),
                              cell_req.time_window->start_time,
                              [](time_point t, const pending_cell_update& p) { return t < p.start_time; });
  ctx.pending.insert(pos,
                     pending_cell_update{cell_req.time_window->start_time, cell_req.time_window->end_time, cell_req});
  return true;
}

bool ntn_configuration_manager_impl::send_cfo_compensation_request(const ntn_cell_config& cell_cfg,
                                                                   time_point             doppler_update_time,
                                                                   const ta_info_t&       ta_info)
{
  if (not cell_cfg.ntn_cfg || not cell_cfg.ntn_cfg->feeder_link_info) {
    return false;
  }

  if (not cell_cfg.ntn_cfg->feeder_link_info->enable_doppler_compensation) {
    return false;
  }

  if (doppler_handler == nullptr) {
    return false;
  }

  const feeder_link_info_t& fl = *cell_cfg.ntn_cfg->feeder_link_info;

  // Send CFO and CFO drift to PHY.
  double doppler_dl      = compute_doppler_hz(ta_info.ta_common_drift, fl.dl_freq);
  double doppler_ul      = compute_doppler_hz(ta_info.ta_common_drift, fl.ul_freq);
  double doppler_dl_rate = compute_doppler_shift_rate_hz_per_s(ta_info.ta_common_drift_variant, fl.dl_freq);
  double doppler_ul_rate = compute_doppler_shift_rate_hz_per_s(ta_info.ta_common_drift_variant, fl.ul_freq);

  // Check if sector_id is configured, warn if missing.
  if (!cell_cfg.sector_id) {
    logger.warning("No sector_id configured, cell={:#x}, using default value 0 for Doppler compensation",
                   cell_cfg.nr_cgi.nci);
  }
  unsigned sector_id = cell_cfg.sector_id.value_or(0);

  doppler_compensation_request dl_cfo_reqs;
  dl_cfo_reqs.sector_id       = sector_id;
  dl_cfo_reqs.cfo_hz          = doppler_dl;
  dl_cfo_reqs.cfo_drift_hz_s  = doppler_dl_rate;
  dl_cfo_reqs.start_timestamp = doppler_update_time;

  doppler_compensation_request ul_cfo_reqs;
  ul_cfo_reqs.sector_id       = sector_id;
  ul_cfo_reqs.cfo_hz          = doppler_ul;
  ul_cfo_reqs.cfo_drift_hz_s  = doppler_ul_rate;
  ul_cfo_reqs.start_timestamp = doppler_update_time;

  logger.debug("Apply feeder link Doppler compensation cell={:#x} time={:%T} dl_doppler={:.1f}Hz "
               "dl_doppler_drift={:.1f}Hz/s ul_doppler={:.1f}Hz ul_doppler_drift={:.1f}Hz/s",
               cell_cfg.nr_cgi.nci,
               doppler_update_time,
               doppler_dl,
               doppler_dl_rate,
               doppler_ul,
               doppler_ul_rate);

  // Send DL and UL requests separately through the interface.
  doppler_handler->handle_dl_doppler_compensation(dl_cfo_reqs);
  doppler_handler->handle_ul_doppler_compensation(ul_cfo_reqs);

  return true;
}

ntn_orbital_state ntn_configuration_manager_impl::compute_orbital_state(per_satellite_context& sat,
                                                                        time_point             epoch_time,
                                                                        slot_point             epoch_slot,
                                                                        unsigned               ntn_ul_sync_validity_dur,
                                                                        bool                   use_state_vector) const
{
  if (sat.last_result && sat.last_result->epoch_slot == epoch_slot &&
      std::chrono::abs(sat.last_result->epoch_time - epoch_time) < std::chrono::milliseconds(5) &&
      sat.last_result->ntn_ul_sync_validity_dur == ntn_ul_sync_validity_dur &&
      sat.last_result->use_state_vector == use_state_vector) {
    return sat.last_result->state;
  }
  ntn_orbital_state result = sat.ocm.compute_orbital_state(epoch_time, ntn_ul_sync_validity_dur, use_state_vector);
  if (result.success) {
    sat.last_result = {epoch_time, epoch_slot, ntn_ul_sync_validity_dur, use_state_vector, result};
  }
  return result;
}

// Wall-clock offset from the current slot to the start of epoch_slot's subframe: a slot lasts
// 1 ms / nof_slots_per_subframe() and the SIB19 EpochTime is subframe-granular, so drop the part of slot_delta below
// a subframe. slot_delta can be negative (the current-slot epoch when SIB19 is not scheduled).
static std::chrono::nanoseconds subframe_aligned_epoch_offset(slot_point epoch_slot, int64_t slot_delta)
{
  const int64_t slot_duration_ns   = 1'000'000LL / static_cast<int64_t>(epoch_slot.nof_slots_per_subframe());
  const int64_t slot_within_subfrm = static_cast<int64_t>(epoch_slot.subframe_slot_index());
  return std::chrono::nanoseconds{(slot_delta - slot_within_subfrm) * slot_duration_ns};
}

void ntn_configuration_manager_impl::periodic_ntn_config_update_task(const nr_cell_global_id_t& nr_cgi,
                                                                     time_point                 tp,
                                                                     slot_point                 sl)
{
  auto it = cells.find(nr_cgi);
  if (it == cells.end()) {
    logger.error("Timer fired for unknown cell={:#x}", nr_cgi.nci);
    return;
  }

  auto& ctx = it->second;

  const ntn_cell_config& cell_cfg = advance_cell_config(ctx, tp);

  // Derive the epoch slot: from the SI windows when SIB19 is scheduled for this cell, otherwise the current slot.
  slot_point next_si_win_start;
  slot_point next_si_win_end;
  slot_point epoch_slot;
  if (cell_cfg.si_sched) {
    next_si_win_start = get_next_si_win_start(*cell_cfg.si_sched, sl);
    next_si_win_end   = next_si_win_start + cell_cfg.si_sched->si_window_len_slots;
    // If absent for the NTN serving cell, the epoch time is the end of SI window where this SIB19 is scheduled.
    epoch_slot = next_si_win_end + 1;
  } else {
    // No SIB19 broadcast: this feeds NTN-NeighbourCellInfo-r18, whose EpochTime is delivered asynchronously via
    // dedicated RRC (only on a UE-triggered reconfiguration). Per TS 38.331 the neighbour epoch is the SFN nearest to
    // the frame where the message is received, so anchor it to the current slot rather than an update_period ahead;
    // the update period drives only the regeneration cadence. Keeping it near "now" also stays well within the 10-bit
    // SFN wrap (+/-5.12 s) regardless of the configured period.
    epoch_slot = sl;
  }
  const auto       slot_diff = epoch_slot - sl;
  const time_point epoch_time =
      std::chrono::time_point_cast<time_point::duration>(tp + subframe_aligned_epoch_offset(epoch_slot, slot_diff));

  // Propagate each serving cell satellite using its own OCM.
  ntn_orbital_state serving_ntn_info;
  if (cell_cfg.ntn_cfg) {
    const ntn_serving_cell_config& ntn_cfg                  = *cell_cfg.ntn_cfg;
    const unsigned                 ntn_ul_sync_validity_dur = ntn_cfg.ntn_ul_sync_validity_dur;
    const bool                     serving_use_state_vector = ntn_cfg.use_state_vector.value_or(false);

    per_satellite_context* sat_ctx = find_satellite_context(ntn_cfg.satellite_index);
    if (sat_ctx == nullptr) {
      logger.error("Satellite index {} not found, cell={:#x}", ntn_cfg.satellite_index, nr_cgi.nci);
      return;
    }
    serving_ntn_info =
        compute_orbital_state(*sat_ctx, epoch_time, epoch_slot, ntn_ul_sync_validity_dur, serving_use_state_vector);

    if (not serving_ntn_info.success) {
      logger.warning(
          "Failed to generate propagated NTN config, cell={:#x} slot={} epoch={:%T}", nr_cgi.nci, sl, epoch_time);
      return;
    }

    if (ntn_cfg.feeder_link_info && !serving_ntn_info.ta_info) {
      logger.error("Feeder link is configured, cell={:#x}, but TA-info was not computed at slot={} epoch={:%T}",
                   nr_cgi.nci,
                   sl,
                   epoch_time);
      return;
    }
  }

  // Sat-switch/neighbor entries without their own validity duration fall back to the serving cell value, which the
  // UE applies when the field is absent (TS 38.331). In a TN cell there is no serving value; use the smallest one.
  const unsigned fallback_ul_sync_validity_dur = cell_cfg.ntn_cfg ? cell_cfg.ntn_cfg->ntn_ul_sync_validity_dur : 5;

  // Optionally propagate sat-switch target satellite using its own OCM.
  std::optional<ntn_orbital_state> sat_sw_ntn_info;
  if (cell_cfg.sat_switch) {
    per_satellite_context* sat_sw_ctx = find_satellite_context(cell_cfg.sat_switch->satellite_index);
    if (sat_sw_ctx == nullptr) {
      logger.warning(
          "Sat-switch satellite index {} not found, cell={:#x}", cell_cfg.sat_switch->satellite_index, nr_cgi.nci);
    } else {
      const unsigned ntn_ul_sync_validity_dur =
          cell_cfg.sat_switch->ntn_ul_sync_validity_dur.value_or(fallback_ul_sync_validity_dur);
      const bool sat_sw_use_state_vector = cell_cfg.sat_switch->use_state_vector.value_or(false);
      sat_sw_ntn_info =
          compute_orbital_state(*sat_sw_ctx, epoch_time, epoch_slot, ntn_ul_sync_validity_dur, sat_sw_use_state_vector);
      if (!sat_sw_ntn_info->success) {
        sat_sw_ntn_info.reset();
        logger.warning("Failed to generate sat-switch propagated config, cell={:#x}", nr_cgi.nci);
      }
    }
  }

  // Propagate each neighbor satellite using its own OCM.
  static_vector<ntn_orbital_state, MAX_NOF_NTN_NEIGHBORS> ncell_ntn_info(cell_cfg.ncells.size(), ntn_orbital_state{});
  for (size_t i = 0; i != cell_cfg.ncells.size(); ++i) {
    const auto&            nc         = cell_cfg.ncells[i];
    per_satellite_context* nc_sat_ctx = find_satellite_context(nc.satellite_index);
    if (nc_sat_ctx == nullptr) {
      logger.warning("Satellite index {} not found for neighbor, cell={:#x}", nc.satellite_index, nr_cgi.nci);
      continue;
    }
    const unsigned ntn_ul_sync_validity_dur = nc.ntn_ul_sync_validity_dur.value_or(fallback_ul_sync_validity_dur);
    const bool     nc_use_state_vector      = nc.use_state_vector.value_or(false);
    ncell_ntn_info[i] =
        compute_orbital_state(*nc_sat_ctx, epoch_time, epoch_slot, ntn_ul_sync_validity_dur, nc_use_state_vector);
    if (!ncell_ntn_info[i].success) {
      logger.warning("Failed to generate neighbor OCM, cell={:#x} sat_idx={}", nr_cgi.nci, nc.satellite_index);
    }
  }

  // Send SIB19 PDU to DU.
  if (sib19_pdu_update_handler and cell_cfg.si_sched) {
    if (OCUDU_UNLIKELY(logger.debug.enabled())) {
      if (cell_cfg.ntn_cfg) {
        assistance_info_wrapper serving_info{next_si_win_start,
                                             next_si_win_end,
                                             epoch_slot,
                                             epoch_time,
                                             serving_ntn_info.ta_info,
                                             serving_ntn_info.ephemeris_info};
        logger.debug("SIB19 msg update, NTN serving cell={:#x}: {}", nr_cgi.nci, serving_info);
        // The sat-switch target is broadcast in the same SIB19, so log the ephemeris the UE gets for it.
        if (sat_sw_ntn_info.has_value()) {
          assistance_info_wrapper sat_sw_info{next_si_win_start,
                                              next_si_win_end,
                                              epoch_slot,
                                              epoch_time,
                                              sat_sw_ntn_info->ta_info,
                                              sat_sw_ntn_info->ephemeris_info};
          logger.debug("SIB19 msg update, NTN sat-switch cell={:#x} satellite={} state_vector={}: {}",
                       nr_cgi.nci,
                       cell_cfg.sat_switch->satellite_index,
                       cell_cfg.sat_switch->use_state_vector.value_or(false),
                       sat_sw_info);
        }
        // The neighbours are broadcast in the same SIB19, so log what each of them contributes. Only a neighbour with
        // a feeder link carries ta-Info, see ntn_neighbor_cell_config::has_feeder_link.
        for (size_t i = 0; i != cell_cfg.ncells.size(); ++i) {
          const ntn_neighbor_cell_config& nc = cell_cfg.ncells[i];
          if (not ncell_ntn_info[i].success) {
            continue;
          }
          assistance_info_wrapper ncell_info{next_si_win_start,
                                             next_si_win_end,
                                             epoch_slot,
                                             epoch_time,
                                             nc.has_feeder_link ? ncell_ntn_info[i].ta_info : std::nullopt,
                                             ncell_ntn_info[i].ephemeris_info};
          logger.debug("SIB19 msg update, NTN neighbour cell={:#x} ncell={} satellite={} pci={} carrier_freq={} "
                       "feeder_link={} state_vector={}: {}",
                       nr_cgi.nci,
                       i,
                       nc.satellite_index,
                       nc.phys_cell_id.has_value() ? static_cast<int>(*nc.phys_cell_id) : -1,
                       nc.carrier_freq.has_value() ? static_cast<int64_t>(nc.carrier_freq->value()) : -1,
                       nc.has_feeder_link,
                       nc.use_state_vector.value_or(false),
                       ncell_info);
        }
      } else {
        logger.debug(
            "SIB19 msg update, TN cell={:#x}: si_window={}-{} epoch_slot={} epoch_time={:%T} nof_ntn_neighbors={}",
            nr_cgi.nci,
            next_si_win_start,
            next_si_win_end,
            epoch_slot,
            epoch_time,
            cell_cfg.ncells.size());
      }
    }

    ntn_sib19_update_request ntn_req;
    ntn_req.nr_cgi             = cell_cfg.nr_cgi;
    ntn_req.slot               = next_si_win_start;
    ntn_req.si_slot_period     = cell_cfg.si_sched->si_period_rf * next_si_win_start.nof_slots_per_frame();
    ntn_req.epoch_time         = epoch_time;
    ntn_req.ref_location_ul_ta = compute_ref_location_ul_ta(serving_ntn_info, cell_cfg);

    ntn_req.sib19 = generate_sib19_info(cell_cfg,
                                        epoch_slot,
                                        serving_ntn_info,
                                        sat_sw_ntn_info.has_value() ? &*sat_sw_ntn_info : nullptr,
                                        ncell_ntn_info);

    ntn_req.si_valuetag_change = sib19_tracked_fields_changed(ctx.last_sib19, ntn_req.sib19);
    if (ntn_req.si_valuetag_change) {
      logger.debug("SIB19 tracked fields changed, cell={:#x}, triggering SIB1 value tag increment", nr_cgi.nci);
    }
    ctx.last_sib19 = ntn_req.sib19;

    sib19_pdu_update_handler->handle_sib19_msg_update(ntn_req);
  }

  // Send CFO compensation request to PHY.
  if (doppler_handler != nullptr and serving_ntn_info.ta_info) {
    send_cfo_compensation_request(cell_cfg, epoch_time, *serving_ntn_info.ta_info);
  }

  // Publish measurement-related NTN neighbour info (e.g. to the CU-CP cell measurement manager).
  if (meas_info_update_handler) {
    ntn_meas_info_update_request meas_req;
    meas_req.serving_cgi = cell_cfg.nr_cgi;
    for (size_t i = 0; i != cell_cfg.ncells.size(); ++i) {
      const ntn_neighbor_cell_config& nc = cell_cfg.ncells[i];
      if (not nc.nci or not ncell_ntn_info[i].success) {
        continue;
      }
      ntn_neighbour_meas_info& info = meas_req.ncells.emplace_back();
      info.nci                      = *nc.nci;
      info.epoch_time               = epoch_time_t{epoch_slot.sfn(), epoch_slot.subframe_index()};
      info.ephemeris                = ncell_ntn_info[i].ephemeris_info;
      info.ref_location             = nc.reference_location;
      info.polarization             = nc.polarization;
    }
    if (not meas_req.ncells.empty()) {
      logger.debug("NTN neighbour meas info update, cell={:#x} epoch_slot={} epoch_time={:%T} nof_ncells={}",
                   nr_cgi.nci,
                   epoch_slot,
                   epoch_time,
                   meas_req.ncells.size());
      meas_info_update_handler->handle_ntn_meas_info_update(meas_req);
    }
  }
}

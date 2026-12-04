// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/nr_cgi.h"
#include "ocudu/ran/ntn.h"
#include <chrono>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace ocudu {

namespace ocudu_ntn {

/// Largest satellite index, matching the 5-digit satelliteId of TS 28.541.
constexpr unsigned MAX_NTN_SATELLITE_IDX = 99999;

/// [Implementation-defined] Maximum age of an ephemeris epoch. A future epoch is not bounded.
constexpr std::chrono::hours MAX_NTN_EPHEMERIS_AGE{1};

/// Ephemeris update of one satellite.
struct ntn_satellite_update_info {
  using time_point = std::chrono::system_clock::time_point;
  /// Satellite index, one of the satellites of the manager configuration.
  unsigned satellite_idx;
  /// Epoch time of the ephemeris.
  time_point epoch_time;
  /// Ephemeris, as ECEF state vector or orbital parameters.
  ntn_ephemeris_info_t ephemeris_info;
  /// Location of the NTN gateway from the epoch time on.
  std::optional<geodetic_coordinates_t> gateway_location;
};

/// When a cell update takes effect.
struct ntn_time_window {
  using time_point = std::chrono::system_clock::time_point;
  /// Time at which the update takes effect.
  time_point start_time;
  /// Time after which the update is dropped if it has not taken effect. An update in effect is not reverted.
  time_point end_time;
};

/// Neighbour NTN cell of a cell update.
struct ntn_neighbor_cell_update_info {
  /// Satellite of the neighbour cell. Absent: the serving satellite of the cell.
  std::optional<unsigned> satellite_idx;
  std::optional<pci_t>    phys_cell_id;
  std::optional<arfcn_t>  carrier_freq;
  /// NTN parameters of the neighbour cell. The ephemeris and TA info are not read.
  std::optional<ntn_config> ntn_cfg;
};

/// Satellite switch with resynchronization of a cell update.
struct ntn_sat_switch_update_info {
  using time_point = std::chrono::system_clock::time_point;
  /// Target satellite.
  unsigned                                                   satellite_idx;
  std::optional<time_point>                                  t_service_start;
  std::optional<sat_switch_with_resync_t::ssb_time_offset_t> ssb_time_offset_sf;
  /// NTN parameters of the target. The ephemeris and TA info are not read.
  ntn_config ntn_cfg;
  /// Whether the target becomes the serving satellite of the cell at its t_service. Absent: kept from the switch the
  /// cell already has, and off where it has none.
  std::optional<bool> promote_to_serving;
  /// Whether the promotion keeps the neighbours of the cell instead of clearing them. Absent: as promote_to_serving.
  std::optional<bool> promote_neighbors;
};

/// NTN config update for a single cell. Absent fields leave the cell config unchanged.
struct ntn_cell_config_update_info {
  using time_point = std::chrono::system_clock::time_point;
  nr_cell_global_id_t nr_cgi;
  /// When the update takes effect. Absent: at once.
  std::optional<ntn_time_window> time_window;
  /// Satellite serving the cell.
  std::optional<unsigned>           satellite_idx;
  std::optional<unsigned>           ntn_ul_sync_validity_duration;
  std::optional<feeder_link_info_t> feeder_link_info;
  // SIB19 value-tag-tracked fields (changes require SIB1 systemInfoValueTag increment).
  std::optional<geodetic_coordinates_t> reference_location;
  std::optional<unsigned>               distance_threshold;
  /// Absent: t_service of the cell is left as it is.
  std::optional<time_point>         t_service;
  std::optional<ntn_polarization_t> polarization;
  std::optional<bool>               ta_report;
  // SIB19 tracked neighbor-cell list.
  std::optional<std::vector<ntn_neighbor_cell_update_info>> ncells;
  // SIB19 exempt fields (changes do not trigger SIB1 systemInfoValueTag increment).
  std::optional<geodetic_coordinates_t> moving_ref_location;
  /// SIB19 tracked sat-switch field. Absent: the sat-switch of the cell is left as it is.
  std::optional<ntn_sat_switch_update_info> sat_switch_with_resync;
  /// Removes the sat-switch of the cell. Mutually exclusive with \c sat_switch_with_resync.
  bool remove_sat_switch = false;
  /// Removes t_service of the cell. Mutually exclusive with \c t_service.
  bool remove_t_service = false;
};

/// NTN config update. Rejected as a whole if any part fails validation.
struct ntn_config_update_info {
  /// Satellites whose ephemeris to update. Applied first.
  std::vector<ntn_satellite_update_info> satellites;
  /// Per-cell NTN config updates. Applied after the satellites.
  std::vector<ntn_cell_config_update_info> cells;
};

/// Result of NTN configuration update operation.
struct ntn_config_update_result {
  /// Cells that were successfully updated.
  std::vector<nr_cell_global_id_t> succeeded;
  /// Cells that failed to update.
  std::vector<nr_cell_global_id_t> failed;
  /// Satellites that were successfully updated.
  std::vector<unsigned> succeeded_satellites;
  /// Satellites that failed to be updated.
  std::vector<unsigned> failed_satellites;
  /// Reason the update failed. Empty on success.
  std::string error;
};

/// Public NTN configuration manager interface.
class ntn_configuration_manager
{
public:
  virtual ~ntn_configuration_manager() = default;

  /// \brief Handle an NTN configuration update of satellites and cells.
  ///
  /// The whole update is checked first and rejected with \c ntn_config_update_result::error if any part of it is
  /// invalid, in which case nothing is applied. Otherwise the satellites are updated, and the cell updates are applied
  /// or scheduled.
  /// \param req NTN configuration update.
  /// \return Result containing the succeeded and failed cells and satellites.
  ///
  /// \remark Blocks until the update is applied in the execution context of the manager. Must not be called from that
  /// context.
  virtual ntn_config_update_result handle_ntn_config_update(const ntn_config_update_info& req) = 0;

  /// \brief Starts the periodic NTN configuration updates.
  ///
  /// Runs one update immediately and then arms the per-cell periodic timers, so that the SIB19 refresh and the feeder
  /// link Doppler compensation do not wait a whole update period. Until this is called the manager is idle: it must
  /// not run before the node accepts configuration updates, or the updates are simply discarded. Idempotent, and may
  /// be called again after \c stop().
  ///
  /// \remark Must not be called from the execution context handed to the manager, as it blocks waiting on it.
  virtual void start() = 0;

  /// \brief Stops the periodic NTN configuration updates.
  ///
  /// Cancels the per-cell update timers and only returns once no further update can be running or pending. This must
  /// be called before tearing down the entities the manager holds references to - the SIB19 update handler, the time
  /// provider and the Doppler compensation handler - none of which is guaranteed to outlive it. Idempotent, and a
  /// no-op if the manager was never started.
  ///
  /// \remark Must not be called from the execution context handed to the manager, as it blocks waiting on it.
  virtual void stop() = 0;
};

} // namespace ocudu_ntn
} // namespace ocudu

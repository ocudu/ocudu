// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/adt/static_vector.h"
#include "ocudu/ran/du_types.h"
#include "ocudu/ran/rnti.h"
#include "ocudu/ran/srs/srs_configuration.h"
#include <optional>

namespace ocudu {

/// [Implementation-defined] Maximum number of positioning measurements that run at the same time in a DU and in a cell.
constexpr unsigned MAX_NOF_CONCURRENT_POSITIONING_MEASUREMENTS = 32;

/// \brief [Implementation-defined] Maximum number of periodic SRS PDUs per slot for the positioning measurements of UEs
/// that are not served by the cell.
///
/// These PDUs are part of the cell's \c MAX_SRS_PDUS_PER_SLOT; the SRS of the UEs that the cell serves use the rest.
/// Each of these measurements takes one reserved RNTI and measures one SRS resource, so a cell limits them by running
/// at most this number of them at the same time.
constexpr unsigned MAX_SRS_POS_PDUS_PER_SLOT = 8;

/// \brief Request for positioning measurements to the scheduler.
struct positioning_measurement_request {
  struct cell_info {
    /// \brief This RNTI can correspond to either a real connected UE C-RNTI or an RNTI assigned just for positioning
    /// measurement.
    rnti_t pos_rnti;
    /// In case the positioning measurement is for a currently connected UE, we also define the UE index.
    std::optional<du_ue_index_t> ue_index;
    /// Cell at which the positioning is to be made.
    du_cell_index_t cell_index;
    /// SRS resources to measure.
    srs_config srs_to_measure;
  };

  // List of cells for which positioning measurements are to be made.
  static_vector<cell_info, MAX_NOF_DU_CELLS> cells;
};

struct positioning_measurement_stop_request {
  /// Cells for which to stop the positioning measurement.
  static_vector<std::pair<du_cell_index_t, rnti_t>, MAX_NOF_DU_CELLS> completed_meas;
};

/// Interface used to start and stop new positioning measurements in the scheduler.
class scheduler_positioning_handler
{
public:
  virtual ~scheduler_positioning_handler() = default;

  /// Initiates a new positioning measurement.
  virtual void handle_positioning_measurement_request(const positioning_measurement_request& req) = 0;

  /// Shuts down an on-going positioning measurement.
  virtual void handle_positioning_measurement_stop(const positioning_measurement_stop_request& req) = 0;
};

/// \brief Interface for handling positioning measurements for a specific cell.
class scheduler_cell_positioning_handler
{
public:
  virtual ~scheduler_cell_positioning_handler() = default;

  /// \brief  Handles a new positioning measurement request for a specific cell.
  ///
  /// A request that the scheduler cannot serve, e.g., because the UE has no SRS configuration, is discarded with a log
  /// and no answer: the caller ends it with its timeout.
  /// \param req Request containing the SRS resources to measure.
  virtual void handle_positioning_measurement_request(const positioning_measurement_request::cell_info& req) = 0;

  /// \brief Stops an on-going positioning measurement for a specific cell.
  /// \param pos_rnti RNTI used for the positioning measurement.
  virtual void handle_positioning_measurement_stop(rnti_t pos_rnti) = 0;
};

} // namespace ocudu

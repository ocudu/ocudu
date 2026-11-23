// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/resource_allocation/ofdm_symbol_range.h"
#include "ocudu/ran/srs/srs_properties.h"
#include "ocudu/scheduler/config/ran_cell_config.h"
#include <optional>

namespace ocudu {
namespace srs_res_mng_details {

/// \brief Helper that computes the SRS bandwidth parameter \f$C_{SRS}\f$ that maximizes the SRS bandwidth
/// \f$m_{SRS,0}\f$ subject to it fitting within \c nof_avail_rbs.
/// \param [in] nof_avail_rbs Number of RBs available for the SRS; this may be the whole UL BWP, or a subset of it
///             (e.g. excluding the RBs used by the common PUCCH resources).
std::optional<unsigned> compute_c_srs(unsigned nof_avail_rbs);

/// \brief Helper that returns the PRB start value for the SRS, relative to the start of the RB interval available
/// for the SRS.
/// \param[in] c_srs \f$C_{SRS}\f$ value, as per Section 6.4.1.4, TS 38.211.
/// \param[in] nof_avail_rbs Number of RBs available for the SRS (see \c compute_c_srs).
/// \return The PRB start value for the SRS, relative to the start of the RB interval available for the SRS; this
///         value is computed in such a way that the SRS resources are placed at the center of that RB interval.
unsigned compute_srs_rb_start(unsigned c_srs, unsigned nof_avail_rbs);

/// Cell-wide frequency parameters of the SRS resources.
struct srs_freq_params {
  /// \c c-SRS of the SRS resources.
  uint8_t c_srs;
  /// \c freqDomainShift of the SRS resources, in CRBs.
  uint16_t freq_shift;
};

/// \brief Computes the cell-wide frequency parameters of the SRS resources.
///
/// If the user does not set the C_SRS, the SRS uses the maximum allowed number of RBs and is located at the center of
/// the RBs available for the SRS, which exclude the RBs of the common PUCCH resources.
/// \remark The cell must have SRS.
srs_freq_params compute_srs_freq_params(const ran_cell_config& cell_cfg);

/// Returns the OFDM symbols that the SRS resources use in a partially-UL slot.
/// \param[in] ul_symbols UL symbols of the slot.
/// \param[in] nof_symbols Number of symbols of each SRS resource.
/// \return The symbols of the SRS resources, or an empty range if no SRS resource fits in the slot.

ofdm_symbol_range get_srs_symbols_in_partial_ul_slot(ofdm_symbol_range ul_symbols, srs_nof_symbols nof_symbols);

/// \brief Computes the slot offset between the DCI and the aperiodic SRS of the cell.
/// \remark The cell must have aperiodic SRS.
unsigned compute_aperiodic_slot_offset(const ran_cell_config& cell_cfg);

} // namespace srs_res_mng_details
} // namespace ocudu

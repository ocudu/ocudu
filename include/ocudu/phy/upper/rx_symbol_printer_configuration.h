// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/adt/interval.h"
#include <limits>
#include <string>

namespace ocudu {

/// RX symbol print triggers.
struct rx_symbol_trigger_configuration {
  /// \brief PRACH buffer print trigger: RSSI threshold in decibels.
  ///
  /// Saves the PRACH buffer in the file when the RSSI is above the selected threshold. Set to infinity for not saving
  /// any PRACH buffer.
  float prach_threshold_rssi_dB = std::numeric_limits<float>::infinity();
  /// \brief UL resource grid print trigger: save the uplink grid when PUSCH message is not decoded successfully.
  ///
  /// Set to true for saving the uplink resource grid when a CRC check fails.
  bool pusch_on_ko = false;
  /// \brief UL resource grid print trigger: save the uplink grid when the measured SINR in a PUSCH message is below
  /// the threshold.
  ///
  /// Saves the uplink resource grid in the file when a PUSCH SINR for a slot is below the given threshold. Set to
  /// minus infinity for disabling this trigger.
  float pusch_threshold_sinr_dB = -std::numeric_limits<float>::infinity();
  /// \brief UL resource grid print trigger: save the uplink grid when the number of decoder iterations is above the
  /// threshold.
  ///
  /// Saves the uplink resource grid in the file when a PUSCH transmission in a slot required more decoder iterations
  /// than the given threshold. Set to infinity for disabling this trigger.
  float pusch_threshold_iter = std::numeric_limits<float>::infinity();
  /// \brief UL resource grid print trigger: save the uplink grid when a PUCCH message is not received successfully.
  ///
  /// Set to true for saving the uplink resource grid when the UCI of a PUCCH transmission carrying HARQ-ACK or CSI
  /// bits is invalid, that is, when the CRC check fails (Formats 2, 3 and 4) or when no transmission is detected
  /// (Formats 0 and 1). Occasions carrying only SR are ignored.
  bool pucch_on_ko = false;
  /// \brief UL resource grid print trigger: save the uplink grid when the measured SINR in a PUCCH message is below
  /// the threshold.
  ///
  /// Saves the uplink resource grid in the file when a PUCCH transmission is received successfully and its SINR is
  /// below the given threshold. Set to minus infinity for disabling this trigger.
  float pucch_threshold_sinr_dB = -std::numeric_limits<float>::infinity();
  /// \brief UL resource grid print trigger: save the uplink grid when the measured RSRP in an SRS message is above the
  /// threshold.
  ///
  /// Saves the uplink resource grid in the file when the slot contains SRS and the measured SRS RSRP is above the given
  /// threshold. Set to infinity for disabling this trigger.
  float srs_threshold_rsrp_dB = std::numeric_limits<float>::infinity();

  /// Returns true if the PRACH buffer trigger is enabled.
  bool has_prach_trigger() const { return prach_threshold_rssi_dB < std::numeric_limits<float>::infinity(); }

  /// Returns true if at least one trigger saves the uplink resource grid.
  bool has_grid_trigger() const
  {
    return pusch_on_ko || pucch_on_ko || (pusch_threshold_sinr_dB > -std::numeric_limits<float>::infinity()) ||
           (pusch_threshold_iter < std::numeric_limits<float>::infinity()) ||
           (pucch_threshold_sinr_dB > -std::numeric_limits<float>::infinity()) ||
           (srs_threshold_rsrp_dB < std::numeric_limits<float>::infinity());
  }
};

struct rx_symbol_printer_configuration {
  std::string                     filename;
  interval<unsigned>              ul_ports;
  rx_symbol_trigger_configuration triggers;
};

} // namespace ocudu

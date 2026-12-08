// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

namespace ocudu {

class lower_phy_center_freq_controller;
class lower_phy_cfo_controller;
class lower_phy_operation_controller;
class lower_phy_tx_time_offset_controller;

/// Lower physical layer controller.
class lower_phy_controller
{
public:
  /// Default destructor.
  virtual ~lower_phy_controller() = default;

  /// Returns the operation controller of the lower physical layer.
  virtual lower_phy_operation_controller& get_operation_controller() = 0;

  /// Returns the transmit carrier frequency offset controller of the lower physical layer.
  virtual lower_phy_cfo_controller& get_tx_cfo_controller() = 0;

  /// Returns the receive carrier frequency offset controller of the lower physical layer.
  virtual lower_phy_cfo_controller& get_rx_cfo_controller() = 0;

  /// Returns the transmit carrier center frequency controller of the lower physical layer.
  virtual lower_phy_center_freq_controller& get_tx_center_freq_controller() = 0;

  /// Returns the receive carrier center frequency controller of the lower physical layer.
  virtual lower_phy_center_freq_controller& get_rx_center_freq_controller() = 0;

  /// Returns the transmit time offset controller of the lower physical layer.
  virtual lower_phy_tx_time_offset_controller& get_tx_time_offset_controller() = 0;
};

} // namespace ocudu

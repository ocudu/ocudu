// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/adt/span.h"
#include "ocudu/ru/ru_controller.h"
#include <vector>

namespace ocudu {

class lower_phy_cfo_controller;
class lower_phy_controller;
class lower_phy_metrics_notifier;
class lower_phy_sector;
class radio_rx_frequency_control;
class radio_rx_gain_control;
class radio_session;
class radio_tx_frequency_control;
class radio_tx_gain_control;

/// \brief SDR Radio Unit gain controller implementation.
///
/// The gain can be modified only in the directions for which the radio provides the corresponding capability.
class ru_gain_controller_sdr_impl : public ru_gain_controller
{
  radio_tx_gain_control* tx_gain_control = nullptr;
  radio_rx_gain_control* rx_gain_control = nullptr;

public:
  ru_gain_controller_sdr_impl() = default;

  ru_gain_controller_sdr_impl(radio_tx_gain_control* tx_gain_control_, radio_rx_gain_control* rx_gain_control_) :
    tx_gain_control(tx_gain_control_), rx_gain_control(rx_gain_control_)
  {
  }

  /// Returns true if the radio supports modifying the gain in at least one direction.
  bool is_supported() const { return tx_gain_control != nullptr || rx_gain_control != nullptr; }

  // See interface for documentation.
  bool set_tx_gain(unsigned port_id, double gain_dB) override;

  // See interface for documentation.
  bool set_rx_gain(unsigned port_id, double gain_dB) override;
};

/// SDR Radio Unit carrier frequency offset controller implementation.
class ru_cfo_controller_sdr_impl : public ru_cfo_controller
{
  std::vector<lower_phy_sector*> phy_sectors;

public:
  ru_cfo_controller_sdr_impl() = default;

  explicit ru_cfo_controller_sdr_impl(std::vector<lower_phy_sector*> phy_sectors_) :
    phy_sectors(std::move(phy_sectors_))
  {
  }

  // See interface for documentation.
  bool set_tx_cfo(unsigned sector_id, const cfo_compensation_request& cfo_request) override;

  // See interface for documentation.
  bool set_rx_cfo(unsigned sector_id, const cfo_compensation_request& cfo_request) override;
};

/// \brief SDR Radio Unit center frequency controller implementation.
///
/// The center frequency can be modified only in the directions for which the radio provides the corresponding
/// capability. The radio is tuned before the lower PHY, which is left untouched if the radio fails.
class ru_center_frequency_controller_sdr_impl : public ru_center_frequency_controller
{
  std::vector<lower_phy_sector*> phy_sectors;
  radio_tx_frequency_control*    tx_frequency_control = nullptr;
  radio_rx_frequency_control*    rx_frequency_control = nullptr;

public:
  ru_center_frequency_controller_sdr_impl() = default;

  ru_center_frequency_controller_sdr_impl(std::vector<lower_phy_sector*> phy_sectors_,
                                          radio_tx_frequency_control*    tx_frequency_control_,
                                          radio_rx_frequency_control*    rx_frequency_control_) :
    phy_sectors(std::move(phy_sectors_)),
    tx_frequency_control(tx_frequency_control_),
    rx_frequency_control(rx_frequency_control_)
  {
  }

  /// Returns true if the radio supports modifying the center frequency in at least one direction.
  bool is_supported() const { return tx_frequency_control != nullptr || rx_frequency_control != nullptr; }

  // See interface for documentation.
  bool set_tx_center_frequency(unsigned sector_id, double center_freq_Hz, std::optional<double> if_freq_Hz) override;

  // See interface for documentation.
  bool set_rx_center_frequency(unsigned sector_id, double center_freq_Hz, std::optional<double> if_freq_Hz) override;
};

/// SDR Radio Unit transmit time offset controller implementation.
class ru_tx_time_offset_controller_sdr_impl : public ru_tx_time_offset_controller
{
  std::vector<lower_phy_sector*> phy_sectors;

public:
  ru_tx_time_offset_controller_sdr_impl() = default;

  explicit ru_tx_time_offset_controller_sdr_impl(std::vector<lower_phy_sector*> phy_sectors_) :
    phy_sectors(std::move(phy_sectors_))
  {
  }

  // See interface for documentation.
  bool set_tx_time_offset(unsigned sector_id, phy_time_unit tx_time_offset) override;
};

/// SDR Radio Unit controller implementation.
class ru_controller_sdr_impl : public ru_controller, public ru_operation_controller
{
public:
  ru_controller_sdr_impl(double srate_MHz_, std::optional<std::chrono::system_clock::time_point> start_time);

  // See interface for documentation.
  ru_operation_controller& get_operation_controller() override { return *this; }

  // See interface for documentation.
  ru_gain_controller* get_gain_controller() override
  {
    return gain_controller.is_supported() ? &gain_controller : nullptr;
  }

  // See interface for documentation.
  ru_cfo_controller* get_cfo_controller() override { return &cfo_controller; }

  // See interface for documentation.
  ru_center_frequency_controller* get_center_frequency_controller() override
  {
    return center_freq_controller.is_supported() ? &center_freq_controller : nullptr;
  }

  // See interface for documentation.
  ru_tx_time_offset_controller* get_tx_time_offset_controller() override { return &tx_time_offset_controller; }

  // See interface for documentation.
  void start() override;

  // See interface for documentation.
  void stop() override;

  /// Sets the radio session of this controller.
  void set_radio(radio_session& session) { radio = &session; }

  /// Set lower phy sectors.
  void set_lower_phy_sectors(std::vector<lower_phy_sector*> sectors);

private:
  double                                               srate_MHz;
  std::optional<std::chrono::system_clock::time_point> start_time;
  radio_session*                                       radio = nullptr;
  std::vector<lower_phy_sector*>                       lower_phy_sectors;
  ru_gain_controller_sdr_impl                          gain_controller;
  ru_cfo_controller_sdr_impl                           cfo_controller;
  ru_center_frequency_controller_sdr_impl              center_freq_controller;
  ru_tx_time_offset_controller_sdr_impl                tx_time_offset_controller;
};

} // namespace ocudu

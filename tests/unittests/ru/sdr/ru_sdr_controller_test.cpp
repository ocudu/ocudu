// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/phy/lower/lower_phy_controller.h"
#include "ocudu/phy/lower/lower_phy_operation_controller.h"
#include "ocudu/phy/lower/processors/lower_phy_center_freq_controller.h"
#include "ocudu/phy/lower/processors/lower_phy_cfo_controller.h"
#include "ocudu/phy/lower/processors/lower_phy_tx_time_offset_controller.h"
#include "ocudu/radio/capabilities/radio_rx_frequency_control.h"
#include "ocudu/radio/capabilities/radio_rx_gain_control.h"
#include "ocudu/radio/capabilities/radio_tx_frequency_control.h"
#include "ocudu/radio/capabilities/radio_tx_gain_control.h"
#include "ocudu/radio/radio_capabilities_registry.h"
#include "ocudu/radio/radio_session.h"
#include "ocudu/ru/sdr/ru_sdr_configuration.h"
#include "ocudu/ru/sdr/ru_sdr_factory.h"
#include "fmt/format.h"
#include "gtest/gtest.h"
#include <string>
#include <vector>

using namespace ocudu;

namespace {

/// Ordered record of the calls received by the radio and the lower PHY controller spies.
using event_log = std::vector<std::string>;

/// Radio session spy, which optionally provides the gain and frequency control capabilities.
class radio_session_spy : public radio_session,
                          public radio_capabilities_registry,
                          private radio_tx_gain_control,
                          private radio_rx_gain_control,
                          private radio_tx_frequency_control,
                          private radio_rx_frequency_control
{
public:
  radio_session_spy(event_log& log_, bool has_gain_control_, bool has_frequency_control_) :
    log(log_), has_gain_control(has_gain_control_), has_frequency_control(has_frequency_control_)
  {
  }

  /// Current time reported by the radio.
  baseband_gateway_timestamp current_time = 0;
  /// Result of the frequency control calls.
  bool frequency_control_result = true;

  radio_capabilities_registry& get_capabilities_registry() override { return *this; }

  baseband_gateway& get_baseband_gateway(unsigned stream_id) override
  {
    report_fatal_error("The controller does not use the baseband gateway.");
  }

  baseband_gateway_timestamp read_current_time() override { return current_time; }

  void start(baseband_gateway_timestamp init_time) override { log.push_back(fmt::format("radio start {}", init_time)); }

  void stop() override { log.push_back("radio stop"); }

private:
  void* query(radio_capability_key key) override
  {
    if (has_gain_control && key == get_radio_capability_key<radio_tx_gain_control>()) {
      return static_cast<radio_tx_gain_control*>(this);
    }
    if (has_gain_control && key == get_radio_capability_key<radio_rx_gain_control>()) {
      return static_cast<radio_rx_gain_control*>(this);
    }
    if (has_frequency_control && key == get_radio_capability_key<radio_tx_frequency_control>()) {
      return static_cast<radio_tx_frequency_control*>(this);
    }
    if (has_frequency_control && key == get_radio_capability_key<radio_rx_frequency_control>()) {
      return static_cast<radio_rx_frequency_control*>(this);
    }
    return nullptr;
  }

  bool set_tx_gain(unsigned port_id, double gain_dB) override
  {
    log.push_back(fmt::format("radio tx gain {} {}", port_id, gain_dB));
    return true;
  }

  bool set_rx_gain(unsigned port_id, double gain_dB) override
  {
    log.push_back(fmt::format("radio rx gain {} {}", port_id, gain_dB));
    return true;
  }

  bool set_tx_freq(unsigned stream_id, double center_freq_Hz) override
  {
    log.push_back(fmt::format("radio tx freq {} {}", stream_id, center_freq_Hz));
    return frequency_control_result;
  }

  bool set_rx_freq(unsigned stream_id, double center_freq_Hz) override
  {
    log.push_back(fmt::format("radio rx freq {} {}", stream_id, center_freq_Hz));
    return frequency_control_result;
  }

  event_log& log;
  bool       has_gain_control;
  bool       has_frequency_control;
};

/// Lower PHY controller spy, which records the controller calls with its sector identifier.
class lower_phy_controller_spy : public lower_phy_controller,
                                 private lower_phy_operation_controller,
                                 private lower_phy_tx_time_offset_controller
{
  /// CFO or center frequency control of one direction.
  class direction_control : public lower_phy_cfo_controller, public lower_phy_center_freq_controller
  {
  public:
    direction_control(event_log& log_, std::string prefix_) : log(log_), prefix(std::move(prefix_)) {}

    bool schedule_cfo_command(time_point time, float cfo_Hz, float cfo_drift_Hz_s) override
    {
      log.push_back(fmt::format("{} cfo {} {}", prefix, cfo_Hz, cfo_drift_Hz_s));
      return true;
    }

    bool set_carrier_center_frequency(double carrier_center_frequency_Hz) override
    {
      log.push_back(fmt::format("{} freq {}", prefix, carrier_center_frequency_Hz));
      return true;
    }

  private:
    event_log&  log;
    std::string prefix;
  };

public:
  lower_phy_controller_spy(event_log& log_, unsigned sector_id) :
    log(log_),
    prefix(fmt::format("sector {}", sector_id)),
    tx_control(log_, fmt::format("sector {} tx", sector_id)),
    rx_control(log_, fmt::format("sector {} rx", sector_id))
  {
  }

  lower_phy_operation_controller& get_operation_controller() override { return *this; }

  lower_phy_cfo_controller& get_tx_cfo_controller() override { return tx_control; }

  lower_phy_cfo_controller& get_rx_cfo_controller() override { return rx_control; }

  lower_phy_center_freq_controller& get_tx_center_freq_controller() override { return tx_control; }

  lower_phy_center_freq_controller& get_rx_center_freq_controller() override { return rx_control; }

  lower_phy_tx_time_offset_controller& get_tx_time_offset_controller() override { return *this; }

private:
  void start(baseband_gateway_timestamp init_time, baseband_gateway_timestamp sfn0_ref_time) override
  {
    log.push_back(fmt::format("{} start {} {}", prefix, init_time, sfn0_ref_time));
  }

  void request_stop() override { log.push_back(fmt::format("{} request stop", prefix)); }

  void wait_stop() override { log.push_back(fmt::format("{} wait stop", prefix)); }

  void set_tx_time_offset(phy_time_unit tx_time_offset) override
  {
    log.push_back(fmt::format("{} tx time offset {}", prefix, tx_time_offset.to_Tc()));
  }

  event_log&        log;
  std::string       prefix;
  direction_control tx_control;
  direction_control rx_control;
};

/// Sampling rate of the tests in MHz.
constexpr double srate_MHz = 1.92;
/// Number of radio samples per second.
constexpr uint64_t nof_samples_per_second = 1920000;

class ru_sdr_controller_test : public ::testing::Test
{
protected:
  /// Creates a controller for two sectors, with a radio that provides the given capabilities.
  std::unique_ptr<ru_controller>
  create_controller(bool                                                 has_gain_control,
                    bool                                                 has_frequency_control,
                    std::optional<std::chrono::system_clock::time_point> start_time = std::nullopt)
  {
    radio = std::make_unique<radio_session_spy>(log, has_gain_control, has_frequency_control);
    sectors.clear();
    sectors.push_back(std::make_unique<lower_phy_controller_spy>(log, 0));
    sectors.push_back(std::make_unique<lower_phy_controller_spy>(log, 1));

    return create_sdr_ru_controller({.srate_MHz = srate_MHz, .start_time = start_time},
                                    {.radio = *radio, .sectors = {sectors[0].get(), sectors[1].get()}});
  }

  event_log                                              log;
  std::unique_ptr<radio_session_spy>                     radio;
  std::vector<std::unique_ptr<lower_phy_controller_spy>> sectors;
};

} // namespace

TEST_F(ru_sdr_controller_test, starts_on_the_subframe_after_100ms)
{
  std::unique_ptr<ru_controller> controller = create_controller(false, false);
  radio->current_time                       = 1000;

  controller->get_operation_controller().start();

  // 1000 samples plus 100 ms, rounded up to the next 1 ms subframe of 1920 samples.
  uint64_t expected_start = 193920;
  EXPECT_EQ(log,
            event_log({fmt::format("radio start {}", expected_start),
                       fmt::format("sector 0 start {} 0", expected_start),
                       fmt::format("sector 1 start {} 0", expected_start)}));
}

TEST_F(ru_sdr_controller_test, starts_10ms_before_the_1pps_after_the_start_time)
{
  // A start time in the past starts without waiting.
  std::unique_ptr<ru_controller> controller =
      create_controller(false, false, std::chrono::system_clock::now() - std::chrono::seconds(1));
  radio->current_time = 5000000;

  controller->get_operation_controller().start();

  // The next 1PPS rising edge is at three seconds. As it is within the first super frame, the SFN 0 reference is the
  // edge itself.
  uint64_t next_pps       = 3 * nof_samples_per_second;
  uint64_t expected_start = next_pps - nof_samples_per_second / 100;
  EXPECT_EQ(log,
            event_log({fmt::format("radio start {}", expected_start),
                       fmt::format("sector 0 start {} {}", expected_start, next_pps),
                       fmt::format("sector 1 start {} {}", expected_start, next_pps)}));
}

TEST_F(ru_sdr_controller_test, stops_the_radio_between_the_stop_request_and_the_wait)
{
  std::unique_ptr<ru_controller> controller = create_controller(false, false);

  controller->get_operation_controller().stop();

  EXPECT_EQ(log,
            event_log({"sector 0 request stop",
                       "sector 1 request stop",
                       "radio stop",
                       "sector 0 wait stop",
                       "sector 1 wait stop"}));
}

TEST_F(ru_sdr_controller_test, has_no_gain_or_frequency_control_without_radio_capabilities)
{
  std::unique_ptr<ru_controller> controller = create_controller(false, false);

  EXPECT_EQ(controller->get_gain_controller(), nullptr);
  EXPECT_EQ(controller->get_center_frequency_controller(), nullptr);
}

TEST_F(ru_sdr_controller_test, forwards_the_gain_to_the_radio)
{
  std::unique_ptr<ru_controller> controller = create_controller(true, false);

  ru_gain_controller* gain_controller = controller->get_gain_controller();
  ASSERT_NE(gain_controller, nullptr);
  EXPECT_TRUE(gain_controller->set_tx_gain(1, 10));
  EXPECT_TRUE(gain_controller->set_rx_gain(0, 20));

  EXPECT_EQ(log, event_log({"radio tx gain 1 10", "radio rx gain 0 20"}));
}

TEST_F(ru_sdr_controller_test, tunes_the_radio_before_the_lower_phy)
{
  std::unique_ptr<ru_controller> controller = create_controller(false, true);

  ru_center_frequency_controller* freq_controller = controller->get_center_frequency_controller();
  ASSERT_NE(freq_controller, nullptr);
  EXPECT_TRUE(freq_controller->set_tx_center_frequency(1, 3.5e9));
  EXPECT_TRUE(freq_controller->set_rx_center_frequency(0, 3.6e9));
  EXPECT_FALSE(freq_controller->set_tx_center_frequency(2, 3.5e9));

  EXPECT_EQ(log,
            event_log({"radio tx freq 1 3500000000",
                       "sector 1 tx freq 3500000000",
                       "radio rx freq 0 3600000000",
                       "sector 0 rx freq 3600000000"}));
}

TEST_F(ru_sdr_controller_test, leaves_the_lower_phy_untouched_if_the_radio_fails_to_tune)
{
  std::unique_ptr<ru_controller> controller = create_controller(false, true);
  radio->frequency_control_result           = false;

  EXPECT_FALSE(controller->get_center_frequency_controller()->set_tx_center_frequency(0, 3.5e9));
  EXPECT_FALSE(controller->get_center_frequency_controller()->set_rx_center_frequency(0, 3.5e9));

  EXPECT_EQ(log, event_log({"radio tx freq 0 3500000000", "radio rx freq 0 3500000000"}));
}

TEST_F(ru_sdr_controller_test, forwards_the_cfo_and_the_tx_time_offset_to_the_sector)
{
  std::unique_ptr<ru_controller> controller = create_controller(false, false);

  ru_cfo_controller* cfo_controller = controller->get_cfo_controller();
  ASSERT_NE(cfo_controller, nullptr);
  EXPECT_TRUE(cfo_controller->set_tx_cfo(1, {.cfo_hz = 100, .cfo_drift_hz_s = 1}));
  EXPECT_TRUE(cfo_controller->set_rx_cfo(0, {.cfo_hz = 200}));
  EXPECT_FALSE(cfo_controller->set_tx_cfo(2, {.cfo_hz = 300}));

  ru_tx_time_offset_controller* offset_controller = controller->get_tx_time_offset_controller();
  ASSERT_NE(offset_controller, nullptr);
  EXPECT_TRUE(offset_controller->set_tx_time_offset(0, phy_time_unit::from_units_of_Tc(64)));
  EXPECT_FALSE(offset_controller->set_tx_time_offset(2, phy_time_unit::from_units_of_Tc(64)));

  EXPECT_EQ(log, event_log({"sector 1 tx cfo 100 1", "sector 0 rx cfo 200 0", "sector 0 tx time offset 64"}));
}

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/radio/radio_factory.h"
#include "ocudu/support/executors/task_worker.h"
#include "ocudu/support/tsan_options.h"
#include "fmt/ostream.h"
#include "gtest/gtest.h"

using namespace ocudu;

namespace fmt {

template <>
struct formatter<ocudu::radio_configuration::clock_sources::source> {
  template <typename ParseContext>
  auto parse(ParseContext& ctx)
  {
    return ctx.begin();
  }

  template <typename FormatContext>
  auto format(const ocudu::radio_configuration::clock_sources::source& source, FormatContext& ctx) const
  {
    switch (source) {
      case ocudu::radio_configuration::clock_sources::source::DEFAULT:
        return fmt::format_to(ctx.out(), "default");
      case ocudu::radio_configuration::clock_sources::source::INTERNAL:
        return fmt::format_to(ctx.out(), "internal");
      case ocudu::radio_configuration::clock_sources::source::EXTERNAL:
        return fmt::format_to(ctx.out(), "external");
      case ocudu::radio_configuration::clock_sources::source::GPSDO:
      default:
        return fmt::format_to(ctx.out(), "gpsdo");
    }
  }
};

template <>
struct formatter<ocudu::radio_configuration::radio> {
  template <typename ParseContext>
  auto parse(ParseContext& ctx)
  {
    return ctx.begin();
  }

  template <typename FormatContext>
  auto format(const ocudu::radio_configuration::radio& config, FormatContext& ctx) const
  {
    return fmt::format_to(ctx.out(), "clock_src={} sync_src={}", config.clock.clock, config.clock.sync);
  }
};
} // namespace fmt

namespace {

const radio_configuration::clock_sources base_clock_sources = {radio_configuration::clock_sources::source::DEFAULT,
                                                               radio_configuration::clock_sources::source::DEFAULT};

const radio_configuration::lo_frequency base_lo_frequency = {3.5e9, 0.0};

const radio_configuration::channel base_tx_channel = {base_lo_frequency, -20.0, "tcp://*:1234"};

const radio_configuration::channel base_rx_channel = {base_lo_frequency, -10.0, "tcp://localhost:1234"};

const radio_configuration::stream base_tx_stream = {{base_tx_channel}, ""};

const radio_configuration::stream base_rx_stream = {{base_rx_channel}, ""};

const radio_configuration::radio radio_base_config = {base_clock_sources,
                                                      {base_tx_stream},
                                                      {base_rx_stream},
                                                      1.92e6,
                                                      radio_configuration::over_the_wire_format::DEFAULT,
                                                      radio_configuration::transmission_mode::continuous,
                                                      0.0F,
                                                      "",
                                                      ocudulog::basic_levels::none};

struct test_case_t {
  std::function<radio_configuration::radio()> get_config;
  std::string                                 message;
};

std::ostream& operator<<(std::ostream& os, const test_case_t& test_case)
{
  fmt::print(os, "{}", test_case.get_config());
  return os;
}

const std::vector<test_case_t> radio_zmq_validator_test_data = {
    {[] {
       radio_configuration::radio config = radio_base_config;
       return config;
     },
     ""},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.clock.clock                = radio_configuration::clock_sources::source::INTERNAL;
       return config;
     },
     "Only 'default' clock source is available.\n"},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.clock.sync                 = radio_configuration::clock_sources::source::INTERNAL;
       return config;
     },
     "Only 'default' sync source is available.\n"},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.tx_streams.clear();
       return config;
     },
     "Transmit and receive number of streams must be equal.\n"},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.tx_streams.clear();
       config.rx_streams.clear();
       return config;
     },
     "At least one transmit and one receive stream must be configured.\n"},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.tx_streams.front().channels.clear();
       return config;
     },
     "Streams must contain at least one channel.\n"},
    {[] {
       radio_configuration::radio config                                   = radio_base_config;
       config.tx_streams.front().channels.front().freq.center_frequency_Hz = 0.0;
       return config;
     },
     "The center frequency must be non-zero, NAN nor infinite.\n"},
    {[] {
       radio_configuration::radio config                               = radio_base_config;
       config.tx_streams.front().channels.front().freq.lo_frequency_Hz = 1.0;
       return config;
     },
     "The custom LO frequency is not currently supported.\n"},
    {[] {
       radio_configuration::radio config                  = radio_base_config;
       config.tx_streams.front().channels.front().gain_dB = NAN;
       return config;
     },
     "Channel gain must not be NAN nor infinite.\n"},
    {[] {
       radio_configuration::radio config                  = radio_base_config;
       config.tx_streams.front().channels.front().gain_dB = 30;
       return config;
     },
     "Channel gain must be <= 0.0 dB for ZMQ-device.\n"},
    {[] {
       radio_configuration::radio config                  = radio_base_config;
       config.tx_streams.front().channels.front().gain_dB = INFINITY;
       return config;
     },
     "Channel gain must not be NAN nor infinite.\n"},
    {[] {
       radio_configuration::radio config               = radio_base_config;
       config.tx_streams.front().channels.front().args = "auto";
       return config;
     },
     "Channel address 'auto' has no transport. Valid transports are: tcp, ipc.\n"},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.tx_streams.front().args    = "some args";
       return config;
     },
     "Stream arguments are not currently supported.\n"},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.rx_streams.front().channels.clear();
       return config;
     },
     "Streams must contain at least one channel.\n"},
    {[] {
       radio_configuration::radio config                                   = radio_base_config;
       config.rx_streams.front().channels.front().freq.center_frequency_Hz = 0.0;
       return config;
     },
     "The center frequency must be non-zero, NAN nor infinite.\n"},
    {[] {
       radio_configuration::radio config                               = radio_base_config;
       config.rx_streams.front().channels.front().freq.lo_frequency_Hz = 1.0;
       return config;
     },
     "The custom LO frequency is not currently supported.\n"},
    {[] {
       radio_configuration::radio config                  = radio_base_config;
       config.rx_streams.front().channels.front().gain_dB = NAN;
       return config;
     },
     "Channel gain must not be NAN nor infinite.\n"},
    {[] {
       radio_configuration::radio config                  = radio_base_config;
       config.rx_streams.front().channels.front().gain_dB = INFINITY;
       return config;
     },
     "Channel gain must not be NAN nor infinite.\n"},
    {[] {
       radio_configuration::radio config               = radio_base_config;
       config.rx_streams.front().channels.front().args = "auto";
       return config;
     },
     "Channel address 'auto' has no transport. Valid transports are: tcp, ipc.\n"},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.rx_streams.front().args    = "some args";
       return config;
     },
     "Stream arguments are not currently supported.\n"},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.sampling_rate_Hz           = 0.0;
       return config;
     },
     "The sampling rate must be non-zero, NAN nor infinite.\n"},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.sampling_rate_Hz           = -1.0;
       return config;
     },
     "The sampling rate must be greater than zero.\n"},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.otw_format                 = radio_configuration::over_the_wire_format::SC12;
       return config;
     },
     "Only default OTW format is currently supported.\n"},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.tx_mode                    = radio_configuration::transmission_mode::discontinuous;
       return config;
     },
     "Discontinuous transmission modes are not supported by the ZMQ radio.\n"},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.power_ramping_us           = 1.0F;
       return config;
     },
     "Power ramping is not supported by the ZMQ radio.\n"},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.args                       = "tx_connection=bind,rx_connection=connect";
       return config;
     },
     ""},
    {[] {
       radio_configuration::radio config               = radio_base_config;
       config.args                                     = "rx_connection=bind";
       config.rx_streams.front().channels.front().args = "tcp://127.0.0.1:1235";
       return config;
     },
     ""},
    {[] {
       radio_configuration::radio config               = radio_base_config;
       config.args                                     = "tx_connection=connect,rx_connection=connect";
       config.tx_streams.front().channels.front().args = "tcp://localhost:1234";
       config.rx_streams.front().channels.front().args = "tcp://localhost:1235";
       return config;
     },
     ""},
    {[] {
       radio_configuration::radio config               = radio_base_config;
       config.args                                     = "tx_connection=connect,rx_connection=bind";
       config.tx_streams.front().channels.front().args = "tcp://localhost:1234";
       config.rx_streams.front().channels.front().args = "tcp://*:1235";
       return config;
     },
     ""},
    {[] {
       radio_configuration::radio config               = radio_base_config;
       config.args                                     = "verbose, rx_connection = bind ";
       config.rx_streams.front().channels.front().args = "tcp://127.0.0.1:1235";
       return config;
     },
     ""},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.args                       = "my_tx_connection=server";
       return config;
     },
     ""},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.args                       = "tx_connection=server";
       return config;
     },
     "Invalid value 'server' for the device argument 'tx_connection'. Valid values are: bind, connect.\n"},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.args                       = "rx_connection=";
       return config;
     },
     "Invalid value '' for the device argument 'rx_connection'. Valid values are: bind, connect.\n"},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.args                       = "tx_connection=bind,tx_connection=bind";
       return config;
     },
     "The device argument 'tx_connection' is set more than once.\n"},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.args                       = "rx_connection=connect,rx_connection=connect";
       return config;
     },
     "The device argument 'rx_connection' is set more than once.\n"},
    {[] {
       radio_configuration::radio config = radio_base_config;
       config.args                       = "tx_connection=connect";
       return config;
     },
     "Channel address 'tcp://*:1234' cannot use the wildcard TCP host on a connecting socket.\n"},
    {[] {
       radio_configuration::radio config               = radio_base_config;
       config.rx_streams.front().channels.front().args = "tcp://*:1235";
       return config;
     },
     "Channel address 'tcp://*:1235' cannot use the wildcard TCP host on a connecting socket.\n"},
    {[] {
       radio_configuration::radio config               = radio_base_config;
       config.rx_streams.front().channels.front().args = "ipc:///tmp/radio_zmq_validator_test";
       return config;
     },
     ""},
    {[] {
       radio_configuration::radio config               = radio_base_config;
       config.rx_streams.front().channels.front().args = "ipc://*";
       return config;
     },
     "Channel address 'ipc://*' cannot use the wildcard IPC path on a connecting socket.\n"},
    {[] {
       radio_configuration::radio config               = radio_base_config;
       config.rx_streams.front().channels.front().args = "ipc://";
       return config;
     },
     "Channel address 'ipc://' has no IPC path.\n"},
    {[] {
       radio_configuration::radio config               = radio_base_config;
       config.rx_streams.front().channels.front().args = "inproc://radio";
       return config;
     },
     "Channel address 'inproc://radio' has an unsupported transport 'inproc'. Valid transports are: tcp, ipc.\n"},
    {[] {
       radio_configuration::radio config               = radio_base_config;
       config.tx_streams.front().channels.front().args = "tcp://*";
       return config;
     },
     "Channel address 'tcp://*' has no TCP port.\n"},
    {[] {
       radio_configuration::radio config               = radio_base_config;
       config.rx_streams.front().channels.front().args = "tcp://:1234";
       return config;
     },
     "Channel address 'tcp://:1234' has an invalid TCP host ''.\n"},
    {[] {
       radio_configuration::radio config               = radio_base_config;
       config.rx_streams.front().channels.front().args = "tcp://local host:1234";
       return config;
     },
     "Channel address 'tcp://local host:1234' has an invalid TCP host 'local host'.\n"},
    {[] {
       radio_configuration::radio config               = radio_base_config;
       config.tx_streams.front().channels.front().args = "tcp://*:";
       return config;
     },
     "Channel address 'tcp://*:' has an invalid TCP port ''. The port must be a number in [1, 65535].\n"},
    {[] {
       radio_configuration::radio config               = radio_base_config;
       config.tx_streams.front().channels.front().args = "tcp://*:*";
       return config;
     },
     "Channel address 'tcp://*:*' has an invalid TCP port '*'. The port must be a number in [1, 65535].\n"},
    {[] {
       radio_configuration::radio config               = radio_base_config;
       config.rx_streams.front().channels.front().args = "tcp://localhost:0";
       return config;
     },
     "Channel address 'tcp://localhost:0' has an invalid TCP port '0'. The port must be a number in [1, 65535].\n"},
    {[] {
       radio_configuration::radio config               = radio_base_config;
       config.rx_streams.front().channels.front().args = "tcp://localhost:65536";
       return config;
     },
     "Channel address 'tcp://localhost:65536' has an invalid TCP port '65536'. The port must be a number in [1, "
     "65535].\n"},
    {[] {
       radio_configuration::radio config               = radio_base_config;
       config.rx_streams.front().channels.front().args = "tcp://localhost:+1234";
       return config;
     },
     "Channel address 'tcp://localhost:+1234' has an invalid TCP port '+1234'. The port must be a number in [1, "
     "65535].\n"},
};

class RadioZmqValidatorFixture : public ::testing::TestWithParam<test_case_t>
{
protected:
  static std::unique_ptr<radio_factory> factory;

  static void SetUpTestSuite()
  {
    if (factory) {
      return;
    }

    // Create pseudo-random sequence generator.
    factory = create_radio_factory("zmq");
    ASSERT_NE(factory, nullptr);
  }
};

class radio_notifier_spy : public radio_event_notifier
{
public:
  void on_radio_rt_event(const event_description& description) override {}
};

std::unique_ptr<radio_factory> RadioZmqValidatorFixture::factory = nullptr;

TEST_P(RadioZmqValidatorFixture, RadioZmqValidatorTest)
{
  ASSERT_NE(factory, nullptr);

  const test_case_t& param = GetParam();

  // Create configuration.
  radio_configuration::radio config = param.get_config();

  // Redirect stdout to buffer.
  ::testing::internal::CaptureStdout();

  // Determine whether the configuration is valid.
  bool        is_valid = factory->get_configuration_validator().is_configuration_valid(config);
  std::string output   = ::testing::internal::GetCapturedStdout();

  // Asserts the validity of the configuration.
  ASSERT_EQ(param.message.empty(), is_valid);

  // Asserts the contents of the standard output.
  ASSERT_EQ(output, param.message);

  // Make sure the process of creation is valid.
  if (param.message.empty()) {
    // Asynchronous task executor.
    task_worker                    async_task_worker("async_thread", 2 * RADIO_MAX_NOF_PORTS);
    std::unique_ptr<task_executor> async_task_executor = make_task_executor_ptr(async_task_worker);

    // Notifier.
    radio_notifier_spy notifier;

    std::unique_ptr<radio_session> radio = factory->create(config, *async_task_executor, notifier);
    ASSERT_NE(radio, nullptr);
  }
}

// Creates test suite that combines all possible parameters.
INSTANTIATE_TEST_SUITE_P(RadioZmqValidatorTest,
                         RadioZmqValidatorFixture,
                         ::testing::ValuesIn(radio_zmq_validator_test_data));

} // namespace

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "compare_sequences.h"
#include "downlink_processor_notifier_test_doubles.h"
#include "pdxch/pdxch_processor_notifier_test_doubles.h"
#include "pdxch/pdxch_processor_test_doubles.h"
#include "ocudu/adt/format.h"
#include "ocudu/gateways/baseband/buffer/baseband_gateway_buffer_reader_view.h"
#include "ocudu/phy/antenna_ports.h"
#include "ocudu/phy/lower/processors/downlink/downlink_processor_baseband.h"
#include "ocudu/phy/lower/processors/downlink/downlink_processor_factories.h"
#include "ocudu/phy/lower/processors/lower_phy_cfo_controller.h"
#include "ocudu/ran/resource_block.h"
#include "ocudu/support/executors/manual_task_worker.h"
#include "ocudu/support/math/math_utils.h"
#include "fmt/ostream.h"
#include <cmath>
#include <gtest/gtest.h>
#include <random>

using namespace ocudu;

namespace ocudu {

std::ostream& operator<<(std::ostream& os, span<const cf_t> data)
{
  fmt::print(os, "{}", data);
  return os;
}

std::ostream& operator<<(std::ostream& os, const pdxch_processor_baseband::slot_context& context)
{
  fmt::print(os, "{} {}", context.slot, context.sector);
  return os;
}

std::ostream& operator<<(std::ostream& os, const sampling_rate& srate)
{
  fmt::print(os, "{}", srate);
  return os;
}

std::ostream& operator<<(std::ostream& os, const subcarrier_spacing& scs)
{
  fmt::print(os, "{}", to_string(scs));
  return os;
}

std::ostream& operator<<(std::ostream& os, cyclic_prefix cp)
{
  fmt::print(os, "{}", cp.to_string());
  return os;
}

std::ostream& operator<<(std::ostream& os, slot_point slot)
{
  fmt::print(os, "{}", slot);
  return os;
}

std::ostream& operator<<(std::ostream& os, const pdxch_processor_configuration& config)
{
  fmt::print(os,
             "CP={} SCS={} SRate={} BW={} CenterFreq={}Hz AntTopology={}",
             config.cp,
             to_string(config.scs),
             config.srate,
             config.bandwidth_rb,
             config.center_freq_Hz,
             to_string(config.tx_ant_topology));
  return os;
}

bool operator==(const pdxch_processor_baseband::slot_context left, const pdxch_processor_baseband::slot_context right)
{
  return (left.slot == right.slot) && (left.sector == right.sector);
}

bool operator==(const baseband_gateway_buffer_reader& left, const baseband_gateway_buffer_reader& right)
{
  if (left.get_nof_channels() != right.get_nof_channels()) {
    return false;
  }

  if (left.get_nof_samples() != right.get_nof_samples()) {
    return false;
  }

  unsigned nof_channels = left.get_nof_channels();

  bool same_data = true;
  for (unsigned i_channel = 0; i_channel != nof_channels; ++i_channel) {
    span<const ci16_t> left_channel  = left.get_channel_buffer(i_channel);
    span<const ci16_t> right_channel = right.get_channel_buffer(i_channel);
    same_data &= (left_channel.data() == right_channel.data());
  }

  if (same_data) {
    return true;
  }

  for (unsigned i_channel = 0; i_channel != nof_channels; ++i_channel) {
    span<const ci16_t> left_channel  = left.get_channel_buffer(i_channel);
    span<const ci16_t> right_channel = right.get_channel_buffer(i_channel);
    if (!std::equal(left_channel.begin(), left_channel.end(), right_channel.begin(), right_channel.end())) {
      return false;
    }
  }

  return true;
}

bool operator!=(const baseband_gateway_buffer_reader& left, const baseband_gateway_buffer_reader& right)
{
  return !(left == right);
}

bool operator==(const pdxch_processor_configuration& left, const pdxch_processor_configuration& right)
{
  return (left.cp == right.cp) && (left.scs == right.scs) && (left.srate == right.srate) &&
         (left.bandwidth_rb == right.bandwidth_rb) && (left.center_freq_Hz == right.center_freq_Hz) &&
         (left.tx_ant_topology == right.tx_ant_topology);
}

} // namespace ocudu

using LowerPhyDownlinkProcessorParams =
    std::tuple<antenna_topology, sampling_rate, std::tuple<subcarrier_spacing, cyclic_prefix>>;

namespace {

class LowerPhyDownlinkProcessorFixture : public ::testing::TestWithParam<LowerPhyDownlinkProcessorParams>
{
protected:
  LowerPhyDownlinkProcessorFixture() :
    ::testing::TestWithParam<LowerPhyDownlinkProcessorParams>(), modulation_executor(MAX_NSYMB_PER_SLOT * MAX_PORTS)
  {
  }

  static void SetUpTestSuite()
  {
    if (dl_proc_factory == nullptr) {
      pdxch_proc_factory = std::make_shared<pdxch_processor_factory_spy>();
      ASSERT_NE(pdxch_proc_factory, nullptr);

      dl_proc_factory = create_downlink_processor_factory_sw(pdxch_proc_factory);
      ASSERT_NE(dl_proc_factory, nullptr);
    }
  }

  void SetUp() override
  {
    ASSERT_NE(dl_proc_factory, nullptr);

    // Select parameters.
    tx_ant_topology = std::get<0>(GetParam());
    srate           = std::get<1>(GetParam());
    scs             = std::get<0>(std::get<2>(GetParam()));
    cp              = std::get<1>(std::get<2>(GetParam()));

    nof_symbols_per_slot   = get_nsymb_per_slot(cp);
    nof_slots_per_subframe = get_nof_slots_per_subframe(scs);
    nof_slots_per_frame    = nof_slots_per_subframe * NOF_SUBFRAMES_PER_FRAME;

    bandwidth_rb   = dist_bandwidth_prb(rgen);
    center_freq_Hz = dist_center_freq_Hz(rgen);

    // Prepare configurations.
    downlink_processor_configuration config = {.sector_id           = sector_id,
                                               .scs                 = scs,
                                               .cp                  = cp,
                                               .rate                = srate,
                                               .bandwidth_prb       = bandwidth_rb,
                                               .center_frequency_Hz = center_freq_Hz,
                                               .tx_ant_topology     = tx_ant_topology};

    // Create processor.
    dl_processor = dl_proc_factory->create(config, modulation_executor);
    ASSERT_NE(dl_processor, nullptr);

    // Select PDxCH processor spy.
    pdxch_proc_spy = &pdxch_proc_factory->get_spy();
  }

  static constexpr unsigned                                    nof_frames_test = 3;
  static constexpr unsigned                                    sector_id       = 0;
  static std::mt19937                                          rgen;
  static std::uniform_int_distribution<unsigned>               dist_bandwidth_prb;
  static std::uniform_real_distribution<double>                dist_center_freq_Hz;
  static std::shared_ptr<pdxch_processor_factory_spy>          pdxch_proc_factory;
  static std::shared_ptr<lower_phy_downlink_processor_factory> dl_proc_factory;

  cyclic_prefix      cp;
  subcarrier_spacing scs;
  sampling_rate      srate;
  unsigned           bandwidth_rb;
  double             center_freq_Hz;
  antenna_topology   tx_ant_topology;
  unsigned           nof_symbols_per_slot;
  unsigned           nof_slots_per_subframe;
  unsigned           nof_slots_per_frame;

  std::unique_ptr<lower_phy_downlink_processor> dl_processor   = nullptr;
  pdxch_processor_spy*                          pdxch_proc_spy = nullptr;
  manual_task_worker                            modulation_executor;
};

std::mt19937                                 LowerPhyDownlinkProcessorFixture::rgen(0);
std::uniform_int_distribution<unsigned>      LowerPhyDownlinkProcessorFixture::dist_bandwidth_prb(1, MAX_NOF_PRBS);
std::uniform_real_distribution<double>       LowerPhyDownlinkProcessorFixture::dist_center_freq_Hz(1e8, 6e9);
std::shared_ptr<pdxch_processor_factory_spy> LowerPhyDownlinkProcessorFixture::pdxch_proc_factory       = nullptr;
std::shared_ptr<lower_phy_downlink_processor_factory> LowerPhyDownlinkProcessorFixture::dl_proc_factory = nullptr;

// Fixture class used to test the transmit buffer metadata generated by the lower phy downlink processor.
class LowerPhyDownlinkProcessorMetadataFixture : public ::testing::Test
{
protected:
  LowerPhyDownlinkProcessorMetadataFixture() : ::testing::Test(), modulation_executor(MAX_NSYMB_PER_SLOT * MAX_PORTS) {}

  void SetUp() override
  {
    // Create a PDxCH processor spy that only processes symbols belonging to some slots.
    std::shared_ptr<pdxch_processor_factory_spy> pdxch_proc_factory = std::make_shared<pdxch_processor_factory_spy>();
    ASSERT_NE(pdxch_proc_factory, nullptr);

    std::shared_ptr<lower_phy_downlink_processor_factory> dl_proc_factory =
        create_downlink_processor_factory_sw(pdxch_proc_factory);
    ASSERT_NE(dl_proc_factory, nullptr);

    // Set test parameters.
    scs             = subcarrier_spacing::kHz30;
    cp              = cyclic_prefix::NORMAL;
    srate           = sampling_rate::from_MHz(7.68);
    tx_ant_topology = antenna_topology::one_port;

    // Prepare configuration.
    downlink_processor_configuration config = {.sector_id           = 0,
                                               .scs                 = scs,
                                               .cp                  = cp,
                                               .rate                = srate,
                                               .bandwidth_prb       = MAX_NOF_PRBS,
                                               .center_frequency_Hz = 3.5e6,
                                               .tx_ant_topology     = tx_ant_topology};

    // Create processor.
    dl_processor = dl_proc_factory->create(config, modulation_executor);
    ASSERT_NE(dl_processor, nullptr);
  }

  std::unique_ptr<lower_phy_downlink_processor> dl_processor = nullptr;
  manual_task_worker                            modulation_executor;

  // configuration parameters.
  sampling_rate      srate;
  subcarrier_spacing scs;
  cyclic_prefix      cp;
  antenna_topology   tx_ant_topology;

private:
};

} // namespace

TEST_P(LowerPhyDownlinkProcessorFixture, PdxchConfiguration)
{
  // Assert PDxCH factory configuration.
  pdxch_processor_configuration expected_pdxch_config = {.cp              = cp,
                                                         .scs             = scs,
                                                         .srate           = srate,
                                                         .bandwidth_rb    = bandwidth_rb,
                                                         .center_freq_Hz  = center_freq_Hz,
                                                         .tx_ant_topology = tx_ant_topology};
  ASSERT_EQ(expected_pdxch_config, pdxch_proc_spy->get_configuration());
}

TEST_P(LowerPhyDownlinkProcessorFixture, PdxchConnection)
{
  // Create notifiers.
  downlink_processor_notifier_spy downlink_proc_notifier_spy;
  pdxch_processor_notifier_spy    pdxch_proc_notifier_spy;

  // Connect.
  dl_processor->connect(downlink_proc_notifier_spy, pdxch_proc_notifier_spy);

  // Assert no notifications.
  ASSERT_EQ(downlink_proc_notifier_spy.get_total_count(), 0);

  // Assert notifier connection.
  ASSERT_EQ(reinterpret_cast<const void*>(&pdxch_proc_notifier_spy),
            reinterpret_cast<const void*>(pdxch_proc_spy->get_notifier()));
}

TEST_P(LowerPhyDownlinkProcessorFixture, PdxchRequestHandler)
{
  // Get expected request handler pointer.
  const pdxch_processor_request_handler* expected_request_handler = &pdxch_proc_spy->get_request_handler();

  // Get actual request handler.
  const pdxch_processor_request_handler* request_handler = &dl_processor->get_downlink_request_handler();

  // Assert request handler.
  ASSERT_EQ(reinterpret_cast<const void*>(expected_request_handler), reinterpret_cast<const void*>(request_handler));
}

TEST_P(LowerPhyDownlinkProcessorFixture, UnalignedFlow)
{
  // Create notifiers and connect.
  downlink_processor_notifier_spy downlink_proc_notifier_spy;
  pdxch_processor_notifier_spy    pdxch_proc_notifier_spy;
  dl_processor->connect(downlink_proc_notifier_spy, pdxch_proc_notifier_spy);

  downlink_processor_baseband& dl_proc_baseband = dl_processor->get_baseband();

  // Initial timestamp, aligned to the last slot of the subframe.
  baseband_gateway_timestamp timestamp = srate.to_kHz() - 1;

  // Process a few slots.
  for (slot_point slot_begin{to_numerology_value(scs), nof_slots_per_subframe - 1},
       slot(slot_begin),
       slot_end = slot_begin + NOF_SUBFRAMES_PER_FRAME * nof_slots_per_subframe * nof_frames_test;
       slot != slot_end;
       ++slot) {
    // Clear spies.
    downlink_proc_notifier_spy.clear_notifications();
    pdxch_proc_notifier_spy.clear_notifications();
    pdxch_proc_spy->clear();

    // Process baseband.
    downlink_processor_baseband::processing_result result = dl_proc_baseband.process(timestamp);

    // Buffer must be valid and the timestamp must match.
    ASSERT_TRUE(result.buffer);
    ASSERT_EQ(result.metadata.ts, timestamp);

    // Prepare expected PDxCH baseband entry context.
    pdxch_processor_baseband::slot_context slot_context = {.slot = slot, .sector = sector_id};

    // Assert processing results. The buffer must be valid and the metadata indicate there are samples.
    ASSERT_FALSE(result.metadata.is_empty);
    ASSERT_FALSE(result.metadata.tx_start.has_value());
    ASSERT_FALSE(result.metadata.tx_end.has_value());

    // The first slot must be for alignment.
    if (slot == slot_begin) {
      // Assert PDxCH processor call. The PDxCH baseband buffer is partially discarded.
      auto& pdxch_proc_entries = pdxch_proc_spy->get_baseband_entries();
      ASSERT_EQ(pdxch_proc_entries.size(), 1);
      auto& pdxch_proc_entry = pdxch_proc_entries.back();
      ASSERT_EQ(pdxch_proc_entry.context, slot_context);

      // The PDxCH processor returns the full slot, while the resulting baseband buffer is resized to the remaining
      // samples until the next slot boundary. They must therefore differ.
      ASSERT_NE(pdxch_proc_entry.samples, result.buffer->get_reader());
    } else {
      // Assert PDxCH processor call.
      auto& pdxch_proc_entries = pdxch_proc_spy->get_baseband_entries();
      ASSERT_EQ(pdxch_proc_entries.size(), 1);
      auto& pdxch_proc_entry = pdxch_proc_entries.back();
      ASSERT_EQ(pdxch_proc_entry.context, slot_context);
      {
        baseband_gateway_buffer_read_only expected(result.buffer->get_reader());
        for (unsigned channel = 0; channel != pdxch_proc_entry.samples.get_nof_channels(); ++channel) {
          error_type<std::string> compare_result = compare_sequences(
              pdxch_proc_entry.samples.get_channel_buffer(channel), expected.get_channel_buffer(channel));
          ASSERT_TRUE(compare_result.has_value()) << compare_result.error();
        }
      }
    }

    // Assert the slot boundary. The slot must be notified always.
    const auto& tti_boundary_entries = downlink_proc_notifier_spy.get_tti_boundaries();
    ASSERT_EQ(tti_boundary_entries.size(), 1);
    ASSERT_EQ(tti_boundary_entries.front().slot, slot_point_extended(slot));

    // No PDxCH notifications.
    ASSERT_EQ(pdxch_proc_notifier_spy.get_nof_notifications(), 0);

    // Increment timestamp.
    timestamp += result.buffer->get_nof_samples();

    // Return buffer to the pool.
    result.buffer.reset();
  }
}

TEST_P(LowerPhyDownlinkProcessorFixture, CfoPhaseFollowsTime)
{
  // Maximum phase error, in radians, caused by the 16-bit quantization of samples of at least the minimum magnitude.
  static constexpr double max_phase_error = 5e-3;
  // Only samples within these magnitudes are checked, as weaker samples are too coarse and stronger ones saturate.
  static constexpr float min_magnitude = 4000;
  static constexpr float max_magnitude = 30000;

  downlink_processor_notifier_spy downlink_proc_notifier_spy;
  pdxch_processor_notifier_spy    pdxch_proc_notifier_spy;
  dl_processor->connect(downlink_proc_notifier_spy, pdxch_proc_notifier_spy);
  downlink_processor_baseband& dl_proc_baseband = dl_processor->get_baseband();
  lower_phy_cfo_controller&    cfo_control      = dl_processor->get_cfo_control();

  // Expected compensation phase: it is zero at the first timestamp and it follows the CFO from the last reference.
  constexpr double           cfo1_Hz   = 1234.5;
  constexpr double           cfo2_Hz   = -567.8;
  double                     cfo_Hz    = cfo1_Hz;
  baseband_gateway_timestamp ref_ts    = 0;
  double                     ref_phase = 0;

  // Processes the slots of a subframe and asserts the phase of every output sample.
  auto process_subframe = [&](baseband_gateway_timestamp timestamp) {
    for (unsigned i_slot = 0; i_slot != nof_slots_per_subframe; ++i_slot) {
      pdxch_proc_spy->clear();
      downlink_processor_baseband::processing_result result = dl_proc_baseband.process(timestamp);
      ASSERT_TRUE(result.buffer);
      ASSERT_EQ(pdxch_proc_spy->get_baseband_entries().size(), 1);
      const baseband_gateway_buffer_reader& input  = pdxch_proc_spy->get_baseband_entries().back().samples;
      const baseband_gateway_buffer_reader& output = result.buffer->get_reader();
      ASSERT_EQ(input.get_nof_samples(), output.get_nof_samples());

      for (unsigned i_port = 0; i_port != input.get_nof_channels(); ++i_port) {
        span<const ci16_t> in  = input[i_port];
        span<const ci16_t> out = output[i_port];
        for (unsigned i_sample = 0; i_sample != in.size(); ++i_sample) {
          cf_t in_sample = to_cf(in[i_sample]);
          if ((std::abs(in_sample) < min_magnitude) || (std::abs(in_sample) > max_magnitude)) {
            continue;
          }
          double phase = std::arg(to_cf(out[i_sample]) * std::conj(in_sample));
          double expected =
              ref_phase + TWOPI * cfo_Hz * static_cast<double>(timestamp + i_sample - ref_ts) / srate.to_Hz<double>();
          double error = std::remainder(phase - expected, TWOPI);
          ASSERT_LT(std::abs(error), max_phase_error)
              << fmt::format("Timestamp {}, port {}, phase error {} rad.", timestamp + i_sample, i_port, error);
        }
      }
      timestamp += result.buffer->get_nof_samples();
    }
  };

  unsigned nof_samples_subframe = srate.to_kHz();

  // The first subframe uses the first CFO.
  cfo_control.schedule_cfo_command({}, cfo1_Hz);
  ASSERT_NO_FATAL_FAILURE(process_subframe(0));

  // The second subframe is skipped. The third one uses the second CFO and starts with the phase advanced through the
  // skipped subframe with the first CFO.
  baseband_gateway_timestamp resume_ts = 2 * nof_samples_subframe;
  ref_phase += TWOPI * cfo1_Hz * static_cast<double>(resume_ts - ref_ts) / srate.to_Hz<double>();
  ref_ts = resume_ts;
  cfo_Hz = cfo2_Hz;
  cfo_control.schedule_cfo_command({}, cfo2_Hz);
  ASSERT_NO_FATAL_FAILURE(process_subframe(resume_ts));
}

// Creates test suite that combines all possible parameters.
INSTANTIATE_TEST_SUITE_P(
    LowerPhyDownlinkProcessor,
    LowerPhyDownlinkProcessorFixture,
    ::testing::Combine(::testing::Values(1, 4),
                       ::testing::Values(sampling_rate::from_MHz(7.68)),
                       ::testing::Values(std::make_tuple(subcarrier_spacing::kHz15, cyclic_prefix::NORMAL),
                                         std::make_tuple(subcarrier_spacing::kHz30, cyclic_prefix::NORMAL),
                                         std::make_tuple(subcarrier_spacing::kHz60, cyclic_prefix::EXTENDED))));

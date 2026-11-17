// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/phy/support/support_factories.h"
#include "ocudu/phy/upper/channel_processors/prach/factories.h"
#include "ocudu/phy/upper/channel_processors/prach/prach_detector.h"
#include "ocudu/phy/upper/channel_processors/prach/prach_generator.h"
#include "ocudu/ran/prach/prach_constants.h"
#include "ocudu/ran/prach/prach_preamble_information.h"
#include <cmath>
#include <gtest/gtest.h>

using namespace ocudu;

namespace {

constexpr prach_format_type        format                = prach_format_type::A1;
constexpr prach_subcarrier_spacing ra_scs                = prach_subcarrier_spacing::kHz15;
constexpr unsigned                 zero_correlation_zone = 0;
constexpr unsigned                 nof_td_occasions      = 3;

/// Writes a preamble into a single time-domain occasion of the buffer.
void fill_occasion(prach_buffer& buffer, unsigned i_td_occasion, unsigned preamble_index)
{
  std::unique_ptr<prach_generator> generator = create_prach_generator_factory_sw()->create();
  prach_generator::configuration   generator_config;
  generator_config.format                = format;
  generator_config.root_sequence_index   = 0;
  generator_config.preamble_index        = preamble_index;
  generator_config.restricted_set        = restricted_set_config::UNRESTRICTED;
  generator_config.zero_correlation_zone = zero_correlation_zone;

  span<const cf_t> sequence    = generator->generate(generator_config);
  unsigned         nof_symbols = get_prach_preamble_short_info(format, ra_scs, false).nof_symbols;
  for (unsigned i_symbol = 0; i_symbol != nof_symbols; ++i_symbol) {
    span<cbf16_t> symbol = buffer.get_symbol(0, i_td_occasion, 0, i_symbol);
    for (unsigned i_re = 0; i_re != sequence.size(); ++i_re) {
      symbol[i_re] = to_cbf16(sequence[i_re]);
    }
  }
}

prach_detector::configuration make_config(unsigned td_occasion)
{
  prach_detector::configuration config;
  config.root_sequence_index   = 0;
  config.format                = format;
  config.restricted_set        = restricted_set_config::UNRESTRICTED;
  config.zero_correlation_zone = zero_correlation_zone;
  config.start_preamble_index  = 0;
  config.nof_preamble_indices  = 64;
  config.ra_scs                = ra_scs;
  config.nof_rx_ports          = 1;
  config.slot                  = slot_point(0, 0, 0);
  config.td_occasion           = td_occasion;
  return config;
}

std::shared_ptr<prach_detector_factory> create_factory()
{
  return create_prach_detector_factory_sw(create_dft_processor_factory_generic(), create_prach_generator_factory_sw());
}

} // namespace

TEST(prach_detector_td_occasion, detects_the_preamble_in_its_own_occasion_only)
{
  std::shared_ptr<prach_detector_factory> factory = create_factory();
  ASSERT_NE(factory, nullptr);
  std::unique_ptr<prach_detector> detector = factory->create();
  ASSERT_NE(detector, nullptr);

  std::unique_ptr<prach_buffer> buffer = create_prach_buffer_short(1, nof_td_occasions, 1);
  ASSERT_NE(buffer, nullptr);
  // Different preambles in occasions 0 and 2, and nothing in occasion 1.
  fill_occasion(*buffer, 0, 11);
  fill_occasion(*buffer, 2, 5);

  prach_detection_result result_0 = detector->detect(*buffer, make_config(0));
  ASSERT_EQ(result_0.preambles.size(), 1U);
  EXPECT_EQ(result_0.preambles.front().preamble_index, 11U);

  prach_detection_result result_2 = detector->detect(*buffer, make_config(2));
  ASSERT_EQ(result_2.preambles.size(), 1U);
  EXPECT_EQ(result_2.preambles.front().preamble_index, 5U);

  EXPECT_TRUE(detector->detect(*buffer, make_config(1)).preambles.empty());
}

TEST(prach_detector_td_occasion, validator_rejects_an_occasion_out_of_range)
{
  std::shared_ptr<prach_detector_factory> factory = create_factory();
  ASSERT_NE(factory, nullptr);
  std::unique_ptr<prach_detector_validator> validator = factory->create_validator();
  ASSERT_NE(validator, nullptr);

  EXPECT_TRUE(validator->is_valid(make_config(prach_constants::MAX_NOF_PRACH_TD_OCCASIONS - 1)).has_value());
  EXPECT_FALSE(validator->is_valid(make_config(prach_constants::MAX_NOF_PRACH_TD_OCCASIONS)).has_value());
}

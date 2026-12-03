// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// \brief Tests the PDSCH block processor on ranges of resource elements against the whole codeword.

#include "compare_sequences.h"
#include "pdsch_processor_helpers.h"
#include "ocudu/phy/upper/channel_coding/ldpc/ldpc_segmenter_buffer.h"
#include "ocudu/phy/upper/channel_processors/pdsch/factories.h"
#include "ocudu/ran/sch/sch_segmentation.h"
#include <gtest/gtest.h>
#include <random>

using namespace ocudu;

namespace {

/// Number of resource elements of the transmission.
constexpr unsigned nof_re = 7001;
/// Number of random resource element ranges tested per configuration.
constexpr unsigned nof_ranges = 50;

std::mt19937 rgen(5678);

/// Test parameters: modulation, number of layers and target code rate.
using test_params = std::tuple<modulation_scheme, unsigned, float>;

class PdschBlockProcessorFixture : public ::testing::TestWithParam<test_params>
{
protected:
  void SetUp() override
  {
    auto [modulation, nof_layers_, code_rate] = GetParam();
    nof_layers                                = nof_layers_;

    std::shared_ptr<crc_calculator_factory> crc_factory = create_crc_calculator_factory_sw("auto");
    report_fatal_error_if_not(crc_factory, "Invalid CRC factory.");

    std::shared_ptr<ldpc_encoder_factory> encoder_factory = create_ldpc_encoder_factory_sw("auto");
    report_fatal_error_if_not(encoder_factory, "Invalid LDPC encoder factory.");

    std::shared_ptr<ldpc_rate_matcher_factory> rm_factory = create_ldpc_rate_matcher_factory_sw();
    report_fatal_error_if_not(rm_factory, "Invalid rate matcher factory.");

    std::shared_ptr<ldpc_segmenter_tx_factory> segmenter_factory = create_ldpc_segmenter_tx_factory_sw(crc_factory);
    report_fatal_error_if_not(segmenter_factory, "Invalid segmenter factory.");

    std::shared_ptr<pseudo_random_generator_factory> prg_factory = create_pseudo_random_generator_sw_factory();
    report_fatal_error_if_not(prg_factory, "Invalid pseudo-random generator factory.");

    std::shared_ptr<modulation_mapper_factory> modulator_factory = create_modulation_mapper_factory();
    report_fatal_error_if_not(modulator_factory, "Invalid modulation mapper factory.");

    std::shared_ptr<pdsch_block_processor_factory> block_processor_factory =
        create_pdsch_block_processor_factory_sw(encoder_factory, rm_factory, prg_factory, modulator_factory);
    report_fatal_error_if_not(block_processor_factory, "Invalid block processor factory.");

    block_processor = block_processor_factory->create();
    segmenter       = segmenter_factory->create();
    report_fatal_error_if_not(block_processor && segmenter, "Invalid block processor or segmenter.");

    // Transport block size for the target code rate.
    unsigned nof_bits = nof_re * nof_layers * get_bits_per_symbol(modulation);
    data.resize(static_cast<unsigned>(nof_bits * code_rate) / 8);
    std::uniform_int_distribution<unsigned> dist(0, 255);
    std::generate(data.begin(), data.end(), [&dist]() { return static_cast<uint8_t>(dist(rgen)); });

    ldpc_base_graph_type base_graph = get_ldpc_base_graph(code_rate, units::bytes(data.size()).to_bits());

    segment_buffer = &segmenter->new_transmission({.transport_block_size = units::bytes(data.size()),
                                                   .base_graph           = base_graph,
                                                   .rv                   = 0,
                                                   .mod                  = modulation,
                                                   .Nref                 = 0,
                                                   .nof_layers           = nof_layers,
                                                   .nof_ch_symbols       = nof_layers * nof_re});

    config = {.rnti            = to_rnti(0x1234),
              .modulation      = modulation,
              .rv              = 0,
              .n_id            = 1,
              .scrambling_id   = 1,
              .ldpc_base_graph = base_graph,
              .nof_re_pdsch    = nof_re,
              .Nref            = units::bits(0),
              .nof_layers      = nof_layers};
  }

  /// Gets the symbols of a range of resource elements, popping blocks of random size.
  std::vector<ci8_t> get_symbols(interval<unsigned> re_range)
  {
    pdsch_block_processor::batch_configuration batch_config =
        pdsch_codeblock_re_map(nof_re, nof_layers, segment_buffer->get_nof_codeblocks())
            .get_batch_configuration(re_range);

    resource_grid_mapper::symbol_buffer& buffer =
        block_processor->configure_new_transmission(data, 1, config, *segment_buffer, batch_config);

    std::vector<ci8_t> symbols;
    while (!buffer.empty()) {
      unsigned max_block_size = buffer.get_max_block_size();
      EXPECT_GT(max_block_size, 0);
      EXPECT_EQ(max_block_size % nof_layers, 0);

      std::uniform_int_distribution<unsigned> dist(1, max_block_size / nof_layers);
      span<const ci8_t>                       block = buffer.pop_symbols(dist(rgen) * nof_layers);
      symbols.insert(symbols.end(), block.begin(), block.end());
    }
    EXPECT_EQ(buffer.get_max_block_size(), 0);
    return symbols;
  }

  std::unique_ptr<pdsch_block_processor> block_processor;
  std::unique_ptr<ldpc_segmenter_tx>     segmenter;
  const ldpc_segmenter_buffer*           segment_buffer = nullptr;
  pdsch_block_processor::configuration   config;
  std::vector<uint8_t>                   data;
  unsigned                               nof_layers;
};

} // namespace

// Checks that any random range of resource elements delivers the same symbols as the whole codeword.
TEST_P(PdschBlockProcessorFixture, RandomResourceElementRanges)
{
  // Gets the full codeword.
  std::vector<ci8_t> codeword = get_symbols({0, nof_re});
  ASSERT_EQ(codeword.size(), nof_re * nof_layers);

  std::uniform_int_distribution<unsigned> dist_re(0, nof_re - 1);
  for (unsigned i_range = 0; i_range != nof_ranges; ++i_range) {
    unsigned re_a = dist_re(rgen);
    unsigned re_b = dist_re(rgen);
    // Include single resource element ranges.
    interval<unsigned> re_range(std::min(re_a, re_b), std::max(re_a, re_b) + 1);

    std::vector<ci8_t> symbols = get_symbols(re_range);
    ASSERT_EQ(symbols.size(), re_range.length() * nof_layers) << fmt::format("re_range={}", re_range);

    error_type<std::string> result = compare_sequences(
        span<const ci8_t>(symbols),
        span<const ci8_t>(codeword).subspan(re_range.start() * nof_layers, re_range.length() * nof_layers));
    ASSERT_TRUE(result.has_value()) << fmt::format("re_range={}\n", re_range) << result.error();
  }
}

INSTANTIATE_TEST_SUITE_P(PdschBlockProcessor,
                         PdschBlockProcessorFixture,
                         ::testing::Combine(::testing::Values(modulation_scheme::QPSK, modulation_scheme::QAM1024),
                                            ::testing::Values(1, 2, 3, 4),
                                            ::testing::Values(0.2F, 0.85F)));

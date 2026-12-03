// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "pdsch_processor_helpers.h"
#include "ocudu/phy/upper/channel_coding/channel_coding_factories.h"
#include "ocudu/phy/upper/channel_coding/ldpc/ldpc_segmenter_buffer.h"
#include "ocudu/ran/precoding/precoding_codebooks.h"
#include <gtest/gtest.h>
#include <random>

using namespace ocudu;

namespace {

std::mt19937 rgen(1234);

/// Sets random weights for the given layers on the given beams. The other weights are left unchanged.
void set_random_weights(precoding_weight_matrix& mimo, interval<unsigned> layers, const pdsch_beam_mask& beams)
{
  std::uniform_real_distribution<float> dist(-1.0F, 1.0F);
  for (unsigned i_layer = layers.start(), i_layer_end = layers.stop(); i_layer != i_layer_end; ++i_layer) {
    for (unsigned i_beam = 0, i_beam_end = beams.size(); i_beam != i_beam_end; ++i_beam) {
      if (beams.test(i_beam)) {
        float real = dist(rgen);
        float imag = dist(rgen);
        mimo.set_coefficient({real, imag}, i_layer, i_beam);
      }
    }
  }
}

/// Creates a precoding matrix with random weights for all the layers on the given beams, and zero weights elsewhere.
precoding_weight_matrix make_random_matrix(unsigned nof_layers, const pdsch_beam_mask& beams)
{
  precoding_weight_matrix mimo(nof_layers, beams.size());
  set_random_weights(mimo, {0, nof_layers}, beams);
  return mimo;
}

/// \brief Creates a two-codeword precoding matrix.
///
/// The layers of each codeword have random weights on the codeword beams and zero weights elsewhere. The first codeword
/// takes the first \f$\lfloor \nu / 2 \rfloor\f$ layers, as per TS38.211 Table 7.3.1.3-1.
precoding_weight_matrix
make_random_matrix(unsigned nof_layers, const pdsch_beam_mask& beams_cw0, const pdsch_beam_mask& beams_cw1)
{
  ocudu_assert(beams_cw0.size() == beams_cw1.size(), "The codeword beam masks must have the same size.");
  unsigned nof_layers_cw0 = nof_layers / 2;

  precoding_weight_matrix mimo(nof_layers, beams_cw0.size());
  set_random_weights(mimo, {0, nof_layers_cw0}, beams_cw0);
  set_random_weights(mimo, {nof_layers_cw0, nof_layers}, beams_cw1);
  return mimo;
}

pdsch_beam_mask make_mask(unsigned nof_beams, std::initializer_list<unsigned> set)
{
  pdsch_beam_mask mask(nof_beams);
  for (unsigned i : set) {
    mask.set(i);
  }
  return mask;
}

precoding_beam_list make_beams(std::initializer_list<unsigned> ids)
{
  precoding_beam_list beams;
  for (unsigned id : ids) {
    beams.push_back(to_beam_id(id));
  }
  return beams;
}

} // namespace

// Tests pdsch_get_codeword_layers() with one and two codewords.
TEST(PdschProcessorHelpers, CodewordLayers)
{
  ASSERT_EQ(pdsch_get_codeword_layers(1, 0), interval<unsigned>(0, 1));
  ASSERT_EQ(pdsch_get_codeword_layers(4, 0), interval<unsigned>(0, 4));
  ASSERT_EQ(pdsch_get_codeword_layers(5, 0), interval<unsigned>(0, 2));
  ASSERT_EQ(pdsch_get_codeword_layers(5, 1), interval<unsigned>(2, 5));
  ASSERT_EQ(pdsch_get_codeword_layers(8, 0), interval<unsigned>(0, 4));
  ASSERT_EQ(pdsch_get_codeword_layers(8, 1), interval<unsigned>(4, 8));
}

// Tests pdsch_codewords_overlap() and pdsch_extract_codeword_precoding() with identity precoding matrices.
TEST(PdschProcessorHelpers, IdentityIsBlockDiagonal)
{
  for (unsigned nof_layers : {5, 6, 7, 8}) {
    precoding_beamforming_configuration precoding =
        precoding_beamforming_configuration::make_wideband(make_identity(nof_layers));
    ASSERT_FALSE(pdsch_codewords_overlap(precoding, 2));

    // Each codeword keeps its own diagonal block, with the beams of its layers.
    const precoding_weight_matrix& mimo = precoding.get_prg(0).mimo;
    for (unsigned i_cw = 0; i_cw != 2; ++i_cw) {
      interval<unsigned>                  layers       = pdsch_get_codeword_layers(nof_layers, i_cw);
      precoding_beamforming_configuration cw_precoding = pdsch_extract_codeword_precoding(precoding, 2, i_cw);
      ASSERT_EQ(cw_precoding.get_nof_layers(), layers.length());
      ASSERT_EQ(cw_precoding.get_nof_beams(), layers.length());
      for (unsigned i_layer = 0; i_layer != layers.length(); ++i_layer) {
        ASSERT_EQ(cw_precoding.get_prg(0).beams[i_layer], to_beam_id(layers.start() + i_layer));
        for (unsigned i_beam = 0; i_beam != layers.length(); ++i_beam) {
          ASSERT_EQ(cw_precoding.get_prg(0).mimo.get_coefficient(i_layer, i_beam),
                    mimo.get_coefficient(layers.start() + i_layer, layers.start() + i_beam));
        }
      }
    }
  }
}

// Tests pdsch_codewords_overlap() and pdsch_extract_codeword_precoding() with a single codeword.
TEST(PdschProcessorHelpers, SingleCodewordUnchanged)
{
  precoding_weight_matrix             mimo      = make_random_matrix(3, make_mask(4, {0, 1, 2, 3}));
  precoding_beamforming_configuration precoding = precoding_beamforming_configuration::make_wideband(mimo);
  ASSERT_FALSE(pdsch_codewords_overlap(precoding, 1));
  ASSERT_EQ(pdsch_extract_codeword_precoding(precoding, 1, 0), precoding);
}

// Tests pdsch_get_codeword_beams(), pdsch_codewords_overlap() and pdsch_extract_codeword_precoding() with codewords on
// interleaved beams.
TEST(PdschProcessorHelpers, DisjointInterleavedBeams)
{
  // CW0 (layers 0, 1) on beams {0, 2, 4}; CW1 (layers 2, 3, 4) on beams {1, 3, 5}; beam 6 unused.
  pdsch_beam_mask                     beams_cw0 = make_mask(7, {0, 2, 4});
  pdsch_beam_mask                     beams_cw1 = make_mask(7, {1, 3, 5});
  precoding_weight_matrix             mimo      = make_random_matrix(5, beams_cw0, beams_cw1);
  precoding_beam_list                 beam_list = make_beams({10, 11, 12, 13, 14, 15, 16});
  precoding_beamforming_configuration precoding = precoding_beamforming_configuration::make_wideband(mimo, beam_list);

  ASSERT_EQ(pdsch_get_codeword_beams(precoding, 0), beams_cw0);
  ASSERT_EQ(pdsch_get_codeword_beams(precoding, 1), beams_cw1);
  ASSERT_FALSE(pdsch_codewords_overlap(precoding, 2));

  precoding_beamforming_configuration cw0 = pdsch_extract_codeword_precoding(precoding, 2, 0);
  ASSERT_EQ(cw0.get_nof_layers(), 2);
  ASSERT_EQ(cw0.get_nof_beams(), 3);
  ASSERT_EQ(cw0.get_prg(0).beams, make_beams({10, 12, 14}));
  ASSERT_EQ(cw0.get_prg(0).mimo.get_coefficient(1, 2), mimo.get_coefficient(1, 4));

  precoding_beamforming_configuration cw1 = pdsch_extract_codeword_precoding(precoding, 2, 1);
  ASSERT_EQ(cw1.get_nof_layers(), 3);
  ASSERT_EQ(cw1.get_nof_beams(), 3);
  ASSERT_EQ(cw1.get_prg(0).beams, make_beams({11, 13, 15}));
  ASSERT_EQ(cw1.get_prg(0).mimo.get_coefficient(0, 0), mimo.get_coefficient(2, 1));
  ASSERT_EQ(cw1.get_prg(0).mimo.get_coefficient(2, 2), mimo.get_coefficient(4, 5));
}

// Tests pdsch_codewords_overlap() with codewords that share a beam.
TEST(PdschProcessorHelpers, SharedBeamOverlaps)
{
  precoding_weight_matrix mimo = make_random_matrix(5, make_mask(8, {0, 1, 2, 3}), make_mask(8, {3, 4, 5, 6, 7}));
  ASSERT_TRUE(pdsch_codewords_overlap(precoding_beamforming_configuration::make_wideband(mimo), 2));
}

// Tests pdsch_codewords_overlap() with a dense precoding matrix.
TEST(PdschProcessorHelpers, DenseOverlaps)
{
  precoding_weight_matrix mimo = make_random_matrix(8, make_mask(8, {0, 1, 2, 3, 4, 5, 6, 7}));
  ASSERT_TRUE(pdsch_codewords_overlap(precoding_beamforming_configuration::make_wideband(mimo), 2));
}

// Tests pdsch_codewords_overlap() with codewords that share a beam in the second PRG only.
TEST(PdschProcessorHelpers, OverlapInSecondPrg)
{
  // PRG 0 is block-diagonal; PRG 1 maps a CW1 layer onto a CW0 beam.
  precoding_beamforming_configuration precoding(5, 8, 2, 4);
  precoding.set_prg({.mimo  = make_random_matrix(5, make_mask(8, {0, 1, 2, 3}), make_mask(8, {4, 5, 6, 7})),
                     .beams = make_beams({0, 1, 2, 3, 4, 5, 6, 7})},
                    0);
  precoding.set_prg({.mimo  = make_random_matrix(5, make_mask(8, {0, 1, 2, 3}), make_mask(8, {0, 4, 5, 6, 7})),
                     .beams = make_beams({0, 1, 2, 3, 4, 5, 6, 7})},
                    1);
  ASSERT_TRUE(pdsch_codewords_overlap(precoding, 2));
}

// Tests pdsch_scale_codeword_layers() with two codewords.
TEST(PdschProcessorHelpers, ScaleCodewordLayers)
{
  precoding_weight_matrix             mimo      = make_random_matrix(5, make_mask(8, {0, 1, 2, 3, 4, 5, 6, 7}));
  precoding_beamforming_configuration precoding = precoding_beamforming_configuration::make_wideband(mimo);

  std::array<float, 2> scaling = {0.5F, 3.0F};
  pdsch_scale_codeword_layers(precoding, scaling);

  for (unsigned i_layer = 0; i_layer != 5; ++i_layer) {
    float scale = (i_layer < 2) ? scaling[0] : scaling[1];
    for (unsigned i_beam = 0; i_beam != 8; ++i_beam) {
      ASSERT_EQ(precoding.get_prg(0).mimo.get_coefficient(i_layer, i_beam),
                mimo.get_coefficient(i_layer, i_beam) * scale);
    }
  }
}

namespace {
/// \brief Number of resource elements of the transmission in the codeblock map tests.
///
/// It is a prime number, so it is not a multiple of the number of codeblocks and the map has both short and long
/// codeblocks.
constexpr unsigned cb_map_nof_re = 7001;
/// Number of layers of the codeword in the codeblock map tests.
constexpr unsigned cb_map_nof_layers = 4;
/// Modulation of the codeword in the codeblock map tests.
constexpr modulation_scheme cb_map_modulation = modulation_scheme::QAM256;
/// Target code rate of the codeword in the codeblock map tests. It results in about 23 codeblocks.
constexpr float cb_map_code_rate = 0.85F;
/// Number of random resource element ranges in the codeblock map tests.
constexpr unsigned cb_map_nof_ranges = 50;

/// \brief Creates a codeblock map and the number of resource elements of each codeblock.
///
/// The number of resource elements of each codeblock is given by the rate-matched lengths of the LDPC segmenter,
/// which is the reference of the map.
class PdschCodeblockReMapFixture : public ::testing::Test
{
protected:
  void SetUp() override
  {
    // Each test case generates the same random ranges, regardless of the other test cases that run.
    rgen.seed(1234);

    // Create CRC calculator factory.
    std::shared_ptr<crc_calculator_factory> crc_factory = create_crc_calculator_factory_sw("auto");
    report_fatal_error_if_not(crc_factory, "Invalid CRC calculator factory.");

    // Create LDPC segmenter factory.
    std::shared_ptr<ldpc_segmenter_tx_factory> segmenter_factory = create_ldpc_segmenter_tx_factory_sw(crc_factory);
    report_fatal_error_if_not(segmenter_factory, "Invalid LDPC segmenter factory.");

    std::unique_ptr<ldpc_segmenter_tx> segmenter = segmenter_factory->create();
    report_fatal_error_if_not(segmenter, "Invalid LDPC segmenter.");

    // Segment a transport block with the size for the target code rate.
    unsigned     nof_cw_symbols = cb_map_nof_re * cb_map_nof_layers;
    units::bytes tbs(static_cast<unsigned>(nof_cw_symbols * get_bits_per_symbol(cb_map_modulation) * cb_map_code_rate) /
                     8);
    const ldpc_segmenter_buffer& segment_buffer =
        segmenter->new_transmission({.transport_block_size = tbs,
                                     .base_graph           = get_ldpc_base_graph(cb_map_code_rate, tbs.to_bits()),
                                     .rv                   = 0,
                                     .mod                  = cb_map_modulation,
                                     .Nref                 = 0,
                                     .nof_layers           = cb_map_nof_layers,
                                     .nof_ch_symbols       = nof_cw_symbols});

    // Number of resource elements of each codeblock.
    for (unsigned i_cb = 0, nof_cb = segment_buffer.get_nof_codeblocks(); i_cb != nof_cb; ++i_cb) {
      cb_nof_re.push_back(segment_buffer.get_rm_length(i_cb) /
                          (cb_map_nof_layers * get_bits_per_symbol(cb_map_modulation)));
    }

    cb_map = pdsch_codeblock_re_map(cb_map_nof_re, cb_map_nof_layers, cb_nof_re.size());
  }

  /// Number of resource elements of each codeblock, from the LDPC segmenter.
  std::vector<unsigned> cb_nof_re;
  /// Codeblock map under test.
  pdsch_codeblock_re_map cb_map;
};

} // namespace

// Tests pdsch_codeblock_re_map::get_offset(), get_codeblock() and get_batch_configuration() for whole codeblocks,
// against the codeblock lengths of the LDPC segmenter.
TEST_F(PdschCodeblockReMapFixture, CodeblockMap)
{
  unsigned nof_cb = cb_nof_re.size();
  ASSERT_GT(nof_cb, 1);
  ASSERT_EQ(cb_map.get_nof_codeblocks(), nof_cb);
  ASSERT_EQ(cb_map.get_offset(nof_cb), cb_map_nof_re);

  unsigned offset = 0;
  for (unsigned i_cb = 0; i_cb != nof_cb; ++i_cb) {
    ASSERT_EQ(cb_map.get_offset(i_cb), offset) << "i_cb=" << i_cb;
    ASSERT_EQ(cb_map.get_codeblock(offset), i_cb);
    ASSERT_EQ(cb_map.get_codeblock(offset + cb_nof_re[i_cb] - 1), i_cb);

    pdsch_block_processor::batch_configuration batch = cb_map.get_batch_configuration(i_cb, 1);
    ASSERT_EQ(batch.first_cb, i_cb);
    ASSERT_EQ(batch.nof_cb, 1);
    ASSERT_EQ(batch.nof_discarded_modulation_symbols, 0);
    ASSERT_EQ(batch.nof_modulation_symbols, cb_nof_re[i_cb] * cb_map_nof_layers);

    offset += cb_nof_re[i_cb];
  }
}

// Tests pdsch_codeblock_re_map::get_batch_configuration() and get_re_range() for random ranges of resource elements.
TEST_F(PdschCodeblockReMapFixture, ResourceElementRanges)
{
  std::uniform_int_distribution<unsigned> dist_re(0, cb_map_nof_re - 1);
  for (unsigned i_range = 0; i_range != cb_map_nof_ranges; ++i_range) {
    unsigned re_a = dist_re(rgen);
    unsigned re_b = dist_re(rgen);
    // Include single resource element ranges.
    interval<unsigned> re_range(std::min(re_a, re_b), std::max(re_a, re_b) + 1);

    pdsch_block_processor::batch_configuration batch = cb_map.get_batch_configuration(re_range);
    ASSERT_EQ(batch.first_cb, cb_map.get_codeblock(re_range.start())) << fmt::format("re_range={}", re_range);
    ASSERT_EQ(batch.first_cb + batch.nof_cb - 1, cb_map.get_codeblock(re_range.stop() - 1))
        << fmt::format("re_range={}", re_range);
    ASSERT_EQ(batch.nof_discarded_modulation_symbols,
              (re_range.start() - cb_map.get_offset(batch.first_cb)) * cb_map_nof_layers)
        << fmt::format("re_range={}", re_range);
    ASSERT_EQ(batch.nof_modulation_symbols, re_range.length() * cb_map_nof_layers)
        << fmt::format("re_range={}", re_range);
    ASSERT_EQ(cb_map.get_re_range(batch), re_range) << fmt::format("re_range={}", re_range);
  }
}

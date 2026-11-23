// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// \brief PUSCH decoder unit test.
///
/// Checks how the PUSCH decoder handles the receive buffer soft bits when no codeblock decoder is available.

#include "pusch_decoder_impl.h"
#include "pusch_decoder_notifier_spy.h"
#include "rx_buffer_test_doubles.h"
#include "ocudu/phy/upper/channel_coding/channel_coding_factories.h"
#include "ocudu/phy/upper/unique_rx_buffer.h"
#include "ocudu/ran/sch/sch_segmentation.h"
#include <algorithm>
#include <gtest/gtest.h>

using namespace ocudu;

namespace {

/// Transport block size in bytes. It results in two codeblocks with base graph 2.
constexpr units::bytes tbs = units::bytes(600);
/// LDPC base graph.
constexpr ldpc_base_graph_type base_graph = ldpc_base_graph_type::BG2;
/// Number of PRBs used for sizing the decoder soft bit buffer.
constexpr unsigned nof_prb = 52;
/// Number of codeword soft bits.
constexpr unsigned nof_codeword_bits = 12000;
/// Soft bit value left in the buffer by a previous transport block.
constexpr log_likelihood_ratio stale_llr = log_likelihood_ratio(10);

/// Creates CRC calculators for the shared channel.
template <typename CrcSet>
CrcSet create_crcs(crc_calculator_factory& crc_factory)
{
  CrcSet crcs;
  crcs.crc16  = crc_factory.create(crc_generator_poly::CRC16);
  crcs.crc24A = crc_factory.create(crc_generator_poly::CRC24A);
  crcs.crc24B = crc_factory.create(crc_generator_poly::CRC24B);
  return crcs;
}

class PuschDecoderFixture : public ::testing::Test
{
protected:
  void SetUp() override
  {
    std::shared_ptr<crc_calculator_factory> crc_factory = create_crc_calculator_factory_sw("auto");
    ASSERT_NE(crc_factory, nullptr);
    std::shared_ptr<ldpc_decoder_factory> ldpc_dec_factory = create_ldpc_decoder_factory_sw("auto", {});
    ASSERT_NE(ldpc_dec_factory, nullptr);
    std::shared_ptr<ldpc_rate_dematcher_factory> dematcher_factory = create_ldpc_rate_dematcher_factory_sw("auto");
    ASSERT_NE(dematcher_factory, nullptr);
    std::shared_ptr<ldpc_segmenter_rx_factory> segmenter_factory = create_ldpc_segmenter_rx_factory_sw();
    ASSERT_NE(segmenter_factory, nullptr);

    // A pool with a single codeblock decoder.
    std::vector<std::unique_ptr<pusch_codeblock_decoder>> codeblock_decoders(1);
    auto cb_crcs = create_crcs<pusch_codeblock_decoder::sch_crc>(*crc_factory);
    codeblock_decoders[0] =
        std::make_unique<pusch_codeblock_decoder>(dematcher_factory->create(), ldpc_dec_factory->create(), cb_crcs);
    decoder_pool = std::make_shared<pusch_decoder_impl::codeblock_decoder_pool>(codeblock_decoders);

    decoder = std::make_unique<pusch_decoder_impl>(segmenter_factory->create(),
                                                   decoder_pool,
                                                   create_crcs<pusch_decoder_impl::sch_crc>(*crc_factory),
                                                   nullptr,
                                                   nof_prb,
                                                   1);

    // Length of a full encoded codeblock, as the decoder sees it. Base graph 2 has rate 1/5.
    static constexpr unsigned bg2_inverse_rate = 5;
    nof_codeblocks                             = compute_nof_codeblocks(tbs.to_bits(), base_graph);
    unsigned lifting_size                      = compute_lifting_size(tbs.to_bits(), base_graph, nof_codeblocks);
    codeblock_size = bg2_inverse_rate * compute_codeblock_size(base_graph, lifting_size).value();
    rm_buffer      = std::make_unique<rx_buffer_spy>(codeblock_size, nof_codeblocks);
    ASSERT_EQ(nof_codeblocks, 2) << "The test expects two codeblocks.";
  }

  /// Fills the soft bits of all codeblocks with a value from a previous transport block.
  void fill_stale_soft_bits()
  {
    for (unsigned i_cb = 0; i_cb != nof_codeblocks; ++i_cb) {
      span<log_likelihood_ratio> soft_bits = rm_buffer->get_codeblock_soft_bits(i_cb, codeblock_size);
      std::fill(soft_bits.begin(), soft_bits.end(), stale_llr);
    }
  }

  /// Decodes a transmission while all the codeblock decoders are in use.
  void decode_without_codeblock_decoders()
  {
    // Take the only codeblock decoder, so the PUSCH decoder cannot get one.
    auto busy_decoder = decoder_pool->get();
    ASSERT_TRUE(busy_decoder);

    pusch_decoder::configuration cfg;
    cfg.base_graph          = base_graph;
    cfg.rv                  = 0;
    cfg.mod                 = modulation_scheme::QPSK;
    cfg.Nref                = 0;
    cfg.nof_layers          = 1;
    cfg.nof_ldpc_iterations = 6;
    cfg.use_early_stop      = true;
    cfg.last_repetition     = true;

    std::vector<uint8_t>              transport_block(tbs.value());
    std::vector<log_likelihood_ratio> llrs(nof_codeword_bits, log_likelihood_ratio(1));

    rm_buffer->try_lock();
    pusch_decoder_buffer& decoder_buffer =
        decoder->new_data(transport_block, unique_rx_buffer(*rm_buffer), notifier, cfg);
    decoder_buffer.on_new_softbits(llrs);
    decoder_buffer.on_end_softbits();
  }

  /// Returns true if all the soft bits of all codeblocks are equal to the given value.
  bool all_soft_bits_equal(log_likelihood_ratio value)
  {
    for (unsigned i_cb = 0; i_cb != nof_codeblocks; ++i_cb) {
      span<const log_likelihood_ratio> soft_bits = rm_buffer->get_codeblock_soft_bits(i_cb, codeblock_size);
      if (!std::all_of(
              soft_bits.begin(), soft_bits.end(), [value](log_likelihood_ratio llr) { return llr == value; })) {
        return false;
      }
    }
    return true;
  }

  std::shared_ptr<pusch_decoder_impl::codeblock_decoder_pool> decoder_pool;
  std::unique_ptr<pusch_decoder_impl>                         decoder;
  pusch_decoder_notifier_spy                                  notifier;
  std::unique_ptr<rx_buffer_spy>                              rm_buffer;
  unsigned                                                    nof_codeblocks = 0;
  unsigned                                                    codeblock_size = 0;
};

} // namespace

// A new transmission that cannot be rate matched clears the soft bits of the previous transport block.
TEST_F(PuschDecoderFixture, new_data_without_codeblock_decoder_clears_soft_bits)
{
  fill_stale_soft_bits();
  rm_buffer->set_new_data(true);

  decode_without_codeblock_decoders();

  ASSERT_EQ(notifier.get_entries().size(), 1);
  ASSERT_FALSE(notifier.get_entries().front().tb_crc_ok);
  ASSERT_FALSE(rm_buffer->is_locked());
  ASSERT_TRUE(all_soft_bits_equal(log_likelihood_ratio(0)))
      << "The soft bits of a new transmission still hold a previous transport block.";
}

// A retransmission that cannot be rate matched keeps the soft bits of its own transport block.
TEST_F(PuschDecoderFixture, retransmission_without_codeblock_decoder_keeps_soft_bits)
{
  fill_stale_soft_bits();
  rm_buffer->set_new_data(false);

  decode_without_codeblock_decoders();

  ASSERT_EQ(notifier.get_entries().size(), 1);
  ASSERT_FALSE(notifier.get_entries().front().tb_crc_ok);
  ASSERT_FALSE(rm_buffer->is_locked());
  ASSERT_TRUE(all_soft_bits_equal(stale_llr)) << "The soft bits of a retransmission were modified.";
}

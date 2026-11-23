// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu_test_requirements.h"
#include "ocudu/adt/format.h"
#include "ocudu/fapi/p7/builders/ul_pucch_pdu_builder.h"
#include "ocudu/support/units.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

TEST(ul_pucch_pdu_builder_test, ue_specific_parameters_are_stored)
{
  rnti_t               rnti = to_rnti(0x4601);
  ul_pucch_pdu         pdu;
  ul_pucch_pdu_builder builder(pdu);

  builder.set_ue_specific_parameters(rnti);

  EXPECT_EQ(rnti, pdu.rnti);
  EXPECT_EQ(0, pdu.handle);
}

TEST(ul_pucch_pdu_builder_test, bwp_parameters_are_stored)
{
  static constexpr subcarrier_spacing scs = subcarrier_spacing::kHz60;
  static constexpr cyclic_prefix      cp  = cyclic_prefix::EXTENDED;

  crb_interval         bwp = {34, 86};
  ul_pucch_pdu         pdu;
  ul_pucch_pdu_builder builder(pdu);

  builder.set_bwp_parameters(bwp, scs, cp);

  EXPECT_EQ(bwp, pdu.bwp);
  EXPECT_EQ(scs, pdu.scs);
  EXPECT_EQ(cp, pdu.cp);
}

TEST(ul_pucch_pdu_builder_test, frequency_allocation_parameters_are_stored)
{
  prb_interval         prbs = {8, 10};
  ul_pucch_pdu         pdu;
  ul_pucch_pdu_builder builder(pdu);

  builder.set_frequency_allocation_parameters(prbs);

  EXPECT_EQ(prbs, pdu.prbs);
}

TEST(ul_pucch_pdu_builder_test, time_allocation_parameters_are_stored)
{
  ofdm_symbol_range    symbols = {4, 6};
  ul_pucch_pdu         pdu;
  ul_pucch_pdu_builder builder(pdu);

  builder.set_time_allocation_parameters(symbols);

  EXPECT_EQ(symbols, pdu.symbols);
}

TEST(ul_pucch_pdu_builder_test, second_hop_prb_enables_frequency_hopping)
{
  static constexpr unsigned second_hop_prb = 100;

  ul_pucch_pdu         pdu;
  ul_pucch_pdu_builder builder(pdu);

  builder.set_hopping_information_parameters(second_hop_prb);

  EXPECT_EQ(second_hop_prb, pdu.second_hop_prb);
}

TEST(ul_pucch_pdu_builder_test, missing_second_hop_prb_disables_frequency_hopping)
{
  ul_pucch_pdu         pdu;
  ul_pucch_pdu_builder builder(pdu);

  builder.set_hopping_information_parameters(100).set_hopping_information_parameters(std::nullopt);

  EXPECT_FALSE(pdu.second_hop_prb.has_value());
}

TEST(ul_pucch_pdu_builder_test, multi_slot_tx_indicator_defaults_to_no_multi_slot)
{
  ul_pucch_pdu pdu;

  EXPECT_EQ(pucch_repetition_tx_slot::no_multi_slot, pdu.multi_slot_tx_indicator);
}

TEST(ul_pucch_pdu_builder_test, multi_slot_tx_indicator_is_stored)
{
  static constexpr pucch_repetition_tx_slot indicator = pucch_repetition_tx_slot::continues;

  ul_pucch_pdu         pdu;
  ul_pucch_pdu_builder builder(pdu);

  builder.set_multi_slot_tx_indicator(indicator);

  EXPECT_EQ(indicator, pdu.multi_slot_tx_indicator);
}

TEST(ul_pucch_pdu_builder_test, format_is_unset_until_a_format_builder_is_requested)
{
  ul_pucch_pdu pdu;

  EXPECT_TRUE(std::holds_alternative<std::monostate>(pdu.format));
}

TEST(ul_pucch_pdu_builder_test, format_0_builder_stores_the_format_0_parameters)
{
  OCUDU_TEST_REQUIREMENTS("DU-PHY-1");

  ul_pucch_pdu_format_0 expected = {
      .nid_pucch_hopping = 200, .initial_cyclic_shift = 7, .sr_present = true, .bit_len_harq = units::bits(2)};
  ul_pucch_pdu         pdu;
  ul_pucch_pdu_builder builder(pdu);

  builder.get_pucch_format_0_builder()
      .set_hopping_parameters(expected.nid_pucch_hopping)
      .set_cyclic_shift_parameters(expected.initial_cyclic_shift)
      .set_payload_parameters(expected.sr_present, expected.bit_len_harq);

  const auto* format = std::get_if<ul_pucch_pdu_format_0>(&pdu.format);
  ASSERT_NE(format, nullptr);
  EXPECT_EQ(expected.nid_pucch_hopping, format->nid_pucch_hopping);
  EXPECT_EQ(expected.initial_cyclic_shift, format->initial_cyclic_shift);
  EXPECT_EQ(expected.sr_present, format->sr_present);
  EXPECT_EQ(expected.bit_len_harq, format->bit_len_harq);
}

TEST(ul_pucch_pdu_builder_test, format_1_builder_stores_the_format_1_parameters)
{
  OCUDU_TEST_REQUIREMENTS("DU-PHY-1");

  ul_pucch_pdu_format_1 expected = {.nid_pucch_hopping     = 200,
                                    .initial_cyclic_shift  = 7,
                                    .time_domain_occ_index = 3,
                                    .sr_present            = true,
                                    .bit_len_harq          = units::bits(2)};
  ul_pucch_pdu          pdu;
  ul_pucch_pdu_builder  builder(pdu);

  builder.get_pucch_format_1_builder()
      .set_hopping_parameters(expected.nid_pucch_hopping)
      .set_cyclic_shift_parameters(expected.initial_cyclic_shift)
      .set_time_domain_parameters(expected.time_domain_occ_index)
      .set_payload_parameters(expected.sr_present, expected.bit_len_harq);

  const auto* format = std::get_if<ul_pucch_pdu_format_1>(&pdu.format);
  ASSERT_NE(format, nullptr);
  EXPECT_EQ(expected.nid_pucch_hopping, format->nid_pucch_hopping);
  EXPECT_EQ(expected.initial_cyclic_shift, format->initial_cyclic_shift);
  EXPECT_EQ(expected.time_domain_occ_index, format->time_domain_occ_index);
  EXPECT_EQ(expected.sr_present, format->sr_present);
  EXPECT_EQ(expected.bit_len_harq, format->bit_len_harq);
}

TEST(ul_pucch_pdu_builder_test, format_2_builder_stores_the_format_2_parameters)
{
  OCUDU_TEST_REQUIREMENTS("DU-PHY-1");

  ul_pucch_pdu_format_2 expected = {.nid_pucch_scrambling       = 500,
                                    .nid0_pucch_dmrs_scrambling = 34567,
                                    .sr_bit_len                 = sr_nof_bits::one,
                                    .csi_part1_bit_length       = units::bits(11),
                                    .bit_len_harq               = units::bits(5)};
  ul_pucch_pdu          pdu;
  ul_pucch_pdu_builder  builder(pdu);

  builder.get_pucch_format_2_builder()
      .set_scrambling_parameters(expected.nid_pucch_scrambling, expected.nid0_pucch_dmrs_scrambling)
      .set_payload_parameters(expected.sr_bit_len, expected.csi_part1_bit_length, expected.bit_len_harq);

  const auto* format = std::get_if<ul_pucch_pdu_format_2>(&pdu.format);
  ASSERT_NE(format, nullptr);
  EXPECT_EQ(expected.nid_pucch_scrambling, format->nid_pucch_scrambling);
  EXPECT_EQ(expected.nid0_pucch_dmrs_scrambling, format->nid0_pucch_dmrs_scrambling);
  EXPECT_EQ(expected.sr_bit_len, format->sr_bit_len);
  EXPECT_EQ(expected.csi_part1_bit_length, format->csi_part1_bit_length);
  EXPECT_EQ(expected.bit_len_harq, format->bit_len_harq);
}

TEST(ul_pucch_pdu_builder_test, format_3_builder_stores_the_format_3_parameters)
{
  OCUDU_TEST_REQUIREMENTS("DU-PHY-1");

  ul_pucch_pdu_format_3 expected = {.pi2_bpsk                   = true,
                                    .nid_pucch_hopping          = 200,
                                    .nid_pucch_scrambling       = 500,
                                    .add_dmrs_flag              = true,
                                    .nid0_pucch_dmrs_scrambling = 34567,
                                    .m0_pucch_dmrs_cyclic_shift = 6,
                                    .sr_bit_len                 = sr_nof_bits::two,
                                    .csi_part1_bit_length       = units::bits(24),
                                    .bit_len_harq               = units::bits(8)};
  ul_pucch_pdu          pdu;
  ul_pucch_pdu_builder  builder(pdu);

  builder.get_pucch_format_3_builder()
      .set_modulation_parameters(expected.pi2_bpsk)
      .set_hopping_parameters(expected.nid_pucch_hopping)
      .set_scrambling_parameters(expected.nid_pucch_scrambling)
      .set_dmrs_parameters(
          expected.add_dmrs_flag, expected.nid0_pucch_dmrs_scrambling, expected.m0_pucch_dmrs_cyclic_shift)
      .set_payload_parameters(expected.sr_bit_len, expected.csi_part1_bit_length, expected.bit_len_harq);

  const auto* format = std::get_if<ul_pucch_pdu_format_3>(&pdu.format);
  ASSERT_NE(format, nullptr);
  EXPECT_EQ(expected.pi2_bpsk, format->pi2_bpsk);
  EXPECT_EQ(expected.nid_pucch_hopping, format->nid_pucch_hopping);
  EXPECT_EQ(expected.nid_pucch_scrambling, format->nid_pucch_scrambling);
  EXPECT_EQ(expected.add_dmrs_flag, format->add_dmrs_flag);
  EXPECT_EQ(expected.nid0_pucch_dmrs_scrambling, format->nid0_pucch_dmrs_scrambling);
  EXPECT_EQ(expected.m0_pucch_dmrs_cyclic_shift, format->m0_pucch_dmrs_cyclic_shift);
  EXPECT_EQ(expected.sr_bit_len, format->sr_bit_len);
  EXPECT_EQ(expected.csi_part1_bit_length, format->csi_part1_bit_length);
  EXPECT_EQ(expected.bit_len_harq, format->bit_len_harq);
}

TEST(ul_pucch_pdu_builder_test, format_4_builder_stores_the_format_4_parameters)
{
  OCUDU_TEST_REQUIREMENTS("DU-PHY-1");

  ul_pucch_pdu_format_4 expected = {.pi2_bpsk                   = true,
                                    .nid_pucch_hopping          = 200,
                                    .nid_pucch_scrambling       = 500,
                                    .pre_dft_occ_idx            = 1,
                                    .pre_dft_occ_len            = 2,
                                    .add_dmrs_flag              = true,
                                    .nid0_pucch_dmrs_scrambling = 34567,
                                    .m0_pucch_dmrs_cyclic_shift = 6,
                                    .sr_bit_len                 = sr_nof_bits::one,
                                    .csi_part1_bit_length       = units::bits(24),
                                    .bit_len_harq               = units::bits(8)};
  ul_pucch_pdu          pdu;
  ul_pucch_pdu_builder  builder(pdu);

  builder.get_pucch_format_4_builder()
      .set_modulation_parameters(expected.pi2_bpsk)
      .set_hopping_parameters(expected.nid_pucch_hopping)
      .set_occ_parameters(expected.pre_dft_occ_idx, expected.pre_dft_occ_len)
      .set_scrambling_parameters(expected.nid_pucch_scrambling)
      .set_dmrs_parameters(
          expected.add_dmrs_flag, expected.nid0_pucch_dmrs_scrambling, expected.m0_pucch_dmrs_cyclic_shift)
      .set_payload_parameters(expected.sr_bit_len, expected.csi_part1_bit_length, expected.bit_len_harq);

  const auto* format = std::get_if<ul_pucch_pdu_format_4>(&pdu.format);
  ASSERT_NE(format, nullptr);
  EXPECT_EQ(expected.pi2_bpsk, format->pi2_bpsk);
  EXPECT_EQ(expected.nid_pucch_hopping, format->nid_pucch_hopping);
  EXPECT_EQ(expected.nid_pucch_scrambling, format->nid_pucch_scrambling);
  EXPECT_EQ(expected.pre_dft_occ_idx, format->pre_dft_occ_idx);
  EXPECT_EQ(expected.pre_dft_occ_len, format->pre_dft_occ_len);
  EXPECT_EQ(expected.add_dmrs_flag, format->add_dmrs_flag);
  EXPECT_EQ(expected.nid0_pucch_dmrs_scrambling, format->nid0_pucch_dmrs_scrambling);
  EXPECT_EQ(expected.m0_pucch_dmrs_cyclic_shift, format->m0_pucch_dmrs_cyclic_shift);
  EXPECT_EQ(expected.sr_bit_len, format->sr_bit_len);
  EXPECT_EQ(expected.csi_part1_bit_length, format->csi_part1_bit_length);
  EXPECT_EQ(expected.bit_len_harq, format->bit_len_harq);
}

TEST(ul_pucch_pdu_builder_test, requesting_the_same_format_builder_again_is_allowed)
{
  static constexpr unsigned nid_pucch_hopping = 200;

  ul_pucch_pdu         pdu;
  ul_pucch_pdu_builder builder(pdu);

  builder.get_pucch_format_1_builder().set_hopping_parameters(100);
  builder.get_pucch_format_1_builder().set_hopping_parameters(nid_pucch_hopping);

  const auto* format = std::get_if<ul_pucch_pdu_format_1>(&pdu.format);
  ASSERT_NE(format, nullptr);
  EXPECT_EQ(nid_pucch_hopping, format->nid_pucch_hopping);
}

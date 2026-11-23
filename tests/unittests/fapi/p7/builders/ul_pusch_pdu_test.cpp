// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/adt/format.h"
#include "ocudu/fapi/p7/builders/ul_pusch_pdu_builder.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

TEST(ul_pusch_pdu_builder_test, new_pdu_has_handle_zero_and_no_optional_parts)
{
  ul_pusch_pdu pdu;

  EXPECT_EQ(0, pdu.handle);
  EXPECT_EQ(INVALID_HARQ_ID, pdu.harq_id);
  EXPECT_FALSE(pdu.pusch_data.has_value());
  EXPECT_FALSE(pdu.pusch_uci.has_value());
  EXPECT_FALSE(pdu.uci_correspondence.has_value());
  EXPECT_FALSE(pdu.rapid.has_value());
  EXPECT_FALSE(pdu.repetitions.has_value());
}

TEST(ul_pusch_pdu_builder_test, constructor_clears_the_dmrs_symbol_positions)
{
  static constexpr unsigned nof_symbols = 14;

  ul_pusch_pdu pdu;
  pdu.ul_dmrs_symb_pos = dmrs_symbol_mask(nof_symbols);
  pdu.ul_dmrs_symb_pos.set(2);
  pdu.ul_dmrs_symb_pos.set(11);

  ul_pusch_pdu_builder builder(pdu);

  EXPECT_EQ(nof_symbols, pdu.ul_dmrs_symb_pos.size());
  EXPECT_TRUE(pdu.ul_dmrs_symb_pos.none());
}

TEST(ul_pusch_pdu_builder_test, ue_specific_parameters_are_stored)
{
  rnti_t               rnti = to_rnti(0x4601);
  ul_pusch_pdu         pdu;
  ul_pusch_pdu_builder builder(pdu);

  builder.set_ue_specific_parameters(rnti);

  EXPECT_EQ(rnti, pdu.rnti);
}

TEST(ul_pusch_pdu_builder_test, bwp_parameters_are_stored)
{
  static constexpr subcarrier_spacing scs = subcarrier_spacing::kHz60;
  static constexpr cyclic_prefix      cp  = cyclic_prefix::EXTENDED;

  crb_interval         bwp = {69, 100};
  ul_pusch_pdu         pdu;
  ul_pusch_pdu_builder builder(pdu);

  builder.set_bwp_parameters(bwp, scs, cp);

  EXPECT_EQ(bwp, pdu.bwp);
  EXPECT_EQ(scs, pdu.scs);
  EXPECT_EQ(cp, pdu.cp);
}

TEST(ul_pusch_pdu_builder_test, information_parameters_are_stored)
{
  static constexpr float             target_code_rate = 948.F;
  static constexpr unsigned          mcs_index        = 27;
  static constexpr unsigned          nid_pusch        = 890;
  static constexpr unsigned          num_layers       = 2;
  static constexpr modulation_scheme modulation       = modulation_scheme::QAM256;
  static constexpr pusch_mcs_table   mcs_table        = pusch_mcs_table::qam256;

  ul_pusch_pdu         pdu;
  ul_pusch_pdu_builder builder(pdu);

  builder.set_information_parameters(target_code_rate, modulation, mcs_index, mcs_table, nid_pusch, num_layers);

  EXPECT_FLOAT_EQ(target_code_rate, pdu.target_code_rate);
  EXPECT_EQ(modulation, pdu.qam_mod_order);
  EXPECT_EQ(mcs_index, pdu.mcs_index);
  EXPECT_EQ(mcs_table, pdu.mcs_table);
  EXPECT_EQ(nid_pusch, pdu.nid_pusch);
  EXPECT_EQ(num_layers, pdu.num_layers);
}

TEST(ul_pusch_pdu_builder_test, transform_precoding_enabled_stores_the_dmrs_identity)
{
  static constexpr unsigned pusch_dmrs_identity = 567;

  ul_pusch_pdu         pdu;
  ul_pusch_pdu_builder builder(pdu);

  builder.set_transform_precoding_disabled_parameters(2).set_transform_precoding_enabled_parameters(
      pusch_dmrs_identity);

  const auto* enabled = std::get_if<ul_pusch_pdu::transform_precoding_enabled>(&pdu.transform_precoding);
  ASSERT_NE(enabled, nullptr);
  EXPECT_EQ(pusch_dmrs_identity, enabled->pusch_dmrs_identity);
}

TEST(ul_pusch_pdu_builder_test, transform_precoding_disabled_stores_the_cdm_groups_without_data)
{
  static constexpr unsigned num_dmrs_cdm_grps_no_data = 2;

  ul_pusch_pdu         pdu;
  ul_pusch_pdu_builder builder(pdu);

  builder.set_transform_precoding_enabled_parameters(567).set_transform_precoding_disabled_parameters(
      num_dmrs_cdm_grps_no_data);

  const auto* disabled = std::get_if<ul_pusch_pdu::transform_precoding_disabled>(&pdu.transform_precoding);
  ASSERT_NE(disabled, nullptr);
  EXPECT_EQ(num_dmrs_cdm_grps_no_data, disabled->num_dmrs_cdm_grps_no_data);
}

TEST(ul_pusch_pdu_builder_test, dmrs_parameters_are_stored)
{
  static constexpr unsigned         pusch_dmrs_scrambling_id = 54;
  static constexpr unsigned         nscid                    = 1;
  static constexpr dmrs_config_type dmrs_type                = dmrs_config_type::type2;

  dmrs_symbol_mask ul_dmrs_symb_pos(14);
  ul_dmrs_symb_pos.set(2);
  ul_dmrs_symb_pos.set(7);
  dmrs_ports_mask dmrs_ports(12);
  dmrs_ports.set(0);
  dmrs_ports.set(2);
  ul_pusch_pdu         pdu;
  ul_pusch_pdu_builder builder(pdu);

  builder.set_dmrs_parameters(ul_dmrs_symb_pos, dmrs_type, pusch_dmrs_scrambling_id, nscid, dmrs_ports);

  EXPECT_EQ(ul_dmrs_symb_pos, pdu.ul_dmrs_symb_pos);
  EXPECT_EQ(dmrs_type, pdu.dmrs_type);
  EXPECT_EQ(pusch_dmrs_scrambling_id, pdu.pusch_dmrs_scrambling_id);
  EXPECT_EQ(nscid, pdu.nscid);
  EXPECT_EQ(dmrs_ports, pdu.dmrs_ports);
}

TEST(ul_pusch_pdu_builder_test, time_allocation_parameters_are_stored)
{
  ofdm_symbol_range    symbols = {0, 14};
  ul_pusch_pdu         pdu;
  ul_pusch_pdu_builder builder(pdu);

  builder.set_time_allocation_parameters(symbols);

  EXPECT_EQ(symbols, pdu.symbols);
}

TEST(ul_pusch_pdu_builder_test, frequency_allocation_parameters_are_stored)
{
  static constexpr ldpc_base_graph_type base_graph        = ldpc_base_graph_type::BG2;
  static constexpr unsigned             tx_direct_current = 3300;

  vrb_interval         vrbs = {13, 127};
  units::bytes         tb_size_lbrm(3232);
  ul_pusch_pdu         pdu;
  ul_pusch_pdu_builder builder(pdu);

  builder.set_frequency_allocation_parameters(vrbs, tx_direct_current, base_graph, tb_size_lbrm);

  EXPECT_EQ(vrbs, pdu.resource_allocation_1.vrbs);
  EXPECT_EQ(tx_direct_current, pdu.tx_direct_current_location);
  EXPECT_EQ(base_graph, pdu.ldpc_base_graph);
  EXPECT_EQ(tb_size_lbrm, pdu.tb_size_lbrm_bytes);
}

TEST(ul_pusch_pdu_builder_test, pusch_data_parameters_are_stored)
{
  ul_pusch_data expected = {
      .rv_index = 2, .harq_process_id = to_harq_id(9), .new_data = false, .tb_size = units::bytes(8448)};
  ul_pusch_pdu         pdu;
  ul_pusch_pdu_builder builder(pdu);

  builder.add_optional_pusch_data(expected.rv_index, expected.harq_process_id, expected.new_data, expected.tb_size);

  ASSERT_TRUE(pdu.pusch_data.has_value());
  EXPECT_EQ(expected.rv_index, pdu.pusch_data->rv_index);
  EXPECT_EQ(expected.harq_process_id, pdu.pusch_data->harq_process_id);
  EXPECT_EQ(expected.new_data, pdu.pusch_data->new_data);
  EXPECT_EQ(expected.tb_size, pdu.pusch_data->tb_size);
}

TEST(ul_pusch_pdu_builder_test, pusch_uci_parameters_are_stored)
{
  for (alpha_scaling_opt alpha_scaling :
       {alpha_scaling_opt::f0p5, alpha_scaling_opt::f0p65, alpha_scaling_opt::f0p8, alpha_scaling_opt::f1}) {
    SCOPED_TRACE(fmt::format("alpha_scaling={}", fmt::underlying(alpha_scaling)));
    ul_pusch_uci         expected = {.harq_ack_bit         = units::bits(3),
                                     .csi_part1_bit        = units::bits(5),
                                     .alpha_scaling        = alpha_scaling,
                                     .beta_offset_harq_ack = 12,
                                     .beta_offset_csi1     = 2,
                                     .beta_offset_csi2     = 3};
    ul_pusch_pdu         pdu;
    ul_pusch_pdu_builder builder(pdu);

    builder.add_optional_pusch_uci(expected.harq_ack_bit,
                                   expected.csi_part1_bit,
                                   expected.alpha_scaling,
                                   expected.beta_offset_harq_ack,
                                   expected.beta_offset_csi1,
                                   expected.beta_offset_csi2);

    ASSERT_TRUE(pdu.pusch_uci.has_value());
    EXPECT_EQ(expected.harq_ack_bit, pdu.pusch_uci->harq_ack_bit);
    EXPECT_EQ(expected.csi_part1_bit, pdu.pusch_uci->csi_part1_bit);
    EXPECT_EQ(expected.alpha_scaling, pdu.pusch_uci->alpha_scaling);
    EXPECT_EQ(expected.beta_offset_harq_ack, pdu.pusch_uci->beta_offset_harq_ack);
    EXPECT_EQ(expected.beta_offset_csi1, pdu.pusch_uci->beta_offset_csi1);
    EXPECT_EQ(expected.beta_offset_csi2, pdu.pusch_uci->beta_offset_csi2);
  }
}

TEST(ul_pusch_pdu_builder_test, uci_part1_part2_correspondences_are_appended_in_order)
{
  static_vector<uint16_t, 4> first_offsets  = {1, 2, 3};
  static_vector<uint8_t, 4>  first_sizes    = {6, 3, 2};
  static_vector<uint16_t, 4> second_offsets = {7};
  static_vector<uint8_t, 4>  second_sizes   = {4};
  ul_pusch_pdu               pdu;
  ul_pusch_pdu_builder       builder(pdu);

  builder.add_uci_part1_part2_correspondence(first_offsets, first_sizes, 31)
      .add_uci_part1_part2_correspondence(second_offsets, second_sizes, 62);

  ASSERT_TRUE(pdu.uci_correspondence.has_value());
  ASSERT_EQ(2, pdu.uci_correspondence->part2.size());
  const auto& first = pdu.uci_correspondence->part2[0];
  EXPECT_EQ(31, first.part2_size_map_index);
  EXPECT_EQ(first_offsets, first.param_offsets);
  EXPECT_EQ(first_sizes, first.param_sizes);
  const auto& second = pdu.uci_correspondence->part2[1];
  EXPECT_EQ(62, second.part2_size_map_index);
  EXPECT_EQ(second_offsets, second.param_offsets);
  EXPECT_EQ(second_sizes, second.param_sizes);
}

TEST(ul_pusch_pdu_builder_test, rapid_is_stored)
{
  static constexpr uint8_t rapid = 63;

  ul_pusch_pdu         pdu;
  ul_pusch_pdu_builder builder(pdu);

  builder.add_optional_rapid(rapid);

  EXPECT_EQ(rapid, pdu.rapid);
}

TEST(ul_pusch_pdu_builder_test, tti_bundling_parameters_are_stored)
{
  ul_pusch_pdu::tti_bundling expected = {.tb_over_ms_num_total_slots = 4, .tb_over_ms_remaining_slots = 3};
  ul_pusch_pdu               pdu;
  ul_pusch_pdu_builder       builder(pdu);

  builder.add_tti_bundling_parameters(expected.tb_over_ms_num_total_slots, expected.tb_over_ms_remaining_slots);

  ASSERT_TRUE(pdu.repetitions.has_value());
  EXPECT_EQ(expected.tb_over_ms_num_total_slots, pdu.repetitions->tb_over_ms_num_total_slots);
  EXPECT_EQ(expected.tb_over_ms_remaining_slots, pdu.repetitions->tb_over_ms_remaining_slots);
}

TEST(ul_pusch_pdu_builder_test, harq_id_is_stored)
{
  harq_id_t            harq_id = to_harq_id(12);
  ul_pusch_pdu         pdu;
  ul_pusch_pdu_builder builder(pdu);

  builder.set_harq_id(harq_id);

  EXPECT_EQ(harq_id, pdu.harq_id);
}

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/adt/format.h"
#include "ocudu/fapi/p7/builders/dl_pdsch_pdu_builder.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

/// Start of the CORESET 0 used by the interleaved VRB-to-PRB mappings.
static constexpr unsigned test_N_start_coreset = 10;
/// Size of the initial DL BWP used by the interleaved VRB-to-PRB mappings.
static constexpr unsigned test_N_bwp_init_size = 48;

TEST(dl_pdsch_pdu_builder_test, ue_specific_parameters_are_stored)
{
  rnti_t               rnti = to_rnti(0x4601);
  dl_pdsch_pdu         pdu;
  dl_pdsch_pdu_builder builder(pdu);

  builder.set_ue_specific_parameters(rnti);

  EXPECT_EQ(rnti, pdu.rnti);
}

TEST(dl_pdsch_pdu_builder_test, bwp_parameters_are_stored)
{
  static constexpr subcarrier_spacing scs = subcarrier_spacing::kHz60;
  static constexpr cyclic_prefix      cp  = cyclic_prefix::EXTENDED;

  crb_interval         bwp = {128, 192};
  dl_pdsch_pdu         pdu;
  dl_pdsch_pdu_builder builder(pdu);

  builder.set_bwp_parameters(bwp, scs, cp);

  EXPECT_EQ(bwp, pdu.bwp);
  EXPECT_EQ(scs, pdu.scs);
  EXPECT_EQ(cp, pdu.cp);
}

TEST(dl_pdsch_pdu_builder_test, add_codeword_appends_codewords_in_order)
{
  std::array<dl_pdsch_codeword, 2> expected = {dl_pdsch_codeword{.qam_mod_order = modulation_scheme::QAM64,
                                                                 .mcs_index     = sch_mcs_index(20),
                                                                 .mcs_table     = pdsch_mcs_table::qam64,
                                                                 .rv_index      = 2,
                                                                 .tb_size       = units::bytes(1024)},
                                               dl_pdsch_codeword{.qam_mod_order = modulation_scheme::QAM256,
                                                                 .mcs_index     = sch_mcs_index(27),
                                                                 .mcs_table     = pdsch_mcs_table::qam256,
                                                                 .rv_index      = 3,
                                                                 .tb_size       = units::bytes(4096)}};
  dl_pdsch_pdu                     pdu;
  dl_pdsch_pdu_builder             builder(pdu);

  for (const dl_pdsch_codeword& cw : expected) {
    builder.add_codeword().set_codeword_parameters(
        cw.qam_mod_order, cw.mcs_index, cw.mcs_table, cw.rv_index, cw.tb_size);
  }

  ASSERT_EQ(expected.size(), pdu.cws.size());
  for (unsigned i = 0, e = expected.size(); i != e; ++i) {
    SCOPED_TRACE(fmt::format("codeword {}", i));
    EXPECT_EQ(expected[i].qam_mod_order, pdu.cws[i].qam_mod_order);
    EXPECT_EQ(expected[i].mcs_index, pdu.cws[i].mcs_index);
    EXPECT_EQ(expected[i].mcs_table, pdu.cws[i].mcs_table);
    EXPECT_EQ(expected[i].rv_index, pdu.cws[i].rv_index);
    EXPECT_EQ(expected[i].tb_size, pdu.cws[i].tb_size);
  }
}

TEST(dl_pdsch_pdu_builder_test, codeword_generation_parameters_are_stored)
{
  static constexpr pdsch_ref_point_type ref_point  = pdsch_ref_point_type::subcarrier_0;
  static constexpr unsigned             n_id_pdsch = 469;
  static constexpr unsigned             num_layers = 2;

  dl_pdsch_pdu         pdu;
  dl_pdsch_pdu_builder builder(pdu);

  builder.set_codeword_generation_parameters(n_id_pdsch, num_layers, ref_point);

  EXPECT_EQ(n_id_pdsch, pdu.nid_pdsch);
  EXPECT_EQ(num_layers, pdu.num_layers);
  EXPECT_EQ(ref_point, pdu.ref_point);
}

TEST(dl_pdsch_pdu_builder_test, dmrs_parameters_are_stored)
{
  static constexpr dmrs_config_type dmrs_type                = dmrs_config_type::type2;
  static constexpr unsigned         dmrs_scrambling_id       = 20;
  static constexpr unsigned         nscid                    = 1;
  static constexpr unsigned         num_dmrs_cdm_grp_no_data = 2;

  dmrs_symbol_mask dmrs_symbol_pos(14);
  dmrs_symbol_pos.set(2);
  dmrs_symbol_pos.set(11);
  dmrs_ports_mask dmrs_ports(12);
  dmrs_ports.set(0);
  dmrs_ports.set(1);
  dl_pdsch_pdu         pdu;
  dl_pdsch_pdu_builder builder(pdu);

  builder.set_dmrs_parameters(
      dmrs_symbol_pos, dmrs_type, dmrs_scrambling_id, nscid, num_dmrs_cdm_grp_no_data, dmrs_ports);

  EXPECT_EQ(dmrs_symbol_pos, pdu.dl_dmrs_symb_pos);
  EXPECT_EQ(dmrs_type, pdu.dmrs_type);
  EXPECT_EQ(dmrs_scrambling_id, pdu.pdsch_dmrs_scrambling_id);
  EXPECT_EQ(nscid, pdu.nscid);
  EXPECT_EQ(num_dmrs_cdm_grp_no_data, pdu.num_dmrs_cdm_grps_no_data);
  EXPECT_EQ(dmrs_ports, pdu.dmrs_ports);
}

TEST(dl_pdsch_pdu_builder_test, frequency_allocation_type_1_stores_the_vrbs_and_the_mapping)
{
  static constexpr vrb_to_prb::mapping_type mapping = vrb_to_prb::mapping_type::interleaved_n2;

  vrb_interval         vrbs = {15, 20};
  dl_pdsch_pdu         pdu;
  dl_pdsch_pdu_builder builder(pdu);

  builder.set_frequency_allocation_type_1(vrbs, mapping);

  const auto* alloc = std::get_if<resource_allocation_type_1>(&pdu.resource_alloc);
  ASSERT_NE(alloc, nullptr);
  EXPECT_EQ(vrbs, alloc->vrbs);
  EXPECT_EQ(mapping, pdu.vrb_to_prb_mapping);
}

TEST(dl_pdsch_pdu_builder_test, frequency_allocation_type_0_stores_the_vrbs_without_interleaving)
{
  vrb_bitmap vrbs(52);
  vrbs.fill(4, 8);
  vrbs.fill(20, 24);
  dl_pdsch_pdu         pdu;
  dl_pdsch_pdu_builder builder(pdu);

  builder.set_frequency_allocation_type_1({0, 1}, vrb_to_prb::mapping_type::interleaved_n4)
      .set_frequency_allocation_type_0(vrbs);

  const auto* alloc = std::get_if<resource_allocation_type_0>(&pdu.resource_alloc);
  ASSERT_NE(alloc, nullptr);
  EXPECT_EQ(vrbs, alloc->vrbs);
  EXPECT_EQ(vrb_to_prb::mapping_type::non_interleaved, pdu.vrb_to_prb_mapping);
}

TEST(dl_pdsch_pdu_builder_test, time_allocation_parameters_are_stored)
{
  ofdm_symbol_range    symbols = {2, 14};
  dl_pdsch_pdu         pdu;
  dl_pdsch_pdu_builder builder(pdu);

  builder.set_time_allocation_parameters(symbols);

  EXPECT_EQ(symbols, pdu.symbols);
}

TEST(dl_pdsch_pdu_builder_test, nr_power_parameters_select_the_nr_power_profile)
{
  static constexpr power_control_offset_ss power_control_offset_ss_dB = power_control_offset_ss::dB_minus_3;
  static constexpr int                     power_control_offset_dB    = -8;

  dl_pdsch_pdu         pdu;
  dl_pdsch_pdu_builder builder(pdu);

  builder.set_profile_nr_tx_power_info_parameters(power_control_offset_dB, power_control_offset_ss_dB);

  const auto* profile = std::get_if<dl_pdsch_pdu::power_profile_nr>(&pdu.power_config);
  ASSERT_NE(profile, nullptr);
  EXPECT_EQ(power_control_offset_dB, profile->pwr_control_offset_db);
  EXPECT_EQ(power_control_offset_ss_dB, profile->pwr_control_offset_ss);
}

TEST(dl_pdsch_pdu_builder_test, sss_power_parameters_select_the_sss_power_profile)
{
  static constexpr float dmrs_power_offset_dB = 22.5F;
  static constexpr float data_power_offset_dB = -10.75F;

  dl_pdsch_pdu         pdu;
  dl_pdsch_pdu_builder builder(pdu);

  builder.set_profile_sss_tx_power_info_parameters(dmrs_power_offset_dB, data_power_offset_dB);

  const auto* profile = std::get_if<dl_pdsch_pdu::power_profile_sss>(&pdu.power_config);
  ASSERT_NE(profile, nullptr);
  EXPECT_FLOAT_EQ(dmrs_power_offset_dB, profile->dmrs_pwr_offset_db);
  EXPECT_FLOAT_EQ(data_power_offset_dB, profile->data_pwr_offset_db);
}

TEST(dl_pdsch_pdu_builder_test, ldpc_base_graph_is_stored)
{
  for (ldpc_base_graph_type base_graph : {ldpc_base_graph_type::BG1, ldpc_base_graph_type::BG2}) {
    SCOPED_TRACE(fmt::format("base_graph={}", fmt::underlying(base_graph)));
    dl_pdsch_pdu         pdu;
    dl_pdsch_pdu_builder builder(pdu);

    builder.set_ldpc_base_graph(base_graph);

    EXPECT_EQ(base_graph, pdu.ldpc_base_graph);
  }
}

TEST(dl_pdsch_pdu_builder_test, non_interleaved_common_ss_mapping_starts_at_crb_zero)
{
  dl_pdsch_pdu         pdu;
  dl_pdsch_pdu_builder builder(pdu);

  builder.set_vrb_to_prb_interleaved_other_parameters().set_vrb_to_prb_non_interleaved_common_ss_parameters();

  const auto* mapping = std::get_if<dl_pdsch_pdu::non_interleaved_common_ss>(&pdu.mapping);
  ASSERT_NE(mapping, nullptr);
  EXPECT_EQ(0, mapping->N_start_coreset);
}

TEST(dl_pdsch_pdu_builder_test, non_interleaved_other_mapping_is_selected)
{
  dl_pdsch_pdu         pdu;
  dl_pdsch_pdu_builder builder(pdu);

  builder.set_vrb_to_prb_non_interleaved_other_parameters();

  EXPECT_TRUE(std::holds_alternative<dl_pdsch_pdu::non_interleaved_other>(pdu.mapping));
}

TEST(dl_pdsch_pdu_builder_test, interleaved_common_type0_coreset0_mapping_stores_the_coreset_and_bwp)
{
  dl_pdsch_pdu         pdu;
  dl_pdsch_pdu_builder builder(pdu);

  builder.set_vrb_to_prb_interleaved_common_type0_coreset0_parameters(test_N_start_coreset, test_N_bwp_init_size);

  const auto* mapping = std::get_if<dl_pdsch_pdu::interleaved_common_type0_coreset0>(&pdu.mapping);
  ASSERT_NE(mapping, nullptr);
  EXPECT_EQ(test_N_start_coreset, mapping->N_start_coreset);
  EXPECT_EQ(test_N_bwp_init_size, mapping->N_bwp_init_size);
}

TEST(dl_pdsch_pdu_builder_test, interleaved_common_any_coreset0_present_mapping_stores_the_coreset_and_bwp)
{
  dl_pdsch_pdu         pdu;
  dl_pdsch_pdu_builder builder(pdu);

  builder.set_vrb_to_prb_interleaved_common_any_coreset0_present_parameters(test_N_start_coreset, test_N_bwp_init_size);

  const auto* mapping = std::get_if<dl_pdsch_pdu::interleaved_common_any_coreset0_present>(&pdu.mapping);
  ASSERT_NE(mapping, nullptr);
  EXPECT_EQ(test_N_start_coreset, mapping->N_start_coreset);
  EXPECT_EQ(test_N_bwp_init_size, mapping->N_bwp_init_size);
}

TEST(dl_pdsch_pdu_builder_test, interleaved_other_mapping_is_selected)
{
  dl_pdsch_pdu         pdu;
  dl_pdsch_pdu_builder builder(pdu);

  builder.set_vrb_to_prb_interleaved_other_parameters();

  EXPECT_TRUE(std::holds_alternative<dl_pdsch_pdu::interleaved_other>(pdu.mapping));
}

TEST(dl_pdsch_pdu_builder_test, lbrm_transport_block_size_is_stored)
{
  units::bytes         tb_size_lbrm(39936);
  dl_pdsch_pdu         pdu;
  dl_pdsch_pdu_builder builder(pdu);

  builder.set_codeword_parameters(tb_size_lbrm);

  EXPECT_EQ(tb_size_lbrm, pdu.tb_size_lbrm);
}

TEST(dl_pdsch_pdu_builder_test, number_of_csi_pdus_for_rate_matching_is_stored)
{
  static constexpr unsigned nof_csi_pdus = 2;

  dl_pdsch_pdu         pdu;
  dl_pdsch_pdu_builder builder(pdu);

  builder.set_number_of_csi_puds(nof_csi_pdus);

  EXPECT_EQ(nof_csi_pdus, pdu.nof_csi_pdus_for_rm);
}

TEST(dl_pdsch_pdu_builder_test, context_is_empty_until_set)
{
  dl_pdsch_pdu pdu;

  EXPECT_FALSE(pdu.context.has_value());
}

TEST(dl_pdsch_pdu_builder_test, vendor_specific_context_is_stored)
{
  static constexpr unsigned k1        = 4;
  static constexpr unsigned nof_retxs = 1;

  harq_id_t            harq_id = to_harq_id(7);
  dl_pdsch_pdu         pdu;
  dl_pdsch_pdu_builder builder(pdu);

  builder.set_context_vendor_specific(harq_id, k1, nof_retxs);

  ASSERT_TRUE(pdu.context.has_value());
  EXPECT_EQ(pdsch_context(harq_id, k1, nof_retxs), *pdu.context);
  EXPECT_EQ(harq_id, pdu.context->get_h_id());
  EXPECT_FALSE(pdu.context->is_new_data());
}

TEST(dl_pdsch_pdu_builder_test, precoding_builder_writes_the_pdu_precoding)
{
  static constexpr unsigned prg_size = 273;
  static constexpr unsigned pm_index = 3;

  dl_pdsch_pdu         pdu;
  dl_pdsch_pdu_builder builder(pdu);

  builder.get_tx_precoding_and_beamforming_pdu_builder().set_prg_parameters(prg_size).set_pmi(pm_index);

  EXPECT_EQ(prg_size, pdu.precoding_and_beamforming.prg_size);
  const auto* index = std::get_if<precoding_matrix_index>(&pdu.precoding_and_beamforming.prg.precoding);
  ASSERT_NE(index, nullptr);
  EXPECT_EQ(pm_index, *index);
}

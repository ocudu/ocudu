// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/adt/format.h"
#include "ocudu/fapi/p7/builders/dl_pdcch_pdu_builder.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

/// Interleaved REG-to-CCE mapping used by the tests.
static constexpr coreset_configuration::interleaved_mapping_type test_interleaved_mapping = {.reg_bundle_sz  = 6,
                                                                                             .interleaver_sz = 2,
                                                                                             .shift_index    = 100};

/// Returns the CORESET frequency domain resources used by the tests.
static freq_resource_bitmap build_freq_domain_resources()
{
  return {true,  false, true,  false, false, false, true, true, true, true,  true,  true, true,  true,  false,
          false, true,  false, false, true,  true,  true, true, true, true,  true,  true, true,  false, false,
          false, true,  true,  true,  false, true,  true, true, true, false, false, true, false, true,  true};
}

TEST(dl_pdcch_pdu_builder_test, bwp_parameters_are_stored)
{
  static constexpr subcarrier_spacing scs = subcarrier_spacing::kHz60;
  static constexpr cyclic_prefix      cp  = cyclic_prefix::EXTENDED;

  crb_interval         coreset_bwp = {24, 75};
  dl_pdcch_pdu         pdu;
  dl_pdcch_pdu_builder builder(pdu);

  builder.set_bwp_parameters(coreset_bwp, scs, cp);

  EXPECT_EQ(coreset_bwp, pdu.coreset_bwp);
  EXPECT_EQ(scs, pdu.scs);
  EXPECT_EQ(cp, pdu.cp);
}

TEST(dl_pdcch_pdu_builder_test, coreset_parameters_are_stored)
{
  static constexpr coreset_configuration::precoder_granularity_type granularity =
      coreset_configuration::precoder_granularity_type::all_contiguous_rbs;

  ofdm_symbol_range    symbols = {2, 4};
  dl_pdcch_pdu         pdu;
  dl_pdcch_pdu_builder builder(pdu);

  builder.set_coreset_parameters(symbols, granularity);

  EXPECT_EQ(symbols, pdu.symbols);
  EXPECT_EQ(granularity, pdu.precoder_granularity);
}

TEST(dl_pdcch_pdu_builder_test, coreset_0_parameters_select_the_coreset_0_mapping)
{
  freq_resource_bitmap freq_domain = build_freq_domain_resources();
  dl_pdcch_pdu         pdu;
  dl_pdcch_pdu_builder builder(pdu);

  builder.set_coreset_0_parameters(test_interleaved_mapping, freq_domain);

  const auto* mapping = std::get_if<dl_pdcch_pdu::mapping_coreset_0>(&pdu.mapping);
  ASSERT_NE(mapping, nullptr);
  EXPECT_EQ(test_interleaved_mapping, mapping->interleaved);
  EXPECT_EQ(freq_domain, pdu.freq_domain_resource);
}

TEST(dl_pdcch_pdu_builder_test, interleaver_parameters_select_the_interleaved_mapping)
{
  freq_resource_bitmap freq_domain = build_freq_domain_resources();
  dl_pdcch_pdu         pdu;
  dl_pdcch_pdu_builder builder(pdu);

  builder.set_interleaver_parameters(test_interleaved_mapping, freq_domain);

  const auto* mapping = std::get_if<dl_pdcch_pdu::mapping_interleaved>(&pdu.mapping);
  ASSERT_NE(mapping, nullptr);
  EXPECT_EQ(test_interleaved_mapping, mapping->interleaved);
  EXPECT_EQ(freq_domain, pdu.freq_domain_resource);
}

TEST(dl_pdcch_pdu_builder_test, non_interleaver_parameters_use_a_reg_bundle_of_six)
{
  freq_resource_bitmap freq_domain = build_freq_domain_resources();
  dl_pdcch_pdu         pdu;
  dl_pdcch_pdu_builder builder(pdu);

  builder.set_non_interleaver_parameters(freq_domain);

  const auto* mapping = std::get_if<dl_pdcch_pdu::mapping_non_interleaved>(&pdu.mapping);
  ASSERT_NE(mapping, nullptr);
  // As per TS 38.211 Section 7.3.2.2, the non-interleaved mapping uses bundles of 6 REGs.
  EXPECT_EQ(6, mapping->reg_bundle_sz);
  EXPECT_EQ(freq_domain, pdu.freq_domain_resource);
}

TEST(dl_pdcch_pdu_builder_test, dci_ue_specific_parameters_are_stored)
{
  rnti_t               rnti = to_rnti(0x4601);
  dl_pdcch_pdu         pdu;
  dl_pdcch_pdu_builder builder(pdu);

  builder.get_dl_dci_pdu_builder().set_ue_specific_parameters(rnti);

  EXPECT_EQ(rnti, pdu.dl_dci.rnti);
}

TEST(dl_pdcch_pdu_builder_test, dci_control_channel_parameters_are_stored)
{
  static constexpr aggregation_level aggr_level = aggregation_level::n4;
  static constexpr unsigned          cce_index  = 12;

  dl_pdcch_pdu         pdu;
  dl_pdcch_pdu_builder builder(pdu);

  builder.get_dl_dci_pdu_builder().set_control_channel_parameters(cce_index, aggr_level);

  EXPECT_EQ(cce_index, pdu.dl_dci.cce_index);
  EXPECT_EQ(aggr_level, pdu.dl_dci.dci_aggregation_level);
}

TEST(dl_pdcch_pdu_builder_test, dci_data_scrambling_parameters_are_stored)
{
  static constexpr unsigned nid_pdcch_data   = 500;
  static constexpr unsigned nrnti_pdcch_data = 0x4601;

  dl_pdcch_pdu         pdu;
  dl_pdcch_pdu_builder builder(pdu);

  builder.get_dl_dci_pdu_builder().set_data_scrambling_parameters(nid_pdcch_data, nrnti_pdcch_data);

  EXPECT_EQ(nid_pdcch_data, pdu.dl_dci.nid_pdcch_data);
  EXPECT_EQ(nrnti_pdcch_data, pdu.dl_dci.nrnti_pdcch_data);
}

TEST(dl_pdcch_pdu_builder_test, dci_dmrs_parameters_are_stored)
{
  static constexpr unsigned nid_pdcch_dmrs = 1007;

  dl_pdcch_pdu         pdu;
  dl_pdcch_pdu_builder builder(pdu);

  builder.get_dl_dci_pdu_builder().set_dmrs_parameters(nid_pdcch_dmrs);

  EXPECT_EQ(nid_pdcch_dmrs, pdu.dl_dci.nid_pdcch_dmrs);
}

TEST(dl_pdcch_pdu_builder_test, dci_nr_power_parameters_select_the_nr_power_profile)
{
  for (int power_control_offset_ss_dB : {-8, 0, 8}) {
    SCOPED_TRACE(fmt::format("power_control_offset_ss={}dB", power_control_offset_ss_dB));
    dl_pdcch_pdu         pdu;
    dl_pdcch_pdu_builder builder(pdu);

    builder.get_dl_dci_pdu_builder().set_profile_nr_tx_power_info_parameters(power_control_offset_ss_dB);

    const auto* profile = std::get_if<dl_dci_pdu::power_profile_nr>(&pdu.dl_dci.power_config);
    ASSERT_NE(profile, nullptr);
    EXPECT_EQ(power_control_offset_ss_dB, profile->power_control_offset_ss_db);
  }
}

TEST(dl_pdcch_pdu_builder_test, dci_sss_power_parameters_select_the_sss_power_profile)
{
  static constexpr float dmrs_power_offset_dB = -3.5F;
  static constexpr float data_power_offset_dB = 1.25F;

  dl_pdcch_pdu         pdu;
  dl_pdcch_pdu_builder builder(pdu);

  builder.get_dl_dci_pdu_builder().set_profile_sss_tx_power_info_parameters(dmrs_power_offset_dB, data_power_offset_dB);

  const auto* profile = std::get_if<dl_dci_pdu::power_profile_sss>(&pdu.dl_dci.power_config);
  ASSERT_NE(profile, nullptr);
  EXPECT_FLOAT_EQ(dmrs_power_offset_dB, profile->dmrs_power_offset_db);
  EXPECT_FLOAT_EQ(data_power_offset_dB, profile->data_power_offset_db);
}

TEST(dl_pdcch_pdu_builder_test, dci_payload_is_stored)
{
  dci_payload          payload = {true, false, false, true, false, false, true, false, true, true, false, false, true};
  dl_pdcch_pdu         pdu;
  dl_pdcch_pdu_builder builder(pdu);

  builder.get_dl_dci_pdu_builder().set_payload(payload);

  EXPECT_EQ(payload, pdu.dl_dci.payload);
}

TEST(dl_pdcch_pdu_builder_test, dci_context_is_empty_until_set)
{
  dl_pdcch_pdu pdu;

  EXPECT_FALSE(pdu.dl_dci.context.has_value());
}

TEST(dl_pdcch_pdu_builder_test, dci_context_parameters_are_stored)
{
  static constexpr search_space_id ss_id                = to_search_space_id(2);
  static constexpr unsigned        harq_feedback_timing = 4;
  static constexpr const char*     dci_format           = "1_1";

  dl_pdcch_pdu         pdu;
  dl_pdcch_pdu_builder builder(pdu);

  builder.get_dl_dci_pdu_builder().set_context_parameters(ss_id, dci_format, harq_feedback_timing);

  EXPECT_EQ(pdcch_context(ss_id, dci_format, harq_feedback_timing), pdu.dl_dci.context);
}

TEST(dl_pdcch_pdu_builder_test, dci_precoding_builder_writes_the_dci_precoding)
{
  static constexpr unsigned prg_size = 273;

  beam_identifier      beam_id = to_beam_id(7);
  dl_pdcch_pdu         pdu;
  dl_pdcch_pdu_builder builder(pdu);

  builder.get_dl_dci_pdu_builder()
      .get_tx_precoding_and_beamforming_pdu_builder()
      .set_prg_parameters(prg_size)
      .set_beams({beam_id});

  EXPECT_EQ(prg_size, pdu.dl_dci.precoding_and_beamforming.prg_size);
  EXPECT_EQ(precoding_beam_list({beam_id}), pdu.dl_dci.precoding_and_beamforming.prg.beams);
}

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/fapi/p7/builders/dl_ssb_pdu_builder.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

TEST(dl_ssb_pdu_builder_test, builder_methods_store_the_ssb_parameters)
{
  static constexpr subcarrier_spacing    scs               = subcarrier_spacing::kHz30;
  static constexpr ssb_pattern_case      case_type         = ssb_pattern_case::C;
  static constexpr pci_t                 pci               = 106;
  static constexpr ssb_id_t              block_index       = 3;
  static constexpr ssb_subcarrier_offset subcarrier_offset = 2;
  static constexpr unsigned              offset_pointA     = 39;
  static constexpr unsigned              L_max             = 8;

  beam_identifier    beam_id = to_beam_id(5);
  dl_ssb_pdu         pdu;
  dl_ssb_pdu_builder builder(pdu);

  builder.set_carrier_parameters(scs)
      .set_cell_parameters(pci)
      .set_ssb_parameters(block_index, subcarrier_offset, offset_pointA, case_type, L_max)
      .get_tx_precoding_and_beamforming_pdu_builder()
      .set_beams({beam_id});

  EXPECT_EQ(scs, pdu.scs);
  EXPECT_EQ(pci, pdu.phys_cell_id);
  EXPECT_EQ(block_index, pdu.ssb_block_index);
  EXPECT_EQ(subcarrier_offset, pdu.subcarrier_offset);
  EXPECT_EQ(offset_pointA, pdu.ssb_offset_pointA.value());
  EXPECT_EQ(case_type, pdu.case_type);
  EXPECT_EQ(L_max, pdu.L_max);
  EXPECT_EQ(precoding_beam_list({beam_id}), pdu.precoding_and_beamforming.prg.beams);
}

TEST(dl_ssb_pdu_builder_test, nr_power_parameters_select_the_nr_power_profile)
{
  static constexpr ssb_pss_to_sss_epre beta_pss = ssb_pss_to_sss_epre::dB_3;

  dl_ssb_pdu         pdu;
  dl_ssb_pdu_builder builder(pdu);

  builder.set_nr_power_parameters(beta_pss);

  const auto* profile = std::get_if<dl_ssb_pdu::power_profile_nr>(&pdu.power_config);
  ASSERT_NE(profile, nullptr);
  EXPECT_EQ(beta_pss, profile->beta_pss);
}

TEST(dl_ssb_pdu_builder_test, sss_power_parameters_select_the_sss_power_profile)
{
  static constexpr float beta_pss_dB = -2.5F;

  dl_ssb_pdu         pdu;
  dl_ssb_pdu_builder builder(pdu);

  builder.set_nr_power_parameters(ssb_pss_to_sss_epre::dB_0).set_sss_power_parameters(beta_pss_dB);

  const auto* profile = std::get_if<dl_ssb_pdu::power_profile_sss>(&pdu.power_config);
  ASSERT_NE(profile, nullptr);
  EXPECT_FLOAT_EQ(beta_pss_dB, profile->beta_pss_db);
}

TEST(dl_ssb_pdu_builder_test, bch_payload_stores_the_24_bit_mib)
{
  static constexpr uint32_t mib = 0b0'101011'1'0101'1'10100101'1'0'0;

  dl_ssb_pdu         pdu;
  dl_ssb_pdu_builder builder(pdu);

  builder.set_bch_payload_phy_timing_info(mib);

  EXPECT_EQ(mib, pdu.bch_payload);
}

TEST(dl_ssb_pdu_builder_test, bch_payload_keeps_every_bit_of_the_largest_mib)
{
  static constexpr uint32_t largest_mib = (1U << 24U) - 1U;

  dl_ssb_pdu         pdu;
  dl_ssb_pdu_builder builder(pdu);

  builder.set_bch_payload_phy_timing_info(largest_mib);

  EXPECT_EQ(largest_mib, pdu.bch_payload);
}

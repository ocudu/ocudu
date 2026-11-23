// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/adt/format.h"
#include "ocudu/fapi/p7/builders/dl_csi_rs_pdu_builder.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

TEST(dl_csi_rs_pdu_builder_test, resource_config_parameters_are_stored)
{
  static constexpr csi_rs_type     type          = csi_rs_type::CSI_RS_ZP;
  static constexpr csi_rs_cdm_type cdm_type      = csi_rs_cdm_type::cdm8_FD2_TD4;
  static constexpr unsigned        row           = 18;
  static constexpr unsigned        scrambling_id = 523;

  dl_csi_rs_pdu         pdu;
  dl_csi_rs_pdu_builder builder(pdu);

  builder.set_csi_resource_config_parameters(type, row, cdm_type, scrambling_id);

  EXPECT_EQ(type, pdu.type);
  EXPECT_EQ(row, pdu.row);
  EXPECT_EQ(cdm_type, pdu.cdm_type);
  EXPECT_EQ(scrambling_id, pdu.scramb_id);
}

TEST(dl_csi_rs_pdu_builder_test, frequency_domain_parameters_are_stored)
{
  static constexpr csi_rs_freq_density_type freq_density = csi_rs_freq_density_type::three;

  // Row 1 of TS 38.211 Table 7.4.1.5.3-1 (TRS) uses a 4-bit bitmap with a single bit set and density 3.
  csi_rs::freq_allocation_mask_type freq_domain = {false, true, false, false};
  dl_csi_rs_pdu                     pdu;
  dl_csi_rs_pdu_builder             builder(pdu);

  builder.set_frequency_domain_parameters(freq_domain, freq_density);

  EXPECT_EQ(freq_domain, pdu.freq_domain);
  EXPECT_EQ(freq_density, pdu.freq_density);
}

TEST(dl_csi_rs_pdu_builder_test, time_domain_parameters_are_stored)
{
  static constexpr unsigned symb_l0 = 4;
  static constexpr unsigned symb_l1 = 9;

  dl_csi_rs_pdu         pdu;
  dl_csi_rs_pdu_builder builder(pdu);

  builder.set_time_domain_parameters(symb_l0, symb_l1);

  EXPECT_EQ(symb_l0, pdu.symb_L0);
  EXPECT_EQ(symb_l1, pdu.symb_L1);
}

TEST(dl_csi_rs_pdu_builder_test, resource_block_parameters_are_stored)
{
  crb_interval          crbs = {12, 48};
  dl_csi_rs_pdu         pdu;
  dl_csi_rs_pdu_builder builder(pdu);

  builder.set_resource_block_parameters(crbs);

  EXPECT_EQ(crbs, pdu.crbs);
}

TEST(dl_csi_rs_pdu_builder_test, bwp_parameters_are_stored)
{
  static constexpr subcarrier_spacing scs = subcarrier_spacing::kHz60;
  static constexpr cyclic_prefix      cp  = cyclic_prefix::EXTENDED;

  crb_interval          bwp = {10, 60};
  dl_csi_rs_pdu         pdu;
  dl_csi_rs_pdu_builder builder(pdu);

  builder.set_bwp_parameters(scs, cp, bwp);

  EXPECT_EQ(scs, pdu.scs);
  EXPECT_EQ(cp, pdu.cp);
  EXPECT_EQ(bwp, pdu.bwp);
}

TEST(dl_csi_rs_pdu_builder_test, nr_power_parameters_select_the_nr_power_profile)
{
  static constexpr power_control_offset_ss power_control_offset_ss_dB = power_control_offset_ss::dB3;
  static constexpr int                     power_control_offset_dB    = -8;

  dl_csi_rs_pdu         pdu;
  dl_csi_rs_pdu_builder builder(pdu);

  builder.set_profile_nr_tx_power_info_parameters(power_control_offset_dB, power_control_offset_ss_dB);

  const auto* profile = std::get_if<dl_csi_rs_pdu::power_profile_nr>(&pdu.power_config);
  ASSERT_NE(profile, nullptr);
  EXPECT_EQ(power_control_offset_dB, profile->pwr_control_offset_db);
  EXPECT_EQ(power_control_offset_ss_dB, profile->pwr_control_offset_ss);
}

TEST(dl_csi_rs_pdu_builder_test, sss_power_parameters_select_the_sss_power_profile)
{
  static constexpr float power_offset_dB = -4.5F;

  dl_csi_rs_pdu         pdu;
  dl_csi_rs_pdu_builder builder(pdu);

  builder.set_profile_nr_tx_power_info_parameters(0, power_control_offset_ss::dB0)
      .set_profile_sss_tx_power_info_parameters(power_offset_dB);

  const auto* profile = std::get_if<dl_csi_rs_pdu::power_profile_sss>(&pdu.power_config);
  ASSERT_NE(profile, nullptr);
  EXPECT_FLOAT_EQ(power_offset_dB, profile->pwr_offset_db);
}

namespace {

/// Power control offset SS value in dB with its FAPI enumeration.
struct power_control_offset_ss_param {
  int                     value_dB;
  power_control_offset_ss value;
};

/// Formatter for test params (the default raw byte dump would read the uninitialized padding bytes).
void PrintTo(const power_control_offset_ss_param& param, std::ostream* os)
{
  *os << fmt::format("{}dB value={}", param.value_dB, fmt::underlying(param.value));
}

class power_control_offset_ss_fixture : public ::testing::TestWithParam<power_control_offset_ss_param>
{};

} // namespace

TEST_P(power_control_offset_ss_fixture, conversion_from_dB_returns_the_enumeration)
{
  EXPECT_EQ(GetParam().value, to_power_control_offset_ss(GetParam().value_dB));
}

TEST_P(power_control_offset_ss_fixture, conversion_to_int_returns_the_dB_value)
{
  EXPECT_EQ(GetParam().value_dB, to_int(GetParam().value));
}

INSTANTIATE_TEST_SUITE_P(
    power_control_offset_ss_values,
    power_control_offset_ss_fixture,
    ::testing::Values(power_control_offset_ss_param{.value_dB = -3, .value = power_control_offset_ss::dB_minus_3},
                      power_control_offset_ss_param{.value_dB = 0, .value = power_control_offset_ss::dB0},
                      power_control_offset_ss_param{.value_dB = 3, .value = power_control_offset_ss::dB3},
                      power_control_offset_ss_param{.value_dB = 6, .value = power_control_offset_ss::dB6}),
    [](const ::testing::TestParamInfo<power_control_offset_ss_param>& param_info) {
      return fmt::format("{}{}dB", param_info.param.value_dB < 0 ? "minus_" : "", std::abs(param_info.param.value_dB));
    });

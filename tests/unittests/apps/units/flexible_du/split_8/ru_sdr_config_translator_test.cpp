// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "apps/units/flexible_o_du/split_8/helpers/ru_sdr_config.h"
#include "apps/units/flexible_o_du/split_8/helpers/ru_sdr_config_translator.h"
#include "ocudu/ran/band_helper.h"
#include <gtest/gtest.h>

using namespace ocudu;

namespace {

/// Frequency overrides and the frequencies they are expected to produce, in Hertz.
struct freq_test_case {
  /// Test case name.
  std::string name;
  /// DL center frequency override.
  std::optional<double> dl_freq_override_Hz;
  /// UL center frequency override.
  std::optional<double> ul_freq_override_Hz;
  /// DL intermediate frequency.
  std::optional<double> dl_if_freq_Hz;
  /// UL intermediate frequency.
  std::optional<double> ul_if_freq_Hz;
  /// Expected radio DL frequency.
  double expected_radio_dl_Hz;
  /// Expected radio UL frequency.
  double expected_radio_ul_Hz;
  /// Expected lower PHY (phase compensation) DL frequency.
  double expected_lphy_dl_Hz;
  /// Expected lower PHY (phase compensation) UL frequency.
  double expected_lphy_ul_Hz;
};

std::ostream& operator<<(std::ostream& os, const freq_test_case& test_case)
{
  return os << test_case.name;
}

// Cell in band n78.
constexpr unsigned cell_arfcn = 632628;
const double       arfcn_Hz   = band_helper::nr_arfcn_to_freq(cell_arfcn);
constexpr double   rf_dl_Hz   = 28.0e9;
constexpr double   rf_ul_Hz   = 28.1e9;
constexpr double   if_dl_Hz   = 3.5e9;
constexpr double   if_ul_Hz   = 3.6e9;

flexible_o_du_ru_config::cell_config make_cell_config()
{
  flexible_o_du_ru_config::cell_config cell = {};
  cell.scs                                  = subcarrier_spacing::kHz30;
  cell.cp                                   = cyclic_prefix::NORMAL;
  cell.bw                                   = bs_channel_bandwidth::MHz20;
  cell.bw_rb                                = 51;
  cell.nof_rx_antennas                      = 1;
  cell.nof_tx_antennas                      = 1;
  cell.dl_arfcn                             = cell_arfcn;
  cell.ul_arfcn                             = cell_arfcn;
  cell.band                                 = nr_band::n78;
  cell.freq_range                           = frequency_range::FR1;
  return cell;
}

class RuSdrConfigTranslatorFreqFixture : public ::testing::TestWithParam<freq_test_case>
{};

TEST_P(RuSdrConfigTranslatorFreqFixture, Frequencies)
{
  const freq_test_case& test_case = GetParam();

  ru_sdr_unit_config ru_cfg;
  ru_cfg.srate_MHz           = 23.04;
  ru_cfg.dl_freq_override_Hz = test_case.dl_freq_override_Hz;
  ru_cfg.ul_freq_override_Hz = test_case.ul_freq_override_Hz;
  ru_cfg.dl_if_freq_Hz       = test_case.dl_if_freq_Hz;
  ru_cfg.ul_if_freq_Hz       = test_case.ul_if_freq_Hz;

  std::vector<flexible_o_du_ru_config::cell_config> cells = {make_cell_config()};

  ru_sdr_configuration out_cfg = generate_ru_sdr_config(ru_cfg, cells, 2, "auto");

  ASSERT_EQ(out_cfg.radio_cfg.tx_streams.size(), 1);
  ASSERT_EQ(out_cfg.radio_cfg.tx_streams.front().channels.size(), 1);
  ASSERT_EQ(out_cfg.radio_cfg.rx_streams.size(), 1);
  ASSERT_EQ(out_cfg.radio_cfg.rx_streams.front().channels.size(), 1);
  ASSERT_EQ(out_cfg.lower_phy_config.size(), 1);

  EXPECT_DOUBLE_EQ(out_cfg.radio_cfg.tx_streams.front().channels.front().freq.center_frequency_Hz,
                   test_case.expected_radio_dl_Hz);
  EXPECT_DOUBLE_EQ(out_cfg.radio_cfg.rx_streams.front().channels.front().freq.center_frequency_Hz,
                   test_case.expected_radio_ul_Hz);
  EXPECT_DOUBLE_EQ(out_cfg.lower_phy_config.front().dl_freq_hz, test_case.expected_lphy_dl_Hz);
  EXPECT_DOUBLE_EQ(out_cfg.lower_phy_config.front().ul_freq_hz, test_case.expected_lphy_ul_Hz);
}

INSTANTIATE_TEST_SUITE_P(
    RuSdrConfigTranslatorFreq,
    RuSdrConfigTranslatorFreqFixture,
    ::testing::Values(freq_test_case{"none", {}, {}, {}, {}, arfcn_Hz, arfcn_Hz, arfcn_Hz, arfcn_Hz},
                      freq_test_case{"override", rf_dl_Hz, rf_ul_Hz, {}, {}, rf_dl_Hz, rf_ul_Hz, rf_dl_Hz, rf_ul_Hz},
                      freq_test_case{"if", {}, {}, if_dl_Hz, if_ul_Hz, if_dl_Hz, if_ul_Hz, arfcn_Hz, arfcn_Hz},
                      freq_test_case{"override_and_if",
                                     rf_dl_Hz,
                                     rf_ul_Hz,
                                     if_dl_Hz,
                                     if_ul_Hz,
                                     if_dl_Hz,
                                     if_ul_Hz,
                                     rf_dl_Hz,
                                     rf_ul_Hz},
                      freq_test_case{"dl_only", rf_dl_Hz, {}, if_dl_Hz, {}, if_dl_Hz, arfcn_Hz, rf_dl_Hz, arfcn_Hz}),
    [](const ::testing::TestParamInfo<freq_test_case>& param_info) { return param_info.param.name; });

} // namespace

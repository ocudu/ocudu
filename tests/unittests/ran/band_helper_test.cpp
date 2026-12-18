// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "tests/ocudu_test_requirements.h"
#include "tests/test_doubles/utils/test_rng.h"
#include "ocudu/adt/format.h"
#include "ocudu/adt/span.h"
#include "ocudu/ran/band_helper.h"
#include "ocudu/ran/bs_channel_bandwidth.h"
#include "ocudu/ran/duplex_mode.h"
#include "ocudu/ran/ssb/ssb_gscn.h"
#include "ocudu/ran/subcarrier_spacing.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace band_helper;

TEST(test_get_band_from_arfcn, mix_bands)
{
  ASSERT_NE(nr_band::invalid, get_band_from_dl_arfcn(530000U));
  ASSERT_EQ(nr_band::invalid, get_band_from_dl_arfcn(975000U));
  ASSERT_EQ(nr_band::n1, get_band_from_dl_arfcn(423000U));
  ASSERT_EQ(nr_band::n3, get_band_from_dl_arfcn(365000U));
  ASSERT_EQ(nr_band::n5, get_band_from_dl_arfcn(175000U));
  ASSERT_EQ(nr_band::n7, get_band_from_dl_arfcn(530000U));
  ASSERT_EQ(nr_band::n25, get_band_from_dl_arfcn(399000U));
  ASSERT_EQ(nr_band::n34, get_band_from_dl_arfcn(404000U));
  ASSERT_EQ(nr_band::n38, get_band_from_dl_arfcn(515000U));
  ASSERT_EQ(nr_band::n41, get_band_from_dl_arfcn(499902U));
  ASSERT_EQ(nr_band::n41, get_band_from_dl_arfcn(504000U));
  ASSERT_EQ(nr_band::n50, get_band_from_dl_arfcn(286500U));
  ASSERT_EQ(nr_band::n51, get_band_from_dl_arfcn(285500U));
  ASSERT_EQ(nr_band::n70, get_band_from_dl_arfcn(400000U));
  ASSERT_EQ(nr_band::n77, get_band_from_dl_arfcn(630500U));
  ASSERT_EQ(nr_band::n247, get_band_from_dl_arfcn(1130000U));
  ASSERT_EQ(nr_band::n250, get_band_from_dl_arfcn(304000U));
}

TEST(test_arfcn_freq_conversion, arfcn_to_freq)
{
  ASSERT_DOUBLE_EQ(3489.42e6, nr_arfcn_to_freq(632628));
  // default refPointA.
  ASSERT_DOUBLE_EQ(3508.92e6, nr_arfcn_to_freq(633928));
  // default ARFCN with freq divisible by 11.52 MHz.
  ASSERT_DOUBLE_EQ(3513.6e6, nr_arfcn_to_freq(634240));
  // n28 n67
  ASSERT_DOUBLE_EQ(703.0e6, nr_arfcn_to_freq(140600));
  ASSERT_DOUBLE_EQ(729.0e6, nr_arfcn_to_freq(145800));
  ASSERT_DOUBLE_EQ(768.0e6, nr_arfcn_to_freq(153600));
  ASSERT_DOUBLE_EQ(788.0e6, nr_arfcn_to_freq(157600));
  // n20
  ASSERT_DOUBLE_EQ(791.0e6, nr_arfcn_to_freq(158200));
  ASSERT_DOUBLE_EQ(801.0e6, nr_arfcn_to_freq(160200));
  ASSERT_DOUBLE_EQ(811.0e6, nr_arfcn_to_freq(162200));
  ASSERT_DOUBLE_EQ(842.0e6, nr_arfcn_to_freq(168400));
  // n32 n75
  ASSERT_DOUBLE_EQ(1452.0e6, nr_arfcn_to_freq(290400));
  ASSERT_DOUBLE_EQ(1472.0e6, nr_arfcn_to_freq(294400));

  // n1
  ASSERT_DOUBLE_EQ(1920.0e6, nr_arfcn_to_freq(384000));
  ASSERT_DOUBLE_EQ(1940.15e6, nr_arfcn_to_freq(388030));
  ASSERT_DOUBLE_EQ(1959.15e6, nr_arfcn_to_freq(391830));
  ASSERT_DOUBLE_EQ(2170.0e6, nr_arfcn_to_freq(434000));
  // n3
  ASSERT_DOUBLE_EQ(1710.0e6, nr_arfcn_to_freq(342000));
  ASSERT_DOUBLE_EQ(1740.0e6, nr_arfcn_to_freq(348000));
  ASSERT_DOUBLE_EQ(1805.0e6, nr_arfcn_to_freq(361000));
  ASSERT_DOUBLE_EQ(1842.5e6, nr_arfcn_to_freq(368500));
  ASSERT_DOUBLE_EQ(1880.0e6, nr_arfcn_to_freq(376000));
  // n5
  ASSERT_DOUBLE_EQ(881.5e6, nr_arfcn_to_freq(176300));
  ASSERT_DOUBLE_EQ(836.5e6, nr_arfcn_to_freq(167300));
  // n7 n38
  ASSERT_DOUBLE_EQ(2500.0e6, nr_arfcn_to_freq(500000));
  ASSERT_DOUBLE_EQ(2540.0e6, nr_arfcn_to_freq(508000));
  ASSERT_DOUBLE_EQ(2610.0e6, nr_arfcn_to_freq(522000));
  ASSERT_DOUBLE_EQ(2690.0e6, nr_arfcn_to_freq(538000));

  // n78
  ASSERT_DOUBLE_EQ(3513.6e6, nr_arfcn_to_freq(634240));

  // n247, n248
  ASSERT_DOUBLE_EQ(10800.0e6, nr_arfcn_to_freq(1120000));
  ASSERT_DOUBLE_EQ(10950.0e6, nr_arfcn_to_freq(1130000));
  // n250, n251
  ASSERT_DOUBLE_EQ(1520.0e6, nr_arfcn_to_freq(304000));
  ASSERT_DOUBLE_EQ(1538.5e6, nr_arfcn_to_freq(307700));
  // n252, n253
  ASSERT_DOUBLE_EQ(2190.0e6, nr_arfcn_to_freq(438000));
  ASSERT_DOUBLE_EQ(1523.0e6, nr_arfcn_to_freq(304600));
}

TEST(test_arfcn_freq_conversion, freq_to_arfcn)
{
  ASSERT_EQ(632628, freq_to_nr_arfcn(3489.42e6));
  ASSERT_EQ(633928, freq_to_nr_arfcn(3508.92e6));
  ASSERT_EQ(634240, freq_to_nr_arfcn(3513.6e6));
  // n28 n67
  ASSERT_EQ(140600, freq_to_nr_arfcn(703.0e6));
  ASSERT_EQ(145800, freq_to_nr_arfcn(729.0e6));
  ASSERT_EQ(153600, freq_to_nr_arfcn(768.0e6));
  ASSERT_EQ(157600, freq_to_nr_arfcn(788.0e6));
  // n5
  ASSERT_EQ(176300, freq_to_nr_arfcn(881.5e6));
}

TEST(get_ul_arfcn_from_dl_arfcn, mixed_frequencies)
{
  // n5
  ASSERT_EQ(167300, get_ul_arfcn_from_dl_arfcn(176300, {}));

  ASSERT_EQ(500000, get_ul_arfcn_from_dl_arfcn(524000, nr_band::n7));
  ASSERT_EQ(504060, get_ul_arfcn_from_dl_arfcn(528060, nr_band::n7));
  ASSERT_EQ(514000, get_ul_arfcn_from_dl_arfcn(538000, nr_band::n7));

  ASSERT_EQ(383000, get_ul_arfcn_from_dl_arfcn(399000, nr_band::n25));

  // n28. The spectrum of this band overlaps with that of n14. We need to check that the return UL ARFCN belongs to n28.
  ASSERT_EQ(142600, get_ul_arfcn_from_dl_arfcn(153600, nr_band::n28));
  ASSERT_EQ(144608, get_ul_arfcn_from_dl_arfcn(155608, nr_band::n28));

  // For n66, n70, n92, n94, n247, n248 the UL spectrum is smaller than the DL spectrum. When we convert the DL ARFCN
  // to the corresponding UL ARFCN, if the UL ARFCN exceeds the band upper-bound, we return 0.
  ASSERT_EQ(356000, get_ul_arfcn_from_dl_arfcn(436000, nr_band::n66));
  ASSERT_EQ(0, get_ul_arfcn_from_dl_arfcn(440000, nr_band::n66));
  ASSERT_EQ(342000, get_ul_arfcn_from_dl_arfcn(402000, nr_band::n70));
  ASSERT_EQ(0, get_ul_arfcn_from_dl_arfcn(404000, nr_band::n70));
  ASSERT_EQ(172400, get_ul_arfcn_from_dl_arfcn(292400, nr_band::n92));
  ASSERT_EQ(0, get_ul_arfcn_from_dl_arfcn(303400, nr_band::n92));
  ASSERT_EQ(183000, get_ul_arfcn_from_dl_arfcn(293400, nr_band::n94));
  ASSERT_EQ(0, get_ul_arfcn_from_dl_arfcn(303400, nr_band::n94));
  ASSERT_EQ(1333333, get_ul_arfcn_from_dl_arfcn(1130000, nr_band::n247));
  ASSERT_EQ(0, get_ul_arfcn_from_dl_arfcn(1130001, nr_band::n247));
  ASSERT_EQ(1366666, get_ul_arfcn_from_dl_arfcn(1146666, nr_band::n248));
  ASSERT_EQ(0, get_ul_arfcn_from_dl_arfcn(1146667, nr_band::n248));
}

TEST(test_arfcn_freq_conversion, arfcn_to_freq_corner_cases)
{
  constexpr arfcn_t max_valid_nr_arfcn = 3279165;

  // Max ARFCN is 3279165 at almost 10 GHz.
  ASSERT_DOUBLE_EQ(99.99996e9, nr_arfcn_to_freq(max_valid_nr_arfcn));
}

TEST(test_ntn_bands, rel17_satellite_bands_are_ntn_bands)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-DEP-3");

  // TS 38.101-5: n255 (L-band) and n256 (S-band) are the Rel-17 satellite bands.
  for (nr_band b : {nr_band::n255, nr_band::n256}) {
    ASSERT_TRUE(is_ntn_band(b)) << "n" << static_cast<unsigned>(b) << " must be an NTN band";
  }
  for (nr_band b : {nr_band::n1, nr_band::n3, nr_band::n65, nr_band::n78}) {
    ASSERT_FALSE(is_ntn_band(b)) << "n" << static_cast<unsigned>(b) << " must not be an NTN band";
  }
}

TEST(test_ntn_bands, every_ntn_band_is_a_licensed_paired_fr1_band)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-DEP-3");

  unsigned nof_ntn_bands = 0;
  for (nr_band b : all_nr_bands_fr1) {
    if (not is_ntn_band(b)) {
      continue;
    }
    ++nof_ntn_bands;
    const unsigned n = static_cast<unsigned>(b);
    ASSERT_TRUE(is_band_known(b)) << "n" << n;
    ASSERT_EQ(duplex_mode::FDD, get_duplex_mode(b)) << "n" << n;
    ASSERT_TRUE(is_paired_spectrum(b)) << "n" << n;
    ASSERT_EQ(frequency_range::FR1, get_freq_range(b)) << "n" << n;
    ASSERT_FALSE(is_unlicensed_band(b)) << "n" << n;
    ASSERT_FALSE(is_band_for_shared_spectrum(b)) << "n" << n;
    ASSERT_NE(ssb_pattern_case::invalid, get_ssb_pattern(b, subcarrier_spacing::kHz15)) << "n" << n;
    ASSERT_NE(min_channel_bandwidth::invalid, get_min_channel_bw(b, subcarrier_spacing::kHz15)) << "n" << n;
  }
  ASSERT_GE(nof_ntn_bands, 2U);
}

TEST(test_ntn_bands, n256_carrier_of_the_ntn_e2e_tests_is_valid_and_paired)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-DEP-3");

  // Carrier used by the NTN e2e tests: DL 2185 MHz and UL 1995 MHz in n256.
  const arfcn_t dl_arfcn = freq_to_nr_arfcn(2185e6);
  const arfcn_t ul_arfcn = freq_to_nr_arfcn(1995e6);

  ASSERT_TRUE(is_dl_arfcn_valid_given_band(nr_band::n256, dl_arfcn, subcarrier_spacing::kHz15).has_value());
  ASSERT_TRUE(is_ul_arfcn_valid_given_band(nr_band::n256, ul_arfcn).has_value());
  ASSERT_EQ(ul_arfcn, get_ul_arfcn_from_dl_arfcn(dl_arfcn, nr_band::n256));

  // The DL of n256 overlaps the terrestrial n65, so the NTN band cannot be derived from the ARFCN and is always given.
  ASSERT_NE(nr_band::n256, get_band_from_dl_arfcn(dl_arfcn));
}

TEST(test_band_duplexing, all_bands)
{
  for (nr_band b : all_nr_bands_fr1) {
    if (b < nr_band::n29 or b == nr_band::n30 or b == nr_band::n65 or b == nr_band::n66 or
        (b >= ocudu::nr_band::n70 and b <= ocudu::nr_band::n74) or b == nr_band::n85 or
        (b >= ocudu::nr_band::n91 and b <= ocudu::nr_band::n94) or b == ocudu::nr_band::n100 or
        (b >= ocudu::nr_band::n247 and b <= ocudu::nr_band::n256)) {
      ASSERT_EQ(duplex_mode::FDD, get_duplex_mode(b));
    } else if ((b >= ocudu::nr_band::n34 and b <= ocudu::nr_band::n53) or
               (b >= ocudu::nr_band::n77 and b <= ocudu::nr_band::n79) or b == ocudu::nr_band::n90 or
               b == ocudu::nr_band::n96 or b > ocudu::nr_band::n100) {
      ASSERT_EQ(duplex_mode::TDD, get_duplex_mode(b));
    } else if (b == ocudu::nr_band::n29 or b == ocudu::nr_band::n67 or b == ocudu::nr_band::n75 or
               b == ocudu::nr_band::n76) {
      ASSERT_EQ(duplex_mode::SDL, get_duplex_mode(b));
    } else if ((b >= ocudu::nr_band::n80 and b <= ocudu::nr_band::n84) or b == ocudu::nr_band::n86 or
               b == ocudu::nr_band::n89 or b == ocudu::nr_band::n95 or
               (b >= ocudu::nr_band::n97 and b <= ocudu::nr_band::n99)) {
      ASSERT_EQ(duplex_mode::SUL, get_duplex_mode(b));
    } else {
      ASSERT_FALSE(true);
    }
  }
}

TEST(test_is_paired_spectrum, paired)
{
  const std::array<nr_band, 10> some_fdd_bands{nr_band::n1,
                                               nr_band::n3,
                                               nr_band::n7,
                                               nr_band::n25,
                                               nr_band::n28,
                                               nr_band::n66,
                                               nr_band::n74,
                                               nr_band::n85,
                                               nr_band::n93,
                                               nr_band::n100};

  for (const auto band : some_fdd_bands) {
    ASSERT_TRUE(is_paired_spectrum(band));
  }
}

TEST(test_is_paired_spectrum, unpaired)
{
  const std::array<nr_band, 13> some_non_fdd_bands{nr_band::n29,
                                                   nr_band::n34,
                                                   nr_band::n40,
                                                   nr_band::n46,
                                                   nr_band::n51,
                                                   nr_band::n75,
                                                   nr_band::n76,
                                                   nr_band::n77,
                                                   nr_band::n79,
                                                   nr_band::n81,
                                                   nr_band::n84,
                                                   nr_band::n98,
                                                   nr_band::n102};

  for (const auto band : some_non_fdd_bands) {
    ASSERT_FALSE(is_paired_spectrum(band));
  }
}

TEST(test_ssb_pattern, ssb_pattern_case_A)
{
  const std::array<nr_band, 16> case_c_bands{nr_band::n18,
                                             nr_band::n38,
                                             nr_band::n40,
                                             nr_band::n46,
                                             nr_band::n48,
                                             nr_band::n50,
                                             nr_band::n77,
                                             nr_band::n78,
                                             nr_band::n79,
                                             nr_band::n90,
                                             nr_band::n96,
                                             nr_band::n102,
                                             nr_band::n104,
                                             nr_band::n247,
                                             nr_band::n248,
                                             nr_band::n254};

  for (const auto band : all_nr_bands_fr1) {
    // Skip SSB case-C-only bands and SUL bands.
    if (std::any_of(
            case_c_bands.begin(), case_c_bands.end(), [band](nr_band non_a_band) { return band == non_a_band; }) or
        get_duplex_mode(band) == ocudu::duplex_mode::SUL) {
      continue;
    }
    ASSERT_EQ(ssb_pattern_case::A, get_ssb_pattern(band, subcarrier_spacing::kHz15));
  }
}

TEST(test_ssb_pattern, ssb_pattern_case_B)
{
  const std::array<nr_band, 5> case_b_bands{nr_band::n5, nr_band::n24, nr_band::n66, nr_band::n251, nr_band::n255};

  for (auto band : case_b_bands) {
    ASSERT_EQ(ssb_pattern_case::B, get_ssb_pattern(band, subcarrier_spacing::kHz30));
  }
}

TEST(test_ssb_pattern, ssb_pattern_case_C)
{
  const std::array<nr_band, 19> case_c_bands{nr_band::n34,
                                             nr_band::n38,
                                             nr_band::n39,
                                             nr_band::n40,
                                             nr_band::n41,
                                             nr_band::n46,
                                             nr_band::n48,
                                             nr_band::n50,
                                             nr_band::n77,
                                             nr_band::n78,
                                             nr_band::n79,
                                             nr_band::n90,
                                             nr_band::n96,
                                             nr_band::n101,
                                             nr_band::n102,
                                             nr_band::n104,
                                             nr_band::n247,
                                             nr_band::n248,
                                             nr_band::n254};
  for (auto band : case_c_bands) {
    ASSERT_EQ(ssb_pattern_case::C, get_ssb_pattern(band, subcarrier_spacing::kHz30));
  }
}

TEST(test_ssb_pattern, ssb_pattern_case_invalid)
{
  ASSERT_GT(ssb_pattern_case::invalid, get_ssb_pattern(nr_band::n1, subcarrier_spacing::kHz15));
  ASSERT_EQ(ssb_pattern_case::invalid, get_ssb_pattern(nr_band::n3, subcarrier_spacing::kHz30));
}

// The SSB table lookups stop at the first band above the requested one, so a row out of band order hides the bands
// that follow it.
TEST(test_ssb_pattern, ssb_pattern_case_d_fr2_bands)
{
  for (nr_band band : {nr_band::n257,
                       nr_band::n258,
                       nr_band::n259,
                       nr_band::n260,
                       nr_band::n261,
                       nr_band::n262,
                       nr_band::n508,
                       nr_band::n509,
                       nr_band::n510,
                       nr_band::n511,
                       nr_band::n512}) {
    ASSERT_EQ(ssb_pattern_case::D, get_ssb_pattern(band, subcarrier_spacing::kHz120)) << fmt::underlying(band);
    ASSERT_EQ(subcarrier_spacing::kHz120, get_most_suitable_ssb_scs(band, subcarrier_spacing::kHz120))
        << fmt::underlying(band);
  }
}

TEST(test_get_point_a_from_f_req, scs_kHz15)
{
  // Band n1, BWs are {5MHz, 10MHz, 15MHz, 20MHz, 50MHz}.
  ASSERT_DOUBLE_EQ(2122150000.0, get_abs_freq_point_a_from_f_ref(2124400000.0, 25, subcarrier_spacing::kHz15, 0));
  ASSERT_DOUBLE_EQ(2119390000.0, get_abs_freq_point_a_from_f_ref(2140000000.0, 25, subcarrier_spacing::kHz15, 102));
  ASSERT_DOUBLE_EQ(2074530000.0, get_abs_freq_point_a_from_f_ref(2167500000.0, 25, subcarrier_spacing::kHz15, 504));
  ASSERT_DOUBLE_EQ(2105420000.0, get_abs_freq_point_a_from_f_ref(2110100000.0, 52, subcarrier_spacing::kHz15, 0));
  ASSERT_DOUBLE_EQ(2116960000.0, get_abs_freq_point_a_from_f_ref(2140000000.0, 52, subcarrier_spacing::kHz15, 102));
  ASSERT_DOUBLE_EQ(2069600000.0, get_abs_freq_point_a_from_f_ref(2165000000.0, 52, subcarrier_spacing::kHz15, 504));
  ASSERT_DOUBLE_EQ(1969240000.0, get_abs_freq_point_a_from_f_ref(1975000000.0, 52, subcarrier_spacing::kHz15, 6));
  ASSERT_DOUBLE_EQ(2108090000.0, get_abs_freq_point_a_from_f_ref(2115200000.0, 79, subcarrier_spacing::kHz15, 0));
  ASSERT_DOUBLE_EQ(2064670000.0, get_abs_freq_point_a_from_f_ref(2162500000.0, 79, subcarrier_spacing::kHz15, 504));
  ASSERT_DOUBLE_EQ(1964310000.0, get_abs_freq_point_a_from_f_ref(1972500000.0, 79, subcarrier_spacing::kHz15, 6));
  ASSERT_DOUBLE_EQ(2150860000.0, get_abs_freq_point_a_from_f_ref(2160400000.0, 106, subcarrier_spacing::kHz15, 0));
  ASSERT_DOUBLE_EQ(2059740000.0, get_abs_freq_point_a_from_f_ref(2160000000.0, 106, subcarrier_spacing::kHz15, 504));
  ASSERT_DOUBLE_EQ(2097340000.0, get_abs_freq_point_a_from_f_ref(2140000000.0, 270, subcarrier_spacing::kHz15, 102));
  ASSERT_DOUBLE_EQ(1929620000.0, get_abs_freq_point_a_from_f_ref(1955000000.0, 270, subcarrier_spacing::kHz15, 6));

  // Band n5, BWs are {5MHz, 10MHz, 20MHz}.
  ASSERT_DOUBLE_EQ(860890000.0, get_abs_freq_point_a_from_f_ref(881500000.0, 25, subcarrier_spacing::kHz15, 102));
  ASSERT_DOUBLE_EQ(743530000.0, get_abs_freq_point_a_from_f_ref(836500000.0, 25, subcarrier_spacing::kHz15, 504));
  ASSERT_DOUBLE_EQ(869320000.0, get_abs_freq_point_a_from_f_ref(874000000.0, 52, subcarrier_spacing::kHz15, 0));
  ASSERT_DOUBLE_EQ(793600000.0, get_abs_freq_point_a_from_f_ref(889000000.0, 52, subcarrier_spacing::kHz15, 504));
  ASSERT_DOUBLE_EQ(738670000.0, get_abs_freq_point_a_from_f_ref(836500000.0, 79, subcarrier_spacing::kHz15, 504));
  ASSERT_DOUBLE_EQ(833310000.0, get_abs_freq_point_a_from_f_ref(841500000.0, 79, subcarrier_spacing::kHz15, 6));
  ASSERT_DOUBLE_EQ(824460000.0, get_abs_freq_point_a_from_f_ref(834000000.0, 106, subcarrier_spacing::kHz15, 0));
  ASSERT_DOUBLE_EQ(736240000.0, get_abs_freq_point_a_from_f_ref(836500000.0, 106, subcarrier_spacing::kHz15, 504));

  // Band n78, BWs are {10MHz, 15MHz, 20MHz, 25MHz, 30MHz, 40MHz, 50MHz}.
  ASSERT_DOUBLE_EQ(3615675000.0, get_abs_freq_point_a_from_f_ref(3620355000.0, 52, subcarrier_spacing::kHz15, 0));
  ASSERT_DOUBLE_EQ(3699600000.0, get_abs_freq_point_a_from_f_ref(3795000000.0, 52, subcarrier_spacing::kHz15, 504));
  ASSERT_DOUBLE_EQ(3613245000.0, get_abs_freq_point_a_from_f_ref(3620355000.0, 79, subcarrier_spacing::kHz15, 0));
  ASSERT_DOUBLE_EQ(3524520000.0, get_abs_freq_point_a_from_f_ref(3549990000.0, 79, subcarrier_spacing::kHz15, 102));
  ASSERT_DOUBLE_EQ(3610815000.0, get_abs_freq_point_a_from_f_ref(3620355000.0, 106, subcarrier_spacing::kHz15, 0));
  ASSERT_DOUBLE_EQ(3689730000.0, get_abs_freq_point_a_from_f_ref(3789990000.0, 106, subcarrier_spacing::kHz15, 504));
  ASSERT_DOUBLE_EQ(3519660000.0, get_abs_freq_point_a_from_f_ref(3549990000.0, 133, subcarrier_spacing::kHz15, 102));
  ASSERT_DOUBLE_EQ(3605955000.0, get_abs_freq_point_a_from_f_ref(3620355000.0, 160, subcarrier_spacing::kHz15, 0));
  ASSERT_DOUBLE_EQ(3517230000.0, get_abs_freq_point_a_from_f_ref(3549990000.0, 160, subcarrier_spacing::kHz15, 102));
  ASSERT_DOUBLE_EQ(3600915000.0, get_abs_freq_point_a_from_f_ref(3620355000.0, 216, subcarrier_spacing::kHz15, 0));
  ASSERT_DOUBLE_EQ(3669840000.0, get_abs_freq_point_a_from_f_ref(3780000000.0, 216, subcarrier_spacing::kHz15, 504));
  ASSERT_DOUBLE_EQ(3596055000.0, get_abs_freq_point_a_from_f_ref(3620355000.0, 270, subcarrier_spacing::kHz15, 0));
  ASSERT_DOUBLE_EQ(3507330000.0, get_abs_freq_point_a_from_f_ref(3549990000.0, 270, subcarrier_spacing::kHz15, 102));
}

TEST(test_get_point_a_from_f_req, scs_kHz30)
{
  // Band n3, BWs are {10MHz, 15MHz, 20MHz, 25MHz, 30MHz, 50MHz}.
  ASSERT_DOUBLE_EQ(1821380000.0, get_abs_freq_point_a_from_f_ref(1825700000.0, 24, subcarrier_spacing::kHz30, 0));
  ASSERT_DOUBLE_EQ(1773520000.0, get_abs_freq_point_a_from_f_ref(1780000000.0, 24, subcarrier_spacing::kHz30, 6));
  ASSERT_DOUBLE_EQ(1844460000.0, get_abs_freq_point_a_from_f_ref(1851300000.0, 38, subcarrier_spacing::kHz30, 0));
  ASSERT_DOUBLE_EQ(1684220000.0, get_abs_freq_point_a_from_f_ref(1872500000.0, 38, subcarrier_spacing::kHz30, 504));
  ASSERT_DOUBLE_EQ(1860220000.0, get_abs_freq_point_a_from_f_ref(1869400000.0, 51, subcarrier_spacing::kHz30, 0));
  ASSERT_DOUBLE_EQ(1796600000.0, get_abs_freq_point_a_from_f_ref(1842500000.0, 51, subcarrier_spacing::kHz30, 102));
  ASSERT_DOUBLE_EQ(1837800000.0, get_abs_freq_point_a_from_f_ref(1849500000.0, 65, subcarrier_spacing::kHz30, 0));
  ASSERT_DOUBLE_EQ(1758640000.0, get_abs_freq_point_a_from_f_ref(1772500000.0, 65, subcarrier_spacing::kHz30, 6));
  ASSERT_DOUBLE_EQ(1842060000.0, get_abs_freq_point_a_from_f_ref(1856100000.0, 78, subcarrier_spacing::kHz30, 0));
  ASSERT_DOUBLE_EQ(1791740000.0, get_abs_freq_point_a_from_f_ref(1842500000.0, 78, subcarrier_spacing::kHz30, 102));
  ASSERT_DOUBLE_EQ(1806060000.0, get_abs_freq_point_a_from_f_ref(1830000000.0, 133, subcarrier_spacing::kHz30, 0));
  ASSERT_DOUBLE_EQ(1542120000.0, get_abs_freq_point_a_from_f_ref(1747500000.0, 133, subcarrier_spacing::kHz30, 504));

  // Band n78, BWs that are tested are {15MHz, 20MHz, 30MHz, 50MHz, 80MHz, 100MHz}.
  ASSERT_DOUBLE_EQ(3697320000.0, get_abs_freq_point_a_from_f_ref(3704160000.0, 38, subcarrier_spacing::kHz30, 0));
  ASSERT_DOUBLE_EQ(3506430000.0, get_abs_freq_point_a_from_f_ref(3549990000.0, 38, subcarrier_spacing::kHz30, 102));
  ASSERT_DOUBLE_EQ(3694980000.0, get_abs_freq_point_a_from_f_ref(3704160000.0, 51, subcarrier_spacing::kHz30, 0));
  ASSERT_DOUBLE_EQ(3599370000.0, get_abs_freq_point_a_from_f_ref(3789990000.0, 51, subcarrier_spacing::kHz30, 504));
  ASSERT_DOUBLE_EQ(3690120000.0, get_abs_freq_point_a_from_f_ref(3704160000.0, 78, subcarrier_spacing::kHz30, 0));
  ASSERT_DOUBLE_EQ(3499230000.0, get_abs_freq_point_a_from_f_ref(3549990000.0, 78, subcarrier_spacing::kHz30, 102));
  ASSERT_DOUBLE_EQ(3680220000.0, get_abs_freq_point_a_from_f_ref(3704160000.0, 133, subcarrier_spacing::kHz30, 0));
  ASSERT_DOUBLE_EQ(3569610000.0, get_abs_freq_point_a_from_f_ref(3774990000.0, 133, subcarrier_spacing::kHz30, 504));
  ASSERT_DOUBLE_EQ(3665100000.0, get_abs_freq_point_a_from_f_ref(3704160000.0, 217, subcarrier_spacing::kHz30, 0));
  ASSERT_DOUBLE_EQ(3539490000.0, get_abs_freq_point_a_from_f_ref(3759990000.0, 217, subcarrier_spacing::kHz30, 504));
  ASSERT_DOUBLE_EQ(3655020000.0, get_abs_freq_point_a_from_f_ref(3704160000.0, 273, subcarrier_spacing::kHz30, 0));
  ASSERT_DOUBLE_EQ(3464130000.0, get_abs_freq_point_a_from_f_ref(3549990000.0, 273, subcarrier_spacing::kHz30, 102));
}

TEST(test_get_point_a_from_f_req, scs_kHz60)
{
  // Band n41, BWs are {40MHz, 50MHz, 60MHz, 70MHz, 80MHz, 90MHz, 100MHz}.
  ASSERT_DOUBLE_EQ(2671620000.0, get_abs_freq_point_a_from_f_ref(2689980000.0, 51, subcarrier_spacing::kHz60));
  ASSERT_DOUBLE_EQ(2666580000.0, get_abs_freq_point_a_from_f_ref(2689980000.0, 65, subcarrier_spacing::kHz60));
  ASSERT_DOUBLE_EQ(2661540000.0, get_abs_freq_point_a_from_f_ref(2689980000.0, 79, subcarrier_spacing::kHz60));
  ASSERT_DOUBLE_EQ(2656500000.0, get_abs_freq_point_a_from_f_ref(2689980000.0, 93, subcarrier_spacing::kHz60));
  ASSERT_DOUBLE_EQ(2651460000.0, get_abs_freq_point_a_from_f_ref(2689980000.0, 107, subcarrier_spacing::kHz60));
  ASSERT_DOUBLE_EQ(2646420000.0, get_abs_freq_point_a_from_f_ref(2689980000.0, 121, subcarrier_spacing::kHz60));
  ASSERT_DOUBLE_EQ(2641380000.0, get_abs_freq_point_a_from_f_ref(2689980000.0, 135, subcarrier_spacing::kHz60));

  // Band n78, BWs that are tested are {10MHz, 40MHz, 60MHz, 70MHz, 90MHz}.
  ASSERT_DOUBLE_EQ(3700200000.0, get_abs_freq_point_a_from_f_ref(3704160000.0, 11, subcarrier_spacing::kHz60));
  ASSERT_DOUBLE_EQ(3685800000.0, get_abs_freq_point_a_from_f_ref(3704160000.0, 51, subcarrier_spacing::kHz60));
  ASSERT_DOUBLE_EQ(3675720000.0, get_abs_freq_point_a_from_f_ref(3704160000.0, 79, subcarrier_spacing::kHz60));
  ASSERT_DOUBLE_EQ(3670680000.0, get_abs_freq_point_a_from_f_ref(3704160000.0, 93, subcarrier_spacing::kHz60));
  ASSERT_DOUBLE_EQ(3660600000.0, get_abs_freq_point_a_from_f_ref(3704160000.0, 121, subcarrier_spacing::kHz60));
}

TEST(test_get_f_req_from_f_req_point_a, scs_kHz15)
{
  // Band n1, BWs are {5MHz, 10MHz, 15MHz, 20MHz}.
  ASSERT_DOUBLE_EQ(2124400000.0, get_f_ref_from_abs_freq_point_a(2122150000.0, 25, subcarrier_spacing::kHz15));
  ASSERT_DOUBLE_EQ(2110100000.0, get_f_ref_from_abs_freq_point_a(2105420000.0, 52, subcarrier_spacing::kHz15));
  ASSERT_DOUBLE_EQ(2115200000.0, get_f_ref_from_abs_freq_point_a(2108090000.0, 79, subcarrier_spacing::kHz15));
  ASSERT_DOUBLE_EQ(2160400000.0, get_f_ref_from_abs_freq_point_a(2150860000.0, 106, subcarrier_spacing::kHz15));

  // Band n78, BWs are {10MHz, 15MHz, 20MHz, 30MHz, 40MHz, 50MHz}.
  ASSERT_DOUBLE_EQ(3620355000.0, get_f_ref_from_abs_freq_point_a(3615675000.0, 52, subcarrier_spacing::kHz15));
  ASSERT_DOUBLE_EQ(3620355000.0, get_f_ref_from_abs_freq_point_a(3613245000.0, 79, subcarrier_spacing::kHz15));
  ASSERT_DOUBLE_EQ(3620355000.0, get_f_ref_from_abs_freq_point_a(3610815000.0, 106, subcarrier_spacing::kHz15));
  ASSERT_DOUBLE_EQ(3620355000.0, get_f_ref_from_abs_freq_point_a(3605955000.0, 160, subcarrier_spacing::kHz15));
  ASSERT_DOUBLE_EQ(3620355000.0, get_f_ref_from_abs_freq_point_a(3600915000.0, 216, subcarrier_spacing::kHz15));
  ASSERT_DOUBLE_EQ(3620355000.0, get_f_ref_from_abs_freq_point_a(3596055000.0, 270, subcarrier_spacing::kHz15));

  // Band n7, BWs are {5MHz, 10MHz, 15MHz, 20MHz}.
  ASSERT_DOUBLE_EQ(2687500000.0, get_f_ref_from_abs_freq_point_a(2594530000.0, 25, subcarrier_spacing::kHz15, 504));
  ASSERT_DOUBLE_EQ(2565000000.0, get_f_ref_from_abs_freq_point_a(2559240000.0, 52, subcarrier_spacing::kHz15, 6));
  ASSERT_DOUBLE_EQ(2655000000.0, get_f_ref_from_abs_freq_point_a(2629530000.0, 79, subcarrier_spacing::kHz15, 102));
  ASSERT_DOUBLE_EQ(2535000000.0, get_f_ref_from_abs_freq_point_a(2434740000.0, 106, subcarrier_spacing::kHz15, 504));
}

TEST(test_get_f_req_from_f_req_point_a, scs_kHz30)
{
  // Band n3, BWs are {10MHz, 15MHz, 20MHz, 25MHz, 30MHz}.
  ASSERT_DOUBLE_EQ(1825700000.0, get_f_ref_from_abs_freq_point_a(1821380000.0, 24, subcarrier_spacing::kHz30));
  ASSERT_DOUBLE_EQ(1851300000.0, get_f_ref_from_abs_freq_point_a(1844460000.0, 38, subcarrier_spacing::kHz30));
  ASSERT_DOUBLE_EQ(1869400000.0, get_f_ref_from_abs_freq_point_a(1860220000.0, 51, subcarrier_spacing::kHz30));
  ASSERT_DOUBLE_EQ(1849500000.0, get_f_ref_from_abs_freq_point_a(1837800000.0, 65, subcarrier_spacing::kHz30));
  ASSERT_DOUBLE_EQ(1849500000.0, get_f_ref_from_abs_freq_point_a(1837800000.0, 65, subcarrier_spacing::kHz30));
  ASSERT_DOUBLE_EQ(1856100000.0, get_f_ref_from_abs_freq_point_a(1842060000.0, 78, subcarrier_spacing::kHz30));

  // Band n78, BWs that are tested are {15MHz, 20MHz, 30MHz, 50MHz, 80MHz, 100MHz}.
  ASSERT_DOUBLE_EQ(3704160000.0, get_f_ref_from_abs_freq_point_a(3697320000.0, 38, subcarrier_spacing::kHz30));
  ASSERT_DOUBLE_EQ(3704160000.0, get_f_ref_from_abs_freq_point_a(3694980000.0, 51, subcarrier_spacing::kHz30));
  ASSERT_DOUBLE_EQ(3704160000.0, get_f_ref_from_abs_freq_point_a(3690120000.0, 78, subcarrier_spacing::kHz30));
  ASSERT_DOUBLE_EQ(3704160000.0, get_f_ref_from_abs_freq_point_a(3680220000.0, 133, subcarrier_spacing::kHz30));
  ASSERT_DOUBLE_EQ(3704160000.0, get_f_ref_from_abs_freq_point_a(3665100000.0, 217, subcarrier_spacing::kHz30));
  ASSERT_DOUBLE_EQ(3704160000.0, get_f_ref_from_abs_freq_point_a(3655020000.0, 273, subcarrier_spacing::kHz30));

  // Band n48, BWs are {20, 40MHz, 50MHz, 90MHz, 100MHz}.
  ASSERT_DOUBLE_EQ(3624990000.0, get_f_ref_from_abs_freq_point_a(3579090000.0, 51, subcarrier_spacing::kHz30, 102));
  ASSERT_DOUBLE_EQ(3679980000.0, get_f_ref_from_abs_freq_point_a(3479460000.0, 106, subcarrier_spacing::kHz30, 504));
  ASSERT_DOUBLE_EQ(3675000000.0, get_f_ref_from_abs_freq_point_a(3469620000.0, 133, subcarrier_spacing::kHz30, 504));
  ASSERT_DOUBLE_EQ(3624990000.0, get_f_ref_from_abs_freq_point_a(3544170000.0, 245, subcarrier_spacing::kHz30, 102));
  ASSERT_DOUBLE_EQ(3649980000.0, get_f_ref_from_abs_freq_point_a(3419400000.0, 273, subcarrier_spacing::kHz30, 504));
}

TEST(test_get_f_req_from_f_req_point_a, scs_kHz60)
{
  // Band n41, BWs are {40MHz, 50MHz, 60MHz, 70MHz, 80MHz, 90MHz, 100MHz}.
  ASSERT_DOUBLE_EQ(2689980000.0, get_f_ref_from_abs_freq_point_a(2671620000.0, 51, subcarrier_spacing::kHz60));
  ASSERT_DOUBLE_EQ(2689980000.0, get_f_ref_from_abs_freq_point_a(2666580000.0, 65, subcarrier_spacing::kHz60));
  ASSERT_DOUBLE_EQ(2689980000.0, get_f_ref_from_abs_freq_point_a(2661540000.0, 79, subcarrier_spacing::kHz60));
  ASSERT_DOUBLE_EQ(2689980000.0, get_f_ref_from_abs_freq_point_a(2656500000.0, 93, subcarrier_spacing::kHz60));
  ASSERT_DOUBLE_EQ(2689980000.0, get_f_ref_from_abs_freq_point_a(2651460000.0, 107, subcarrier_spacing::kHz60));
  ASSERT_DOUBLE_EQ(2689980000.0, get_f_ref_from_abs_freq_point_a(2646420000.0, 121, subcarrier_spacing::kHz60));
  ASSERT_DOUBLE_EQ(2689980000.0, get_f_ref_from_abs_freq_point_a(2641380000.0, 135, subcarrier_spacing::kHz60));

  // Band n78, BWs that are tested are {10MHz, 40MHz, 60MHz, 70MHz, 90MHz}.
  ASSERT_DOUBLE_EQ(3704160000.0, get_f_ref_from_abs_freq_point_a(3700200000.0, 11, subcarrier_spacing::kHz60, 0));
  ASSERT_DOUBLE_EQ(3549990000.0, get_f_ref_from_abs_freq_point_a(3472590000.0, 11, subcarrier_spacing::kHz60, 102));
  ASSERT_DOUBLE_EQ(3704160000.0, get_f_ref_from_abs_freq_point_a(3685800000.0, 51, subcarrier_spacing::kHz60, 0));
  ASSERT_DOUBLE_EQ(3780000000.0, get_f_ref_from_abs_freq_point_a(3398760000.0, 51, subcarrier_spacing::kHz60, 504));
  ASSERT_DOUBLE_EQ(3704160000.0, get_f_ref_from_abs_freq_point_a(3675720000.0, 79, subcarrier_spacing::kHz60, 0));
  ASSERT_DOUBLE_EQ(3769980000.0, get_f_ref_from_abs_freq_point_a(3378660000.0, 79, subcarrier_spacing::kHz60, 504));
  ASSERT_DOUBLE_EQ(3704160000.0, get_f_ref_from_abs_freq_point_a(3670680000.0, 93, subcarrier_spacing::kHz60, 0));
  ASSERT_DOUBLE_EQ(3549990000.0, get_f_ref_from_abs_freq_point_a(3443070000.0, 93, subcarrier_spacing::kHz60, 102));
  ASSERT_DOUBLE_EQ(3704160000.0, get_f_ref_from_abs_freq_point_a(3660600000.0, 121, subcarrier_spacing::kHz60, 0));
  ASSERT_DOUBLE_EQ(3754980000.0, get_f_ref_from_abs_freq_point_a(3348540000.0, 121, subcarrier_spacing::kHz60, 504));
}

TEST(test_get_n_rbs_from_bw, scs_15kHz)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-BW-16-1");

  ASSERT_EQ(25, get_n_rbs_from_bw(bs_channel_bandwidth::MHz5, subcarrier_spacing::kHz15, frequency_range::FR1));
  ASSERT_EQ(52, get_n_rbs_from_bw(bs_channel_bandwidth::MHz10, subcarrier_spacing::kHz15, frequency_range::FR1));
  ASSERT_EQ(79, get_n_rbs_from_bw(bs_channel_bandwidth::MHz15, subcarrier_spacing::kHz15, frequency_range::FR1));
  ASSERT_EQ(106, get_n_rbs_from_bw(bs_channel_bandwidth::MHz20, subcarrier_spacing::kHz15, frequency_range::FR1));
  ASSERT_EQ(133, get_n_rbs_from_bw(bs_channel_bandwidth::MHz25, subcarrier_spacing::kHz15, frequency_range::FR1));
  ASSERT_EQ(160, get_n_rbs_from_bw(bs_channel_bandwidth::MHz30, subcarrier_spacing::kHz15, frequency_range::FR1));
  ASSERT_EQ(188, get_n_rbs_from_bw(bs_channel_bandwidth::MHz35, subcarrier_spacing::kHz15, frequency_range::FR1));
  ASSERT_EQ(216, get_n_rbs_from_bw(bs_channel_bandwidth::MHz40, subcarrier_spacing::kHz15, frequency_range::FR1));
  ASSERT_EQ(242, get_n_rbs_from_bw(bs_channel_bandwidth::MHz45, subcarrier_spacing::kHz15, frequency_range::FR1));
  ASSERT_EQ(270, get_n_rbs_from_bw(bs_channel_bandwidth::MHz50, subcarrier_spacing::kHz15, frequency_range::FR1));
  ASSERT_EQ(0, get_n_rbs_from_bw(bs_channel_bandwidth::MHz60, subcarrier_spacing::kHz15, frequency_range::FR1));
}

TEST(test_get_n_rbs_from_bw, scs_30kHz)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-BW-16-1");

  ASSERT_EQ(11, get_n_rbs_from_bw(bs_channel_bandwidth::MHz5, subcarrier_spacing::kHz30, frequency_range::FR1));
  ASSERT_EQ(24, get_n_rbs_from_bw(bs_channel_bandwidth::MHz10, subcarrier_spacing::kHz30, frequency_range::FR1));
  ASSERT_EQ(38, get_n_rbs_from_bw(bs_channel_bandwidth::MHz15, subcarrier_spacing::kHz30, frequency_range::FR1));
  ASSERT_EQ(51, get_n_rbs_from_bw(bs_channel_bandwidth::MHz20, subcarrier_spacing::kHz30, frequency_range::FR1));
  ASSERT_EQ(65, get_n_rbs_from_bw(bs_channel_bandwidth::MHz25, subcarrier_spacing::kHz30, frequency_range::FR1));
  ASSERT_EQ(78, get_n_rbs_from_bw(bs_channel_bandwidth::MHz30, subcarrier_spacing::kHz30, frequency_range::FR1));
  ASSERT_EQ(92, get_n_rbs_from_bw(bs_channel_bandwidth::MHz35, subcarrier_spacing::kHz30, frequency_range::FR1));
  ASSERT_EQ(106, get_n_rbs_from_bw(bs_channel_bandwidth::MHz40, subcarrier_spacing::kHz30, frequency_range::FR1));
  ASSERT_EQ(119, get_n_rbs_from_bw(bs_channel_bandwidth::MHz45, subcarrier_spacing::kHz30, frequency_range::FR1));
  ASSERT_EQ(133, get_n_rbs_from_bw(bs_channel_bandwidth::MHz50, subcarrier_spacing::kHz30, frequency_range::FR1));
  ASSERT_EQ(162, get_n_rbs_from_bw(bs_channel_bandwidth::MHz60, subcarrier_spacing::kHz30, frequency_range::FR1));
  ASSERT_EQ(189, get_n_rbs_from_bw(bs_channel_bandwidth::MHz70, subcarrier_spacing::kHz30, frequency_range::FR1));
  ASSERT_EQ(217, get_n_rbs_from_bw(bs_channel_bandwidth::MHz80, subcarrier_spacing::kHz30, frequency_range::FR1));
  ASSERT_EQ(245, get_n_rbs_from_bw(bs_channel_bandwidth::MHz90, subcarrier_spacing::kHz30, frequency_range::FR1));
  ASSERT_EQ(273, get_n_rbs_from_bw(bs_channel_bandwidth::MHz100, subcarrier_spacing::kHz30, frequency_range::FR1));
}

TEST(test_get_n_rbs_from_bw, scs_60kHz)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-BW-16-1");

  ASSERT_EQ(0, get_n_rbs_from_bw(bs_channel_bandwidth::MHz5, subcarrier_spacing::kHz60, frequency_range::FR1));
  ASSERT_EQ(11, get_n_rbs_from_bw(bs_channel_bandwidth::MHz10, subcarrier_spacing::kHz60, frequency_range::FR1));
  ASSERT_EQ(18, get_n_rbs_from_bw(bs_channel_bandwidth::MHz15, subcarrier_spacing::kHz60, frequency_range::FR1));
  ASSERT_EQ(24, get_n_rbs_from_bw(bs_channel_bandwidth::MHz20, subcarrier_spacing::kHz60, frequency_range::FR1));
  ASSERT_EQ(31, get_n_rbs_from_bw(bs_channel_bandwidth::MHz25, subcarrier_spacing::kHz60, frequency_range::FR1));
  ASSERT_EQ(38, get_n_rbs_from_bw(bs_channel_bandwidth::MHz30, subcarrier_spacing::kHz60, frequency_range::FR1));
  ASSERT_EQ(44, get_n_rbs_from_bw(bs_channel_bandwidth::MHz35, subcarrier_spacing::kHz60, frequency_range::FR1));
  ASSERT_EQ(51, get_n_rbs_from_bw(bs_channel_bandwidth::MHz40, subcarrier_spacing::kHz60, frequency_range::FR1));
  ASSERT_EQ(58, get_n_rbs_from_bw(bs_channel_bandwidth::MHz45, subcarrier_spacing::kHz60, frequency_range::FR1));
  ASSERT_EQ(65, get_n_rbs_from_bw(bs_channel_bandwidth::MHz50, subcarrier_spacing::kHz60, frequency_range::FR1));
  ASSERT_EQ(79, get_n_rbs_from_bw(bs_channel_bandwidth::MHz60, subcarrier_spacing::kHz60, frequency_range::FR1));
  ASSERT_EQ(93, get_n_rbs_from_bw(bs_channel_bandwidth::MHz70, subcarrier_spacing::kHz60, frequency_range::FR1));
  ASSERT_EQ(107, get_n_rbs_from_bw(bs_channel_bandwidth::MHz80, subcarrier_spacing::kHz60, frequency_range::FR1));
  ASSERT_EQ(121, get_n_rbs_from_bw(bs_channel_bandwidth::MHz90, subcarrier_spacing::kHz60, frequency_range::FR1));
  ASSERT_EQ(135, get_n_rbs_from_bw(bs_channel_bandwidth::MHz100, subcarrier_spacing::kHz60, frequency_range::FR1));
}

TEST(test_get_n_rbs_from_bw, scs_120kHz_fr2)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-BW-16-1");

  ASSERT_EQ(66, get_n_rbs_from_bw(bs_channel_bandwidth::MHz50, subcarrier_spacing::kHz60, frequency_range::FR2));
  ASSERT_EQ(132, get_n_rbs_from_bw(bs_channel_bandwidth::MHz100, subcarrier_spacing::kHz60, frequency_range::FR2));
  ASSERT_EQ(264, get_n_rbs_from_bw(bs_channel_bandwidth::MHz200, subcarrier_spacing::kHz60, frequency_range::FR2));
}

TEST(test_get_n_rbs_from_bw, scs_120kHz)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-BW-16-1");

  ASSERT_EQ(32, get_n_rbs_from_bw(bs_channel_bandwidth::MHz50, subcarrier_spacing::kHz120, frequency_range::FR2));
  ASSERT_EQ(66, get_n_rbs_from_bw(bs_channel_bandwidth::MHz100, subcarrier_spacing::kHz120, frequency_range::FR2));
  ASSERT_EQ(132, get_n_rbs_from_bw(bs_channel_bandwidth::MHz200, subcarrier_spacing::kHz120, frequency_range::FR2));
  ASSERT_EQ(264, get_n_rbs_from_bw(bs_channel_bandwidth::MHz400, subcarrier_spacing::kHz120, frequency_range::FR2));
}

TEST(test_get_n_rbs_from_bw, invalid_cases)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-BW-16-1");

  ASSERT_EQ(0, get_n_rbs_from_bw(bs_channel_bandwidth::MHz200, subcarrier_spacing::kHz60, frequency_range::FR1));
  ASSERT_EQ(0, get_n_rbs_from_bw(bs_channel_bandwidth::MHz400, subcarrier_spacing::kHz60, frequency_range::FR2));
  ASSERT_EQ(0, get_n_rbs_from_bw(bs_channel_bandwidth::MHz400, subcarrier_spacing::kHz15, frequency_range::FR2));
  ASSERT_EQ(0, get_n_rbs_from_bw(bs_channel_bandwidth::MHz400, subcarrier_spacing::kHz240, frequency_range::FR2));
  ASSERT_EQ(0, get_n_rbs_from_bw(bs_channel_bandwidth::MHz100, subcarrier_spacing::kHz120, frequency_range::FR1));
  // Bandwidths that are only defined for FR1 must not be looked up in the FR1 table when FR2 is requested.
  ASSERT_EQ(0, get_n_rbs_from_bw(bs_channel_bandwidth::MHz20, subcarrier_spacing::kHz60, frequency_range::FR2));
  ASSERT_EQ(0, get_n_rbs_from_bw(bs_channel_bandwidth::MHz5, subcarrier_spacing::kHz120, frequency_range::FR2));
}

TEST(test_get_min_channel_bw, invalid_cases)
{
  ASSERT_EQ(min_channel_bandwidth::MHz5, get_min_channel_bw(nr_band::n1, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n1, subcarrier_spacing::kHz30));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n1, subcarrier_spacing::kHz60));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n1, subcarrier_spacing::kHz120));

  ASSERT_EQ(min_channel_bandwidth::MHz5, get_min_channel_bw(nr_band::n3, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n3, subcarrier_spacing::kHz30));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n3, subcarrier_spacing::kHz60));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n3, subcarrier_spacing::kHz120));

  ASSERT_EQ(min_channel_bandwidth::MHz5, get_min_channel_bw(nr_band::n7, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n7, subcarrier_spacing::kHz30));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n7, subcarrier_spacing::kHz60));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n7, subcarrier_spacing::kHz120));

  ASSERT_EQ(min_channel_bandwidth::MHz5, get_min_channel_bw(nr_band::n20, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n20, subcarrier_spacing::kHz30));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n20, subcarrier_spacing::kHz60));

  ASSERT_EQ(min_channel_bandwidth::MHz5, get_min_channel_bw(nr_band::n76, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n76, subcarrier_spacing::kHz30));

  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n78, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n78, subcarrier_spacing::kHz30));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n78, subcarrier_spacing::kHz60));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n78, subcarrier_spacing::kHz120));

  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n79, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n79, subcarrier_spacing::kHz30));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n79, subcarrier_spacing::kHz60));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n79, subcarrier_spacing::kHz120));

  ASSERT_EQ(min_channel_bandwidth::MHz20, get_min_channel_bw(nr_band::n102, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::MHz20, get_min_channel_bw(nr_band::n102, subcarrier_spacing::kHz30));
  ASSERT_EQ(min_channel_bandwidth::MHz20, get_min_channel_bw(nr_band::n102, subcarrier_spacing::kHz60));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n102, subcarrier_spacing::kHz120));

  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n247, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n247, subcarrier_spacing::kHz30));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n247, subcarrier_spacing::kHz60));

  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n248, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n248, subcarrier_spacing::kHz30));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n248, subcarrier_spacing::kHz60));

  ASSERT_EQ(min_channel_bandwidth::MHz5, get_min_channel_bw(nr_band::n250, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n250, subcarrier_spacing::kHz30));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n250, subcarrier_spacing::kHz60));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n250, subcarrier_spacing::kHz120));

  ASSERT_EQ(min_channel_bandwidth::MHz5, get_min_channel_bw(nr_band::n251, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n251, subcarrier_spacing::kHz30));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n251, subcarrier_spacing::kHz60));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n251, subcarrier_spacing::kHz120));

  ASSERT_EQ(min_channel_bandwidth::MHz5, get_min_channel_bw(nr_band::n252, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n252, subcarrier_spacing::kHz30));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n252, subcarrier_spacing::kHz60));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n252, subcarrier_spacing::kHz120));

  ASSERT_EQ(min_channel_bandwidth::MHz5, get_min_channel_bw(nr_band::n253, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n253, subcarrier_spacing::kHz30));

  ASSERT_EQ(min_channel_bandwidth::MHz5, get_min_channel_bw(nr_band::n254, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n254, subcarrier_spacing::kHz30));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n254, subcarrier_spacing::kHz60));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n254, subcarrier_spacing::kHz120));

  ASSERT_EQ(min_channel_bandwidth::MHz5, get_min_channel_bw(nr_band::n255, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n255, subcarrier_spacing::kHz30));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n255, subcarrier_spacing::kHz60));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n255, subcarrier_spacing::kHz120));

  ASSERT_EQ(min_channel_bandwidth::MHz5, get_min_channel_bw(nr_band::n256, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n256, subcarrier_spacing::kHz30));
  ASSERT_EQ(min_channel_bandwidth::MHz10, get_min_channel_bw(nr_band::n256, subcarrier_spacing::kHz60));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n256, subcarrier_spacing::kHz120));

  ASSERT_EQ(min_channel_bandwidth::MHz50, get_min_channel_bw(nr_band::n257, subcarrier_spacing::kHz60));
  ASSERT_EQ(min_channel_bandwidth::MHz50, get_min_channel_bw(nr_band::n258, subcarrier_spacing::kHz60));
  ASSERT_EQ(min_channel_bandwidth::MHz50, get_min_channel_bw(nr_band::n260, subcarrier_spacing::kHz60));
  ASSERT_EQ(min_channel_bandwidth::MHz50, get_min_channel_bw(nr_band::n261, subcarrier_spacing::kHz60));
  ASSERT_EQ(min_channel_bandwidth::MHz50, get_min_channel_bw(nr_band::n257, subcarrier_spacing::kHz120));
  ASSERT_EQ(min_channel_bandwidth::MHz50, get_min_channel_bw(nr_band::n258, subcarrier_spacing::kHz120));
  ASSERT_EQ(min_channel_bandwidth::MHz50, get_min_channel_bw(nr_band::n260, subcarrier_spacing::kHz120));
  ASSERT_EQ(min_channel_bandwidth::MHz50, get_min_channel_bw(nr_band::n261, subcarrier_spacing::kHz120));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n257, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n258, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n260, subcarrier_spacing::kHz15));
  ASSERT_EQ(min_channel_bandwidth::invalid, get_min_channel_bw(nr_band::n261, subcarrier_spacing::kHz15));
}

TEST(test_is_valid_ssb_arfcn, mixed_bands)
{
  // ARFCN 427970 is a valid SSB ARFCN for n1, expect no error.
  ASSERT_TRUE(is_ssb_arfcn_valid_given_band(427970U, nr_band::n1, subcarrier_spacing::kHz15).has_value());
  // ARFCN 433970 is NOT a valid SSB ARFCN for n1, expect an error.
  ASSERT_FALSE(is_ssb_arfcn_valid_given_band(433970U, nr_band::n1, subcarrier_spacing::kHz15).has_value());

  // ARFCN 427970 is a valid SSB ARFCN for n1, expect no error.
  ASSERT_TRUE(is_ssb_arfcn_valid_given_band(755712U, nr_band::n46, subcarrier_spacing::kHz30).has_value());
  // ARFCN 433970 is NOT a valid SSB ARFCN for n1, expect an error.
  ASSERT_FALSE(is_ssb_arfcn_valid_given_band(785856U, nr_band::n46, subcarrier_spacing::kHz30).has_value());
}

TEST(test_dl_arfcn_validator, test_different_fdd_bands)
{
  // Get a random raster point from the band raster. If outside_raster is true, the function returns a point outside the
  // raster.
  auto get_rnd_raster_point = [](span<const uint32_t> raster, bool outside_raster = false) -> uint32_t {
    const uint32_t raster_step = raster[1];
    if (outside_raster) {
      return test_rng::bernoulli(0.5) ? raster.front() - raster_step : raster.back() + raster_step;
    }
    const unsigned nof_raster_points = (raster.back() - raster.front()) / raster_step + 1;
    return test_rng::uniform_int<unsigned>(0, nof_raster_points - 1) * raster_step + raster.front();
  };

  // Definition of UL rasters for different bands.
  constexpr std::array<uint32_t, 3> n1_raster  = {422000, 20, 434000};
  constexpr std::array<uint32_t, 3> n2_raster  = {386000, 20, 398000};
  constexpr std::array<uint32_t, 3> n3_raster  = {361000, 20, 376000};
  constexpr std::array<uint32_t, 3> n5_raster  = {173800, 20, 178800};
  constexpr std::array<uint32_t, 3> n7_raster  = {524000, 20, 538000};
  constexpr std::array<uint32_t, 3> n14_raster = {151600, 20, 153600};
  constexpr std::array<uint32_t, 3> n28_raster = {151600, 20, 160600};

  // FDD bands
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(nr_band::n1, get_rnd_raster_point(n1_raster), subcarrier_spacing::kHz15)
                  .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n1, get_rnd_raster_point(n1_raster, true), subcarrier_spacing::kHz15)
          .has_value());
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(nr_band::n2, get_rnd_raster_point(n2_raster), subcarrier_spacing::kHz15)
                  .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n2, get_rnd_raster_point(n2_raster, true), subcarrier_spacing::kHz15)
          .has_value());
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(nr_band::n3, get_rnd_raster_point(n3_raster), subcarrier_spacing::kHz15)
                  .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n3, get_rnd_raster_point(n3_raster, true), subcarrier_spacing::kHz15)
          .has_value());
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(nr_band::n5, get_rnd_raster_point(n5_raster), subcarrier_spacing::kHz15)
                  .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n5, get_rnd_raster_point(n5_raster, true), subcarrier_spacing::kHz15)
          .has_value());
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(nr_band::n7, get_rnd_raster_point(n7_raster), subcarrier_spacing::kHz15)
                  .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n7, get_rnd_raster_point(n7_raster, true), subcarrier_spacing::kHz15)
          .has_value());
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(nr_band::n14, get_rnd_raster_point(n14_raster), subcarrier_spacing::kHz15)
                  .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n14, get_rnd_raster_point(n14_raster, true), subcarrier_spacing::kHz15)
          .has_value());
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(nr_band::n28, get_rnd_raster_point(n28_raster), subcarrier_spacing::kHz15)
                  .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n28, get_rnd_raster_point(n28_raster, true), subcarrier_spacing::kHz15)
          .has_value());
  // Single UL ARFCN for n28, BW 40Mhz.
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n28, 155608, subcarrier_spacing::kHz15, ocudu::bs_channel_bandwidth::MHz40)
          .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n28, 155608, subcarrier_spacing::kHz15, ocudu::bs_channel_bandwidth::MHz20)
          .has_value());
}

TEST(test_dl_arfcn_validator, test_different_tdd_bands_with_regular_raster)
{
  // Get a random raster point from the band raster. If outside_raster is true, the function returns a point outside the
  // raster.
  auto get_rnd_raster_point = [](span<const uint32_t> raster, bool outside_raster = false) -> uint32_t {
    const uint32_t raster_step = raster[1];
    if (outside_raster) {
      return test_rng::bernoulli(0.5) ? raster.front() - raster_step : raster.back() + raster_step;
    }
    const unsigned nof_raster_points = (raster.back() - raster.front()) / raster_step + 1;
    return test_rng::uniform_int<unsigned>(0, nof_raster_points - 1) * raster_step + raster.front();
  };

  // Definition of UL rasters for different bands.
  constexpr std::array<uint32_t, 3> n34_raster  = {402000, 20, 405000};
  constexpr std::array<uint32_t, 3> n38_raster  = {514000, 20, 524000};
  constexpr std::array<uint32_t, 3> n39_raster  = {376000, 20, 384000};
  constexpr std::array<uint32_t, 3> n40_raster  = {460000, 20, 480000};
  constexpr std::array<uint32_t, 3> n50_raster  = {286400, 20, 303400};
  constexpr std::array<uint32_t, 3> n51_raster  = {285400, 20, 286400};
  constexpr std::array<uint32_t, 3> n53_raster  = {496700, 20, 499000};
  constexpr std::array<uint32_t, 3> n100_raster = {183880, 20, 185000};

  // TDD bands.
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(nr_band::n34, get_rnd_raster_point(n34_raster), subcarrier_spacing::kHz30)
                  .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n34, get_rnd_raster_point(n34_raster, true), subcarrier_spacing::kHz30)
          .has_value());
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(nr_band::n38, get_rnd_raster_point(n38_raster), subcarrier_spacing::kHz30)
                  .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n38, get_rnd_raster_point(n38_raster, true), subcarrier_spacing::kHz30)
          .has_value());
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(nr_band::n39, get_rnd_raster_point(n39_raster), subcarrier_spacing::kHz30)
                  .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n39, get_rnd_raster_point(n39_raster, true), subcarrier_spacing::kHz30)
          .has_value());
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(nr_band::n40, get_rnd_raster_point(n40_raster), subcarrier_spacing::kHz30)
                  .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n40, get_rnd_raster_point(n40_raster, true), subcarrier_spacing::kHz30)
          .has_value());
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(nr_band::n50, get_rnd_raster_point(n50_raster), subcarrier_spacing::kHz30)
                  .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n50, get_rnd_raster_point(n50_raster, true), subcarrier_spacing::kHz30)
          .has_value());
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(nr_band::n51, get_rnd_raster_point(n51_raster), subcarrier_spacing::kHz30)
                  .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n51, get_rnd_raster_point(n51_raster, true), subcarrier_spacing::kHz30)
          .has_value());
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(nr_band::n53, get_rnd_raster_point(n53_raster), subcarrier_spacing::kHz30)
                  .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n53, get_rnd_raster_point(n53_raster, true), subcarrier_spacing::kHz30)
          .has_value());
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(nr_band::n100, get_rnd_raster_point(n100_raster), subcarrier_spacing::kHz30)
                  .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n100, get_rnd_raster_point(n100_raster, true), subcarrier_spacing::kHz30)
          .has_value());
}

TEST(test_dl_arfcn_validator, test_tdd_bands_with_sparse_raster)
{
  // Band n46.
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n46, 788668U, subcarrier_spacing::kHz15, ocudu::bs_channel_bandwidth::MHz10)
          .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n46, 769332U, subcarrier_spacing::kHz15, ocudu::bs_channel_bandwidth::MHz10)
          .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n46, 774668U, subcarrier_spacing::kHz15, ocudu::bs_channel_bandwidth::MHz20)
          .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n46, 782000U, subcarrier_spacing::kHz15, ocudu::bs_channel_bandwidth::MHz20)
          .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n46, 770000U, subcarrier_spacing::kHz15, ocudu::bs_channel_bandwidth::MHz40)
          .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n46, 755334U, subcarrier_spacing::kHz15, ocudu::bs_channel_bandwidth::MHz40)
          .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n46, 778668U, subcarrier_spacing::kHz15, ocudu::bs_channel_bandwidth::MHz60)
          .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n46, 746000U, subcarrier_spacing::kHz15, ocudu::bs_channel_bandwidth::MHz60)
          .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n46, 746000U, subcarrier_spacing::kHz15, ocudu::bs_channel_bandwidth::MHz80)
          .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n46, 791000U, subcarrier_spacing::kHz15, ocudu::bs_channel_bandwidth::MHz80)
          .has_value());
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(
                  nr_band::n46, 791000U, subcarrier_spacing::kHz15, ocudu::bs_channel_bandwidth::MHz100)
                  .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n46, 782000U, subcarrier_spacing::kHz15, ocudu::bs_channel_bandwidth::MHz100)
                   .has_value());

  // Band n96.
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n96, 838332U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz20)
          .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n96, 827000U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz20)
          .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n96, 821668U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz40)
          .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n96, 857000U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz40)
          .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n96, 873000U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz60)
          .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n96, 859000U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz60)
          .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n96, 815000U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz80)
          .has_value());
  ASSERT_FALSE(
      is_dl_arfcn_valid_given_band(nr_band::n96, 798332U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz80)
          .has_value());
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(
                  nr_band::n96, 870332U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz100)
                  .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n96, 841668U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz100)
                   .has_value());

  // Band n102.
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(
                  nr_band::n102, 805000U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz20)
                  .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n102, 797668U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz20)
                   .has_value());
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(
                  nr_band::n102, 808332U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz40)
                  .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n102, 805000U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz40)
                   .has_value());
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(
                  nr_band::n102, 803668U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz60)
                  .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n102, 800332U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz60)
                   .has_value());
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(
                  nr_band::n102, 825668U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz80)
                  .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n102, 852000U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz80)
                   .has_value());
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(
                  nr_band::n102, 814332U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz100)
                  .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n102, 798332U, subcarrier_spacing::kHz30, ocudu::bs_channel_bandwidth::MHz100)
                   .has_value());
}

TEST(test_dl_arfcn_validator, test_tdd_bands_with_scs_dependent_raster)
{
  // Get a random raster point from the band raster. If outside_raster is true, the function returns a point outside the
  // raster.
  auto get_rnd_raster_point = [](span<const uint32_t> raster, bool outside_raster = false) -> uint32_t {
    const uint32_t raster_step = raster[1];
    if (outside_raster) {
      return test_rng::bernoulli(0.5) ? raster.front() - raster_step : raster.back() + raster_step;
    }
    const unsigned nof_raster_points = (raster.back() - raster.front()) / raster_step + 1;
    return test_rng::uniform_int<unsigned>(0, nof_raster_points - 1) * raster_step + raster.front();
  };

  // Definition of UL rasters for different bands.
  constexpr std::array<uint32_t, 3> n41_raster_scs_15  = {499200, 3, 537999};
  constexpr std::array<uint32_t, 3> n41_raster_scs_30  = {499200, 6, 537996};
  constexpr std::array<uint32_t, 3> n48_raster_scs_15  = {636667, 1, 646666};
  constexpr std::array<uint32_t, 3> n48_raster_scs_30  = {636668, 2, 646666};
  constexpr std::array<uint32_t, 3> n77_raster_scs_15  = {620000, 1, 680000};
  constexpr std::array<uint32_t, 3> n77_raster_scs_30  = {620000, 2, 680000};
  constexpr std::array<uint32_t, 3> n78_raster_scs_15  = {620000, 1, 653333};
  constexpr std::array<uint32_t, 3> n78_raster_scs_30  = {620000, 2, 653332};
  constexpr std::array<uint32_t, 3> n79_raster_scs_15  = {693334, 1, 733333};
  constexpr std::array<uint32_t, 3> n79_raster_scs_30  = {693334, 2, 733332};
  constexpr std::array<uint32_t, 3> n90_raster_scs_15  = {499200, 3, 537999};
  constexpr std::array<uint32_t, 3> n90_raster_scs_30  = {499200, 6, 537996};
  constexpr std::array<uint32_t, 3> n104_raster_scs_15 = {828334, 1, 875000};
  constexpr std::array<uint32_t, 3> n104_raster_scs_30 = {828334, 2, 875000};

  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n41, get_rnd_raster_point(n41_raster_scs_15), subcarrier_spacing::kHz15)
          .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n41, get_rnd_raster_point(n41_raster_scs_15, true), subcarrier_spacing::kHz15)
                   .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n41, get_rnd_raster_point(n41_raster_scs_30), subcarrier_spacing::kHz30)
          .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n41, get_rnd_raster_point(n41_raster_scs_30, true), subcarrier_spacing::kHz30)
                   .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n48, get_rnd_raster_point(n48_raster_scs_15), subcarrier_spacing::kHz15)
          .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n48, get_rnd_raster_point(n48_raster_scs_15, true), subcarrier_spacing::kHz15)
                   .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n48, get_rnd_raster_point(n48_raster_scs_30), subcarrier_spacing::kHz30)
          .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n48, get_rnd_raster_point(n48_raster_scs_30, true), subcarrier_spacing::kHz30)
                   .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n77, get_rnd_raster_point(n77_raster_scs_15), subcarrier_spacing::kHz15)
          .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n77, get_rnd_raster_point(n77_raster_scs_15, true), subcarrier_spacing::kHz15)
                   .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n77, get_rnd_raster_point(n77_raster_scs_30), subcarrier_spacing::kHz30)
          .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n77, get_rnd_raster_point(n77_raster_scs_30, true), subcarrier_spacing::kHz30)
                   .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n78, get_rnd_raster_point(n78_raster_scs_15), subcarrier_spacing::kHz15)
          .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n78, get_rnd_raster_point(n78_raster_scs_15, true), subcarrier_spacing::kHz15)
                   .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n78, get_rnd_raster_point(n78_raster_scs_30), subcarrier_spacing::kHz30)
          .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n78, get_rnd_raster_point(n78_raster_scs_30, true), subcarrier_spacing::kHz30)
                   .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n79, get_rnd_raster_point(n79_raster_scs_15), subcarrier_spacing::kHz15)
          .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n79, get_rnd_raster_point(n79_raster_scs_15, true), subcarrier_spacing::kHz15)
                   .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n79, get_rnd_raster_point(n79_raster_scs_30), subcarrier_spacing::kHz30)
          .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n79, get_rnd_raster_point(n79_raster_scs_30, true), subcarrier_spacing::kHz30)
                   .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n90, get_rnd_raster_point(n90_raster_scs_15), subcarrier_spacing::kHz15)
          .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n90, get_rnd_raster_point(n90_raster_scs_15, true), subcarrier_spacing::kHz15)
                   .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n90, get_rnd_raster_point(n90_raster_scs_30), subcarrier_spacing::kHz30)
          .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n90, get_rnd_raster_point(n90_raster_scs_30, true), subcarrier_spacing::kHz30)
                   .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n104, get_rnd_raster_point(n104_raster_scs_15), subcarrier_spacing::kHz15)
          .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n104, get_rnd_raster_point(n104_raster_scs_15, true), subcarrier_spacing::kHz15)
                   .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n104, get_rnd_raster_point(n104_raster_scs_30), subcarrier_spacing::kHz30)
          .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n104, get_rnd_raster_point(n104_raster_scs_30, true), subcarrier_spacing::kHz30)
                   .has_value());
}

TEST(test_dl_arfcn_validator, test_fdd_bands_with_scs_dependent_raster)
{
  // Get a random raster point from the band raster. If outside_raster is true, the function returns a point outside the
  // raster.
  auto get_rnd_raster_point = [](span<const uint32_t> raster, bool outside_raster = false) -> uint32_t {
    const uint32_t raster_step = raster[1];
    if (outside_raster) {
      return test_rng::bernoulli(0.5) ? raster.front() - raster_step : raster.back() + raster_step;
    }
    const unsigned nof_raster_points = (raster.back() - raster.front()) / raster_step + 1;
    return test_rng::uniform_int<unsigned>(0, nof_raster_points - 1) * raster_step + raster.front();
  };

  // n247 and n248 use a non-standard 15/30 kHz channel raster (like n41/n48/n77/n78/n79/n104) instead of the
  // default 100 kHz raster.
  constexpr std::array<uint32_t, 3> n247_raster_scs_15 = {1113334, 1, 1250000};
  constexpr std::array<uint32_t, 3> n247_raster_scs_30 = {1113334, 2, 1250000};
  constexpr std::array<uint32_t, 3> n248_raster_scs_15 = {1113334, 1, 1250000};
  constexpr std::array<uint32_t, 3> n248_raster_scs_30 = {1113334, 2, 1250000};

  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n247, get_rnd_raster_point(n247_raster_scs_15), subcarrier_spacing::kHz15)
          .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n247, get_rnd_raster_point(n247_raster_scs_15, true), subcarrier_spacing::kHz15)
                   .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n247, get_rnd_raster_point(n247_raster_scs_30), subcarrier_spacing::kHz30)
          .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n247, get_rnd_raster_point(n247_raster_scs_30, true), subcarrier_spacing::kHz30)
                   .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n248, get_rnd_raster_point(n248_raster_scs_15), subcarrier_spacing::kHz15)
          .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n248, get_rnd_raster_point(n248_raster_scs_15, true), subcarrier_spacing::kHz15)
                   .has_value());
  ASSERT_TRUE(
      is_dl_arfcn_valid_given_band(nr_band::n248, get_rnd_raster_point(n248_raster_scs_30), subcarrier_spacing::kHz30)
          .has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(
                   nr_band::n248, get_rnd_raster_point(n248_raster_scs_30, true), subcarrier_spacing::kHz30)
                   .has_value());
}

TEST(test_ul_arfcn_validator, test_different_bands)
{
  // Get a random raster point from the band raster. If outside_raster is true, the function returns a point outside the
  // raster.
  auto get_rnd_raster_point = [](span<const uint32_t> raster, bool outside_raster = false) -> uint32_t {
    const uint32_t raster_step = raster[1];
    if (outside_raster) {
      return test_rng::bernoulli(0.5) ? raster.front() - raster_step : raster.back() + raster_step;
    }
    const unsigned nof_raster_points = (raster.back() - raster.front()) / raster_step + 1;
    return test_rng::uniform_int<unsigned>(0, nof_raster_points - 1) * raster_step + raster.front();
  };

  // Definition of UL rasters for different bands.
  constexpr std::array<uint32_t, 3> n2_raster  = {370000, 20, 382000};
  constexpr std::array<uint32_t, 3> n3_raster  = {342000, 20, 357000};
  constexpr std::array<uint32_t, 3> n7_raster  = {500000, 20, 514000};
  constexpr std::array<uint32_t, 3> n14_raster = {157600, 20, 159600};
  constexpr std::array<uint32_t, 3> n28_raster = {140600, 20, 149600};

  ASSERT_TRUE(is_ul_arfcn_valid_given_band(nr_band::n2, get_rnd_raster_point(n2_raster)).has_value());
  ASSERT_FALSE(is_ul_arfcn_valid_given_band(nr_band::n2, get_rnd_raster_point(n2_raster, true)).has_value());
  ASSERT_TRUE(is_ul_arfcn_valid_given_band(nr_band::n3, get_rnd_raster_point(n3_raster)).has_value());
  ASSERT_FALSE(is_ul_arfcn_valid_given_band(nr_band::n3, get_rnd_raster_point(n3_raster, true)).has_value());
  ASSERT_TRUE(is_ul_arfcn_valid_given_band(nr_band::n7, get_rnd_raster_point(n7_raster)).has_value());
  ASSERT_FALSE(is_ul_arfcn_valid_given_band(nr_band::n7, get_rnd_raster_point(n7_raster, true)).has_value());
  ASSERT_TRUE(is_ul_arfcn_valid_given_band(nr_band::n14, get_rnd_raster_point(n14_raster)).has_value());
  ASSERT_FALSE(is_ul_arfcn_valid_given_band(nr_band::n14, get_rnd_raster_point(n14_raster, true)).has_value());
  ASSERT_TRUE(is_ul_arfcn_valid_given_band(nr_band::n28, get_rnd_raster_point(n28_raster)).has_value());
  ASSERT_FALSE(is_ul_arfcn_valid_given_band(nr_band::n28, get_rnd_raster_point(n28_raster, true)).has_value());
  // Single UL ARFCN for n28, BW 40Mhz.
  ASSERT_TRUE(is_ul_arfcn_valid_given_band(nr_band::n28, 144608, bs_channel_bandwidth::MHz40).has_value());
  // Let's provide a n14 frequency to n28.
  ASSERT_FALSE(is_ul_arfcn_valid_given_band(nr_band::n28, 157600).has_value());
}

TEST(test_ul_arfcn_validator, test_fdd_bands_with_scs_dependent_raster)
{
  // Get a random raster point from the band raster. If outside_raster is true, the function returns a point outside the
  // raster.
  auto get_rnd_raster_point = [](span<const uint32_t> raster, bool outside_raster = false) -> uint32_t {
    const uint32_t raster_step = raster[1];
    if (outside_raster) {
      return test_rng::bernoulli(0.5) ? raster.front() - raster_step : raster.back() + raster_step;
    }
    const unsigned nof_raster_points = (raster.back() - raster.front()) / raster_step + 1;
    return test_rng::uniform_int<unsigned>(0, nof_raster_points - 1) * raster_step + raster.front();
  };

  // n247, n248 use a non-standard 15/30 kHz UL raster.
  constexpr std::array<uint32_t, 3> n247_raster_scs_15 = {1316667, 1, 1333333};
  constexpr std::array<uint32_t, 3> n247_raster_scs_30 = {1316668, 2, 1333332};
  constexpr std::array<uint32_t, 3> n248_raster_scs_15 = {1333334, 1, 1366666};
  constexpr std::array<uint32_t, 3> n248_raster_scs_30 = {1333334, 2, 1366666};

  ASSERT_TRUE(is_ul_arfcn_valid_given_band(nr_band::n247,
                                           get_rnd_raster_point(n247_raster_scs_15),
                                           bs_channel_bandwidth::MHz10,
                                           subcarrier_spacing::kHz15)
                  .has_value());
  ASSERT_TRUE(is_ul_arfcn_valid_given_band(nr_band::n247,
                                           get_rnd_raster_point(n247_raster_scs_30),
                                           bs_channel_bandwidth::MHz10,
                                           subcarrier_spacing::kHz30)
                  .has_value());
  ASSERT_TRUE(is_ul_arfcn_valid_given_band(nr_band::n248,
                                           get_rnd_raster_point(n248_raster_scs_15),
                                           bs_channel_bandwidth::MHz10,
                                           subcarrier_spacing::kHz15)
                  .has_value());
  ASSERT_TRUE(is_ul_arfcn_valid_given_band(nr_band::n248,
                                           get_rnd_raster_point(n248_raster_scs_30),
                                           bs_channel_bandwidth::MHz10,
                                           subcarrier_spacing::kHz30)
                  .has_value());
}

class custom_band_test : public ::testing::Test
{
protected:
  void SetUp() override
  {
    band_helper::custom_band_config tdd;
    tdd.band          = uint_to_nr_band(109);
    tdd.delta_f_rast  = delta_freq_raster::kHz30;
    tdd.dl_nref_first = 620100;
    tdd.dl_nref_step  = 20;
    tdd.dl_nref_last  = 625000;
    tdd.ul_nref_first = 0; // TDD
    tdd.ssb_scs       = subcarrier_spacing::kHz30;
    tdd.ssb_case_c    = true;
    tdd.delta_gscn    = 3;

    band_helper::custom_band_config fdd;
    fdd.band          = uint_to_nr_band(200);
    fdd.delta_f_rast  = delta_freq_raster::kHz100;
    fdd.dl_nref_first = 386000;
    fdd.dl_nref_step  = 20;
    fdd.dl_nref_last  = 398000;
    fdd.ul_nref_first = 370000;
    fdd.ul_nref_step  = 20;
    fdd.ul_nref_last  = 382000;
    fdd.ssb_scs       = subcarrier_spacing::kHz15;

    band_helper::custom_band_config ntn;
    ntn.band          = uint_to_nr_band(300);
    ntn.delta_f_rast  = delta_freq_raster::kHz100;
    ntn.dl_nref_first = 322000;
    ntn.dl_nref_step  = 20;
    ntn.dl_nref_last  = 325300;
    ntn.ul_nref_first = 496700;
    ntn.ul_nref_step  = 20;
    ntn.ul_nref_last  = 500000;
    ntn.ssb_scs       = subcarrier_spacing::kHz15;
    ntn.ntn           = true;

    std::array<band_helper::custom_band_config, 3> bands = {tdd, fdd, ntn};
    band_helper::register_custom_bands(bands);
  }
  void TearDown() override { band_helper::register_custom_bands({}); }
};

TEST_F(custom_band_test, duplex_mode_tdd)
{
  ASSERT_EQ(duplex_mode::TDD, get_duplex_mode(uint_to_nr_band(109)));
}

TEST_F(custom_band_test, duplex_mode_fdd)
{
  ASSERT_EQ(duplex_mode::FDD, get_duplex_mode(uint_to_nr_band(200)));
}

TEST_F(custom_band_test, band_from_dl_arfcn)
{
  ASSERT_EQ(uint_to_nr_band(109), get_band_from_dl_arfcn(620100U));
  ASSERT_EQ(uint_to_nr_band(109), get_band_from_dl_arfcn(625000U));
  // Test wrong step.
  ASSERT_NE(uint_to_nr_band(109), get_band_from_dl_arfcn(620110U));
  ASSERT_EQ(uint_to_nr_band(200), get_band_from_dl_arfcn(386000U));
}

TEST_F(custom_band_test, dl_arfcn_valid)
{
  ASSERT_TRUE(is_dl_arfcn_valid_given_band(uint_to_nr_band(109), 620100U, subcarrier_spacing::kHz30).has_value());
  ASSERT_FALSE(is_dl_arfcn_valid_given_band(uint_to_nr_band(109), 619000U, subcarrier_spacing::kHz30).has_value());
}

TEST_F(custom_band_test, ul_arfcn_tdd)
{
  ASSERT_EQ(arfcn_t{620100U}, get_ul_arfcn_from_dl_arfcn(620100U, uint_to_nr_band(109)));
}

TEST_F(custom_band_test, ul_arfcn_fdd)
{
  ASSERT_EQ(arfcn_t{370000U}, get_ul_arfcn_from_dl_arfcn(386000U, uint_to_nr_band(200)));
}

TEST_F(custom_band_test, ssb_pattern)
{
  ASSERT_EQ(ssb_pattern_case::C, get_ssb_pattern(uint_to_nr_band(109), subcarrier_spacing::kHz30));
  ASSERT_EQ(ssb_pattern_case::A, get_ssb_pattern(uint_to_nr_band(200), subcarrier_spacing::kHz15));
  ASSERT_EQ(ssb_pattern_case::invalid, get_ssb_pattern(uint_to_nr_band(109), subcarrier_spacing::kHz15));
}

TEST_F(custom_band_test, ntn_flag)
{
  ASSERT_FALSE(is_ntn_band(uint_to_nr_band(109)));
  ASSERT_TRUE(is_ntn_band(uint_to_nr_band(300)));
  // Standard NTN bands still work.
  ASSERT_TRUE(is_ntn_band(nr_band::n254));
}

TEST_F(custom_band_test, freq_range_fr1)
{
  // Band 109 has dl_arfcn_min=620100 < 2016667 (FR1 threshold).
  ASSERT_EQ(frequency_range::FR1, get_freq_range(uint_to_nr_band(109)));
}

TEST_F(custom_band_test, clear_restores_unknown)
{
  band_helper::register_custom_bands({});
  ASSERT_EQ(duplex_mode::INVALID, get_duplex_mode(uint_to_nr_band(109)));
  ASSERT_FALSE(is_ntn_band(uint_to_nr_band(300)));
}

// FR2-NTN bands n510-n512 (TS 38.101-5): FDD, downlink below 24.25 GHz on the 15 kHz global raster, uplink on the FR2
// raster, SSB on every 12th GSCN of the 3-24.25 GHz synchronization raster.
TEST(test_fr2_ntn_bands, band_properties)
{
  for (nr_band band : {nr_band::n510, nr_band::n511, nr_band::n512}) {
    EXPECT_EQ(frequency_range::FR2, band_helper::get_freq_range(band));
    EXPECT_EQ(duplex_mode::FDD, band_helper::get_duplex_mode(band));
    EXPECT_TRUE(band_helper::is_ntn_band(band));
    EXPECT_EQ(ssb_pattern_case::D, band_helper::get_ssb_pattern(band, subcarrier_spacing::kHz120));
  }
}

TEST(test_fr2_ntn_bands, arfcn_validity)
{
  // 18999.96 MHz, on the 120 kHz downlink raster 1553336 <8> 1746664 (Table 5.4.2.3-3, TS 38.101-5).
  const arfcn_t dl_arfcn{1666664};
  const arfcn_t off_raster_dl_arfcn{dl_arfcn.value() + 1};
  // The uplink keeps the downlink offset from the band edge: 27500.04 + 1699.92 MHz = 29199.96 MHz.
  const arfcn_t           expected_ul_arfcn{2099165};
  static constexpr double expected_ul_freq_hz = 29199.96e6;
  static constexpr double freq_tolerance_hz   = 1.0;
  const arfcn_t           no_ul_arfcn{0};

  EXPECT_TRUE(band_helper::is_dl_arfcn_valid_given_band(
                  nr_band::n512, dl_arfcn, subcarrier_spacing::kHz120, bs_channel_bandwidth::MHz100)
                  .has_value());
  EXPECT_FALSE(band_helper::is_dl_arfcn_valid_given_band(
                   nr_band::n512, off_raster_dl_arfcn, subcarrier_spacing::kHz120, bs_channel_bandwidth::MHz100)
                   .has_value());
  EXPECT_EQ(nr_band::n510, band_helper::get_band_from_dl_arfcn(dl_arfcn));

  const arfcn_t ul_arfcn = band_helper::get_ul_arfcn_from_dl_arfcn(dl_arfcn, nr_band::n512);
  EXPECT_EQ(expected_ul_arfcn, ul_arfcn);
  EXPECT_NEAR(expected_ul_freq_hz, band_helper::nr_arfcn_to_freq(ul_arfcn), freq_tolerance_hz);
  EXPECT_TRUE(band_helper::is_ul_arfcn_valid_given_band(
                  nr_band::n512, ul_arfcn, bs_channel_bandwidth::MHz100, subcarrier_spacing::kHz120)
                  .has_value());
  // n510's uplink ends at 28350 MHz, too close for that offset.
  EXPECT_EQ(no_ul_arfcn, band_helper::get_ul_arfcn_from_dl_arfcn(dl_arfcn, nr_band::n510));
}

TEST(test_fr2_ntn_bands, gscn_raster)
{
  // 120 kHz SSB on GSCN 17448 <12> 19428 (Table 5.4.3.3-2, TS 38.101-5).
  static constexpr unsigned first_gscn = 17448;
  static constexpr unsigned gscn_step  = 12;
  static constexpr unsigned nof_steps  = 100;
  static constexpr unsigned valid_gscn = first_gscn + gscn_step * nof_steps;

  EXPECT_TRUE(band_helper::is_gscn_valid_given_band(
                  valid_gscn, nr_band::n512, subcarrier_spacing::kHz120, bs_channel_bandwidth::MHz100)
                  .has_value());
  EXPECT_FALSE(band_helper::is_gscn_valid_given_band(
                   valid_gscn + 1, nr_band::n512, subcarrier_spacing::kHz120, bs_channel_bandwidth::MHz100)
                   .has_value());
}

// FR2-NTN Ku bands n508 and n509 (TS 38.101-5): FDD, both links below 24.25 GHz on the 15 kHz global raster, 120 kHz
// SCS only, SSB on every 12th GSCN from 12864.
TEST(test_fr2_ntn_ku_bands, band_properties)
{
  for (nr_band band : {nr_band::n508, nr_band::n509}) {
    EXPECT_EQ(frequency_range::FR2, band_helper::get_freq_range(band));
    EXPECT_EQ(duplex_mode::FDD, band_helper::get_duplex_mode(band));
    EXPECT_TRUE(band_helper::is_ntn_band(band));
    EXPECT_EQ(ssb_pattern_case::D, band_helper::get_ssb_pattern(band, subcarrier_spacing::kHz120));
    EXPECT_EQ(min_channel_bandwidth::MHz50, band_helper::get_min_channel_bw(band, subcarrier_spacing::kHz120));
    EXPECT_EQ(min_channel_bandwidth::invalid, band_helper::get_min_channel_bw(band, subcarrier_spacing::kHz60));
    EXPECT_EQ(std::make_pair(12864U, 12U), band_helper::get_fr2_ntn_gscn_raster(band, subcarrier_spacing::kHz120));
    EXPECT_FALSE(band_helper::get_fr2_ntn_gscn_raster(band, subcarrier_spacing::kHz240).has_value());
  }
}

TEST(test_fr2_ntn_ku_bands, arfcn_validity)
{
  // 10800 MHz, on the 120 kHz downlink raster 1113336 <8> 1250000 (Table 5.4.2.3-3, TS 38.101-5).
  const arfcn_t dl_arfcn{1120000};
  const arfcn_t off_raster_dl_arfcn{dl_arfcn.value() + 1};
  // 12000 MHz, too far from the lower band edge for the uplink of n508 to keep the same offset.
  const arfcn_t           high_dl_arfcn{1200000};
  static constexpr double freq_tolerance_hz = 1.0;
  const arfcn_t           no_ul_arfcn{0};

  for (nr_band band : {nr_band::n508, nr_band::n509}) {
    EXPECT_TRUE(band_helper::is_dl_arfcn_valid_given_band(
                    band, dl_arfcn, subcarrier_spacing::kHz120, bs_channel_bandwidth::MHz100)
                    .has_value());
    EXPECT_FALSE(band_helper::is_dl_arfcn_valid_given_band(
                     band, off_raster_dl_arfcn, subcarrier_spacing::kHz120, bs_channel_bandwidth::MHz100)
                     .has_value());
    // There is no 60 kHz raster in these bands.
    EXPECT_FALSE(band_helper::is_dl_arfcn_valid_given_band(
                     band, dl_arfcn, subcarrier_spacing::kHz60, bs_channel_bandwidth::MHz100)
                     .has_value());
  }
  // The Ku downlink overlaps FR1-NTN n247, which comes first in the band table, so the band must be configured.
  EXPECT_EQ(nr_band::n247, band_helper::get_band_from_dl_arfcn(dl_arfcn));

  // The uplink keeps the downlink offset from the band edge: 13750.08 + 99.96 MHz for n508, 14000.04 + 99.96 MHz for
  // n509.
  const arfcn_t ul_arfcn_n508 = band_helper::get_ul_arfcn_from_dl_arfcn(dl_arfcn, nr_band::n508);
  EXPECT_EQ(arfcn_t{1323336}, ul_arfcn_n508);
  EXPECT_NEAR(13850.04e6, band_helper::nr_arfcn_to_freq(ul_arfcn_n508), freq_tolerance_hz);
  EXPECT_TRUE(band_helper::is_ul_arfcn_valid_given_band(
                  nr_band::n508, ul_arfcn_n508, bs_channel_bandwidth::MHz100, subcarrier_spacing::kHz120)
                  .has_value());

  const arfcn_t ul_arfcn_n509 = band_helper::get_ul_arfcn_from_dl_arfcn(dl_arfcn, nr_band::n509);
  EXPECT_EQ(arfcn_t{1340000}, ul_arfcn_n509);
  EXPECT_NEAR(14100.0e6, band_helper::nr_arfcn_to_freq(ul_arfcn_n509), freq_tolerance_hz);
  EXPECT_TRUE(band_helper::is_ul_arfcn_valid_given_band(
                  nr_band::n509, ul_arfcn_n509, bs_channel_bandwidth::MHz100, subcarrier_spacing::kHz120)
                  .has_value());

  EXPECT_EQ(no_ul_arfcn, band_helper::get_ul_arfcn_from_dl_arfcn(high_dl_arfcn, nr_band::n508));
}

TEST(test_fr2_ntn_ku_bands, gscn_raster)
{
  // 120 kHz SSB on GSCN 12864 <12> 14256 (Table 5.4.3.3-2, TS 38.101-5).
  static constexpr unsigned first_gscn = 12864;
  static constexpr unsigned gscn_step  = 12;
  static constexpr unsigned last_gscn  = 14256;

  for (nr_band band : {nr_band::n508, nr_band::n509}) {
    for (unsigned gscn : {first_gscn, first_gscn + gscn_step * 50, last_gscn}) {
      EXPECT_TRUE(
          band_helper::is_gscn_valid_given_band(gscn, band, subcarrier_spacing::kHz120, bs_channel_bandwidth::MHz100)
              .has_value());
    }
    for (unsigned gscn : {first_gscn - gscn_step, first_gscn + 1, last_gscn + gscn_step}) {
      EXPECT_FALSE(
          band_helper::is_gscn_valid_given_band(gscn, band, subcarrier_spacing::kHz120, bs_channel_bandwidth::MHz100)
              .has_value());
    }
  }
}

TEST(test_fr2_ntn_ku_bands, ssb_placed_on_ku_raster)
{
  // 100 MHz at 120 kHz SCS, as per Table 5.3.2-2, TS 38.104.
  static constexpr unsigned n_rbs                 = 66;
  static constexpr uint8_t  max_coreset0_duration = 2;
  const arfcn_t             dl_arfcn{1120000};

  const auto ssb_loc = band_helper::get_ssb_coreset0_freq_location(dl_arfcn,
                                                                   nr_band::n508,
                                                                   n_rbs,
                                                                   subcarrier_spacing::kHz120,
                                                                   subcarrier_spacing::kHz120,
                                                                   search_space0_index{0},
                                                                   max_coreset0_duration);
  ASSERT_TRUE(ssb_loc.has_value());

  const std::optional<unsigned> gscn =
      band_helper::get_gscn_from_ss_ref(band_helper::nr_arfcn_to_freq(ssb_loc->ssb_arfcn));
  ASSERT_TRUE(gscn.has_value());
  EXPECT_TRUE(band_helper::is_gscn_valid_given_band(
                  *gscn, nr_band::n508, subcarrier_spacing::kHz120, bs_channel_bandwidth::MHz100)
                  .has_value());
}

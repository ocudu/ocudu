// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "mcs_calculator.h"
#include "ocudu/adt/span.h"
#include "ocudu/support/ocudu_assert.h"

using namespace ocudu;

static constexpr unsigned CQI_TABLE_SIZE = 16;

// The table below performs the mapping of the CQI into the closest MCS, based on the corresponding spectral efficiency.
// The mapping works as follows:
// - With respect to TS 38.214 V15.14.0,
//   CQI_table_idx:
//                1 -> Table 5.2.2.1-2.
//                2 -> Table 5.2.2.1-3.
//                3 -> Table 5.2.2.1-4.
// - With respect to TS 38.214 V15.14.0,
//   MCS_table_idx:
//                1 -> Table 5.1.3.1-1.
//                2 -> Table 5.1.3.1-2.
//                3 -> Table 5.1.3.1-3
// - it is assumed that MCS_table_idx == CQI_table_idx, which is given by \c mcs_table, as per TS 38.331.
// - select spectral efficiency from the CQI from tables Table 5.2.2.1-2, Table 5.2.2.1-3, or Table 5.2.2.1-4.
// - select MCS corresponding to same spectral efficiency from Table 5.1.3.1-1, Table 5.1.3.1-2, or Table 5.1.3.1-3..
//
// The array cqi_to_mcs_table[MCS_table_idx][CQI] provides the mapping of the CQI to the MCS corresponding, based on
// MCS_table_idx.
static constexpr int cqi_to_mcs_table[3][CQI_TABLE_SIZE] = {
    // clang-format off
    // CQI Table 1 and MCS_table_idx 1
    {-1, 0, 0, 2, 4, 6, 8, 11, 13, 15, 18, 20, 22, 24, 26, 28},
    // CQI Table 2 and MCS_table_idx 2
    {-1, 0, 1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27},
    // CQI Table 3 and MCS_table_idx 3
    {-1, 0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28}
    // clang-format on
};

// Minimum estimated PUSCH SINR in dB for each MCS index, at a first transmission BLER of 10%; the n-th element is for
// MCS index n. Derived with pusch_snr_mcs_calculator over AWGN, with 50 PRB, one receive port, one layer, DMRS
// additional position 2 and 10 LDPC iterations. OLLA compensates for other channels.

// For 64QAM PUSCH MCS table.
static constexpr std::array<double, 29> ul_snr_mcs_table = {
    // clang-format off
    /* MCS      0       1       2       3       4       5       6       7       8       9 */
      -5.17,  -4.07,  -3.15,  -1.88,  -0.85,   0.16,   1.04,   2.03,   2.84,   3.88,
    /* MCS     10      11      12      13      14      15      16      17      18      19 */
       4.23,   4.92,   5.96,   6.71,   7.83,   8.66,   9.34,  10.04,  10.53,  11.56,
    /* MCS     20      21      22      23      24      25      26      27      28 */
      12.53,  13.16,  14.23,  15.26,  16.18,  17.16,  18.28,  18.82,  20.45
    // clang-format on
};

// For 256QAM PUSCH MCS table.
static constexpr std::array<double, 28> ul_snr_256qam_mcs_table = {
    // clang-format off
    /* MCS      0       1       2       3       4       5       6       7       8       9 */
      -5.15,  -3.16,  -0.84,   1.05,   2.86,   4.89,   5.94,   6.72,   7.83,   8.65,
    /* MCS     10      11      12      13      14      15      16      17      18      19 */
       9.33,  10.51,  11.55,  12.55,  13.22,  14.30,  15.27,  16.19,  17.18,  18.27,
    /* MCS     20      21      22      23      24      25      26      27 */
      19.11,  20.02,  20.92,  21.88,  22.81,  24.18,  24.70,  26.09
    // clang-format on
};

// For 64QAM low spectral efficiency PUSCH MCS table.
static constexpr std::array<double, 29> ul_snr_qam64_lowse_mcs_table = {
    // clang-format off
    /* MCS      0       1       2       3       4       5       6       7       8       9 */
     -12.12, -10.34,  -9.38,  -7.86,  -7.08,  -5.98,  -5.12,  -4.12,  -3.15,  -1.87,
    /* MCS     10      11      12      13      14      15      16      17      18      19 */
      -0.85,   0.15,   1.07,   2.02,   2.82,   4.23,   4.93,   5.96,   6.70,   7.83,
    /* MCS     20      21      22      23      24      25      26      27      28 */
       8.68,  10.05,  10.50,  11.55,  12.57,  13.19,  14.28,  15.22,  16.18
    // clang-format on
};

std::optional<sch_mcs_index> ocudu::map_cqi_to_mcs(unsigned cqi, pdsch_mcs_table mcs_table)
{
  std::optional<sch_mcs_index> mcs;
  if (cqi == 0 or cqi >= CQI_TABLE_SIZE) {
    return std::nullopt;
  }

  switch (mcs_table) {
    case pdsch_mcs_table::qam64:
      return mcs.emplace(cqi_to_mcs_table[0][static_cast<size_t>(cqi)]);
    case pdsch_mcs_table::qam256:
      return cqi_to_mcs_table[1][static_cast<size_t>(cqi)];
    case pdsch_mcs_table::qam64LowSe:
      return cqi_to_mcs_table[2][static_cast<size_t>(cqi)];
    default:
      break;
  }

  // NOTE: if the MCS needs to be tweaked to compensate for any low BLER, do it here.
  return mcs;
}

/// Gets the SNR thresholds of the valid MCS indexes of a PUSCH MCS table.
static span<const double> get_ul_snr_mcs_table(pusch_mcs_table mcs_table, bool use_transform_precoder)
{
  span<const double> selected_mcs_table = ul_snr_mcs_table;
  if (mcs_table == pusch_mcs_table::qam256) {
    selected_mcs_table = ul_snr_256qam_mcs_table;
  } else if (mcs_table == pusch_mcs_table::qam64LowSe) {
    selected_mcs_table = ul_snr_qam64_lowse_mcs_table;
  }

  // Prevent selecting a reserved MCS entry when TP is enabled.
  // The PUSCH MCS tables used when TP is enabled (TS 38.214 Table 6.1.4.1-1/2, see \ref ocudu::pusch_mcs_get_config)
  // only have 28 valid (non-reserved) entries, while the regular qam64 and qam64LowSe tables have 29 valid entries.
  if (use_transform_precoder and mcs_table != pusch_mcs_table::qam256) {
    selected_mcs_table = selected_mcs_table.first(28);
  }
  return selected_mcs_table;
}

sch_mcs_index ocudu::map_snr_to_mcs_ul(double snr, pusch_mcs_table mcs_table, bool use_transform_precoder)
{
  // The objective of this function is to find the maximum MCS that can be used for a given SNR. A possible approach to
  // this problem would be to get the iterator to the biggest element of the SNR vector not greater than the target SNR.
  // Instead, we do the following: (i) we rely on the built-in function std::upper_bound(), which returns an iterator to
  // the smallest element greater than the target SNR; (ii) we need to subtract 1 from the iterator returned by
  // std::upper_bound(), to obtain wanted MCS.
  span<const double> selected_mcs_table = get_ul_snr_mcs_table(mcs_table, use_transform_precoder);
  const unsigned     MIN_MCS            = 0;

  // Check of the SNR is lower than the minimum, or greater than the maximum. If so, return the min or max MCS.
  if (snr <= selected_mcs_table.front()) {
    return MIN_MCS;
  }
  // NOTE: The sign > is not sufficient, as, with an input snr == ul_snr_mcs_table.back(), the std::upper_bound()
  // below would return ul_snr_mcs_table.end(). To prevent this, we need the sign >= in the comparison.
  if (snr >= selected_mcs_table.back()) {
    return selected_mcs_table.size() - 1;
  }

  const auto* it_ub = std::upper_bound(selected_mcs_table.begin(), selected_mcs_table.end(), snr);

  // NOTE: By design, it_ub > ul_snr_mcs_table.begin(). All SNR values such it_ub == ul_snr_mcs_table.begin() are
  // handled above, in the "if (snr <= ul_snr_mcs_table.front())" statement above.
  return it_ub - selected_mcs_table.begin() - 1;
}

sch_mcs_index ocudu::lower_mcs_for_re_overhead(pdsch_mcs_table mcs_table,
                                               sch_mcs_index   mcs,
                                               unsigned        nof_overhead_re,
                                               unsigned        nof_re)
{
  ocudu_assert(nof_re != 0, "The PDSCH has no resource elements");
  if (nof_overhead_re == 0) {
    return mcs;
  }

  // [Implementation-defined] Return the highest MCS whose spectral efficiency, as per TS 38.214, Section 5.1.3.1, does
  // not exceed that of the given MCS, scaled by the fraction of resource elements that the overhead leaves. The PDSCH
  // then carries no more bits per resource element than intended. Unlike the code rate, the spectral efficiency is
  // comparable across modulation orders.
  const float max_spectral_efficiency = pdsch_mcs_get_config(mcs_table, mcs).get_spectral_efficiency() *
                                        (1.0F - static_cast<float>(nof_overhead_re) / static_cast<float>(nof_re));
  sch_mcs_index lowered_mcs = mcs;
  while (lowered_mcs != 0 and
         pdsch_mcs_get_config(mcs_table, lowered_mcs).get_spectral_efficiency() > max_spectral_efficiency) {
    lowered_mcs = lowered_mcs - 1;
  }
  return lowered_mcs;
}

double ocudu::get_ul_mcs_min_snr(sch_mcs_index mcs, pusch_mcs_table mcs_table, bool use_transform_precoder)
{
  span<const double> selected_mcs_table = get_ul_snr_mcs_table(mcs_table, use_transform_precoder);
  return selected_mcs_table[std::min<unsigned>(mcs.value(), selected_mcs_table.size() - 1)];
}

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/pdsch/pdsch_mcs.h"
#include "ocudu/ran/pusch/pusch_mcs.h"
#include "ocudu/ran/sch/sch_mcs.h"
#include <optional>

namespace ocudu {

/// \brief Performs CQI to MCS mapping - for DL.
///
/// This is based on Tables 5.2.2.1-2, 5.2.2.1-3, 5.2.2.1-4 and Tables 5.1.3.1-1, 5.1.3.1-2, 5.1.3.1-3, TS 38.214.
///
/// \param[in] cqi CQI reported by the UE.
/// \param[in] mcs_table MCS table to be used for the mapping.
/// \return The MCS corresponding to map.
std::optional<sch_mcs_index> map_cqi_to_mcs(unsigned cqi, pdsch_mcs_table mcs_table);

/// \brief Maps the (PUSCH) SNR to a given MCS for PUSCH.
///
/// The objective of this function is to find the maximum MCS that can be used for a given SNR.
/// TODO: revise this function once the SNR to BLER curves will have been prepared.
sch_mcs_index map_snr_to_mcs_ul(double snr, pusch_mcs_table mcs_table, bool use_transform_precoder);

/// Gets the minimum PUSCH SNR, in dB, at which \c map_snr_to_mcs_ul selects the given MCS.
double get_ul_mcs_min_snr(sch_mcs_index mcs, pusch_mcs_table mcs_table, bool use_transform_precoder);

/// \brief Retrieves the maximum MCS value of a new transmission for a given PDSCH MCS table.
///
/// The MCS value ranges are given in TS 38.214 Section 5.1.3.1.
inline sch_mcs_index get_max_mcs_dl(pdsch_mcs_table mcs_table)
{
  switch (mcs_table) {
    case pdsch_mcs_table::qam256:
      return 27;
    case pdsch_mcs_table::qam1024:
      return 26;
    default:
      return 28;
  }
}

/// \brief Retrieves the maximum MCS value for a given MCS table.
///
/// The MCS value ranges are given in TS 38.214 Section 6.1.4.2.
inline sch_mcs_index get_max_mcs_ul(pusch_mcs_table mcs_table, bool transform_precoding)
{
  return ((mcs_table == pusch_mcs_table::qam256) or transform_precoding) ? 27 : 28;
}

/// \brief Lowers the MCS of a PDSCH by the share of its resource elements taken by an overhead that the TBS does not
/// account for, such as the CSI-RS around which the PDSCH is rate-matched.
///
/// \param[in] mcs_table       MCS table of the PDSCH.
/// \param[in] mcs             MCS chosen by link adaptation.
/// \param[in] nof_overhead_re Number of resource elements of the PDSCH taken by the overhead.
/// \param[in] nof_re          Number of resource elements of the PDSCH, DM-RS excluded. It must not be zero.
/// \return The lowered MCS, or \c mcs if there is no overhead.
sch_mcs_index
lower_mcs_for_re_overhead(pdsch_mcs_table mcs_table, sch_mcs_index mcs, unsigned nof_overhead_re, unsigned nof_re);

} // namespace ocudu

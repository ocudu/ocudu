// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/adt/bounded_integer.h"
#include "ocudu/ran/csi_report/csi_report_configuration.h"
#include "ocudu/ran/csi_report/csi_report_data.h"
#include "ocudu/ran/csi_report/csi_report_packed.h"
#include "ocudu/ran/csi_report/csi_report_size.h"
#include "ocudu/ran/precoding/precoding_codebook_configuration.h"
#include "ocudu/ran/precoding/precoding_codebook_type2_helpers.h"

namespace ocudu {

/// Collects the CRI (or SSBRI), RSRP, and differential RSRP fields bit-widths.
struct cri_ssbri_rsrp_sizes {
  /// CSI Resource Indicator or the SS/PBCH Block resource indicator fields bit-width.
  unsigned cri;
  /// RSRP measurement field bit-width.
  unsigned rsrp;
  /// Differential RSRP fields bit-width.
  unsigned diff_rsrp;
};

/// \brief Gets the bit-widths of the CRI, SSBRI, RSRP, and differential RSRP fields bit-widths.
///
/// The bit-width of each of the fields is given in TS 38.214 Table 6.3.1.1.2-6.
///
/// \param[in] nof_csi_rs_resources The number of CSI-RS resources in the corresponding resource set, parameter
///                                 \f$K_{s}^{CSI-RS}\f$ or \f$K_{s}^{SSB}\f$ for CSI-RS or SSB resource sets
///                                 respectively.
cri_ssbri_rsrp_sizes get_cri_ssbri_rsrp_sizes(unsigned nof_csi_rs_resources);

/// \brief Gets the CSI report size for quantities \e cri-RSRP and \e ssb-Index-RSRP.
///
/// The CSI report for these quantities is given is TS 38.212 Table 6.3.1.1.2-8. The calculation is common for PUCCH and
/// PUSCH.
///
/// \param[in] nof_csi_rs_resources The number of CSI-RS resources in the corresponding resource set, parameter
///                                 \f$K_{s}^{CSI-RS}\f$ or \f$K_{s}^{SSB}\f$ for CSI-RS or SSB resource sets
///                                 respectively.
/// \param[in] nof_reported_rs      Number of reported Resource Sets.
csi_report_size
get_csi_report_size_cri_ssbri_rsrp(unsigned                                             nof_csi_rs_resources,
                                   bounded_integer<uint8_t, 1, csi_max_nof_reported_rs> nof_reported_rs);

/// Unpacks the wideband CQI field from a packed CSI report.
csi_report_data::wideband_cqi_type csi_report_unpack_wideband_cqi(csi_report_packed packed);

/// \brief Unpacks the PMI fields from a packed CSI report.
///
/// \param[in] packed         Packed PMI fields.
/// \param[in] codebook       PMI codebook configuration.
/// \param[in] ri             The value of the rank.
/// \param[in] nof_amplitudes Number of non-zero wideband amplitude coefficients \f$M_l\f$ for each of the reported
///                           layers. It is only required by the Type II codebook.
///
/// \return Unpacked Precoding Matrix Indicator.
precoding_matrix_indicator csi_report_unpack_pmi(const csi_report_packed&     packed,
                                                 const pmi_codebook_config&   codebook,
                                                 csi_report_data::ri_type     ri,
                                                 const typeII_nof_amplitudes& nof_amplitudes = {});

/// \brief Validates the contents of the packed Type II PMI fields.
///
/// This validator can be used before calling \ref csi_report_unpack_pmi to avoid triggering any assertions.
///
/// \param[in] packed         Packed PMI fields.
/// \param[in] codebook       Type II PMI codebook configuration.
/// \param[in] nof_amplitudes Number of non-zero wideband amplitude coefficients \f$M_l\f$ for each of the reported
///                           layers.
///
/// \return \c true if the beam rotation, the beam group selection and the strongest coefficient indicators are within
/// range and the number of non-zero wideband amplitudes of each layer matches \c nof_amplitudes, \c false otherwise.
bool csi_report_validate_pmi_typeII(const csi_report_packed&     packed,
                                    const pmi_codebook_typeII&   codebook,
                                    const typeII_nof_amplitudes& nof_amplitudes);

/// Unpacks RI as per TS 38.212 Section 6.3.1.1.2. and TS 38.214 Section 5.2.2.2.1.
csi_report_data::ri_type csi_report_unpack_ri(const csi_report_packed&   ri_packed,
                                              const ri_restriction_type& ri_restriction);

/// \brief Appends a CSI report field to a packed CSI report.
///
/// An assertion is triggered if \c value does not fit in \c nof_bits bits.
void csi_report_pack_field(csi_report_packed& packed, unsigned value, unsigned nof_bits);

/// \brief Packs the RI as per TS 38.212 Section 6.3.1.1.2. and TS 38.214 Section 5.2.2.2.1.
///
/// \param[in,out] packed         Packed CSI report the RI field is appended to.
/// \param[in]     ri             The value of the rank.
/// \param[in]     ri_restriction Rank Indicator restriction.
/// \param[in]     nof_bits       RI field bit-width.
void csi_report_pack_ri(csi_report_packed&         packed,
                        csi_report_data::ri_type   ri,
                        const ri_restriction_type& ri_restriction,
                        unsigned                   nof_bits);

/// \brief Packs the PMI fields of a CSI report.
///
/// Type II PMI packing is not supported.
///
/// \param[in,out] packed   Packed CSI report the PMI fields are appended to.
/// \param[in]     pmi      Precoding Matrix Indicator.
/// \param[in]     codebook PMI codebook configuration.
/// \param[in]     ri       The value of the rank.
void csi_report_pack_pmi(csi_report_packed&                packed,
                         const precoding_matrix_indicator& pmi,
                         const pmi_codebook_config&        codebook,
                         csi_report_data::ri_type          ri);

/// \brief Packs \e cri-RSRP and \e ssb-Index-RSRP CSI reports as per TS 38.212 Table 6.3.1.1.2-8.
///
/// \param[in] data                 CSI report data.
/// \param[in] nof_csi_rs_resources The number of CSI-RS resources in the corresponding resource set.
/// \param[in] nof_reported_rs      Number of reported Resource Sets.
csi_report_packed csi_report_pack_cri_ssbri_rsrp(const csi_report_data& data,
                                                 unsigned               nof_csi_rs_resources,
                                                 bounded_integer<uint8_t, 1, csi_max_nof_reported_rs> nof_reported_rs);

/// \brief Unpacks \e cri-RSRP and \e ssb-Index-RSRP CSI reports as per TS 38.212 Table 6.3.1.1.2-8.
///
/// \param[in] packed               Packed CSI report.
/// \param[in] nof_csi_rs_resources The number of CSI-RS resources in the corresponding resource set, parameter
///                                 \f$K_{s}^{CSI-RS}\f$ or \f$K_{s}^{SSB}\f$ for CSI-RS or SSB resource sets
///                                 respectively.
/// \param[in] nof_reported_rs      Number of reported Resource Sets.
csi_report_data csi_report_unpack_cri_ssbri_rsrp(const csi_report_packed& packed,
                                                 unsigned                 nof_csi_rs_resources,
                                                 bounded_integer<uint8_t, 1, csi_max_nof_reported_rs> nof_reported_rs);

} // namespace ocudu

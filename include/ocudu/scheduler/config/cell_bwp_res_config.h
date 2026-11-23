// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/configured_grant/cg_parameters.h"
#include "ocudu/ran/csi_report/csi_report_configuration.h"
#include "ocudu/ran/csi_rs/csi_meas_config.h"
#include "ocudu/ran/csi_rs/csi_report_config.h"
#include "ocudu/ran/dmrs/dmrs.h"
#include "ocudu/ran/pucch/pucch_configuration.h"
#include "ocudu/ran/pucch/pucch_constants.h"
#include "ocudu/ran/pusch/pusch_time_domain_resource.h"
#include "ocudu/ran/srs/cell_srs_resource.h"
#include "ocudu/ran/uci/uci_configuration.h"
#include "ocudu/scheduler/config/ran_cell_config.h"
#include "ocudu/scheduler/config/ue_bwp_config.h"
#include "ocudu/scheduler/result/resource_block_group.h"
#include "ocudu/scheduler/rrm/cell_rrm_config.h"
#include <vector>

namespace ocudu {

/// CSI parameters that are the same for all the UEs of a BWP.
struct cell_bwp_csi_config {
  /// Time domain behavior of the CSI reports.
  csi_report_type report_type;
  /// CSI report with the Type-I codebook.
  csi_report_configuration type1_report;
  /// CSI report with the Type-II codebook. Present only if the cell offers the Type-II codebook.
  std::optional<csi_report_configuration> type2_report;
  /// NZP-CSI-RS resources transmitted in the BWP.
  std::vector<nzp_csi_rs_resource> nzp_csi_rs_list;
  /// ZP-CSI-RS resources of the BWP.
  std::vector<zp_csi_rs_resource> zp_csi_rs_list;

  /// Gets the CSI report of a UE with the given codebook.
  const csi_report_configuration& report(csi_codebook_type codebook) const
  {
    if (codebook == csi_codebook_type::type1) {
      return type1_report;
    }
    ocudu_assert(type2_report.has_value(), "The cell does not offer the Type-II codebook");
    return *type2_report;
  }

  /// Gets the CSI report on PUCCH. Null for aperiodic CSI reports.
  const csi_report_configuration* pucch_report() const
  {
    // Periodic CSI reports use only the Type-I codebook.
    return report_type == csi_report_type::periodic ? &type1_report : nullptr;
  }
};

/// PDSCH parameters that are the same for all the UEs of a BWP.
struct cell_pdsch_res_config {
  /// Overhead that the PDSCH scheduling assumes for the UEs with a dedicated configuration, as per TS 38.214,
  /// Section 5.1.3.2 (\c xOverhead).
  x_overhead x_ov_head = x_overhead::not_set;
  /// Additional DMRS positions of the PDSCH of mapping type A.
  dmrs_additional_positions dmrs_add_pos = dmrs_additional_positions::pos2;
  /// Maximum number of front-loaded DMRS symbols of the PDSCH of mapping type A.
  dmrs_max_length dmrs_max_len = dmrs_max_length::len1;
  /// RBG size of the PDSCH resource allocation type 0.
  rbg_size rbg_sz = rbg_size::config1;
  /// DCI format 1_1 time domain allocation list of the UEs with PDSCH repetitions. Empty if the cell has none.
  std::vector<pdsch_time_domain_resource_allocation> rep_td_alloc_list;

  bool operator==(const cell_pdsch_res_config& other) const
  {
    return x_ov_head == other.x_ov_head and dmrs_add_pos == other.dmrs_add_pos and
           dmrs_max_len == other.dmrs_max_len and rbg_sz == other.rbg_sz and
           rep_td_alloc_list == other.rep_td_alloc_list;
  }
};

/// PUSCH parameters that are the same for all the UEs of a BWP.
struct cell_pusch_res_config {
  /// Overhead that the PUSCH scheduling assumes for the UEs with a dedicated configuration, as per TS 38.214,
  /// Section 6.1.4.2 (\c xOverhead).
  x_overhead x_ov_head = x_overhead::not_set;
  /// Whether the UEs use transform precoding for the PUSCH scheduled with their dedicated configuration.
  bool transform_precoding_enabled = false;
  /// Additional DMRS positions of the PUSCH of mapping type A.
  dmrs_additional_positions dmrs_add_pos = dmrs_additional_positions::pos2;
  /// Maximum number of front-loaded DMRS symbols of the PUSCH of mapping type A.
  dmrs_max_length dmrs_max_len = dmrs_max_length::len1;
  /// Beta offsets of the UCI multiplexed on the PUSCH.
  beta_offsets uci_beta_offsets;
  /// DCI format 0_1 time domain allocation list of the UEs with PUSCH repetitions. Empty if the cell has none.
  std::vector<pusch_time_domain_resource_allocation> rep_td_alloc_list;

  bool operator==(const cell_pusch_res_config& other) const
  {
    return x_ov_head == other.x_ov_head and transform_precoding_enabled == other.transform_precoding_enabled and
           dmrs_add_pos == other.dmrs_add_pos and dmrs_max_len == other.dmrs_max_len and
           uci_beta_offsets == other.uci_beta_offsets and rep_td_alloc_list == other.rep_td_alloc_list;
  }
};

/// This structure defines all the UE dedicated DL resources available in a given BWP.
struct cell_dl_bwp_res_config {
  /// List of possible UE-dedicated PDCCH configs.
  std::vector<pdcch_config> ded_pdcchs;
  /// CSI parameters. Present only if the cell configures CSI.
  std::optional<cell_bwp_csi_config> csi;
  cell_pdsch_res_config              pdsch;

  bool operator==(const cell_dl_bwp_res_config& other) const
  {
    return ded_pdcchs == other.ded_pdcchs and pdsch == other.pdsch;
  }
};

/// This structure defines all the PUCCH resources available in a given BWP.
struct cell_pucch_res_config {
  /// List of common PUCCH resources, indexed by \f$r_{PUCCH}\f$ (TS 38.213 Section 9.2.1).
  std::array<pucch_resource, pucch_constants::MAX_NOF_CELL_COMMON_PUCCH_RESOURCES> common;
  /// UE-dedicated resources, and a mapping from the IDs allocated by the RRM to a UE to their corresponding resources.
  cell_pucch_resources dedicated;

  bool operator==(const cell_pucch_res_config& other) const
  {
    return common == other.common and dedicated.resources == other.dedicated.resources;
  }

  /// Returns the total number of PUCCH resources in the cell.
  unsigned nof_total_res() const { return common.size() + dedicated.resources.size(); }

  /// Gets the common PUCCH resource indexed by \f$r_{PUCCH}\f$.
  const pucch_resource& get_cmn(unsigned r_pucch) const
  {
    ocudu_assert(r_pucch < common.size(), "Invalid r_pucch for common PUCCH resource: {}", r_pucch);
    return common[r_pucch];
  }
};

/// Configured grant of a cell, which is the same for all the UEs of the cell.
struct cell_cg_res_config {
  /// Grant of a Type 1 configured grant.
  struct type1_grant {
    /// Index into the common PUSCH time domain allocation list.
    uint8_t time_domain_allocation = 0;
    /// MCS of the grant.
    uint8_t mcs = 0;
    /// Size of the BWP in RBs, which the frequency allocation of the grant refers to.
    unsigned bwp_nof_rbs = 0;

    bool operator==(const type1_grant& other) const
    {
      return time_domain_allocation == other.time_domain_allocation and mcs == other.mcs and
             bwp_nof_rbs == other.bwp_nof_rbs;
    }
  };

  /// Periodicity of the grant.
  cg_periodicity periodicity = cg_periodicity::sl40;
  /// Number of HARQ processes that the UE reserves for the configured grant.
  uint8_t nof_harq_processes = 1;
  /// Grant of a Type 1 configured grant. Absent for a Type 2 configured grant.
  std::optional<type1_grant> type1;
  /// Beta offsets of the UCI multiplexed on the configured grant PUSCH.
  beta_offsets uci_beta_offsets;
  /// Number of PRBs of the grant of each UE.
  unsigned nof_rbs_per_ue;

  bool operator==(const cell_cg_res_config& other) const
  {
    return periodicity == other.periodicity and nof_harq_processes == other.nof_harq_processes and
           type1 == other.type1 and uci_beta_offsets == other.uci_beta_offsets and
           nof_rbs_per_ue == other.nof_rbs_per_ue;
  }
};

/// SRS parameters and resources that are the same for all the UEs of a BWP.
struct cell_srs_res_config {
  /// Type of SRS of the UEs.
  srs_type type = srs_type::periodic;
  /// Period of the periodic SRS.
  srs_periodicity period = srs_periodicity::sl40;
  /// Size of the transmission comb of the SRS resources.
  tx_comb_size tx_comb = tx_comb_size::n4;
  /// \c c-SRS of the SRS resources.
  uint8_t c_srs = 0;
  /// \c freqDomainShift of the SRS resources, in CRBs.
  uint16_t freq_domain_shift = 0;
  /// Slot offset between the DCI and the aperiodic SRS.
  uint8_t aperiodic_slot_offset = 0;
  /// SRS resources of the cell, indexed by the cell resource ID (\c cell_res_id) that the RRM allocates to a UE.
  std::vector<cell_srs_resource> res;

  bool operator==(const cell_srs_res_config& other) const
  {
    return type == other.type and period == other.period and tx_comb == other.tx_comb and c_srs == other.c_srs and
           freq_domain_shift == other.freq_domain_shift and aperiodic_slot_offset == other.aperiodic_slot_offset and
           res == other.res;
  }
};

/// \brief Cell-wide UL resources available in a given BWP.
struct cell_ul_bwp_res_config {
  cell_pucch_res_config pucch;
  cell_pusch_res_config pusch;
  /// Configured grant of the cell. Absent if the cell has none.
  std::optional<cell_cg_res_config> cg;
  /// SRS of the cell. Absent if the cell has no SRS configured.
  std::optional<cell_srs_res_config> srs;

  /// Minimum time between 2 aperiodic SRS of a UE. Absent if the BWP does not use aperiodic SRS.
  std::optional<srs_periodicity> aperiodic_srs_prohibit_time() const
  {
    return srs.has_value() and srs->type == srs_type::aperiodic ? std::optional<srs_periodicity>{srs->period}
                                                                : std::nullopt;
  }

  bool operator==(const cell_ul_bwp_res_config& other) const
  {
    return pucch == other.pucch and pusch == other.pusch and cg == other.cg and srs == other.srs;
  }
};

/// \brief List of all configured RAN resources associated with a given cell and BWP.
///
/// This list contains both common and the UE-dedicated resources that UEs may use for a given BWP.
struct cell_bwp_res_config {
  cell_dl_bwp_res_config dl;
  cell_ul_bwp_res_config ul;

  bool operator==(const cell_bwp_res_config& other) const { return ul == other.ul; }
};

// Generate the cell-common BWP configuration from the cell configuration and the resources that the RRM allocates.
cell_bwp_res_config make_cell_bwp_res_config(const ran_cell_config& cell_cfg, const cell_rrm_config& rrm_cfg);

} // namespace ocudu

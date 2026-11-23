// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/adt/span.h"
#include "ocudu/adt/static_vector.h"
#include "ocudu/ran/configured_grant/cg_parameters.h"
#include "ocudu/ran/csi_rs/csi_meas_config.h"
#include "ocudu/ran/dmrs/dmrs.h"
#include "ocudu/ran/pdsch/pdsch_time_domain_resource.h"
#include "ocudu/ran/pucch/pucch_configuration.h"
#include "ocudu/ran/pusch/pusch_time_domain_resource.h"
#include "ocudu/ran/sch/tbs_calculator.h"
#include "ocudu/ran/sr_configuration.h"
#include "ocudu/ran/srs/cell_srs_resource.h"
#include "ocudu/ran/srs/srs_constants.h"
#include "ocudu/ran/uci/uci_configuration.h"
#include "ocudu/scheduler/config/srs_builder_params.h"
#include "ocudu/scheduler/result/resource_block_group.h"
#include "ocudu/scheduler/rrm/cell_pucch_resources.h"
#include <optional>
#include <vector>

namespace ocudu {

struct ran_cell_config;

/// PUCCH resources that the RRM allocates to the UEs of a cell.
struct cell_pucch_rrm_config {
  /// UE-dedicated PUCCH resources of the cell, and the map from the IDs that the RRM allocates to a UE to them.
  cell_pucch_resources res;
  /// Periodicity of the SR.
  sr_periodicity sr_period = sr_periodicity::sl_40;
  /// Maximum code rate of the Format 2, 3 and 4 resources.
  max_pucch_code_rate max_code_rate_234 = max_pucch_code_rate::not_set;
  /// Slot offsets between a PDSCH and its HARQ-ACK.
  static_vector<uint8_t, MAX_NOF_DL_DATA_TO_UL_ACK_K1> dl_data_to_ul_ack;
};

/// Size of the static PRB bundle of the PDSCH. See TS 38.214, Section 5.1.2.3.
enum class pdsch_prb_bundle_size { n4, wideband };

/// SRS parameters of the UEs of a cell.
struct cell_srs_rrm_config {
  /// Type of SRS of the UEs.
  srs_type type = srs_type::periodic;
  /// Period of the periodic SRS, or prohibit time of the aperiodic SRS, in slots. See TS 38.331, \c
  /// periodicityAndOffset-p, \c SRS-Resource, for the period.
  srs_periodicity period_or_prohibit_time = srs_periodicity::sl40;
  /// Size of the transmission comb of the SRS resources. See TS 38.331, \c transmissionComb.
  tx_comb_size tx_comb = tx_comb_size::n4;
  /// \c c-SRS of the SRS resources. See TS 38.331, \c SRS-Resource.
  uint8_t c_srs = 0;
  /// \c freqDomainShift of the SRS resources, in CRBs. See TS 38.331, \c SRS-Resource.
  uint16_t freq_domain_shift = 0;
  /// \c p0 of the SRS resource sets, in dBm. See TS 38.331, \c SRS-ResourceSet.
  int16_t p0 = srs_constants::DEFAULT_SRS_P0;
  /// Slot offset between the DCI and the SRS. Only the aperiodic SRS uses it. See TS 38.331, \c slotOffset, \c
  /// SRS-ResourceSet.
  uint8_t aperiodic_slot_offset = 0;
  /// SRS resources of the cell. The UEs share them.
  std::vector<cell_srs_resource> res;

  bool operator==(const cell_srs_rrm_config& other) const
  {
    return type == other.type and period_or_prohibit_time == other.period_or_prohibit_time and
           tx_comb == other.tx_comb and c_srs == other.c_srs and freq_domain_shift == other.freq_domain_shift and
           p0 == other.p0 and aperiodic_slot_offset == other.aperiodic_slot_offset and res == other.res;
  }
};

/// PDSCH parameters of the UEs of a cell.
struct cell_pdsch_rrm_config {
  /// \c xOverhead of the \c PDSCH-ServingCellConfig of the UEs.
  x_overhead x_ov_head = x_overhead::not_set;
  /// Additional DMRS positions of the PDSCH of mapping type A.
  dmrs_additional_positions dmrs_add_pos = dmrs_additional_positions::pos2;
  /// Maximum number of front-loaded DMRS symbols of the PDSCH of mapping type A.
  dmrs_max_length dmrs_max_len = dmrs_max_length::len1;
  /// RBG size of the PDSCH resource allocation type 0. See TS 38.331, \c rbg-Size.
  rbg_size rbg_sz = rbg_size::config1;
  /// Size of the static PRB bundle of the PDSCH. If absent, the UE applies a size of 2 PRBs. See TS 38.331, \c
  /// prb-BundlingType.
  std::optional<pdsch_prb_bundle_size> prb_bundle_size;
  /// Time domain allocation list of the UEs with PDSCH repetitions: the common list plus one entry for the repetitions.
  /// The same for all the UEs. Empty if the cell has no repetitions. See \ref make_ue_pdsch_td_alloc_list.
  std::vector<pdsch_time_domain_resource_allocation> rep_td_alloc_list;
};

/// CSI-RS parameters of the UEs of a cell.
struct cell_csi_rrm_config {
  /// ZP-CSI-RS resources, which the UE rate matches the PDSCH around.
  std::vector<zp_csi_rs_resource> zp_csi_rs_res_list;
  /// Periodic set of the ZP-CSI-RS resources. The ZP-CSI-RS resource set ID of the set is 0.
  std::optional<zp_csi_rs_resource_set> p_zp_csi_rs_res;
};

/// PUSCH parameters of the UEs of a cell.
struct cell_pusch_rrm_config {
  /// \c xOverhead of the \c PUSCH-ServingCellConfig of the UEs.
  x_overhead x_ov_head = x_overhead::not_set;
  /// Whether the UEs use transform precoding for the PUSCH scheduled with their dedicated configuration.
  bool transform_precoding_enabled = false;
  /// Additional DMRS positions of the PUSCH of mapping type A.
  dmrs_additional_positions dmrs_add_pos = dmrs_additional_positions::pos2;
  /// Maximum number of front-loaded DMRS symbols of the PUSCH of mapping type A.
  dmrs_max_length dmrs_max_len = dmrs_max_length::len1;
  /// Beta offsets of the UCI multiplexed on the PUSCH.
  beta_offsets uci_beta_offsets;
  /// DCI format 0_1 time domain allocation list of the UEs with PUSCH repetitions: the common list, plus one entry
  /// for the repetitions. Empty if the cell has no PUSCH repetitions. See \ref make_ue_pusch_td_alloc_list.
  std::vector<pusch_time_domain_resource_allocation> rep_td_alloc_list;
};

/// Configured grant parameters of a cell. They are the same for all the UEs of the cell.
struct cell_cg_rrm_config {
  /// Grant that the RRC configures to the UEs of a Type 1 configured grant.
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
  cg_periodicity periodicity;
  /// Number of HARQ processes that the UE reserves for the configured grant.
  uint8_t nof_harq_processes;
  /// Grant of a Type 1 configured grant. Absent for a Type 2 configured grant.
  std::optional<type1_grant> type1;
  /// Beta offsets of the UCI multiplexed on the configured grant PUSCH.
  beta_offsets uci_beta_offsets;
  /// Number of PRBs of the grant of each UE. It follows from the grant size or bitrate and the MCS.
  unsigned nof_rbs_per_ue;

  bool operator==(const cell_cg_rrm_config& other) const
  {
    return periodicity == other.periodicity and nof_harq_processes == other.nof_harq_processes and
           type1 == other.type1 and uci_beta_offsets == other.uci_beta_offsets and
           nof_rbs_per_ue == other.nof_rbs_per_ue;
  }
};

/// Cell resources that the RRM allocates to the UEs of a cell.
struct cell_rrm_config {
  cell_pucch_rrm_config pucch;
  cell_pdsch_rrm_config pdsch;
  cell_csi_rrm_config   csi;
  cell_pusch_rrm_config pusch;
  /// SRS of the cell. Absent if the cell has no SRS.
  std::optional<cell_srs_rrm_config> srs;
  /// Configured grant of the cell. Absent if the cell has none.
  std::optional<cell_cg_rrm_config> cg;
};

/// \brief Makes the PDSCH time domain allocation list of the UEs with repetitions: the common list plus one entry for
/// the repetitions.
///
/// The list is empty if the cell has no repetitions: the app does not enable them, the common list has no room for one
/// more entry, or it has no entry that ends at the last symbol of the slot.
std::vector<pdsch_time_domain_resource_allocation> make_pdsch_rep_td_alloc_list(const ran_cell_config& cell_cfg);

/// \brief Makes the dedicated PDSCH time domain allocation list of a UE.
///
/// The list is empty if the UE has no repetitions (\c nof_repetitions of 1) or the cell has no repetition list, thus
/// the UE uses the common list. Else, it is the list of the cell, with the repetition count of the UE in the last
/// entry.
///
/// \param[in] cell_rep_list Repetition list of the cell. See \ref cell_pdsch_rrm_config::rep_td_alloc_list.
/// \param[in] nof_repetitions Number of PDSCH repetitions of the UE. A value of 1 means no repetitions.
std::vector<pdsch_time_domain_resource_allocation>
make_ue_pdsch_td_alloc_list(span<const pdsch_time_domain_resource_allocation> cell_rep_list, unsigned nof_repetitions);

/// \brief Makes the dedicated PUSCH time domain allocation list of a UE.
///
/// The list is empty if the UE has no repetitions, thus it uses the common list. Else, it is the list of the cell, with
/// the repetition count of the UE in the last entry.
///
/// \param[in] cell_rep_list Repetition list of the cell. See \ref cell_pusch_rrm_config::rep_td_alloc_list.
/// \param[in] nof_repetitions Number of PUSCH repetitions of the UE. A value of 1 means no repetitions.
std::vector<pusch_time_domain_resource_allocation>
make_ue_pusch_td_alloc_list(span<const pusch_time_domain_resource_allocation> cell_rep_list, unsigned nof_repetitions);

/// Generates the SRS parameters and resources that the RRM allocates to the UEs of a cell. Empty if the cell has no
/// SRS.
std::optional<cell_srs_rrm_config> make_cell_srs_rrm_config(const ran_cell_config& cell_cfg);

/// Generates the CSI resources that the RRM allocates to the UEs of a cell.
cell_csi_rrm_config make_cell_csi_rrm_config(const ran_cell_config& cell_cfg);

/// \brief Generates the cell values of the Configured Grant configuration from the cell-level CG parameters.
/// \remark This function must only be called if the cell has CG enabled (i.e. \c cell_cfg.init_bwp.cg_cfg is set).
cell_cg_rrm_config make_cell_cg_rrm_config(const ran_cell_config& cell_cfg);

/// Generates the cell resources that the RRM allocates to the UEs of a cell.
cell_rrm_config make_cell_rrm_config(const ran_cell_config& cell_cfg);

} // namespace ocudu

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/harq_id.h"
#include "ocudu/ran/pdcch/dci_packing.h"
#include "ocudu/ran/pdsch/pdsch_mcs.h"
#include "ocudu/ran/pusch/pusch_mcs.h"
#include "ocudu/ran/pusch/tx_scheme_configuration.h"
#include "ocudu/ran/resource_allocation/rb_interval.h"
#include "ocudu/ran/resource_allocation/vrb_to_prb.h"
#include "ocudu/ran/rnti.h"
#include "ocudu/ran/srs/srs_configuration.h"
#include "ocudu/scheduler/config/pucch_resource_builder_params.h"
#include "ocudu/scheduler/rrm/cell_pucch_resources.h"
#include <optional>

namespace ocudu {

/// \brief UE-specific information related to PUCCH configuration.
struct ue_pucch_config {
  pucch_resource_set_config_id res_set_cfg_id;
  pucch_sr_resource_id         sr_res_id;
  unsigned                     sr_offset;
  unsigned                     max_pucch_payload;
  /// Whether the UE supports dynamic PUCCH repetition (slotBasedDynamicPUCCH-Rep-r17) for Format 1/3/4 resources.
  bool rep_f1_3_4_enabled = false;
  /// Whether the UE supports dynamic PUCCH repetition (slotBasedDynamicPUCCH-Rep-r17) for Format 0/2 resources.
  bool rep_f0_2_enabled = false;

  bool operator==(const ue_pucch_config& other) const
  {
    return res_set_cfg_id == other.res_set_cfg_id and sr_res_id == other.sr_res_id and sr_offset == other.sr_offset and
           rep_f1_3_4_enabled == other.rep_f1_3_4_enabled and rep_f0_2_enabled == other.rep_f0_2_enabled;
  }
};

/// PMI codebook of the CSI reports of a UE.
enum class csi_codebook_type : uint8_t { type1, type2 };

/// \brief UE-specific information related to periodic CSI reporting configuration.
struct ue_periodic_csi_config {
  pucch_csi_resource_id pucch_res_id;
  unsigned              offset;

  bool operator==(const ue_periodic_csi_config& other) const
  {
    return pucch_res_id == other.pucch_res_id and offset == other.offset;
  }
};

/// UE-specific information related to the CSI reports.
struct ue_csi_config {
  /// Present only if periodic CSI reporting is enabled in the cell.
  std::optional<ue_periodic_csi_config> periodic_report;
  /// Codebook of the CSI reports. The cell must offer the Type-II codebook to set \c csi_codebook_type::type2.
  csi_codebook_type codebook = csi_codebook_type::type1;

  bool operator==(const ue_csi_config& other) const
  {
    return periodic_report == other.periodic_report and codebook == other.codebook;
  }
};

struct ue_pusch_config {
  tx_scheme_codebook tx_cfg;
  /// Number of UL HARQ processes of the UE.
  uint8_t nof_harqs = MAX_NOF_HARQS_NON_NTN;
  /// A bit set to 1 identifies a UL HARQ process in mode A, and a bit set to 0 a process in mode B.
  harq_ul_mode_mask harq_mode = ~harq_ul_mode_mask(MAX_NOF_HARQS);
  /// MCS table of the PUSCH of the UE.
  pusch_mcs_table mcs_table = pusch_mcs_table::qam64;
  /// Resource allocation type of the PUSCH of the UE.
  resource_allocation res_alloc = resource_allocation::type_1;
  /// Number of bits of the HARQ process number field of the DCI formats 0_1 and 0_2.
  harq_process_num_field_size dci_harq_field_size = harq_process_num_field_size::n4;

  bool operator==(const ue_pusch_config& other) const
  {
    return tx_cfg == other.tx_cfg and nof_harqs == other.nof_harqs and harq_mode == other.harq_mode and
           mcs_table == other.mcs_table and res_alloc == other.res_alloc and
           dci_harq_field_size == other.dci_harq_field_size;
  }
};

struct ue_cg_config {
  unsigned     cg_offset;
  vrb_interval vrbs;

  bool operator==(const ue_cg_config& other) const { return cg_offset == other.cg_offset and vrbs == other.vrbs; }
};

/// SRS resource of a UE. Absent if the cell has no SRS.
struct ue_srs_config {
  /// ID of the SRS resource of the UE in the cell. See \ref cell_srs_res_config::res.
  uint16_t cell_res_id = 0;
  /// Slot offset of the SRS within its period. Only the periodic SRS uses it.
  uint16_t offset = 0;
  /// Number of SRS ports of the UE.
  srs_resource::nof_srs_ports nof_ports = srs_resource::nof_srs_ports::port1;

  bool operator==(const ue_srs_config& other) const
  {
    return cell_res_id == other.cell_res_id and offset == other.offset and nof_ports == other.nof_ports;
  }
};

/// \brief UE-specific information of an UL BWP configuration.
///
/// This structure contains all the UL BWP parameters that may vary per UE. Together with \ref
/// cell_uplink_bwp_config, it defines the complete configuration of a BWP for a specific UE.
///
/// \remark Only meaningful when associated to its \ref cell_uplink_bwp_config.
struct ue_uplink_bwp_config {
  ue_pucch_config              pucch;
  ue_csi_config                csi;
  ue_pusch_config              pusch;
  std::optional<ue_cg_config>  cg;
  std::optional<ue_srs_config> srs;

  bool operator==(const ue_uplink_bwp_config& other) const
  {
    return pucch == other.pucch and csi == other.csi and pusch == other.pusch and srs == other.srs and cg == other.cg;
  }
};

/// UE-specific information related to the PDSCH configuration.
struct ue_pdsch_config {
  /// Maximum number of PDSCH layers of the UE in the cell, as per TS 38.331, \c maxMIMO-Layers. Absent if only the
  /// cell limits the number of layers.
  std::optional<unsigned> max_nof_layers;
  /// Number of DL HARQ processes of the UE.
  uint8_t nof_harqs = MAX_NOF_HARQS_NON_NTN;
  /// A bit set to 1 identifies a DL HARQ process with disabled HARQ feedback.
  harq_dl_feedback_disabled_mask harq_feedback_disabled = harq_dl_feedback_disabled_mask(MAX_NOF_HARQS);
  /// MCS table of the UE PDSCH.
  pdsch_mcs_table mcs_table = pdsch_mcs_table::qam64;
  /// VRB-to-PRB mapping of the UE PDSCH, when scheduled by the DCI format 1_1.
  vrb_to_prb::mapping_type interleaving = vrb_to_prb::mapping_type::non_interleaved;
  /// Resource allocation type of the DCI format 1_1.
  resource_allocation res_alloc = resource_allocation::type_1;
  /// Number of bits of the HARQ process number field of the DCI format 1_1.
  harq_process_num_field_size dci_harq_field_size = harq_process_num_field_size::n4;

  bool operator==(const ue_pdsch_config& other) const
  {
    return max_nof_layers == other.max_nof_layers and nof_harqs == other.nof_harqs and
           harq_feedback_disabled == other.harq_feedback_disabled and mcs_table == other.mcs_table and
           interleaving == other.interleaving and res_alloc == other.res_alloc and
           dci_harq_field_size == other.dci_harq_field_size;
  }
};

/// UE-specific information of a DL BWP configuration.
struct ue_downlink_bwp_config {
  ue_pdsch_config pdsch;

  bool operator==(const ue_downlink_bwp_config& other) const { return pdsch == other.pdsch; }
};

/// UE-specific configuration parameters for a given BWP.
struct ue_bwp_config {
  ue_downlink_bwp_config dl;
  ue_uplink_bwp_config   ul;
};

} // namespace ocudu

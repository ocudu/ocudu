// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/csi_report/csi_report_configuration.h"
#include "ocudu/ran/du_types.h"
#include "ocudu/ran/harq_id.h"
#include "ocudu/ran/pusch/pusch_mcs.h"
#include "ocudu/ran/rnti.h"
#include "ocudu/ran/uci/uci_configuration.h"
#include "ocudu/scheduler/config/bwp_configuration.h"
#include "ocudu/scheduler/result/dmrs_info.h"
#include "ocudu/scheduler/result/vrb_alloc.h"
#include "ocudu/support/units.h"

namespace ocudu {

/// Information relative to a PUSCH allocation.
struct pusch_information {
  /// \brief PUSCH repetition Type A / TTI-bundling parameters, set only when this PDU is one occasion of a Rel-16
  /// bundle. Mirrors the FAPI \c ul_pusch_pdu::tti_bundling IE (SCF-222 v4.0, section 3.4.3.2), which the PHY uses
  /// to soft-combine the occasions.
  struct repetition_info {
    /// Total number of repetitions in the bundle, constant across every occasion. FAPI \c tb_over_ms_num_total_slots.
    uint8_t nof_repetitions;
    /// \brief Repetitions remaining after this occasion: counts down from \c nof_repetitions - 1 to 0, the last one
    /// triggering the PHY to decode the combined bundle. FAPI \c tb_over_ms_remaining_slots.
    uint8_t nof_remaining_repetitions;
  };

  rnti_t                   rnti;
  const bwp_configuration* bwp_cfg;
  vrb_alloc                rbs;
  ofdm_symbol_range        symbols;
  /// \brief True if this is a PUSCH with Configured Grant.
  bool is_cg = false;
  /// \brief For resource allocation type 1, it indicates if intra-slot frequency hopping is enabled, as per TS 38.212
  /// Section 7.3.1.1.
  bool intra_slot_freq_hopping;
  /// \brief Index of the first PRB after intra-slot frequency hopping, as indicated by the value of \f$RB_{start}\f$
  /// for i=1, as per TS 38.214, Section 6.3. Valid when intra_slot_freq_hopping is enabled. Values: {0,...274}.
  uint16_t pusch_second_hop_prb;
  /// \brief The uplink Tx Direct Current location for the carrier. Only values in the value range of this field
  /// between 0 and 3299, which indicate the subcarrier index within the carrier corresponding to the numerology of the
  /// corresponding uplink BWP and value 3300, which indicates "Outside the carrier" and value 3301, which indicates
  /// "Undetermined position within the carrier" are used.
  uint16_t tx_direct_current_location;
  /// Indicates whether there is 7.5 kHz shift or not.
  bool ul_freq_shift_7p5khz;
  /// Modulation and coding scheme.
  sch_mcs_description mcs_descr;
  /// \brief MCS index, range {0, ..., 31} (See TS 38.214 Section 5.1.4.1).
  /// \note Should match value sent in DCI.
  sch_mcs_index mcs_index;
  /// MCS table (See TS 38.214 Section 6.1.4.1).
  pusch_mcs_table mcs_table;
  /// Indicates if transform precoding is enabled or disabled (see TS 38.214, Section 6.1.4.1).
  bool transform_precoding;
  /// Parameter \f$n_{ID}\f$ as per TS 38.211 Section 6.3.1.1. Values: {0,...,1023}.
  uint16_t n_id;
  /// Number of layers as per TS 38.211, Section 6.3.1.3. Values: {1,...,4}.
  uint8_t nof_layers;
  /// DMRS configuration as per TS 38.211 Section 6.4.1.1.
  dmrs_information dmrs;
  /// \brief PUSCH DMRS ID \f$n_{ID}^{RS}\f$ as per TS 38.211 Section 6.4.1.1.1.2. This field is only valid when
  /// transform_precoding is enabled. Values: {0,...,1007} (Rel-15), {0,...,65535} (Rel-16).
  uint16_t pusch_dmrs_id;
  /// \brief PUSCH DMRS hopping mode as per TS 38.211, Section 6.4.1.1.1.2. It is only valid when the transform
  /// precoding for PUSCH is enabled.
  enum class dmrs_hopping_mode { no_hopping, group_hopping, sequence_hopping } dmrs_hopping_mode;
  /// Redundancy version index (see TS 38.214 Table 6.1.4). Values: {0,...,3}.
  uint8_t rv_index;
  /// HARQ process number as per TS 38.212 Section 6.3.1.1. Values: {0,...,31}.
  harq_id_t harq_id;
  /// \brief Signals whether the PUSCH PDU corresponds to an initial transmission or a retransmission of a MAC PDU for
  /// this HARQ process ID for this TB. Note: Unlike NDI, new_data does not toggle to indicate new transmission,
  /// but is set to 1.
  bool new_data;
  /// Transport block size in bytes.
  units::bytes tb_size_bytes;
  /// \brief Number of CBs in the TB (could be more than the number of CBs in this PUSCH transmission). Should be set
  /// to zero in any of the following conditions: 1) CBG is not supported or requested 2) newData=1 (new transmission)
  /// 3) tbSize=0.
  uint16_t nof_cb;
  /// Where this PDU sits in its repetition bundle. Absent when the PUSCH is a single transmission.
  std::optional<repetition_info> repetitions;
};

struct uci_info {
  /// Contains the HARQ-ACK information for UCI on PUSCH.
  struct harq_info {
    /// Number of bits of ACK to be reported.
    uint16_t harq_ack_nof_bits = 0;
    /// \f$\beta^{HARQ-ACK}_{offset}\f$ parameter, as per Section 9.3, TS 38.213. The default value is defined in \c
    /// BetaOffsets, TS 38.331.
    uint8_t beta_offset_harq_ack = 11;
  };

  /// Contains the CSI part 1 and part 2 information for UCI on PUSCH.
  struct csi_info {
    /// Contains information how the CSI bits are to be decoded.
    csi_report_configuration csi_rep_cfg;
    /// Number of bits of CSI Part 1 to be reported.
    uint16_t csi_part1_nof_bits = 0;
    /// \f$\beta^{CSI-1}_{offset}\f$ parameter, as per Section 9.3, TS 38.213. The default value is defined in \c
    /// BetaOffsets, TS 38.331.
    uint8_t beta_offset_csi_1 = 13;
    /// \f$\beta^{CSI-2}_{offset}\f$ parameter, as per Section 9.3, TS 38.213.
    /// If set, the CSI report includes CSI Part 2.
    std::optional<uint8_t> beta_offset_csi_2;
  };

  std::optional<harq_info> harq;
  std::optional<csi_info>  csi;
  /// \f$\alpha\f$ parameter, as per Section 6.3.2.4.1.1-3, TS 38.212.
  alpha_scaling_opt alpha;
};

/// Information related to a scheduler UL allocation, which includes PUSCH and may include UCI.
struct ul_sched_info {
  pusch_information       pusch_cfg;
  std::optional<uci_info> uci;

  /// \brief Information relative to a PUSCH allocation decision that is used for the purpose of logging or
  /// tracing, but not passed to the PHY.
  struct decision_context {
    du_ue_index_t   ue_index;
    search_space_id ss_id;
    /// Chosen k2 delay between UL PDCCH and PUSCH. Values: {1,...,32}.
    uint8_t k2;
    /// Number of times the HARQ process has been retransmitted.
    uint8_t nof_retxs;
    /// Delay between PDSCH message with RAR and its corresponding PUSCH. Only set for the Msg3 first tx.
    std::optional<unsigned> msg3_delay;
    /// RAPID (RACH preamble index) of the UE this PUSCH belongs to. Only set for MsgA PUSCH.
    std::optional<unsigned> rapid;
    /// Offset that the OLLA algorithm applied to derive the UL MCS.
    std::optional<float> olla_offset;
    /// Number of overhead PRBs.
    unsigned nof_oh_prb;
    /// RAN slice the grant was scheduled for. Unset for the grants that belong to no slice.
    std::optional<uint8_t> ran_slice_id;
  } context;
};

} // namespace ocudu

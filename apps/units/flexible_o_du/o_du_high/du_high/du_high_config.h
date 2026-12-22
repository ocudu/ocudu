// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "apps/helpers/metrics/metrics_config.h"
#include "apps/helpers/ntn/ntn_satellite_config.h"
#include "ntn/du_high_unit_cell_ntn_config.h"
#include "ocudu/ocudulog/logger.h"
#include "ocudu/ran/antenna_topology.h"
#include "ocudu/ran/band_helper.h"
#include "ocudu/ran/bs_channel_bandwidth.h"
#include "ocudu/ran/csi_report/csi_report_configuration.h"
#include "ocudu/ran/direct_current_offset.h"
#include "ocudu/ran/gnb_du_id.h"
#include "ocudu/ran/gnb_id.h"
#include "ocudu/ran/harq_id.h"
#include "ocudu/ran/pcch/pcch_configuration.h"
#include "ocudu/ran/pci.h"
#include "ocudu/ran/pdcch/dci_packing.h"
#include "ocudu/ran/pdcch/search_space.h"
#include "ocudu/ran/pdsch/pdsch_mcs.h"
#include "ocudu/ran/prach/prach_configuration.h"
#include "ocudu/ran/prach/ssb_per_rach_occasions.h"
#include "ocudu/ran/pucch/pucch_configuration.h"
#include "ocudu/ran/pucch/pucch_mapping.h"
#include "ocudu/ran/pusch/pusch_mcs.h"
#include "ocudu/ran/qos/five_qi.h"
#include "ocudu/ran/radio_link_monitoring.h"
#include "ocudu/ran/rb_id.h"
#include "ocudu/ran/rnti.h"
#include "ocudu/ran/sib/system_info_config.h"
#include "ocudu/ran/slot_pdu_capacity_constants.h"
#include "ocudu/ran/subcarrier_spacing.h"
#include "ocudu/ran/tac.h"
#include "ocudu/rlc/rlc_resource_defaults.h"
#include "ocudu/scheduler/config/scheduler_expert_config.h"
#include "ocudu/scheduler/config/serving_cell_config.h"
#include "ocudu/scheduler/result/resource_block_group.h"
#include "ocudu/support/units.h"
#include <algorithm>
#include <chrono>
#include <map>
#include <string>
#include <variant>
#include <vector>

namespace ocudu {

/// DU high logging functionalities.
struct du_high_unit_logger_config {
  ocudulog::basic_levels du_level   = ocudulog::basic_levels::warning;
  ocudulog::basic_levels mac_level  = ocudulog::basic_levels::warning;
  ocudulog::basic_levels rlc_level  = ocudulog::basic_levels::warning;
  ocudulog::basic_levels f1ap_level = ocudulog::basic_levels::warning;
  ocudulog::basic_levels f1u_level  = ocudulog::basic_levels::warning;
  ocudulog::basic_levels gtpu_level = ocudulog::basic_levels::warning;
  ocudulog::basic_levels ntn_level  = ocudulog::basic_levels::warning;

  /// Maximum number of bytes to write when dumping hex arrays.
  int hex_max_size = 0;
  /// Set to true to log broadcasting messages and all PRACH opportunities.
  bool broadcast_enabled = false;
  /// Enable JSON generation for the F1AP Tx and Rx PDUs.
  bool f1ap_json_enabled = false;
  /// Log metrics (e.g. context switches) when RT slowdowns are detected.
  bool high_latency_diagnostics_enabled = false;
};

/// Configuration of schedtrace, to trace scheduler events and decisions.
struct du_high_schedtrace_config {
  /// Whether to enable tracing of scheduler events and decisions.
  bool enabled = false;
  /// \brief Directory where schedtrace files will be stored.
  ///
  /// One file will be generated per active cell.
  std::string path = "/tmp";
  /// Period at which pending events are flushed into schedtrace file.
  unsigned flush_period_ms = 50;
};

/// DU high tracing functionalities.
struct du_high_unit_tracer_config {
  /// \brief Whether to enable tracing of the DU-high executors.
  bool executor_tracing_enabled = false;
  /// MAC scheduler event and decision making tracing.
  du_high_schedtrace_config schedtrace;
};

/// Timing Advance MAC CE scheduling expert configuration.
struct du_high_unit_ta_sched_control_config {
  /// Measurements periodicity in nof. slots over which the new Timing Advance Command is computed.
  unsigned ta_measurement_slot_period = 80;
  ///  Delay in nof. slots between issuing the TA_CMD and starting TA measurements.
  unsigned ta_measurement_slot_prohibit_period = 0;
  /// Timing Advance Command (T_A) offset threshold above which Timing Advance Command is triggered. Possible valid
  /// values {0,...,32}. If set to less than zero, issuing of TA Command is disabled.
  /// \remark T_A is defined in TS 38.213, clause 4.2.
  int ta_cmd_offset_threshold = 1;
  /// Timing Advance target in units of TA.
  float ta_target = 1.0F;
  /// UL SINR threshold (in dB) above which reported N_TA update measurement is considered valid.
  float ta_update_measurement_ul_sinr_threshold = 0.0F;
  /// Z-score threshold for outlier detection in N_TA measurements.
  float ta_outlier_detection_zscore_threshold = 1.75F;
};

/// Configuration for radio resource scheduling.
struct du_high_unit_scheduler_config {
  /// \brief Number of UEs pre-selected for PDSCH/PUSCH newTx scheduling in each slot. The scheduling policy will only
  /// be applied to the pre-selected UEs.
  ///
  /// When \c nof_preselected_newtx_ues is lower than the total number of active UEs in the cell, the scheduler will
  /// operate as a hybrid between a Round-Robin scheduler and whichever scheduler policy was selected (e.g. QoS-aware).
  /// This parameter is useful to reduce the complexity of the scheduling decision, at the cost of some performance.
  unsigned nof_preselected_newtx_ues = 128;
  /// Scheduler policy employed to prioritize or deprioritize pre-selected UE candidates.
  std::optional<scheduler_policy_config> policy_cfg;

  /// MCS index to use for Paging PDSCH allocations.
  unsigned paging_mcs_index = 5;
  /// Aggregation level for Paging DCI (PDCCH). Values: {1, 2, 4, 8, 16}.
  unsigned paging_dci_aggr_lev = 4;
  /// Maximum number of times a paging message is retransmitted before being dropped.
  unsigned max_paging_retries = 2;
};

/// DRX configuration.
struct du_high_unit_drx_config {
  /// drx-onDurationTimer in milliseconds, as per TS 38.331.
  unsigned on_duration_timer = 10;
  /// drx-InactivityTimer in milliseconds, as per TS 38.331.
  unsigned inactivity_timer = 0;
  /// drx-RetransmissionTimerDL in slots, as per TS 38.331.
  unsigned retx_timer_dl = 0;
  /// drx-RetransmissionTimerUL in slots, as per TS 38.331.
  unsigned retx_timer_ul = 0;
  /// drx-LongCycle in milliseconds, as per TS 38.331. The value 0 is used for disabling DRX.
  unsigned long_cycle = 0;
};

/// \brief Beam that the reference signals of a cell can be transmitted on.
///
/// The beam is a position within the beam grid that the antenna topology of the cell defines, as per TS 38.214
/// Section 5.2.2.2.
///
/// \remark An accepted beam is not a guarantee that the RU is able to form it.
struct du_high_unit_ref_beam_config {
  /// \brief Identifier that the reference signals of the cell use to select this beam.
  /// \remark Not to be confused with \c beam_identifier, the beam that the RAN and PHY layers transmit on.
  unsigned ref_beam_id = 0;
  /// Index of the antenna panel that forms the beam.
  unsigned i_panel = 0;
  /// Beam polarization index.
  unsigned i_pol = 0;
  /// First dimension beam index, parameter \f$l\f$ of TS 38.214 Section 5.2.2.2.
  unsigned i_beam_dim1 = 0;
  /// Second dimension beam index, parameter \f$m\f$ of TS 38.214 Section 5.2.2.2.
  unsigned i_beam_dim2 = 0;
};

/// Beam assigned to one transmitted SSB candidate.
struct du_high_unit_ssb_beam_config {
  /// Index of the SSB candidate within the SSB burst, as per TS 38.213 Section 4.1.
  unsigned ssb_index = 0;
  /// \brief Cell reference beam for this SSB.
  ///
  /// The DU assigns one automatically if not present, sweeping the beam grid over the transmitted SSB candidates.
  std::optional<unsigned> ref_beam_id;
};

struct du_high_unit_ssb_config {
  /// \brief Transmitted SSB candidates and the beam assigned to each of them.
  /// Determines \c ssb-PositionsInBurst, as per TS 38.331.
  std::vector<du_high_unit_ssb_beam_config> beams = {{}};
  /// SSB period in milliseconds.
  unsigned ssb_period_msec = 10;
  /// \brief \c ss-PBCH-BlockPower, part of \c ServingCellConfigCommonSIB, as per TS 38.331.
  /// Average EPRE of the REs that carry secondary synchronization signals in dBm used for SSB transmission.
  /// Values: {-60,..,70}
  int ssb_block_power = -16;
  /// PSS EPRE to SSS EPRE for SSB, as per TS 38.213, Section 4.1.
  ssb_pss_to_sss_epre pss_to_sss_epre = ssb_pss_to_sss_epre::dB_0;
};

/// Common uplink parameters of a cell.
struct du_high_unit_ul_common_config {
  /// Maximum transmit power allowed in this serving cell. Values: {-30,...,33}dBm.
  std::optional<int> p_max;
  /// Maximum number of PUCCH grants per slot.
  unsigned max_pucchs_per_slot = 31U;
  /// Maximum number of PUSCH + PUCCH grants per slot.
  unsigned max_ul_grants_per_slot = 32U;
  /// Minimum distance in PRBs between PUCCH and UE-dedicated PUSCH grants.
  unsigned min_pucch_pusch_prb_distance = 1U;
  /// UL frequency shift of 7.5 kHz (TS 38.211, Section 6.3.3.2): if true, subcarriers are shifted by 7.5 kHz for
  /// LTE/NR coexistence on FDD bands.
  bool freq_shift_7p5khz = false;
};

/// PDSCH application configuration.
struct du_high_unit_pdsch_config {
  /// Minimum modulation and coding scheme index for C-RNTI PDSCH allocations. Note that setting a high minimum MCS
  /// may lead to a high BLER if the SINR is low.
  unsigned min_ue_mcs = 0;
  /// Maximum modulation and coding scheme index for C-RNTI PDSCH allocations. To set a fixed MCS, set \c min_ue_mcs
  /// equal to the \c max_ue_mcs.
  unsigned max_ue_mcs = 28;
  /// RAR modulation and coding scheme index.
  unsigned fixed_rar_mcs = 0;
  /// SI modulation and coding scheme index.
  unsigned fixed_sib1_mcs = 5;
  /// Disable DL HARQ feedback for specific HARQ processes in an NTN cell.
  /// This sets the harq_feedback_disabled mask (RRC IE downlinkHARQ-FeedbackDisabled, TS 38.331),
  /// where bits set to 1 indicate HARQ processes with feedback disabled, and 0 indicate feedback enabled.
  /// The bitset has size of MAX_NOF_HARQS. The first/leftmost bit corresponds to HARQ process ID 0. Bits corresponding
  /// to HARQ process IDs that are not configured are ignored.
  harq_dl_feedback_disabled_mask harq_feedback_disabled = harq_dl_feedback_disabled_mask(MAX_NOF_HARQS);
  /// Number of UE DL HARQ processes.
  unsigned nof_harqs = 16;
  /// Maximum number of times a DL HARQ process can be retransmitted, before it gets discarded.
  unsigned max_nof_harq_retxs = 4;
  /// \brief Maximum time, in milliseconds, between a HARQ NACK and the scheduler allocating the respective HARQ for
  /// retransmission. If this timeout is exceeded, the HARQ process is discarded.
  unsigned harq_retx_timeout = 100;
  /// Maximum number of consecutive DL KOs before an RLF is reported.
  unsigned max_consecutive_kos = 100;
  /// Redundancy version sequence to use. Each element can have one of the following values: {0, 1, 2, 3}.
  std::vector<unsigned> rv_sequence = {0, 2, 3, 1};
  /// MCS table to use for PDSCH
  pdsch_mcs_table mcs_table = pdsch_mcs_table::qam256;
  /// \brief Maximum number of PDSCH repetitions offered in the dedicated Rel-16 TDRA list of supporting UEs. Value 1
  /// disables dynamic PDSCH repetitions. Values: {1, 2, 3, 4, 5, 6, 7, 8, 16}.
  unsigned max_nof_rep = 1;
  /// \brief CQI threshold below which the scheduler uses PDSCH repetitions for supporting UEs. The effective CQI
  /// is compared against this value. Value 0 disables CQI-triggered repetitions. Values: [0,...,15].
  float cqi_rep_threshold = 0.0F;
  /// Minimum number of RBs for resource allocation of UE PDSCHs.
  unsigned min_rb_size = 1;
  /// Maximum number of RBs for resource allocation of UE PDSCHs.
  unsigned max_rb_size = MAX_NOF_PRBS;
  /// Start RB for resource allocation of UE PDSCHs.
  unsigned start_rb = 0;
  /// End RB for resource allocation of UE PDSCHs.
  unsigned end_rb = MAX_NOF_PRBS;
  /// Maximum number of PDSCH grants per slot.
  unsigned max_pdschs_per_slot = MAX_PDSCH_PDUS_PER_SLOT;
  /// Maximum number of DL or UL PDCCH allocation attempts per slot.
  unsigned max_pdcch_alloc_attempts_per_slot = std::max(MAX_DL_PDCCH_PDUS_PER_SLOT, MAX_UL_PDCCH_PDUS_PER_SLOT);
  /// CQI offset increment used in outer loop link adaptation (OLLA) algorithm. If set to zero, OLLA is disabled.
  float olla_cqi_inc{0.001};
  /// DL Target BLER to be achieved with OLLA.
  float olla_target_bler{0.1};
  /// Maximum CQI offset that the OLLA algorithm can apply to the reported CQI.
  float olla_max_cqi_offset{4.0};
  /// Direct Current (DC) offset, in number of subcarriers, used to populate \c txDirectCurrentLocation-v1530 in SIB1
  /// under FrequencyInfoDL IE.
  ///
  /// The numerology of the active DL BWP is used as a reference to determine the number of subcarriers.
  /// The DC offset value 0 corresponds to the center of the SCS-Carrier for the numerology of the active DL BWP.
  dc_offset_t dc_offset{dc_offset_t::center};
  /// Link Adaptation (LA) threshold for drop in CQI of the first HARQ transmission above which HARQ retransmissions
  /// are cancelled.
  uint8_t harq_la_cqi_drop_threshold{3};
  /// Link Adaptation (LA) threshold for drop in nof. layers of the first HARQ transmission above which HARQ
  /// retransmission is cancelled.
  uint8_t harq_la_ri_drop_threshold{1};
  /// Position for additional DM-RS in DL, see Tables 7.4.1.1.2-3 and 7.4.1.1.2-4 in TS 38.211.
  unsigned dmrs_add_pos{2};
  /// \brief Bundle size used for interleaving.
  ///
  /// Controls the bundle size used for interleaving for PDSCH transmissions scheduled on dedicated search spaces. If
  /// set to zero, interleaving will be disabled. All other PDSCH transmissions will be always non-interleaved.
  vrb_to_prb::mapping_type interleaving_bundle_size{vrb_to_prb::mapping_type::non_interleaved};
  /// \brief Frequency domain resource allocation type for PDSCH transmissions scheduled on dedicated search spaces.
  ///
  /// UEs that do not support the dynamic switch between types 0 and 1 use type 1 instead.
  resource_allocation res_alloc = resource_allocation::type_1;
  /// RBG size configuration for PDSCH resource allocation type 0.
  rbg_size rbg_sz = rbg_size::config1;
  /// Limits the maximum rank UEs can report. It must not exceed the number of transmit antennas.
  std::optional<unsigned> max_rank;
  /// Enable multiplexing of CSI-RS and PDSCH.
  bool enable_csi_rs_pdsch_multiplexing = true;
};

/// PUSCH application configuration.
struct du_high_unit_pusch_config {
  /// \brief Minimum modulation and coding scheme index for C-RNTI PUSCH allocations. Note that setting a high minimum
  /// MCS may lead to a high BLER if the SINR is low.
  unsigned min_ue_mcs = 0;
  /// Maximum modulation and coding scheme index for C-RNTI PUSCH allocations. To set a fixed MCS, set \c min_ue_mcs
  /// equal to the \c max_ue_mcs.
  unsigned max_ue_mcs = 28;
  /// Set UL HARQ Mode B for specific UL HARQ processes in an NTN cell.
  /// HARQ mode B allows scheduling and reusing a HARQ process before the RTT of the previous HARQ process has elapsed.
  /// A bit set to one identifies a HARQ process in mode B and a bit set to zero identifies a HARQ process in mode A.
  /// The flipped harq_mode_b mask is used to fill the RRC IE uplinkHARQ-mode (TS 38.331), where bits set to 1 indicate
  /// HARQ processes with feedback disabled, and 0 indicate feedback enabled.
  /// The bitset has size of MAX_NOF_HARQS. The first/leftmost bit corresponds to HARQ process ID 0. Bits corresponding
  /// to HARQ process IDs that are not configured are ignored.
  harq_ul_mode_mask harq_mode_b = harq_ul_mode_mask(MAX_NOF_HARQS);
  /// Number of UE UL HARQ processes.
  unsigned nof_harqs = 16;
  /// Maximum number of times a UL HARQ process can be retransmitted, before it gets discarded.
  unsigned max_nof_harq_retxs = 4;
  /// \brief Maximum time, in milliseconds, between a CRC=KO and the scheduler allocating the respective HARQ for
  /// retransmission. If this timeout is exceeded, the HARQ process is discarded.
  unsigned harq_retx_timeout = 100;
  /// Maximum number of consecutive UL KOs before an RLF is reported.
  unsigned max_consecutive_kos = 100;
  /// Redundancy version sequence to use. Each element can have one of the following values: {0, 1, 2, 3}.
  std::vector<unsigned> rv_sequence = {0};
  /// Maximum rank. Limits the number of layers for PUSCH transmissions.
  unsigned max_rank = 4;
  /// MCS table to use for PUSCH
  pusch_mcs_table mcs_table = pusch_mcs_table::qam256;
  /// \brief Maximum number of PUSCH repetitions offered in the dedicated Rel-16 TDRA list of supporting UEs. Value 1
  /// disables dynamic PUSCH repetitions. Values: {1, 2, 3, 4, 7, 8, 12, 16}.
  unsigned max_nof_rep = 1;
  /// \brief SINR threshold, in dB, below which the scheduler uses PUSCH repetitions for supporting UEs. The
  /// effective SINR is compared against this value. If not set, SINR-triggered repetitions are disabled.
  std::optional<float> sinr_rep_threshold;
  /// \brief If true, PUSCH repetitions are used for all supporting UEs regardless of the estimated SINR. Intended
  /// for testing in setups without RF impairments, where the SINR never drops below \c sinr_rep_threshold.
  bool force_rep = false;
  /// \c msg3-DeltaPreamble, TS 38.331. Values: {-1,...,6}.
  int msg3_delta_preamble = 6;
  /// \c p0-NominalWithGrant, TS 38.331. Value in dBm. Only even values allowed within {-202,...,24}.
  int p0_nominal_with_grant = -76;
  /// \c p0-NominalWithoutGrant, TS 38.331. Value in dBm. Only even values allowed within {-202,...,24}.
  /// Default -76 keeps parity with \c p0_nominal_with_grant.
  int p0_nominal_without_grant = -76;

  /// \defgroup betaoffsets
  /// \brief Beta offsets for uplink control information multiplexed in PUSCH.
  ///
  /// Default beta offset values have been derived from the formula
  /// \f$\beta^{PUSCH}_{\text{offset}}\gt \frac{E^{O_{UCI}}_{min}+K_{OH}Q_m\nu}{O_{UCI}+L_{UCI}}R\f$ where:
  /// - \f$E^{O_{UCI}}_{min}\f$ is the minimum number of rate matched bits that guarantee the detection of the UCI bits;
  /// - \f$K_{OH}\f$ is the number of overhead resource elements (i.e., DC position);
  /// - \f$Q_m\f$ is the maximum modulation order, fixed to \f$8\f$;
  /// - \f$\nu\f$ is the maximum number of layers, fixed to \f$2\f$;
  /// - \f$R\f$ is the maximum code rate, fixed to \f$948/1024\f$;
  /// - \f$O_{UCI}\f$ is the number of information bits; and
  /// - \f$L_{UCI}\f$ is the number of CRC bits.
  ///
  /// @{
  /// \brief Parameter \e betaOffsetACK-Index1, in Information Element \c BetaOffsets, TS 38.331. Values: {0,...,15}.
  ///
  /// Used for deriving \f$\beta_{\text{HARQ−ACK}}^{offset}\f$ when the PUSCH multiplexes up two HARQ-ACK information
  /// bits. The default value assumes \f$E^{O_{UCI}}_{min}=24\f$ and \f$K_{OH}=1\f$.
  unsigned beta_offset_ack_idx_1 = 11;
  /// \brief Parameter \e betaOffsetACK-Index2, in Information Element \c BetaOffsets, TS 38.331. Values: {0,...,15}.
  ///
  /// Used for deriving \f$\beta_{\text{HARQ−ACK}}^{offset}\f$ when the PUSCH multiplexes up 11 HARQ-ACK information
  /// bits. The default value assumes \f$E^{O_{UCI}}_{min}=32\f$ and \f$K_{OH}=2\f$.
  unsigned beta_offset_ack_idx_2 = 6;
  /// \brief Parameter \e betaOffsetACK-Index3, in Information Element \c BetaOffsets, TS 38.331. Values: {0,...,15}.
  ///
  /// Used for deriving \f$\beta_{\text{HARQ−ACK}}^{offset}\f$ when the PUSCH multiplexes more than 11 HARQ-ACK
  /// information bits. The default value assumes \f$E^{O_{UCI}}_{min}=40\f$ and \f$K_{OH}=2\f$.
  unsigned beta_offset_ack_idx_3 = 4;
  /// \brief Parameter \e betaOffsetCSI-Part1-Index1, in Information Element \c BetaOffsets, TS 38.331. Values:
  /// {0,...,18}.
  ///
  /// Used for deriving \f$\beta_{\text{CSI−1}}^{offset}\f$ when the PUSCH multiplexes up to 11 CSI Part 1 information
  /// bits. The default value assumes \f$E^{O_{UCI}}_{min}=32\f$ and \f$K_{OH}=2\f$.
  unsigned beta_offset_csi_p1_idx_1 = 13;
  /// \brief Parameter \e betaOffsetCSI-Part1-Index2, in Information Element \c BetaOffsets, TS 38.331. Values:
  /// {0,...,18}.
  ///
  /// Used for deriving \f$\beta_{\text{CSI−1}}^{offset}\f$ when the PUSCH multiplexes more than 11 CSI Part 1
  /// information bits. The default value assumes \f$E^{O_{UCI}}_{min}=40\f$ and \f$K_{OH}=2\f$.
  unsigned beta_offset_csi_p1_idx_2 = 10;
  /// \brief Parameter \e betaOffsetCSI-Part2-Index1, in Information Element \c BetaOffsets, TS 38.331. Values:
  /// {0,...,18}.
  ///
  /// Used for deriving \f$\beta_{\text{CSI−2}}^{offset}\f$ when the PUSCH multiplexes up to 11 CSI Part 2 information
  /// bits. The default value assumes \f$E^{O_{UCI}}_{min}=32\f$ and \f$K_{OH}=2\f$.
  unsigned beta_offset_csi_p2_idx_1 = 13;
  /// \brief Parameter \e betaOffsetCSI-Part2-Index2, in Information Element \c BetaOffsets, TS 38.331. Values:
  /// {0,...,18}.
  ///
  /// Used for deriving \f$\beta_{\text{CSI−2}}^{offset}\f$ when the PUSCH multiplexes more than 11 CSI Part 2
  /// information bits. The default value assumes \f$E^{O_{UCI}}_{min}=40\f$ and \f$K_{OH}=2\f$.
  unsigned beta_offset_csi_p2_idx_2 = 10;
  /// @}

  /// \brief Power level corresponding to MSG-3 TPC command in dB, as per Table 8.2-2, TS 38.213.
  /// Values {-6,...,8} and must be a multiple of 2.
  int msg3_delta_power = 8;

  /// Minimum k2 value (distance in slots between UL PDCCH and PUSCH) that the gNB can use. Values: {1, ..., 32}.
  unsigned min_k2 = 4;
  /// Maximum number of PUSCH grants per slot.
  unsigned max_puschs_per_slot = MAX_PUSCH_PDUS_PER_SLOT;
  /// \brief Direct Current (DC) offset, in number of subcarriers, used in PUSCH.
  ///
  /// The numerology of the active UL BWP is used as a reference to determine the number of subcarriers.
  /// The DC offset value 0 corresponds to the center of the SCS-Carrier for the numerology of the active UL BWP.
  dc_offset_t dc_offset = dc_offset_t::center;

  /// UL SNR offset increment used in outer loop link adaptation (OLLA) algorithm. If set to zero, OLLA is disabled.
  float olla_snr_inc{0.001};
  /// UL Target BLER to be achieved with OLLA.
  float olla_target_bler{0.1};
  /// Maximum CQI offset that the OLLA algorithm can apply to the reported CQI.
  float olla_max_snr_offset{5.0};
  /// SINR, in dB, below which a PUSCH with a CRC KO is taken as noise only and ignored by the link adaptation.
  float min_snr_thres{-15.0};
  /// Position for additional DM-RS in UL (see TS 38.211, clause 6.4.1.1.3).
  unsigned dmrs_add_pos{1};
  /// Minimum number of RBs for resource allocation of UE PUSCHs.
  unsigned min_rb_size = 1;
  /// Maximum number of RBs for resource allocation of UE PUSCHs.
  unsigned max_rb_size = MAX_NOF_PRBS;
  /// Start RB for resource allocation of UE PUSCHs.
  unsigned start_rb = 0;
  /// End RB for resource allocation of UE PUSCHs.
  unsigned end_rb = MAX_NOF_PRBS;

  /// Enable closed-loop PUSCH power control.
  bool enable_closed_loop_pw_control = false;
  /// Enable bandwidth adaptation to prevent negative PHR.
  bool enable_phr_bw_adaptation = false;
  /// Target PUSCH SINR to be achieved with close-loop power control, in dB. Only relevant if \c
  /// enable_closed_loop_pw_control is set to true.
  float target_pusch_sinr{10.0f};
  /// Path-loss at which the Target PUSCH SINR is expected to be achieved, in dB.
  /// This is used to compute the path loss compensation for PUSCH fractional power control. The value must be positive.
  /// Only relevant if \c enable_closed_loop_pw_control is set to true and \c path_loss_compensation_factor is set to a
  /// value different from 1.0.
  float path_loss_for_target_pusch_sinr{70.0f};
  /// Factor "alpha" for fractional path-loss compensation in PUSCH power control.
  /// Values: {0.4, 0.5, 0.6, 0.7, 0.8, 0.9, 1.0}.
  float path_loss_compensation_factor{1.0f};
  /// Smoothing factor "alpha" for Exponential Moving Average filter of PUSCH Closed-Loop Power Control SINR.
  /// Range: (0, 1).
  float ema_alpha_cl_pw_control_sinr{0.5f};
  /// Set to true to enable transform precoding in PUSCH.
  bool enable_transform_precoding = false;
};

struct du_high_unit_pucch_config {
  /// \c PUCCH-ConfigCommon parameters.
  /// \c p0-nominal, TS 38.331. Value in dBm. Only even values allowed within {-202,...,24}.
  int p0_nominal = -90;
  /// \c pucch-ResourceCommon, TS 38.331. Values: {0,...,15}. Defines the PUCCH resource set used common configuration.
  std::optional<unsigned> pucch_resource_common;

  /// \c PUCCH-Config parameters.
  /// PUCCH format combination. See \ref pucch_formats for details.
  pucch_formats formats = pucch_formats::f1_and_f2;
  /// Number of PUCCH resources per UE (per PUCCH resource set) for HARQ-ACK reporting.
  /// Values {3,...,8} if \c formats == pucch_formats::f0_and_f2. Else, Values {1,...,8}.
  /// \remark We assume the number of PUCCH F0/F1 resources for HARQ-ACK is equal to the equivalent number of Format 2
  /// resources.
  unsigned res_set_size = 8;
  /// \brief Number of separate PUCCH resource set configurations for HARQ-ACK reporting that are available in a cell.
  /// \remark A resource set configuration defines the PUCCH resources present in Resource Set ID 0 and Resource Set ID
  /// 1 for a given UE. UEs will be distributed possibly over different configurations. The more configurations, the
  /// fewer UEs will have to share the same set, which reduces the chances that UEs won't be allocated PUCCH due to lack
  /// of resources. However, the usage of PUCCH-dedicated REs will be proportional to the number of sets.
  unsigned nof_cell_res_set_configs = 2;
  /// Number of PUCCH Format 0/1 cell resources for SR.
  unsigned nof_cell_sr_resources = 8;
  /// Number of PUCCH Format 2/3/4 cell resources for CSI.
  unsigned nof_cell_csi_resources = 8;
  /// \brief Number of PRBs at each BWP edge left free before the dedicated PUCCH resources.
  /// If not set, the dedicated resources start after the common PUCCH resources. For pucch-ResourceCommon 15, the
  /// common resources are not at the BWP edges, and the dedicated resources start at the BWP edges.
  std::optional<unsigned> nof_edge_prbs;

  /// \brief \c SR period in milliseconds.
  /// Among all values given in \c periodicityAndOffset, part of \c SchedulingRequestResourceConfig, TS 38.331,
  /// these are the only ones supported. Values: {1, 2, 2.5, 4, 5, 8, 10, 16, 20, 40, 80}.
  float sr_period_msec = 20.0F;

  /// PUCCH F0 resource parameter.
  /// Set true for PUCCH Format 0 intra-slot frequency hopping.
  bool f0_intraslot_freq_hopping = false;

  /// PUCCH F1 resource parameters.
  /// \defgroup pucch_f1_params
  /// \brief PUCCH F1 resource parameters.
  /// @{
  /// \brief Enable Orthogonal Cover Code for PUCCH Format 1.
  bool f1_enable_occ = false;
  /// \brief Number of different Initial Cyclic Shifts that can be used for PUCCH Format 1.
  /// Values: {1, 2, 3, 4, 6, 12}; 0 corresponds to "no cyclic shift".
  unsigned f1_nof_cyclic_shifts = 2;
  /// Set true for PUCCH Format 1 intra-slot frequency hopping.
  bool f1_intraslot_freq_hopping = false;
  /// @}

  /// PUCCH F2 resource parameters.
  /// \defgroup pucch_f2_params
  /// \brief PUCCH F2 resource parameters.
  /// @{
  /// Max number of PRBs for PUCCH Format 2. Values {1,...,16}.
  unsigned f2_max_nof_rbs = 1;
  /// \brief Min required payload capacity in bits that can be carried by PUCCH Format 2. Values {4,...,40}.
  /// If this is set, \ref f2_max_nof_rbs is ignored.
  std::optional<unsigned> f2_max_payload_bits;
  /// Max code rate for PUCCH Format 2.
  max_pucch_code_rate f2_max_code_rate = max_pucch_code_rate::dot_35;
  /// Set true for PUCCH Format 2 intra-slot frequency hopping. This field is ignored if f2_nof_symbols == 1.
  bool f2_intraslot_freq_hopping = false;
  /// @}

  /// PUCCH F3 resource parameters.
  /// \defgroup pucch_f3_params
  /// \brief PUCCH F3 resource parameters.
  /// @{
  /// Max number of PRBs for PUCCH Format 3. Values {1,...,16}.
  unsigned f3_max_nof_rbs = 1;
  /// \brief Min required payload capacity in bits that can be carried by PUCCH Format 3. Values {4,...,40}.
  /// If this is set, \ref f2_max_nof_rbs is ignored.
  std::optional<unsigned> f3_max_payload_bits;
  /// Max code rate for PUCCH Format 3.
  max_pucch_code_rate f3_max_code_rate = max_pucch_code_rate::dot_35;
  /// Set true for PUCCH Format 3 intra-slot frequency hopping.
  bool f3_intraslot_freq_hopping = false;
  /// Set true for PUCCH Format 3 additional DM-RS.
  bool f3_additional_dmrs = false;
  /// Set true to use pi/2-BPSK as the modulation for PUCCH Format 3.
  bool f3_pi2_bpsk = false;
  /// @}

  /// PUCCH F4 resource parameters.
  /// \defgroup pucch_f4_params
  /// \brief PUCCH F4 resource parameters.
  /// @{
  /// Max code rate for PUCCH Format 4.
  max_pucch_code_rate f4_max_code_rate = max_pucch_code_rate::dot_35;
  /// Set true for PUCCH Format 4 intra-slot frequency hopping.
  bool f4_intraslot_freq_hopping = false;
  /// Set true for PUCCH Format 4 additional DM-RS.
  bool f4_additional_dmrs = false;
  /// Set true to use pi/2-BPSK as the modulation for PUCCH Format 4.
  bool f4_pi2_bpsk = false;
  /// Enable Orthogonal Cover Code multiplexing for PUCCH Format 4.
  bool     f4_enable_occ = false;
  unsigned f4_occ_length = 2;
  /// @}

  /// Minimum k1 value (distance in slots between PDSCH and HARQ-ACK) that the gNB can use. Values: {1, ..., 7}.
  /// [Implementation-defined] As min_k1 is used for both common and dedicated PUCCH configuration, and in the UE
  /// fallback scheduler only allow max k1 = 7, we restrict min_k1 to 7.
  unsigned min_k1 = 4;

  /// Maximum number of consecutive undecoded PUCCH Format 2 for CSI before an RLF is reported.
  unsigned max_consecutive_kos = 100;

  /// \brief SINR threshold, in dB, below which PUCCH UCI indications reported by the PHY are considered invalid.
  /// If not set, no SINR-based filtering of PUCCH UCI indications is applied.
  std::optional<float> sinr_threshold_dB;

  /// Enable closed-loop PUCCH power control.
  bool enable_closed_loop_pw_control = false;
  /// Target PUSCH SINR to be achieved with close-loop power control, in dB. Only relevant if \c
  /// enable_closed_loop_pw_control is set to true and if the corresponding PUCCH format is used.
  /// SINR target are based on the requirements in terms of 1% ACK missed detection probability, as per TS 38.104,
  /// Tables 8.3.2.2-1 and 8.3.2.2-1 for Format 0, Table 8.3.4.1.2-1 and Table 8.3.4.1.2-2 for Format 2; while, for
  /// Format 3, they are based on the UCI block error probability not exceeding 1%, as per Table 8.3.5.2-1
  /// and 8.3.5.2-2.
  float pucch_f0_sinr_target_dB{10.0f};
  float pucch_f2_sinr_target_dB{6.0f};
  float pucch_f3_sinr_target_dB{1.0f};
  /// Smoothing factor "alpha" for Exponential Moving Average filter of PUCCH Closed-Loop Power Control SINR.
  /// Range: (0, 1).
  float ema_alpha_cl_pw_control_sinr{0.5f};

  /// Thresholds for the mapping of SINR (in dB) to PUCCH repetition factor. The list is interpreted as
  /// [max SINR for 2 reps, max SINR for 4 reps, max SINR for 8 reps]. Up to 3 entries. An empty list disables
  /// PUCCH repetition.
  std::vector<float> repetition_sinr_thresholds;
  /// Repetition factor configured for each PUCCH resource within a HARQ-ACK PUCCH resource set. The size of this
  /// list must equal \ref res_set_size when \ref repetition_sinr_thresholds is not empty. Allowed values: {1, 2, 4, 8}.
  std::vector<unsigned> repetition_factors;

  template <typename T>
  bool almost_equal(T a, T b) const
  {
    // This is only to detect if a given parameter differs from the default value.
    constexpr T tolerance = 0.01;
    return std::fabs(a - b) <= tolerance;
  }

  bool operator==(const du_high_unit_pucch_config& rhs) const
  {
    return p0_nominal == rhs.p0_nominal && pucch_resource_common == rhs.pucch_resource_common &&
           formats == rhs.formats && res_set_size == rhs.res_set_size &&
           nof_cell_res_set_configs == rhs.nof_cell_res_set_configs &&
           nof_cell_sr_resources == rhs.nof_cell_sr_resources && nof_cell_csi_resources == rhs.nof_cell_csi_resources &&
           nof_edge_prbs == rhs.nof_edge_prbs && almost_equal<float>(sr_period_msec, rhs.sr_period_msec) &&
           f0_intraslot_freq_hopping == rhs.f0_intraslot_freq_hopping && f1_enable_occ == rhs.f1_enable_occ &&
           f1_nof_cyclic_shifts == rhs.f1_nof_cyclic_shifts &&
           f1_intraslot_freq_hopping == rhs.f1_intraslot_freq_hopping && f2_max_nof_rbs == rhs.f2_max_nof_rbs &&
           f2_max_payload_bits == rhs.f2_max_payload_bits && f2_max_code_rate == rhs.f2_max_code_rate &&
           f2_intraslot_freq_hopping == rhs.f2_intraslot_freq_hopping && f3_max_nof_rbs == rhs.f3_max_nof_rbs &&
           f3_max_payload_bits == rhs.f3_max_payload_bits && f3_max_code_rate == rhs.f3_max_code_rate &&
           f3_intraslot_freq_hopping == rhs.f3_intraslot_freq_hopping && f3_additional_dmrs == rhs.f3_additional_dmrs &&
           f3_pi2_bpsk == rhs.f3_pi2_bpsk && f4_max_code_rate == rhs.f4_max_code_rate &&
           f4_intraslot_freq_hopping == rhs.f4_intraslot_freq_hopping && f4_additional_dmrs == rhs.f4_additional_dmrs &&
           f4_pi2_bpsk == rhs.f4_pi2_bpsk && f4_enable_occ == rhs.f4_enable_occ && f4_occ_length == rhs.f4_occ_length &&
           min_k1 == rhs.min_k1 && max_consecutive_kos == rhs.max_consecutive_kos &&
           sinr_threshold_dB.has_value() == rhs.sinr_threshold_dB.has_value() &&
           (!sinr_threshold_dB.has_value() || almost_equal<float>(*sinr_threshold_dB, *rhs.sinr_threshold_dB)) &&
           enable_closed_loop_pw_control == rhs.enable_closed_loop_pw_control &&
           almost_equal<float>(pucch_f0_sinr_target_dB, rhs.pucch_f0_sinr_target_dB) &&
           almost_equal<float>(pucch_f2_sinr_target_dB, rhs.pucch_f2_sinr_target_dB) &&
           almost_equal<float>(pucch_f3_sinr_target_dB, rhs.pucch_f3_sinr_target_dB) &&
           almost_equal<float>(ema_alpha_cl_pw_control_sinr, rhs.ema_alpha_cl_pw_control_sinr) &&
           repetition_sinr_thresholds.size() == rhs.repetition_sinr_thresholds.size() &&
           std::equal(repetition_sinr_thresholds.begin(),
                      repetition_sinr_thresholds.end(),
                      rhs.repetition_sinr_thresholds.begin(),
                      [this](float a, float b) { return almost_equal<float>(a, b); }) &&
           repetition_factors == rhs.repetition_factors;
  }
  bool operator!=(const du_high_unit_pucch_config& rhs) const { return !(*this == rhs); }
};

struct du_high_configured_grants {
  /// If present, enables Configured Grants Type1 and sets its periodicity in slots.
  /// For 14-symbol slots, values: {1, 2, 4, 5, 8, 10, 16, 20, 32, 40, 64, 80, 128, 160, 256, 320, 512, 640, 1024, 1280,
  /// 2560, 5120}.
  /// For 12 symbol slots, all values above except {1014, 5120}.
  /// \remark Only 14-symbol slot is currently supported.
  std::optional<unsigned> periodicity_slots;
  /// True if Configured Grant is set as type 2.
  bool type2 = false;
  /// Configured Grant grant size in bytes.
  /// When \ref requested_bitrate is set, \c grant_size gets ignored.
  /// \remark The default of 120 bytes results in 10 PRBs at the default MCS 5, which fits within the default
  /// \ref max_nof_cell_cg_rbs.
  unsigned grant_size{120};
  /// Configured Grant requested bitrate. The CLI value is expressed in kBps, while this field stores it normalized in
  /// bytes per second.
  /// Setting this automatically makes \ref grant_size be ignored.
  /// \remark The periodicity doesn't change this bitrate, but it affects the auto-computed grant size per period.
  std::optional<unsigned> requested_bitrate;
  /// MCS configured for the UE configured grant. Values: {1,...,27}.
  unsigned mcs = 5;
  /// Number of HARQ processes reserved for configured grant. Values: {1,...,16}.
  unsigned nof_harq_processes = 4;
  /// Number of RBs that are available for configured grants at cell-level. Values: {1,...,275}.
  unsigned max_nof_cell_cg_rbs = 20;
  /// SINR threshold required for the Configured Grant PUSCH to be detected as transmitted. Range: [-30.0, 30.0].
  float sinr_threshold_dB = -8.0;
};

struct du_high_unit_srs_config {
  /// Enables and sets the Sounding Reference Signals (SRS) type to be used.
  /// Values: {"disabled", "periodic", "aperiodic"}.
  std::string srs_type_enabled = "disabled";
  /// For periodic SRS, defines the SRS period in milliseconds.
  /// For aperiodic SRS, defines the prohibit time in milliseconds (the SRS is not transmitted more often than the
  /// prohibit time).
  /// The available values are a subset of the values in \c SRS-PeriodicityAndOffset, \c SRS-Resource \c SRS-Config,
  /// TS 38.331, converted to millisecond.
  /// Values: {1, 2, 2.5, 4, 5, 8, 10, 16, 20, 32, 40, 64, 80, 160, 320, 640, 1280, 2560}.
  float srs_period_prohibit_time_ms = 20;
  /// Defines the C_SRS parameter to be used for SRS, as per \c c-SRS, \c SRS-Resource \c SRS-Config, TS 38.331.
  /// If not set, the C_SRS is computed automatically and configured to use the maximum allowed SRS bandwidth.
  /// \remark The Frequency-Hopping SRS parameters assume b-SRS = 0.
  /// Values: {0,..,63}.
  std::optional<unsigned> c_srs = std::nullopt;
  /// \brief Defines the maximum number of symbols dedicated to (all) the cell SRS resources in a slot.
  /// This is the space that the GNB reserves for all the cell SRS resources in the UL slots, not to be confused with
  /// the symbols per SRS resource configured in the UE dedicated configuration. Values: {1,...,6}.
  unsigned max_nof_symbols_per_slot = 2;
  /// Defines the number of symbols per SRS resource as per \c nrofSymbols, \c resourceMapping, \c SRS-Resource \c
  /// SRS-Config, TS 38.331. Values: {1, 2, 4}.
  unsigned nof_symbols = 1;
  /// Defines the lowest CRB index of the SRS CRBs interval, \c freqDomainShift. Only used if \ref c_srs is set.
  /// \remark Note this defines the CRB index, not the PRB.
  /// Values: {0,..,268}.
  unsigned freq_domain_shift = 0;
  /// \c Transmission comb number, \c transmissionComb, \c SRS-Resource \c SRS-Config, TS 38.331. Values: {2, 4}.
  unsigned tx_comb = 4;
  /// Defines the Cyclic Shift (CS) reuse factor for the SRS resources.
  /// \remark With 2 or 4 antenna ports, different cyclic shifts are used by the different antennas. This parameter
  /// defines how many UEs can be multiplexed in the same symbols and RBs by exploiting different cyclic shifts.
  /// Values: {no_cyclic_shift, two, four} for 2 UL antenna ports and tx_comb == 2.
  /// Values: {no_cyclic_shift, two, three, four, six} for 2 UL antenna ports and tx_comb == 4.
  /// Values: {no_cyclic_shift, two} for 4 UL antenna ports and tx_comb == 2.
  /// Values: {no_cyclic_shift, three} for 4 UL antenna ports and tx_comb == 4.
  /// Refer to Section 6.4.1.4.2, TS 38.211 for the definition of "Cyclic Shift".
  unsigned cyclic_shift_reuse_factor = 1;
  /// Defines the reuse of the SRS sequence ID for different UEs within the same cell.
  /// \remark The goal of the SRS sequence ID would be to reduce the inter-cell interference. However, if the cell is
  /// not in a dense multi-cell environment, we can reuse different sequence ID for different cell UEs.
  /// Values: {1, 2, 3, 5, 6, 10, 15, 30}.
  /// Refer to Section 6.4.1.4.2, TS 38.211 for the definition of "sequenceId".
  unsigned sequence_id_reuse_factor = 1;
  /// \c p0, TS 38.331. Value in dBm. Only even values allowed within {-202,...,24}.
  int p0 = -84;
};

/// Parameters that are used to initialize or build the \c PhysicalCellGroupConfig, TS 38.331.
struct du_high_unit_phy_cell_group_config {
  /// \brief \c p-NR-FR1, part of \c PhysicalCellGroupConfig, TS 38.331. Values: {-30,...,33}.
  /// The maximum total TX power to be used by the UE in this NR cell group across all serving cells in FR1.
  std::optional<int> p_nr_fr1;
};

/// \brief Normal-accuracy geographical position of the cell/TRP antenna, i.e. the NG-RAN Access Point Position IE.
/// See TS 38.473, Section 9.3.1.174.
struct du_high_unit_cell_geo_coordinates_normal_config {
  /// Latitude of the antenna position, in degrees [-90, 90].
  double latitude = 0.0;
  /// Longitude of the antenna position, in degrees [-180, 180].
  double longitude = 0.0;
  /// Altitude of the antenna position, in metres.
  double altitude = 0.0;
  /// Uncertainty semi-major axis, as an "uncertainty code" per TS 38.473, Section 9.3.1.174. Values: {0,...,127}.
  /// \remark Defaults to the maximum code (largest uncertainty): K=0 would encode a literal 0 metre uncertainty
  /// (perfect precision), which is a misleading claim to make by default rather than an "unset" sentinel.
  uint8_t uncertainty_semi_major = 127;
  /// Uncertainty semi-minor axis, as an "uncertainty code" per TS 38.473, Section 9.3.1.174. Values: {0,...,127}.
  /// \remark Defaults to the maximum code (largest uncertainty); see \c uncertainty_semi_major.
  uint8_t uncertainty_semi_minor = 127;
  /// Orientation of the major axis of the uncertainty ellipse, in degrees. Values: {0,...,179}.
  uint8_t orientation_of_major_axis = 0;
  /// Uncertainty altitude, as an "uncertainty code" per TS 38.473, Section 9.3.1.174. Values: {0,...,127}.
  /// \remark Defaults to the maximum code (largest uncertainty); see \c uncertainty_semi_major.
  uint8_t uncertainty_altitude = 127;
  /// Confidence, in percentage. Values: {0,...,100}.
  /// \remark Defaults to 0, which TS 23.032, Section 6.5 defines as the "no information" sentinel value.
  uint8_t confidence = 0;
};

/// \brief High-accuracy geographical position of the cell/TRP antenna, i.e. the NG-RAN High Accuracy Access Point
/// Position IE. See TS 38.473, Section 9.3.1.190.
/// \remark Latitude, longitude and altitude are given in real-world units and converted to their IE-encoded values
/// using the High Accuracy Point/Altitude scale factors defined in TS 23.032, Sections 6.1a and 6.3a. The
/// uncertainty and uncertainty altitude fields are left as raw "uncertainty code" values (TS 23.032, Sections 6.2a
/// and 6.4), as for the normal-accuracy NG-RAN Access Point Position.
struct du_high_unit_cell_geo_coordinates_ha_config {
  /// Latitude of the antenna position, in degrees [-90, 90].
  double latitude = 0.0;
  /// Longitude of the antenna position, in degrees [-180, 180].
  double longitude = 0.0;
  /// Altitude of the antenna position, in metres [-500, 10000].
  double altitude = 0.0;
  /// Uncertainty semi-major axis, as an "uncertainty code" per TS 23.032, Section 6.2a. Values: {0,...,255}.
  /// \remark Defaults to the maximum code (largest uncertainty): K=0 would encode a literal 0 metre uncertainty
  /// (perfect precision), which is a misleading claim to make by default rather than an "unset" sentinel.
  uint16_t uncertainty_semi_major = 255;
  /// Uncertainty semi-minor axis, as an "uncertainty code" per TS 23.032, Section 6.2a. Values: {0,...,255}.
  /// \remark Defaults to the maximum code (largest uncertainty); see \c uncertainty_semi_major.
  uint16_t uncertainty_semi_minor = 255;
  /// Orientation of the major axis of the uncertainty ellipse, in degrees. Values: {0,...,179}.
  uint8_t orientation_of_major_axis = 0;
  /// Horizontal confidence, in percentage. Values: {0,...,100}.
  /// \remark Defaults to 0, which TS 23.032, Section 6.5 defines as the "no information" sentinel value.
  uint8_t horizontal_confidence = 0;
  /// Uncertainty altitude, as an "uncertainty code" per TS 23.032, Section 6.4. Values: {0,...,255}.
  /// \remark Defaults to the maximum code (largest uncertainty); see \c uncertainty_semi_major.
  uint16_t uncertainty_altitude = 255;
  /// Vertical confidence, in percentage. Values: {0,...,100}.
  /// \remark Defaults to 0, which TS 23.032, Section 6.5 defines as the "no information" sentinel value.
  uint8_t vertical_confidence = 0;
};

/// \brief Orientation of the antenna array of the cell/TRP, as the bearing, downtilt and slant angles of TS 38.901
/// section 7.1.3.
///
/// The local coordinate system (LCS) of the array has its x-axis along the array normal and its y-axis along the array
/// axis. The y-axis points to the side of positive broadside angles, as the PHY reports them. The DU sends this
/// orientation with the angle of arrival measurements, as the LCS to GCS Translation IE of TS 38.473 section 9.3.1.241.
struct du_high_unit_cell_antenna_orientation_config {
  /// Bearing angle alpha of the array normal, in degrees, counter-clockwise from geographic North. Values: [0, 360).
  double bearing = 0.0;
  /// Downtilt angle beta of the array normal, in degrees. Values: [0, 360). Values below 90 degrees point the normal
  /// below the horizon.
  double downtilt = 0.0;
  /// Slant angle gamma of the array around the array normal, in degrees. Values: [0, 360).
  double slant = 0.0;
  /// \brief Reports the TRP angle of arrival of a linear array as the Zenith Angle of Arrival Information, as per
  /// TS 38.473, Section 9.3.1.239.
  ///
  /// The IE has the criticality "reject", so only an LMF with Rel-17 support accepts it.
  bool report_zenith_aoa = false;
};

/// \brief Geographical coordinates of the cell/TRP antenna, reported to the CU in the F1AP TRP Information Response
/// procedure. See TS 38.473, Section 9.3.1.184 (Direct definition): either the normal- or the high-accuracy
/// position, never both.
using du_high_unit_cell_geo_coordinates_config =
    std::variant<du_high_unit_cell_geo_coordinates_normal_config, du_high_unit_cell_geo_coordinates_ha_config>;

/// TDD pattern configuration. See TS 38.331, \c TDD-UL-DL-Pattern.
struct tdd_ul_dl_pattern_unit_config {
  /// Periodicity of the DL-UL pattern in slots. Values {2,...,80}.
  unsigned dl_ul_period_slots = 10;
  /// Values: {0,...,maxNrofSlots=80}.
  unsigned nof_dl_slots = 6;
  /// Values: {0,...,maxNrofSymbols-1=13}.
  unsigned nof_dl_symbols = 8;
  /// Values: {0,...,maxNrofSlots=80}.
  unsigned nof_ul_slots = 3;
  /// Values: {0,...,maxNrofSymbols-1=13}.
  unsigned nof_ul_symbols = 0;
};

/// TDD configuration. See TS 38.331, \c TDD-UL-DL-ConfigCommon.
struct du_high_unit_tdd_ul_dl_config {
  tdd_ul_dl_pattern_unit_config                pattern1;
  std::optional<tdd_ul_dl_pattern_unit_config> pattern2;
};

/// Paging related configuration. See TS 38.331, PCCH-Config.
struct du_high_unit_paging_config {
  /// SearchSpace to use for Paging. Values {0, 1}.
  unsigned paging_search_space_id = 1;
  /// Default Paging cycle in nof. Radio Frames. Values {32, 64, 128, 256}.
  unsigned default_paging_cycle = 128;
  /// Number of paging frames per DRX cycle. Values {oneT, halfT, quarterT, oneEighthT, oneSixteenthT}.
  pcch_config::nof_pf_per_drx_cycle nof_pf = pcch_config::nof_pf_per_drx_cycle::oneT;
  /// Paging frame offset. Values {0,...,(T/nof_pf_per_paging_cycle) - 1}.
  unsigned pf_offset = 0;
  /// Number of paging occasions per paging frame. Values {1, 2, 4}.
  unsigned nof_po_per_pf = 1;
  /// Whether to enable eDRX.
  bool edrx_enabled = false;
};

/// PDCCH Common configuration.
struct pdcch_common_unit_config {
  /// CORESET#0 index as per tables in TS 38.213, clause 13.
  std::optional<unsigned> coreset0_index;
  /// Number of PDCCH candidates per aggregation level for SearchSpace#1. The aggregation level for the array element
  /// with index "x" is L=1U << x. The possible values for each element are {0, 1, 2, 3, 4, 5, 6, 8}.
  std::array<uint8_t, 5> ss1_n_candidates = {0, 0, 2, 0, 0};
  /// SearchSpace#0 index as per tables in TS 38.213, clause 13.
  unsigned ss0_index = 0;
  /// Maximum CORESET#0 duration in OFDM symbols to consider when deriving CORESET#0 index.
  std::optional<uint8_t> max_coreset0_duration;
};

/// PDCCH Dedicated configuration.
struct pdcch_dedicated_unit_config {
  /// Starting Common Resource Block (CRB) number for CORESET 1 relative to CRB 0.
  std::optional<unsigned> coreset1_rb_start;
  /// Length of CORESET 1 in number of CRBs.
  std::optional<unsigned> coreset1_l_crb;
  /// Duration of CORESET 1 in number of OFDM symbols.
  std::optional<unsigned> coreset1_duration;
  /// Number of PDCCH candidates per aggregation level for SearchSpace#2. The aggregation level for the array element
  /// with index "x" is L=1U << x. The possible values for each element are {0, 1, 2, 3, 4, 5, 6, 8}.
  /// NOTE: A value of {0, 0, 0, 0, 0} lets the gNB decide nof. candidates for SearchSpace#2.
  std::array<uint8_t, 5> ss2_n_candidates = {0, 0, 0, 0, 0};
  /// Flag specifying whether to use non-fallback or fallback DCI format in SearchSpace#2.
  bool dci_format_0_1_and_1_1 = true;
  /// SearchSpace type of SearchSpace#2.
  search_space_configuration::type_t ss2_type = search_space_configuration::type_t::ue_dedicated;
  /// Offset applied to the CQI for PDCCH aggregation level calculation.
  /// This allows fine-tuning of the aggregation level selection:
  ///  - A positive offset leads to a lower AL, resulting in a higher code rate and increased BLER.
  ///  - A positive offset leads to a higher AL, resulting in a lower code rate and reduced BLER.
  float al_cqi_offset = 0;
};

/// PDCCH application configuration.
struct du_high_unit_pdcch_config {
  /// PDCCH Common configuration applicable for entire cell.
  pdcch_common_unit_config common;
  /// PDCCH Dedicated configuration applicable for each UE.
  pdcch_dedicated_unit_config dedicated;
};

struct pci_range_config {
  /// Start of the PCI range. Values: {0, ..., 1007}.
  pci_t start = 0;
  /// Size of the PCI range. Values: {1, 4, 8, 12, 16, 24, 32, 48, 64, 84, 96, 128, 168, 252, 504, 1008}.
  unsigned size = 1;
};

/// Configuration of SIBs and SI-message scheduling.
struct du_high_unit_sib_config {
  struct si_sched_info_config {
    /// List of SIB indexes (sib2 => value 2 in list, sib3 => value 3 in list, ...) included in this SI message. The
    /// list has at most 32 elements.
    std::vector<uint8_t> sib_mapping_info;
    /// Periodicity of the SI-message in radio frames. Values: {8, 16, 32, 64, 128, 256, 512}.
    unsigned si_period_rf = 32;
    /// SI window position of the associated SI-message. See TS 38.331, \c SchedulingInfo2-r17. Values: {1,...,256}.
    /// \remark This field is only applicable for release 17 \c SI-SchedulingInfo2.
    std::optional<unsigned> si_window_position;
  };

  struct sib2_config {
    // Hysteresis value for ranking criteria. Values: {0, 1, 2, 3, 4, 5, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24}.
    unsigned q_hyst = 3;
    /// Rx level threshold used by the UE on the serving cell when reselecting towards a lower priority RAT/frequency.
    /// Values: {0, ..., 31}.
    unsigned thresh_serving_low_p = 0;
    /// Integer part of the cell reselection priority for the frequency of this cell. Values: {0, ..., 7}.
    unsigned cell_reselection_priority = 6;
    /// Minimum required Rx level in the cell in dBm. Values: {-140, -138, -136, ..., -44} dBm.
    int q_rx_lev_min = -140;
    /// Rx level threshold for intra frequency measurements in dB. Values: {0, 2, 4, ..., 62}.
    unsigned s_intra_search_p = 62;
    /// Cell reselection timer value in seconds. Values: {0, ..., 7}.
    unsigned t_reselection_nr = 1;
  };

  struct sib3_config {
    struct intra_freq_neigh_cell_config {
      /// Physical cell identifier. Values: {0, ..., 1007}.
      pci_t pci = 0;
      /// Parameter "Qoffsets,n" in TS 38.304. Specifies the offset between the two cells.
      int8_t q_offset_cell = 0;
    };
    /// List of intra-frequency neighbouring cells with specific cell reselection parameters.
    std::vector<intra_freq_neigh_cell_config> intra_freq_neigh_cell_list;
    /// List of excluded intra-frequency neighbouring cells.
    std::vector<pci_range_config> intra_freq_excluded_cell_list;
  };

  struct sib4_config {
    struct inter_freq_carrier_freq_config {
      /// ARFCN of the carrier frequency.
      uint32_t arfcn;
      /// SSB subcarrier spacing.
      subcarrier_spacing ssb_scs                    = subcarrier_spacing::kHz15;
      bool               derive_ssb_index_from_cell = false;
      /// Minimum required Rx level in the cell in dBm. Values: {-140, -138, -136, ..., -44}.
      int q_rx_lev_min = -140;
      /// Rx level threshold in dB used when reselecting to a higher priority RAT/frequency. Values: {0, 2, 4, ..., 62}.
      unsigned thresh_x_high_p = 0;
      /// Rx level threshold in dB used when reselecting to a lower priority RAT/frequency. Values: {0, 2, 4, ..., 62}.
      unsigned thresh_x_low_p = 0;
      /// Frequency specific offset in dB for equal priority NR frequencies. Values: {-24, ... , 24}.
      /// \remark Not all values in that range are allowed, see \ref q_offset_range_t.
      int q_offset_freq = 0;
    };
    /// List of neighbouring carrier frequencies and frequency specific cell reselection information.
    std::vector<inter_freq_carrier_freq_config> inter_freq_carrier_freq_list;
  };

  struct sib5_config {
    struct carrier_freq_eutra_config {
      /// EUTRA ARFCN of the carrier frequency.
      uint32_t earfcn;
      /// Maximum allowed measurement bandwidth in RBs. Values: {6, 15, 25, 50, 75, 100}.
      unsigned allowed_meas_bandwidth;
      /// Indicates whether all the neighbouring cells use Antenna Port 1.
      bool presence_antenna_port1 = false;
      // Integer part of the cell reselection priority for this frequency.
      std::optional<unsigned> cell_reselection_priority;
      /// Rx level threshold in dB used when reselecting to a higher priority RAT/frequency. Values: {0, 2, 4, ..., 62}.
      unsigned thresh_x_high = 0;
      /// Rx level threshold in dB used when reselecting to a lower priority RAT/frequency. Values: {0, 2, 4, ..., 62}.
      unsigned thresh_x_low = 0;
      /// Minimum required Rx level in the cell in dBm. Values: {-140, -138, -136, ..., -44}.
      int q_rx_lev_min = -140;
      /// Minimum required quality level in the cell in dB. Values: {-34, ..., -3}.
      int q_qual_min = -34;
      /// Maximum allowed transmission power in dBm on the (uplink) carrier frequency. Values: {-30, ..., 33}.
      int p_max_eutra = 33;
    };
    /// Cell reselection timer value in seconds. Values: {0, ..., 7}.
    unsigned t_reselection_eutra;
    /// List of carrier frequencies of E-UTRA.
    std::vector<carrier_freq_eutra_config> carrier_freq_list_eutra;
  };

  struct sib16_config {
    struct slice_info_config {
      /// NSAG ID. Values: {0, ..., 255}.
      unsigned nsag_id = 0;
      /// Whether the list of cells in this slice_info are allowed or excluded.
      bool allowed = true;
      /// Priority associated with this cell reselection slice. Values: {0, 0.2, 0.4, 0.6, 0.8, 1, 1.2, ..., 7.8}.
      float reselection_priority = 0.0F;
      /// List of PCI ranges for this frequency and NSAG. If empty, all cells are allowed. Max list size is 16.
      std::vector<pci_range_config> cells;
    };

    struct freq_priority_slicing_config {
      /// Indicates the downlink carrier frequency to which the slice info list is associated with. Frequency 0
      /// corresponds to the serving cell downlink carrier frequency. Frequencies 1, 2, ... correspond to the
      /// frequencies of the inter-frequency carrier frequencies in SIB4. Values: {0, ..., 8}.
      unsigned dl_implicit_carrier_freq = 0;
      /// List of slice information for this frequency priority. Max list size is 8.
      std::vector<slice_info_config> slice_info_list;
    };

    /// Indicates the cell reselection priorities for slicing. Max list size is 9.
    std::vector<freq_priority_slicing_config> freq_prio_list_slicing;
  };

  /// \brief Earthquake and Tsunami Warning System (ETWS) configuration.
  ///
  /// ETWS messages are broadcast over SIB 6 and SIB 7. SIB 6 carries the ETWS primary notification, while SIB 7
  /// carries the secondary notification. A cell only accepts a Write-Replace Warning for them if this is set.
  struct etws_config {
    /// \brief Fixed ETWS content that the cell broadcasts from its start, for testing purposes.
    ///
    /// This is a testing aid, not part of the real Write-Replace Warning feature.
    struct test_config {
      /// \brief ETWS message ID (see \ref sib6_info::message_id). Values: {0, ..., 0xffff}
      /// \remark See TS23.041 Section 9.4.1.2.2 for a list of meaningful values.
      unsigned message_id = 0x1104;
      /// \brief ETWS message serial number (see \ref sib6_info::serial_number). Values: {0, ..., 0xffff}
      /// \remark See TS23.041 Section 9.4.1.2.1 for a list of meaningful values.
      unsigned serial_num = 0x3000;
      /// \brief ETWS warning type (see \ref sib6_info::warning_type). Values: {0, ..., 0xffff}
      /// \remark See TS23.041 Section 9.3.24 for a list of meaningful values.
      unsigned warning_type = 0x0980;
      /// \brief CBS Coding scheme used for the warning message. Values: {0, ..., 0xff}.
      ///
      /// Supported coding schemes:
      ///   - 0x00..0x0f: Languages using GSM-7 default alphabet.
      ///   - 0x40..0x4f: General data coding indication (uncompressed text, no message class meaning).
      ///     Set bits 3..2 to 0b00 for GSM-7 or 0b10 for UCS-2. Other character sets are not supported.
      ///   - 0x50..0x5f: General data coding indication (uncompressed text, message class meaning).
      ///     Set bits 3..2 to 0b00 for GSM-7 or 0b10 for UCS-2. Other character sets are not supported.
      ///   - 0xf0..0xff: Data coding / message handling.
      ///     Bit 2 must be set to 0 (GSM-7 encoding).
      ///
      /// \remark See TS23.038 Section 5 for a list of meaningful values.
      unsigned data_coding_scheme = 0x00;
      /// \brief ETWS warning message.
      /// \remark Character support depends on the chosen coding scheme (see \ref data_coding_scheme). Must not be
      /// empty.
      std::string warning_message = "Test ETWS warning message.";
    };

    /// \brief si-Periodicity of the SI messages carrying SIB6 and SIB7, in radio frames.
    /// \remark Values: {8, 16, 32, 64, 128, 256, 512}.
    unsigned si_period_rf = 64;
    /// \brief Content broadcast from the cell start. If unset, SIB6/7 stay dormant until an F1AP Write-Replace
    /// Warning arrives.
    std::optional<test_config> test;
  };

  /// \brief Commercial Mobile Alert Service (CMAS) configuration.
  ///
  /// CMAS messages are broadcast over SIB 8. A cell only accepts a Write-Replace Warning for it if this is set.
  struct cmas_config {
    /// \brief Fixed CMAS content that the cell broadcasts from its start, for testing purposes.
    ///
    /// This is a testing aid, not part of the real Write-Replace Warning feature.
    struct test_config {
      /// \brief CMAS message ID (see \ref sib8_info::message_id). Values: {0, ..., 0xffff}
      /// \remark See TS23.041 Section 9.4.1.2.2 for a list of meaningful values.
      unsigned message_id = 0x1112;
      /// \brief CMAS message serial number (see \ref sib8_info::serial_number). Values: {0, ..., 0xffff}
      /// \remark See TS23.041 Section 9.4.1.2.1 for a list of meaningful values.
      unsigned serial_num = 0x3003;
      /// \brief CBS Coding scheme used for the warning message Values: {0, ..., 0xff}.
      ///
      /// Supported coding schemes:
      ///   - 0x00..0x0f: Languages using GSM-7 default alphabet.
      ///   - 0x40..0x4f: General data coding indication (uncompressed text, no message class meaning).
      ///     Set bits 3..2 to 0b00 for GSM-7 or 0b10 for UCS-2. Other character sets are not supported.
      ///   - 0x50..0x5f: General data coding indication (uncompressed text, message class meaning).
      ///     Set bits 3..2 to 0b00 for GSM-7 or 0b10 for UCS-2. Other character sets are not supported.
      ///   - 0xf0..0xff: Data coding / message handling.
      ///     Bit 2 must be set to 0 (GSM-7 encoding).
      ///
      /// \remark See TS23.038 Section 5 for a list of meaningful values.
      unsigned data_coding_scheme = 0x00;
      /// \brief CMAS warning message.
      /// \remark Character support depends on the chosen coding scheme (see \ref data_coding_scheme). Must not be
      /// empty.
      std::string warning_message = "Test CMAS warning message.";
    };

    /// \brief si-Periodicity of the SI message carrying SIB8, in radio frames.
    /// \remark Values: {8, 16, 32, 64, 128, 256, 512}.
    unsigned si_period_rf = 64;
    /// \brief Content broadcast from the cell start. If unset, SIB8 stays dormant until an F1AP Write-Replace Warning
    /// arrives.
    std::optional<test_config> test;
  };

  struct sib_ue_timers_and_constants {
    /// t300
    /// Values (in ms): {100, 200, 300, 400, 600, 1000, 1500, 2000}
    unsigned t300 = 1000;
    /// t301
    /// Values (in ms): {100, 200, 300, 400, 600, 1000, 1500, 2000}
    unsigned t301 = 1000;
    /// t310
    /// Values (in ms): {0, 50, 100, 200, 500, 1000, 2000}
    unsigned t310 = 1000;
    /// n310
    /// Values: {1, 2, 3, 4, 6, 8, 10, 20}
    unsigned n310 = 1;
    /// t311
    /// Values (in ms): {1000, 3000, 5000, 10000, 15000, 20000, 30000}
    unsigned t311 = 3000;
    /// n311
    /// Values: {1, 2, 3, 4, 5, 6, 8, 10}
    unsigned n311 = 1;
    /// t319
    /// Values (in ms): {100, 200, 300, 400, 600, 1000, 1500, 2000}
    unsigned t319 = 1000;
    /// t304
    /// Values (in ms): {50, 100, 150, 200, 500, 1000, 2000, 10000}
    unsigned t304 = 2000;
  };

  /// The length of the SI scheduling window, in slots. It is always shorter or equal to the period of the SI message.
  /// Values: {5, 10, 20, 40, 80, 160, 320, 640, 1280}.
  unsigned si_window_len_slots = 160;
  /// List of SI-messages and associated scheduling information.
  std::vector<si_sched_info_config> si_sched_info;
  /// UE timers and constants parameters
  sib_ue_timers_and_constants ue_timers_and_constants;
  /// SIB2 configuration parameters.
  std::optional<sib2_config> sib2_cfg;
  /// SIB3 configuration parameters.
  std::optional<sib3_config> sib3_cfg;
  /// SIB4 configuration parameters.
  std::optional<sib4_config> sib4_cfg;
  /// SIB5 configuration parameters.
  std::optional<sib5_config> sib5_cfg;
  /// SIB16 configuration parameters.
  std::optional<sib16_config> sib16_cfg;
  /// Parameters of the SIB19.
  sib19_info sib19;
  /// ETWS configuration parameters.
  std::optional<etws_config> etws_cfg;
  /// CMAS configuration parameters.
  std::optional<cmas_config> cmas_cfg;
};

struct du_high_unit_csi_config {
  /// \brief Enable CSI-RS and CSI reporting in the cell.
  bool csi_rs_enabled = true;
  /// \brief \c CSI-RS period in milliseconds. Limited by TS 38.214, clause 5.1.6.1.1. Values: {10, 20, 40, 80}.
  unsigned csi_rs_period_msec = 20;
  /// \brief Slot offset for measurement CSI-RS resources. If not set, it is automatically derived to avoid collisions
  /// with SSB and SIB1.
  std::optional<unsigned> meas_csi_slot_offset;
  /// \brief Slot offset of the first CSI-RS resource used for tracking. If not set, it is automatically derived to
  /// avoid collisions with SSB and SIB1.
  std::optional<unsigned> tracking_csi_slot_offset;
  /// \brief Slot offset for the zp-CSI-RS resources. If not set, it is automatically derived to avoid collisions with
  /// SSB and SIB1.
  std::optional<unsigned> zp_csi_slot_offset;
  /// \brief \c powerControlOffset, part of \c NZP-CSI-RS-Resource, as per TS 38.331.
  /// Power offset of PDSCH RE to NZP CSI-RS RE. Value in dB {-8,...,15}.
  int pwr_ctrl_offset = 0;
  /// \brief Type of CSI reporting configuration to use.
  csi_report_type report_type = csi_report_type::periodic;
  /// \brief Enable Type-II CSI reporting in the cell for UEs that support Type-II codebook.
  ///
  /// Note the use of precoding Type-II codebooks limits the maximum number of layer per UE to 2.
  bool type2_codebook_enabled = false;
};

/// \brief Configuration of a single DL-PRS resource within a PRS Resource Set.
///
/// \remark See TS 38.455, Section 9.2.44 and TS 38.211, Section 7.4.1.7.
struct du_high_unit_prs_resource_config {
  /// Sequence ID seeding the PRS pseudo-random sequence. Values: {0,...,4095}.
  unsigned sequence_id = 0;
  /// RE offset (comb offset) of the resource. Values: {0,...,comb_size - 1}.
  unsigned re_offset = 0;
  /// Slot offset of the resource, on top of the slot offset of the resource set. Values: {0,...,511}.
  unsigned slot_offset = 0;
  /// First OFDM symbol of the resource within the slot. Values: {0,...,12}.
  unsigned symbol_offset = 0;
};

/// \brief Configuration of a DL-PRS Resource Set.
///
/// \remark See TS 38.455, Section 9.2.44 and TS 38.211, Section 7.4.1.7.
struct du_high_unit_prs_resource_set_config {
  /// \brief PRS bandwidth, in PRBs. It must be a multiple of 4. Values: {24,...,272}.
  ///
  /// If not set, it is derived from the cell bandwidth, rounded down to a multiple of 4 PRBs.
  std::optional<unsigned> bandwidth_prbs;
  /// Start PRB of the resource set, relative to Point A. Values: {0,...,2176}.
  unsigned start_prb = 0;
  /// Comb size, or \f$K_{comb}^{PRS}\f$. Values: {2, 4, 6, 12}.
  unsigned comb_size = 2;
  /// \brief Resource set periodicity, or \f$T_{per}^{PRS}\f$, in slots.
  ///
  /// Valid values are given by \ref prs_constants::VALID_PERIODICITIES.
  unsigned periodicity_slots = 160;
  /// Resource set slot offset within the period, or \f$T_{offset}^{PRS}\f$. Values: {0,...,periodicity - 1}.
  unsigned slot_offset = 0;
  /// Resource repetition factor, or \f$T_{rep}^{PRS}\f$. Values: {1, 2, 4, 6, 8, 16, 32}.
  unsigned repetition_factor = 1;
  /// Resource time gap between repetitions, or \f$T_{gap}^{PRS}\f$, in slots. Values: {1, 2, 4, 8, 16, 32}.
  unsigned time_gap = 1;
  /// Number of OFDM symbols of each resource, or \f$L_{PRS}\f$. Values: {2, 4, 6, 12}.
  unsigned nof_symbols = 2;
  /// Transmission power offset of the resource set, in dB. Values: {-60,...,50}.
  int power_offset_db = 0;
  /// PRS resources belonging to this resource set. TS 38.455, Section 9.2.44, allows up to 64 resources per set.
  std::vector<du_high_unit_prs_resource_config> resources;
  // TODO: Muting (Options 1 and 2) and QCL information.
};

/// DL-PRS application configuration.
struct du_high_unit_prs_config {
  /// PRS resource sets of the cell. TS 38.455, Section 9.2.44, allows up to 8 resource sets per TRP.
  std::vector<du_high_unit_prs_resource_set_config> resource_sets;
};

/// MAC Buffer Status Report application configuration.
struct mac_bsr_unit_config {
  /// Periodic Buffer Status Report Timer value in nof. subframes. Values {1, 5, 10, 16, 20, 32, 40, 64, 80, 128, 160,
  /// 320, 640, 1280, 2560, 0}.
  /// \remark Value 0 equates to periodicBSR-Timer value of infinity.
  unsigned periodic_bsr_timer = 10;
  /// Retransmission Buffer Status Report Timer value in nof. subframes. Values {10, 20, 40, 80, 160, 320, 640, 1280,
  /// 2560, 5120, 10240}.
  unsigned retx_bsr_timer = 80;
  /// Logical Channel SR delay timer in nof. subframes. Values {20, 40, 64, 128, 512, 1024, 2560}.
  std::optional<unsigned> lc_sr_delay_timer;
};

/// MAC Power Headroom Reporting configuration.
struct mac_phr_unit_config {
  /// \brief \c phr-ProhibitTimer, value in number of subframes for PHR reporting.
  /// Values: {0, 10, 20, 50, 100, 200, 500, 1000}.
  unsigned phr_prohib_timer = 10;
};

/// MAC Scheduler Request configuration.
struct mac_sr_unit_config {
  /// \brief \c sr-ProhibitTimer, or timer for SR transmission on PUCCH.
  /// Values are in ms. Values: {1, 2, 4, 8, 16, 32, 64, 128}, and {192, 256, 320, 384, 448, 512, 576, 640, 1082} for
  /// NTN (\c sr-ProhibitTimer-v1700). When the field is absent, the UE applies the value 0.
  std::optional<unsigned> sr_prohibit_timer;
  /// \brief \c sr-TransMax possible values, or maximum number of SR transmissions.
  /// Values: {4, 8, 16, 32, 64}.
  unsigned sr_trans_max = 64;
};

// MAC Cell group application configuration.
struct du_high_unit_mac_cell_group_config {
  /// Buffer Status Report configuration.
  mac_bsr_unit_config bsr_cfg;
  /// Power Headroom Reporting configuration.
  mac_phr_unit_config phr_cfg;
  /// Scheduler Request configuration
  mac_sr_unit_config sr_cfg;
};

/// RACH application configuration.
struct du_high_unit_rach_config {
  struct ra_prioritization_slice_info {
    /// List of NSAG IDs with the provided RA prioritization slice information.
    std::vector<uint8_t> nsag_ids;
    /// Power ramping step applied for the prioritized RA procedure. Possible values: {0, 2, 4, 6}.
    unsigned power_ramp_step_high_priority = 0;
    /// Scaling factor applied to the number of preamble transmissions for the prioritized RA procedure. Possible
    /// values: {0, 0.25, 0.5, 0.75}.
    std::optional<float> scaling_factor_bi;
  };
  /// Parameters for two-step RACH. Currently, only shared RACH occasions with 4-step RACH is supported.
  struct two_step_info {
    /// Number of CB preambles per SSB per shared RO for 2-step RA. Values: {1, ..., 60}.
    uint8_t cb_preambles_per_ssb_per_shared_ro = 4;
    /// RSRP threshold in dBm above which the UE selects 2-step RA over 4-step RA. Values: {-156, ..., -29}.
    int msga_rsrp_thres_dbm = -100;
    /// MsgB response window length in slots. Values: {1, 2, 4, 8, 10, 20, 40, 80, 160, 320}.
    unsigned msgb_response_window_slots = 40;
    /// Time-domain offset in slots from the PRACH slot to the MsgA PUSCH slot. Values: {1, ..., 32}.
    uint8_t td_offset = 1;
    /// Index into the PUSCH-TimeDomainAllocationResource table for MsgA PUSCH scheduling.
    uint8_t pusch_td_res_index = 0;
    /// MCS index for MsgA PUSCH transmission. Values: {0, ..., 28}.
    uint8_t mcs = 0;
    /// Number of PRBs per MsgA PUSCH occasion. Values: {1, ..., 32}.
    uint8_t nof_prbs_per_msga_po = 3;
    /// Frequency offset in PRBs of the lowest MsgA PUSCH occasion from PRB 0.
    unsigned prb_start = 0;
    /// Number of MsgA PUSCH occasions FDMed in one time instance. Values: {1, 2, 4, 8}.
    uint8_t po_fdm = 1;
  };

  /// PRACH configuration index. If not specified, it is automatically derived to fit in an UL slot.
  std::optional<unsigned> prach_config_index;
  /// PRACH root sequence index.
  unsigned prach_root_sequence_index = 1;
  /// Zero correlation zone
  unsigned zero_correlation_zone = 0;
  unsigned fixed_msg3_mcs        = 0;
  unsigned max_msg3_harq_retx    = 4;
  /// SINR threshold, in dB, below which a CBRA Msg3 CRC KO is considered DTX and its reTxs dropped.
  float msg3_dtx_sinr_threshold = -15.0F;
  /// \brief SNR threshold, in dB, below which a detected PRACH preamble is excluded from the RAR/Msg3 grant and
  /// triggers a Backoff Indicator in the RAR. Disabled if not set.
  std::optional<float> backoff_indicator_snr_threshold;
  /// \brief Maximum number of preambles accepted per PRACH occasion. Excess preambles (weakest by SNR first) are
  /// excluded from the RAR/Msg3 grant and trigger a Backoff Indicator in the RAR. Defaults to the maximum number of
  /// preambles per occasion, i.e. no filtering.
  unsigned backoff_indicator_max_preambles = MAX_PREAMBLES_PER_PRACH_OCCASION;
  /// \brief Requested Backoff Indicator duration, in ms, signalled in the RAR when congestion control is triggered.
  /// Mapped to the closest value in TS 38.321, Table 7.2-1.
  unsigned backoff_indicator_duration_ms = 40;
  /// \c preambleReceivedTargetPower, target power at the network rx side, in dBm. Only values multiple of 2 are
  /// valid.
  int preamble_rx_target_pw = -100;
  /// Total number of PRACH preambles used for contention based and contention free random access in the RACH resources
  /// in the RACH-ConfigCommon.
  unsigned total_nof_ra_preambles = 64;
  /// \brief Whether to enable contention-free random access (CFRA) or not. If enabled, the number of RA preambles
  /// used for CBRA (see \c nof_cb_preambles_per_ssb) must be less than \c total_nof_ra_preambles.
  bool cfra_enabled = false;
  /// \brief Whether a CFRA UE's pending UCI may be multiplexed into its Msg3 PUSCH, rather than restricting the Msg3
  /// to slots where the UE has no PUCCH.
  bool multiplex_uci_on_cf_rar_ul_grant = true;
  /// Offset of lowest PRACH transmission occasion in frequency domain respective to PRB 0. To minimize interference
  /// with the PUCCH, the user should leave some guardband between the PUCCH CRBs and the PRACH PRBs.
  /// Possible values: {0,...,MAX_NOF_PRB - 1}.
  std::optional<unsigned> prach_frequency_start;
  /// Max number of RA preamble transmissions performed before declaring a failure. Values {3, 4, 5, 6, 7, 8, 10, 20,
  /// 50, 100, 200}.
  uint8_t preamble_trans_max = 7;
  /// Power ramping steps for PRACH. Values {0, 2, 4, 6}.
  uint8_t power_ramping_step_db = 4;
  /// Ports list for PRACH reception.
  std::vector<uint8_t> ports = {0};
  /// Indicates the number of SSBs per RACH occasion (L1 parameter 'SSB-per-rach-occasion'). See TS 38.331, \c
  /// ssb-perRACH-OccasionAndCB-PreamblesPerSSB.
  ssb_per_rach_occasions nof_ssb_per_ro = ssb_per_rach_occasions::one;
  /// Indicates the number of Contention Based preambles per SSB (L1 parameter 'CB-preambles-per-SSB'). See TS 38.331,
  /// \c ssb-perRACH-OccasionAndCB-PreamblesPerSSB.
  /// \remark Values of \c cb_preambles_per_ssb depends on value of \c ssb_per_ro.
  uint8_t nof_cb_preambles_per_ssb = 64;
  /// RA-Response (MSG2) window length in number of slots. Values: {1, 2, 4, 8, 10, 20, 40, 80}.  If not specified, it
  /// is automatically derived to be equal to 10ms.
  std::optional<unsigned> ra_resp_window;
  /// Number of RBs that are used as guardband on each side of the PRACH RBs dedicated interval.
  unsigned nof_prach_guardbands_rbs = 3;
  /// Configuration of slice-specific RACH configurations.
  std::vector<ra_prioritization_slice_info> ra_prio_slice_info_list;
  /// Parameters of two-step RACH, if enabled.
  std::optional<two_step_info> two_step;
};

/// Slice scheduling configuration for a cell.
struct du_high_unit_cell_slice_sched_config {
  /// Sets the minimum percentage of PRBs to be allocated to this slice.
  unsigned min_prb_policy_ratio = 0;
  /// Sets the maximum percentage of PRBs to be allocated to this slice.
  /// \remark This parameter must satisfy the inequality min_prb_policy_ratio <= max_prb_policy_ratio.
  unsigned max_prb_policy_ratio = 100;
  /// Sets the dedicated percentage of PRBs to be allocated to this slice.
  /// \remark This parameter must satisfy the inequality ded_prb_policy_ratio <= min_prb_policy_ratio.
  unsigned ded_prb_policy_ratio = 0;
  /// Sets the slice priority. Values: {0,...,254}. 255 is reserved for the SRBs.
  unsigned priority = 0;
  /// Scheduler policy configuration for the slice. Default: Policy configured for the cell.
  std::optional<scheduler_policy_config> slice_policy_cfg;
};

/// Radio Link Monitoring Config for a cell.
struct du_high_unit_rlm_config {
  /// Resource type used for Radio Resource Monitoring.
  /// "default_type" sets the default resources (the same as used for TCI states for PDCCH reception).
  /// "ssb" sets the only SSB resource of the cell.
  /// "csi_rs" sets the CSI-RS resources used for tracking, if enabled.
  /// "ssb_and_csi_rs" sets both SSB and CSI-RS resources used for tracking.
  rlm_resource_type resource_type = rlm_resource_type::default_type;
};

/// RedCap configuration for a cell.
struct du_high_unit_redcap_config {
  /// [Implementation-defined] Enables RedCap broadcast on cells up to 20 MHz in FR1.
  bool enabled = false;
  /// SIB1 intraFreqReselectionRedCap-r17, as per TS 38.331, Section 6.2.2. True means allowed.
  bool intra_freq_reselection = true;
  /// SIB1 cellBarredRedCap1Rx-r17 and cellBarredRedCap2Rx-r17, as per TS 38.331, Section 6.2.2.
  /// Both fields use the same value. True means barred.
  bool cell_barred = false;
};

/// Slice configuration for a cell.
struct du_high_unit_cell_slice_config {
  /// Slice/Service Type.
  uint8_t sst;
  /// Slice Differentiator.
  uint32_t sd = 0xffffffU;
  /// Slice scheduling configuration.
  du_high_unit_cell_slice_sched_config sched_cfg;
};

/// Base cell configuration.
struct du_high_unit_base_cell_config {
  /// Physical cell identifier.
  pci_t pci = 1;
  /// Sector Id (4-14 bits) that gets concatenated with gNB-Id to form the NR Cell Identity (NCI).
  std::optional<unsigned> sector_id;
  /// DL ARFCN of "F_REF", which is the RF reference frequency, as per TS 38.104, Section 5.4.2.1.
  arfcn_t dl_f_ref_arfcn = 536020;
  /// Common subcarrier spacing for the entire resource grid. It must be supported by the band SS raster.
  subcarrier_spacing common_scs = subcarrier_spacing::kHz15;
  /// NR band.
  std::optional<nr_band> band;
  /// Channel bandwidth in MHz.
  bs_channel_bandwidth channel_bw_mhz = bs_channel_bandwidth::MHz20;
  /// Number of antennas in downlink.
  unsigned nof_antennas_dl = 1;
  /// \brief Transmit antenna topology.
  ///
  /// If not configured, it is derived from the number of downlink antennas as they were independent antennas without
  /// any specific geometry. It is set once, so that all stack components of a cell/sector use the same topology.
  ///
  /// \see get_tx_antenna_topology for more information about the topology selection derivation.
  std::optional<antenna_topology> tx_ant_topology;
  /// Number of antennas in uplink.
  unsigned nof_antennas_ul = 1;
  /// Human readable full PLMN (without possible filler digit).
  std::string plmn = "00101";
  /// List of human readable PLMNs (without possible filler digit) that are additionally supported by the cell.
  std::vector<std::string> additional_plmns;
  /// TAC.
  tac_t tac = 7;
  /// Additional TACs broadcast alongside \c tac in \c trackingAreaList, TS 38.331. NTN cells only; at most
  /// MAX_NOF_TACS_NTN - 1, since \c tac takes the first.
  std::vector<tac_t> additional_tacs;
  /// Whether the DU adds this cell to the list of served cells while communicating with the CU-CP or it waits for a
  /// command from the SMO to activate it.
  bool enabled = true;
  /// MIB cellBarred field (TS 38.331): if true, UEs cannot camp on this cell.
  bool cell_barred = false;
  /// Coexistence with E-UTRA/NB-IoT (TS 38.331): if true, LTE-style UL frequency shift is enabled.
  bool eutra_coexistence = false;
  /// MIB intraFreqReselection field (TS 38.331): if true, intra-frequency cell reselection is allowed when barred.
  bool intra_freq_reselection = true;
  /// \c q-RxLevMin, part of \c cellSelectionInfo, \c SIB1, TS 38.331, in dBm.
  int q_rx_lev_min = -70;
  /// \c q-QualMin, part of \c cellSelectionInfo, \c SIB1, TS 38.331, in dB.
  int q_qual_min = -20;
  /// SSB parameters.
  du_high_unit_ssb_config ssb_cfg;
  /// \brief List of beams for transmitting the reference signals of the cell.
  ///
  /// Leave empty for letting the DU select the beams automatically.
  std::vector<du_high_unit_ref_beam_config> ref_beams;
  /// SIB parameters.
  du_high_unit_sib_config sib_cfg;
  /// UL common configuration parameters.
  du_high_unit_ul_common_config ul_common_cfg;
  /// PDCCH configuration.
  du_high_unit_pdcch_config pdcch_cfg;
  /// PDSCH configuration.
  du_high_unit_pdsch_config pdsch_cfg;
  /// PRACH configuration.
  du_high_unit_rach_config prach_cfg;
  /// PUSCH configuration.
  du_high_unit_pusch_config pusch_cfg;
  /// PUCCH configuration.
  du_high_unit_pucch_config pucch_cfg;
  /// SRS configuration.
  du_high_unit_srs_config srs_cfg;
  /// Configured Grant configuration.
  du_high_configured_grants cg_cfg;
  /// Physical Cell Group parameters.
  du_high_unit_phy_cell_group_config pcg_cfg;
  /// Geographical coordinates of the cell/TRP antenna, reported in the F1AP TRP Information Response.
  std::optional<du_high_unit_cell_geo_coordinates_config> geo_coordinates_cfg;
  /// Orientation of the antenna array of the cell/TRP, reported with the angle of arrival measurements.
  std::optional<du_high_unit_cell_antenna_orientation_config> antenna_orientation_cfg;
  /// MAC Cell Gropup parameters.
  du_high_unit_mac_cell_group_config mcg_cfg;
  /// TDD slot configuration.
  std::optional<du_high_unit_tdd_ul_dl_config> tdd_ul_dl_cfg;
  /// Paging configuration.
  du_high_unit_paging_config paging_cfg;
  /// CSI configuration.
  du_high_unit_csi_config csi_cfg;
  /// DL-PRS configuration.
  du_high_unit_prs_config prs_cfg;
  /// Scheduler radio resource allocation configuration.
  du_high_unit_scheduler_config scheduler_cfg;
  /// Timing Advance MAC CE control-loop management and scheduling configuration.
  du_high_unit_ta_sched_control_config ta_cfg;
  /// DRX configuration used when cell corresponds to PCell.
  du_high_unit_drx_config drx_cfg;
  /// Network slice configuration.
  std::vector<du_high_unit_cell_slice_config> slice_cfg;
  /// NTN configuration.
  std::optional<du_high_unit_cell_ntn_config> ntn_cfg;
  /// Radio Link Monitoring configuration.
  du_high_unit_rlm_config rlm_cfg;
  /// RedCap configuration.
  du_high_unit_redcap_config redcap_cfg;
};

struct du_high_unit_test_mode_ue_config {
  /// C-RNTI to assign to the test UE.
  rnti_t rnti = rnti_t::INVALID_RNTI;
  /// Number of test UE(s) to create.
  uint16_t nof_ues = 1;
  /// Number of slots between consecutive test mode UE creations.
  unsigned ue_creation_stagger_slots = 10;
  /// \brief Delay, in slots, before the MAC test mode auto-generates the UCI/CRC indication to pass to the scheduler.
  /// This feature should be avoided if the OFH/UL PHY are operational, otherwise the auto-generated indications
  /// may interfere with the UL PHY HARQ handling.
  std::optional<unsigned> auto_ack_indication_delay;
  /// \brief Duration in milliseconds of active traffic after all UEs are established before they are released and
  /// recreated. When set, UEs cycle indefinitely through attach, traffic, and detach. Unset disables cycling.
  std::optional<unsigned> attach_detach_duration_ms;
  /// Guard period duration in milliseconds between a release cycle and the next creation cycle.
  unsigned attach_detach_guard_duration_ms = 1000;
  /// Whether PDSCH grants are automatically assigned to the test UE.
  bool pdsch_active = true;
  /// Whether PUSCH grants are automatically assigned to the test UE.
  bool pusch_active = true;
  /// Channel Quality Indicator to use for the test UE.
  unsigned cqi = 15;
  /// Rank Indicator to use for the test UE. This value has to be lower than the number of ports.
  unsigned ri = 1;
  /// Precoding Matrix Indicators to use for the test UE.
  unsigned pmi = 0;
  /// Precoding codebook indexes to be used in case of more than 2 antenna ports.
  unsigned i_1_1 = 0;
  unsigned i_1_2 = 0;
  unsigned i_1_3 = 0;
  unsigned i_2   = 0;
};

/// gNB app Test Mode configuration.
struct du_high_unit_test_mode_config {
  /// Creates a UE with the given the given params for testing purposes.
  du_high_unit_test_mode_ue_config test_ue;
};

/// Cell configuration
struct du_high_unit_cell_config {
  /// Cell configuration.
  du_high_unit_base_cell_config cell;
};

/// Configuration to enable/disable metrics per layer.
struct du_high_unit_metrics_layer_config {
  bool enable_scheduler = true;
  /// Enable per-UE scheduler metrics. Only takes effect when scheduler metrics are enabled.
  bool enable_scheduler_ue = true;
  bool enable_rlc          = false;
  bool enable_mac          = false;
  /// Enable DU management and control procedure metrics.
  bool enable_du_proc = false;
  /// Enable the UDP traffic metrics of the F1-U sockets (DU side). Only applies to a split F1-U.
  bool enable_udp_f1u = false;

  /// Returns true if one or more layers are enabled, otherwise false.
  bool are_metrics_enabled() const
  {
    return enable_scheduler || enable_rlc || enable_mac || enable_du_proc || enable_udp_f1u;
  }
};

/// Metrics report configuration.
struct du_high_unit_metrics_config {
  /// Scheduler report period in milliseconds.
  unsigned                          du_report_period         = 1000;
  bool                              autostart_stdout_metrics = false;
  app_helpers::metrics_config       common_metrics_cfg;
  du_high_unit_metrics_layer_config layers_cfg;
};

struct du_high_unit_pcap_config {
  struct {
    std::string filename = "/tmp/du_f1ap.pcap";
    bool        enabled  = false;
  } f1ap;
  struct {
    std::string filename = "/tmp/du_f1u.pcap";
    bool        enabled  = false;
  } f1u;
  struct {
    std::string filename = "/tmp/du_rlc.pcap";
    std::string rb_type  = "all";
    bool        enabled  = false;
  } rlc;
  struct {
    std::string filename = "/tmp/du_mac.pcap";
    std::string type     = "udp";
    bool        enabled  = false;
  } mac;

  /// When using the gNB app, there is no point in instantiating
  /// F1 pcaps twice. This function force disables them.
  /// TODO: revisit
  void disable_f1_pcaps()
  {
    f1u.enabled  = false;
    f1ap.enabled = false;
  }
};

/// Configuration of the task executors queues.
struct du_high_unit_execution_queues_config {
  uint32_t ue_data_executor_queue_size = 8192;
};

/// Expert configuration of the DU high.
struct du_high_unit_expert_execution_config {
  /// \brief Task executor configuration for the DU.
  du_high_unit_execution_queues_config du_queue_cfg;
};

/// RLC UM TX configuration
struct du_high_unit_rlc_tx_am_config {
  uint16_t sn_field_length; ///< Number of bits used for sequence number
  int32_t  t_poll_retx;     ///< Poll retx timeout (ms)
  uint32_t max_retx_thresh; ///< Max retx threshold
  int32_t  poll_pdu;        ///< Insert poll bit after this many PDUs
  int32_t  poll_byte;       ///< Insert poll bit after this much data (bytes)
  uint32_t max_window = 0;  ///< Custom parameter to limit the maximum window size for memory reasons. 0 means no limit.
  uint32_t queue_size = 4096;              ///< RLC SDU queue size
  uint32_t queue_size_bytes = 4096 * 1507; ///< RLC SDU queue size in bytes
};

/// RLC UM RX configuration
struct du_high_unit_rlc_rx_am_config {
  uint16_t sn_field_length;   ///< Number of bits used for sequence number
  int32_t  t_reassembly;      ///< Timer used by rx to detect PDU loss (ms)
  int32_t  t_status_prohibit; ///< Timer used by rx to prohibit tx of status PDU (ms)

  // Implementation-specific parameters that are not specified by 3GPP
  /// Maximum number of visited SNs in the RX window when building a status report.
  /// 0 means use the SN-size-appropriate default (2048 for 12-bit SN, 8192 for 18-bit SN).
  uint32_t max_sn_per_status = 0;
  /// Maximum number of SDU segments buffered across all incomplete SDUs.
  uint32_t max_nof_stored_segments = rlc_rx_max_nof_stored_segments;
};

/// RLC AM configuration
struct du_high_unit_rlc_am_config {
  du_high_unit_rlc_tx_am_config tx;
  du_high_unit_rlc_rx_am_config rx;
};

/// Proactive UL grant triggered in reaction to a DL allocation on an SRB. Presence enables the feature; the grant size
/// is fixed internally. Currently supported only for SRB1.
struct du_high_unit_srb_triggered_ul_grant_config {
  // Minimum delay between DL PDCCH and UL PDCCH grant in ms.
  std::chrono::milliseconds delay{10};
};

/// MAC scheduler configuration for an SRB.
struct du_high_unit_srb_mac_config {
  std::optional<du_high_unit_srb_triggered_ul_grant_config> triggered_ul_grant;
};

/// SRB configuration
struct du_high_unit_srb_config {
  unsigned                    srb_id;
  du_high_unit_rlc_am_config  rlc;
  du_high_unit_srb_mac_config mac;
};

/// F1-U configuration at DU side
struct du_high_unit_f1u_du_config {
  int32_t  t_notify;       ///< Maximum backoff time for transmit/delivery notifications from DU to CU_UP (ms)
  uint32_t ul_buffer_size; ///< UL buffer size to be used during handover.
};

/// RLC UM TX configuration
struct du_high_unit_rlc_tx_um_config {
  uint16_t sn_field_length;  ///< Number of bits used for sequence number
  uint32_t queue_size;       ///< RLC SDU queue size in pdus
  uint32_t queue_size_bytes; ///< RLC SDU queue size in bytes
};

/// RLC UM RX configuration
struct du_high_unit_rlc_rx_um_config {
  uint16_t sn_field_length; ///< Number of bits used for sequence number
  int32_t  t_reassembly;    ///< Timer used by rx to detect PDU loss (ms)

  // Implementation-specific parameters that are not specified by 3GPP
  /// Maximum number of SDU segments buffered across all incomplete SDUs.
  uint32_t max_nof_stored_segments = rlc_rx_max_nof_stored_segments;
};

/// RLC UM configuration
struct du_high_unit_rlc_um_config {
  du_high_unit_rlc_tx_um_config tx;
  du_high_unit_rlc_rx_um_config rx;
};

/// RLC configuration
struct du_high_unit_rlc_bearer_config {
  std::string                mode = "am";
  du_high_unit_rlc_um_config um;
  du_high_unit_rlc_am_config am;
};

/// Proactive UL grant triggered in reaction to a DL allocation, per 5QI.
struct du_high_unit_triggered_ul_grant_config {
  // Minimum delay between PDSCH and UL PDCCH grant in ms.
  std::chrono::milliseconds delay{3};
  // Value of triggered ul grant in bytes.
  units::bytes grant_size{512};
};

/// MAC scheduler configuration per 5QI.
struct du_high_unit_mac_config {
  std::optional<du_high_unit_triggered_ul_grant_config> triggered_ul_grant;
  /// UL HARQ mode a grant must use for a logical channel of this 5QI to be multiplexed into it, as per \c
  /// allowedHARQ-mode, TS 38.331. One of {mode_a, mode_b}. Unrestricted when absent.
  std::optional<std::string> allowed_harq_mode;
  /// [Implementation-defined] DL HARQ feedback a process must carry for a logical channel of this 5QI to be
  /// multiplexed into its transport block. One of {enabled, disabled}. Unrestricted when absent.
  std::optional<std::string> dl_harq_feedback;
};

/// QoS configuration
struct du_high_unit_qos_config {
  five_qi_t                      five_qi = uint_to_five_qi(9);
  du_high_unit_rlc_bearer_config rlc;
  du_high_unit_f1u_du_config     f1u_du;
  du_high_unit_mac_config        mac;
};

/// User-defined NR frequency band.
struct du_high_unit_custom_band_config {
  /// Band identifier (1-1024). Used as a lookup key; any value in range is accepted.
  /// If the number matches an existing standard NR band, this custom definition takes priority.
  uint16_t band_nr = 0;
  /// DL frequency range in MHz.
  double dl_freq_min = 0.0;
  double dl_freq_max = 0.0;
  /// UL frequency range in MHz. Absent for TDD (UL same as DL).
  std::optional<double> ul_freq_min;
  std::optional<double> ul_freq_max;
  /// ARFCN raster (channel spacing). Determines dl_nref_step / ul_nref_step.
  band_helper::delta_freq_raster f_raster     = band_helper::delta_freq_raster::kHz100;
  subcarrier_spacing             ssb_scs      = subcarrier_spacing::kHz15;
  bool                           ssb_case_c   = false;
  bool                           min_40mhz_bw = false;
  /// GSCN step for SSB candidate search. Valid values: 1, 3, 7, 16. Default = 1.
  uint8_t delta_gscn = 1;
  bool    ntn        = false;
};

/// RLC configuration.
struct du_high_unit_rlc_config {
  std::size_t drb_rx_window_seg_size      = 256;
  std::size_t drb_rx_window_seg_pool_size = 2048;
  std::size_t drb_tx_window_seg_size      = 256;
  std::size_t drb_tx_window_seg_pool_size = 2048;
  std::size_t srb_rx_window_seg_size      = 8;
  std::size_t srb_rx_window_seg_pool_size = 2048;
  std::size_t srb_tx_window_seg_size      = 8;
  std::size_t srb_tx_window_seg_pool_size = 2048;
  std::size_t pdu_recycler_size           = 524288;
};

/// DU high configuration.
struct du_high_unit_config {
  bool warn_on_drop = false;
  /// gNodeB identifier.
  gnb_id_t gnb_id = {411, 22};
  /// DU identifier.
  gnb_du_id_t gnb_du_id = gnb_du_id_t::min;
  /// PCAPs.
  du_high_unit_pcap_config pcaps;
  /// Metrics.
  du_high_unit_metrics_config metrics;
  /// Loggers.
  du_high_unit_logger_config loggers;
  /// Tracer.
  du_high_unit_tracer_config tracer;
  /// Configuration for testing purposes.
  du_high_unit_test_mode_config test_mode_cfg = {};
  /// \brief Cell configuration.
  ///
  /// \note Add one cell by default.
  std::vector<du_high_unit_cell_config> cells_cfg = {{}};
  /// User-defined non-standard NR frequency bands.
  std::vector<du_high_unit_custom_band_config> custom_freq_bands;
  /// QoS configuration.
  std::vector<du_high_unit_qos_config> qos_cfg;
  /// DU high expert execution settings.
  du_high_unit_expert_execution_config expert_execution_cfg;
  /// SRB configuration. A list of per-SRB entries keyed internally by their srb_id field; converted to the
  /// srb_id-keyed form during translation.
  std::vector<du_high_unit_srb_config> srb_cfg;
  /// Globally-defined satellites, referenced by satellite_idx in per-cell NTN configs.
  std::vector<ntn_satellite_config> ntn_satellites;
  /// RLC configuration.
  du_high_unit_rlc_config rlc_cfg;
  /// \brief Whether a failed F1-C TNL connection is retried indefinitely on startup.
  ///
  /// \note It is not part of the DU-high CLI schema. Only the applications that connect to a remote CU-CP own an F1-C
  /// TNL connection, so the option lives in their own F1AP section and is copied here before the unit is created.
  bool retry_f1c_connection = false;

  /// Returns true if testmode is enabled, false otherwise.
  bool is_testmode_enabled() const { return test_mode_cfg.test_ue.rnti != rnti_t::INVALID_RNTI; }
};

/// DU high configuration.
struct du_high_parsed_config {
  du_high_unit_config config;

  /// \brief Base cell application configuration.
  ///
  /// \note When a cell is added, it will use the values of this base cell as default values for its base cell
  /// configuration. This parameter usage is restricted for filling cell information in the \remark cell_cfg
  /// variable.
  du_high_unit_base_cell_config common_cell_cfg;
};

} // namespace ocudu

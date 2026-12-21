// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/du_types.h"
#include "ocudu/ran/nr_cell_identity.h"
#include "ocudu/ran/pci.h"
#include "ocudu/ran/rnti.h"
#include "ocudu/ran/rrm.h"
#include "ocudu/ran/sch/sch_mcs.h"
#include "ocudu/ran/slot_point.h"
#include "ocudu/ran/slot_point_extended.h"
#include "ocudu/scheduler/sched_consts.h"
#include "ocudu/support/math/stats.h"
#include "ocudu/support/zero_copy_notifier.h"
#include <array>
#include <chrono>
#include <optional>
#include <vector>

namespace ocudu {

/// \brief Snapshot of the metrics for a UE.
struct scheduler_ue_metrics {
  /// UE index in the DU for this UE.
  du_ue_index_t ue_index;
  /// PCI of the UE's PCell.
  pci_t pci;
  /// Currently used C-RNTI for this UE.
  rnti_t rnti;
  /// Average MCS index used for DL grants.
  sch_mcs_index dl_mcs;
  /// Number of RBs used for PDSCH.
  unsigned tot_pdsch_prbs_used;
  /// \brief Experienced MAC DL bit rate in kbps, considering the size of the allocated MAC DL PDUs for which a positive
  /// HARQ-ACK was received.
  double dl_brate_kbps;
  /// Number of positive HARQ-ACKs received.
  unsigned dl_nof_ok;
  /// Number of detected HARQ NACKs or HARQ-ACK misdetections.
  unsigned dl_nof_nok;
  /// SNR in dB estimated for the PUSCH.
  float pusch_snr_db;
  /// RSRP in dB estimated for the PUSCH.
  float pusch_rsrp_db;
  /// SNR in dB estimated for the PUCCH.
  float pucch_snr_db;
  /// Average MCS index used for UL grants.
  sch_mcs_index ul_mcs;
  /// Number of RBs used for PUSCH.
  unsigned tot_pusch_prbs_used;
  /// \brief Experienced MAC UL bit rate in kbps, considering the size of the allocated MAC UL PDUs for which the
  /// respective CRC was decoded.
  double ul_brate_kbps;
  /// Number of positive CRC PDU indications received.
  unsigned ul_nof_ok;
  /// Number of negative CRC PDU indications received.
  unsigned ul_nof_nok;
  /// Sum of the last UL buffer status reports (BSRs) of all logical channel groups.
  unsigned bsr;
  /// Number of scheduling requests detected.
  unsigned sr_count;
  /// Sum of the last DL buffer occupancy reports of all logical channels.
  unsigned dl_bs;
  /// Invalid UCI reception metrics.
  /// @{
  unsigned nof_pucch_f0f1_invalid_harqs;
  unsigned nof_pucch_f2f3f4_invalid_harqs;
  unsigned nof_pucch_f2f3f4_invalid_csis;
  unsigned nof_pusch_invalid_harqs;
  unsigned nof_pusch_invalid_csis;
  /// @}
  /// Delay metrics.
  /// @{
  std::optional<float> avg_ce_delay_ms;
  std::optional<float> max_ce_delay_ms;
  std::optional<float> avg_crc_delay_ms;
  std::optional<float> max_crc_delay_ms;
  std::optional<float> avg_pusch_harq_delay_ms;
  std::optional<float> max_pusch_harq_delay_ms;
  std::optional<float> avg_pucch_harq_delay_ms;
  std::optional<float> max_pucch_harq_delay_ms;
  std::optional<float> avg_sr_to_pusch_delay_ms;
  std::optional<float> max_sr_to_pusch_delay_ms;
  std::optional<float> max_dl_lcid0_flush_delay_ms;
  std::optional<float> max_dl_lcid1_flush_delay_ms;
  /// @}
  std::optional<float>    last_dl_olla;
  std::optional<float>    last_ul_olla;
  std::optional<int>      last_phr;
  std::optional<unsigned> max_pdsch_distance_ms;
  std::optional<unsigned> max_pusch_distance_ms;
  /// Time advance statistics in seconds.
  sample_statistics<float> ta_stats;
  sample_statistics<float> pusch_ta_stats;
  sample_statistics<float> pucch_ta_stats;
  sample_statistics<float> srs_ta_stats;
  /// CQI statistics over the metrics report interval.
  sample_statistics<unsigned> cqi_stats;
  /// DL RI statistics over the metrics report interval.
  sample_statistics<unsigned> dl_ri_stats;
  /// UL RI statistics over the metrics report interval.
  sample_statistics<unsigned> ul_ri_stats;
};

/// \brief Snapshot of the metrics for a RAN slice of a cell.
struct scheduler_slice_metrics {
  /// RAN slice identifier, unique in the cell while the slice exists. It can be reused once the slice is removed.
  unsigned slice_id = 0;
  /// PLMN and S-NSSAI of the slice. Unset for the slices that the scheduler creates itself (SRBs and default DRBs).
  std::optional<rrm_policy_member> member;
  /// Total number of PRBs used by the UE PDSCH grants of the slice in the report period.
  unsigned tot_pdsch_prbs_used = 0;
  /// Total number of PRBs used by the UE PUSCH grants of the slice in the report period.
  unsigned tot_pusch_prbs_used = 0;
  /// Mean number of UEs of the slice with DL data pending, sampled in every slot, as per TS 28.552, Section 5.1.1.23.1.
  float mean_active_ues_dl = 0.0f;
  /// Mean number of UEs of the slice with UL data pending, sampled in every slot, as per TS 28.552, Section 5.1.1.23.3.
  float mean_active_ues_ul = 0.0f;
  /// Maximum number of UEs of the slice with DL data pending in a slot of the report period, as per TS 28.552,
  /// Section 5.1.1.23.2.
  unsigned max_active_ues_dl = 0;
  /// Maximum number of UEs of the slice with UL data pending in a slot of the report period, as per TS 28.552,
  /// Section 5.1.1.23.4.
  unsigned max_active_ues_ul = 0;
};

/// \brief Event that occurred in the cell of the scheduler.
struct scheduler_cell_event {
  enum class event_type { ue_add, ue_reconf, ue_rem };

  slot_point slot;
  rnti_t     rnti = rnti_t::INVALID_RNTI;
  event_type type;
};

inline const char* sched_event_to_string(scheduler_cell_event::event_type ev)
{
  static constexpr std::array<const char*, 3> names = {"ue_add", "ue_reconf", "ue_rem"};
  return names[std::min(static_cast<size_t>(ev), names.size() - 1)];
}

/// \brief Snapshot of the metrics for a cell and its UEs.
struct scheduler_cell_metrics {
  /// Latency histogram number of bins.
  static constexpr unsigned latency_hist_bins = 10;
  /// Distance between histogram bins.
  static constexpr unsigned nof_usec_per_bin = 50;
  /// Maximum number of entries of \c slice_metrics: the RAN slices of the cell and those removed in the report period.
  static constexpr unsigned max_nof_slice_metrics = 2 * MAX_NOF_RAN_SLICE_IDS;

  /// NCI of the cell for which the metrics are reported.
  nr_cell_identity nci;
  /// Cell PCI for which the metrics are reported.
  pci_t pci;
  /// Slot at which the metrics started being tracked for this report.
  slot_point slot;
  /// Number of slots accounted for in this report.
  unsigned nof_slots = 0;
  /// Number of cell PRBs.
  unsigned nof_prbs = 0;
  /// Number of downlink slots.
  unsigned nof_dl_slots = 0;
  /// Number of uplink slots (only full uplink slots counted for now).
  unsigned nof_ul_slots = 0;
  /// Total number of PRACH preambles detected.
  unsigned total_prach_preambles = 0;
  /// Number of detected PRACH preambles for 2-step RACH (MsgA). Subset of \c total_prach_preambles.
  unsigned two_step_prachs_detected = 0;
  /// Counter of UE PDSCH grants (RARs, SIBs and Paging are not considered).
  unsigned dl_grants_count = 0;
  /// Counter of UE PUSCH grants.
  unsigned ul_grants_count = 0;
  /// Number of failed DL PDCCH allocation attempts (common and UE-dedicated SearchSpaces).
  unsigned failed_dl_pdcch = 0;
  /// Number of failed UL PDCCH allocation attempts (common and UE-dedicated SearchSpaces).
  unsigned failed_ul_pdcch = 0;
  /// Number of failed DL PDCCH allocation attempts in common SearchSpaces. Subset of \c failed_dl_pdcch.
  unsigned failed_common_dl_pdcch = 0;
  /// Number of failed UL PDCCH allocation attempts in common SearchSpaces. Subset of \c failed_ul_pdcch.
  unsigned failed_common_ul_pdcch = 0;
  /// Number of failed UCI allocation attempts.
  unsigned nof_failed_uci_allocs = 0;
  /// Number of fallback DL grants dropped because the common HARQ-ACK PUCCH collided on every candidate k1.
  unsigned failed_fallback_uci_allocs = 0;
  /// Number of MSG3s.
  unsigned nof_msg3_ok = 0;
  /// Number of MSG3 KOs.
  unsigned nof_msg3_nok = 0;
  /// Number of MSG3 KOs considered DTX, whose retransmissions were dropped.
  unsigned nof_msg3_dtx = 0;
  /// Number of ra-ContentionResolutionTimer expiries that occurred before the ConRes CE could be scheduled.
  unsigned nof_conres_timer_expired = 0;
  /// Number of ra-ContentionResolutionTimer expiries where the ConRes CE was scheduled but never positively ACKed.
  unsigned nof_conres_ce_never_acked = 0;
  /// Average PRACH delay in slots.
  std::optional<float> avg_prach_delay_slots;
  /// Number of failed PDSCH allocations due to late HARQs.
  unsigned nof_failed_pdsch_allocs_late_harqs = 0;
  /// Number of failed PUSCH allocations due to late HARQs.
  unsigned nof_failed_pusch_allocs_late_harqs = 0;
  /// Number of UE events not reported because the maximum number of events was reached.
  unsigned nof_filtered_events = 0;
  /// Average number of RBs used for PUCCH per UL slot.
  float pucch_tot_rb_usage_avg = 0.0f;

  unsigned                                nof_error_indications = 0;
  std::chrono::microseconds               average_decision_latency{0};
  std::chrono::microseconds               max_decision_latency{0};
  slot_point                              max_decision_latency_slot;
  std::array<unsigned, latency_hist_bins> latency_histogram{0};
  /// Average number of RBs used for PUSCH per slot index in the TDD pattern.
  std::vector<unsigned> pusch_prbs_used_per_tdd_slot_idx;
  std::vector<unsigned> pdsch_prbs_used_per_tdd_slot_idx;
  /// Number of detected PRACH preambles per SS/PBCH block index, i.e., in the RACH occasions associated with each SSB
  /// (TS 38.213, clause 8.1). Indexed by SSB index, up to the highest transmitted SSB index.
  std::vector<unsigned>             prach_preambles_per_ssb;
  std::vector<scheduler_cell_event> events;
  std::vector<scheduler_ue_metrics> ue_metrics;
  /// Metrics of the RAN slices of the cell, including the ones removed in the report period.
  std::vector<scheduler_slice_metrics> slice_metrics;
  /// Whether the per-UE metrics in this report should be consumed/printed by consumers.
  bool report_ue_metrics = true;
};

/// Scheduler metrics report for all active cells of the DU.
struct scheduler_metrics_report {
  std::vector<scheduler_cell_metrics> cells;
};

/// \brief Notifier interface used by scheduler to report metrics.
class scheduler_metrics_notifier
{
public:
  virtual ~scheduler_metrics_notifier() = default;

  /// \brief This method will be called periodically by the scheduler to report the latest UE metrics statistics.
  virtual void report_metrics(const scheduler_cell_metrics& report) = 0;
};

/// Interface used by the scheduler to determine whether a new metric report is required.
class scheduler_cell_metrics_notifier : public zero_copy_notifier<scheduler_cell_metrics>
{
public:
  /// Check whether a new metric report is required given the current slot.
  virtual bool is_sched_report_required(slot_point_extended sl_tx) const = 0;
};

} // namespace ocudu

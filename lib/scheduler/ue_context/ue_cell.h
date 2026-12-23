// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "../cell/cell_harq_manager.h"
#include "../config/ue_configuration.h"
#include "../support/pucch_power_controller.h"
#include "../support/pusch_power_controller.h"
#include "ue_channel_state_manager.h"
#include "ue_conf_grant_state_manager.h"
#include "ue_drx_controller.h"
#include "ue_fsm_states.h"
#include "ue_koffset_tracker.h"
#include "ue_link_adaptation_controller.h"
#include "ue_ta_report_tracker.h"
#include "ocudu/ran/logical_channel/lcid_dl_sch.h"
#include "ocudu/ran/slot_point.h"
#include "ocudu/scheduler/config/scheduler_expert_config.h"
#include "ocudu/scheduler/scheduler_feedback_handler.h"
#include "ocudu/support/memory_pool/free_list_memory_pool.h"
#include <algorithm>

namespace ocudu {

struct ul_crc_pdu_indication;
struct pdsch_config_params;
struct pusch_config_params;

/// State shared across UE carriers.
struct ue_shared_context {
  /// DRX controller.
  ue_drx_controller& drx_ctrl;
  /// Tracker of the uplink timing advance reported by the UE.
  ue_ta_report_tracker& ta_report_tracker;
  /// Tracker of the Differential Koffset the UE applies.
  ue_koffset_tracker& koffset_tracker;
};

/// \brief Returns whether the transport block of a DL HARQ process carried a Differential Koffset MAC CE.
///
/// A retransmission carries no logical channel list of its own, so the one the HARQ saved identifies the block.
inline bool carries_differential_koffset_ce(const dl_harq_process_handle& h_dl)
{
  const auto& lc_sched_info = h_dl.get_grant_params().lc_sched_info;
  return std::any_of(lc_sched_info.begin(), lc_sched_info.end(), [](const auto& lc) {
    return lc.lcid == lcid_dl_sch_t::from_elcid(elcid_dl_sch_t::DIFFERENTIAL_KOFFSET);
  });
}

/// State of the UE PCell.
struct ue_pcell_state {
  /// RRC configuration progress state.
  /// \note When in fallback mode, only the search spaces and the configuration of cellConfigCommon are used.
  ue_config_state config_st = ue_config_state::config_applied;
  /// Contention resolution state.
  ue_conres_state conres_st = ue_conres_state::conres_completed;
  /// MSG3 rx-slot, set for RACH-created UEs (conres_st == pending_conres_ce).
  slot_point msg3_rx_slot;
  /// Slot at which the PRACH preamble was received, set for RACH-created UEs tracked by the RA scheduler.
  slot_point prach_slot_rx;
  /// PRACH slot of the CFRA attempt whose latest RAR UL grant PUSCH got a CRC KO that was not DTX. Invalid if none.
  slot_point cfra_msg3_crc_ko_prach_slot;

  /// \brief Reference slot for the start of the ra-ContentionResolutionTimer window, on the gNB DL clock.
  ///
  /// \c prach_slot_rx precedes \c msg3_rx_slot and is therefore the more accurate reference, but it is only known
  /// if the RA scheduler still had a live entry for this UE by the time it was created; \c msg3_rx_slot is used as
  /// a fallback otherwise. \c ntn_ul_alloc_delay_slots makes up the part of the PRACH to Msg3 gap that an NTN cell
  /// dominates; the RAR wait and the k2 of the Msg3 grant are left as margin, so the gNB gives up before the UE.
  slot_point conres_win_start(unsigned ntn_ul_alloc_delay_slots) const
  {
    return prach_slot_rx.valid() ? prach_slot_rx + ntn_ul_alloc_delay_slots : msg3_rx_slot;
  }
};

struct ue_cell_components {
  /// State relative to the PCell of the UE, if applicable.
  ue_pcell_state*                                           pcell_state = nullptr;
  free_list_object_pool<ue_channel_state_manager>::ptr      channel_state;
  free_list_object_pool<ue_link_adaptation_controller>::ptr ue_mcs_calculator;
  free_list_object_pool<pusch_power_controller>::ptr        pusch_pwr_controller;
  free_list_object_pool<pucch_power_controller>::ptr        pucch_pwr_controller;
  free_list_object_pool<ue_conf_grant_state_manager>::ptr   config_grant_state;
};

/// \brief Context respective to a UE serving cell.
class ue_cell
{
public:
  ue_cell(du_ue_index_t                ue_index_,
          rnti_t                       crnti_val,
          const ue_cell_configuration& ue_cell_cfg_,
          cell_harq_manager&           cell_harq_pool,
          ue_shared_context            shared_ctx,
          ue_cell_components&&         components,
          ocudulog::basic_logger&      logger_);

  const du_ue_index_t   ue_index;
  const du_cell_index_t cell_index;

  unique_ue_harq_entity harqs;

  rnti_t rnti() const { return crnti_; }

  bwp_id_t                active_bwp_id() const { return to_bwp_id(0); }
  const sched_bwp_config& active_bwp() const { return cfg().bwp(active_bwp_id()); }

  /// \brief Determines whether the UE cell is currently active.
  bool is_active() const { return active; }

  /// Whether the UE is in fallback mode.
  bool is_in_fallback_mode() const
  {
    return components.pcell_state != nullptr and
           is_in_fallback(components.pcell_state->config_st, components.pcell_state->conres_st);
  }

  const ue_cell_configuration& cfg() const { return *ue_cfg; }

  /// \brief Deactivates cell.
  void deactivate();

  void handle_reconfiguration_request(const ue_cell_configuration& ue_cell_cfg);

  /// \brief Determines whether a PDCCH for this UE is possible in the provided slot.
  ///
  /// Requires the Koffset the UE applies to the PDCCH to be known, see \c ue_koffset_tracker::is_known_at.
  bool is_pdcch_enabled(slot_point dl_slot) const
  {
    return active and cfg().is_dl_enabled(dl_slot) and shared_ctx.drx_ctrl.is_pdcch_enabled() and
           (cell_cfg.ntn_cs_koffset == 0 or shared_ctx.koffset_tracker.is_known_at(dl_slot));
  }
  /// \brief Determines whether UL allocations are possible in the provided slot.
  ///
  /// Combines the configured uplink timeline with the UE runtime state the uplink measurement gap window depends on,
  /// the same way \c is_pdcch_enabled combines the DL timeline with the DRX active time.
  bool is_ul_enabled(slot_point ul_slot) const
  {
    return cfg().is_ul_enabled(ul_slot, shared_ctx.ta_report_tracker.last_reported_ul_ta());
  }

  /// \brief Returns the Koffset in slots of the UE, as per TS 38.213, Section 4.2.
  ///
  /// RAR UL grants and TC-RNTI DCIs use the cell-specific Koffset instead, as per TS 38.213, Sections 8.3 and 9.
  unsigned ntn_koffset() const
  {
    if (cell_cfg.ntn_cs_koffset == 0) {
      return 0;
    }
    const unsigned ue_koffset_slots = static_cast<unsigned>(shared_ctx.koffset_tracker.applied_koffset().count()) *
                                      get_nof_slots_per_subframe(cell_cfg.scs_common());
    ocudu_assert(ue_koffset_slots <= cell_cfg.ntn_cs_koffset, "Differential Koffset exceeds the cell-specific one");
    return ue_koffset_slots < cell_cfg.ntn_cs_koffset ? cell_cfg.ntn_cs_koffset - ue_koffset_slots : 0;
  }

  /// Returns whether a DL HARQ process of the UE still holds a transport block carrying a Differential Koffset MAC CE.
  bool holds_differential_koffset_ce() const
  {
    for (unsigned h_id = 0, e = harqs.nof_dl_harqs(); h_id != e; ++h_id) {
      const std::optional<const dl_harq_process_handle> h_dl = harqs.dl_harq(to_harq_id(h_id));
      if (h_dl.has_value() and carries_differential_koffset_ce(*h_dl)) {
        return true;
      }
    }
    return false;
  }

  bool is_pdsch_enabled(slot_point pdcch_slot, slot_point pdsch_slot) const
  {
    // Verify that the DL is activated for the chosen slots (e.g. they are not UL slots in TDD or there is no measGap).
    return is_pdcch_enabled(pdcch_slot) and (pdcch_slot == pdsch_slot or cfg().is_dl_enabled(pdsch_slot)) and
           // Verify only one PDSCH exists for the same RNTI in the same slot, and that the PDSCHs are in the same order
           // as PDCCHs. [TS 38.214, 5.1] "For any HARQ process ID(s) in a given scheduled cell, the UE is not expected
           // to receive a PDSCH that overlaps in time with another PDSCH". [TS 38.214, 5.1] "For any two HARQ process
           // IDs in a given scheduled cell, if the UE is scheduled to start receiving a first PDSCH starting in symbol
           // j by a PDCCH ending in symbol i, the UE is not expected to be scheduled to receive a PDSCH starting
           // earlier than the end of the first PDSCH with a PDCCH that ends later than symbol i.".
           (not harqs.last_pdsch_slot().valid() or harqs.last_pdsch_slot() < pdsch_slot) and
           // Verify that CQI > 0, meaning that the UE is not out-of-reach.
           channel_state_manager().get_wideband_cqi() != csi_report_wideband_cqi_type{0};
  }
  bool is_pusch_enabled(slot_point pdcch_slot, slot_point pusch_slot) const
  {
    // Verify that the DL is activated for the chosen PDCCH slot and UL is activated for the chosen PUSCH slot
    // (e.g the chosen slots fall in DL and UL slots of a TDD pattern respective, and there is no measGap).
    return is_pdcch_enabled(pdcch_slot) and is_ul_enabled(pusch_slot) and
           // Verify that the order of PUSCHs for the same UE matches the order of PDCCHs and that there is at most one
           // PUSCH per slot. [TS 38.214, 6.1] "For any HARQ process ID(s) in a given scheduled cell, the UE is not
           // expected to transmit a PUSCH that overlaps in time with another PUSCH". [TS 38.214, 6.1] "For any two HARQ
           // process IDs in a given scheduled cell, if the UE is scheduled to start a first PUSCH transmission starting
           // in symbol j by a PDCCH ending in symbol i, the UE is not expected to be scheduled to transmit a PUSCH
           // starting earlier than the end of the first PUSCH by a PDCCH that ends later than symbol i".
           (not harqs.last_pusch_slot().valid() or harqs.last_pusch_slot() < pusch_slot);
  }

  std::optional<dl_harq_process_handle> handle_dl_ack_info(slot_point                 uci_slot,
                                                           mac_harq_ack_report_status ack_value,
                                                           unsigned                   harq_bit_idx,
                                                           std::optional<float>       pucch_snr);

  uint8_t get_pdsch_rv(unsigned nof_retxs) const
  {
    return cell_cfg.expert_cfg.ue.pdsch_rv_sequence[nof_retxs % cell_cfg.expert_cfg.ue.pdsch_rv_sequence.size()];
  }
  uint8_t get_pusch_rv(unsigned nof_retxs) const
  {
    return cell_cfg.expert_cfg.ue.pusch_rv_sequence[nof_retxs % cell_cfg.expert_cfg.ue.pusch_rv_sequence.size()];
  }

  /// Reason why a CRC PDU did not conclude an UL HARQ transmission of this UE cell.
  enum class crc_not_concluded {
    /// \brief No UL HARQ of this UE cell was expecting this CRC.
    ///
    /// Either the report is stale, or the HARQ it belongs to is owned elsewhere -- the Msg3 of a contention-free
    /// access, for instance, which the RA scheduler drives.
    unattributed,
    /// \brief The CRC belongs to a PUSCH repetition bundle whose remaining occasions are still to be received.
    ///
    /// Its result has been folded into the transmission's accumulated CRC and will be acted upon at the last
    /// occasion. This is an ordinary step of receiving a bundle, not a failure to attribute the report.
    held_for_bundle
  };

  /// Outcome of a CRC PDU that concluded an UL HARQ transmission of this UE cell.
  struct crc_outcome {
    /// TBS that was (N)ACKed, or 0 if the PUSCH was not detected (DTX).
    units::bytes tbs;
    /// Whether the PUSCH was detected as transmitted (false if DTX).
    bool pusch_transmitted;
    /// Whether the PUSCH was a Configured Grant PUSCH.
    bool is_cg;
  };

  /// \brief Handle CRC PDU indication.
  ///
  /// Dynamic PUSCH CRC always yields a "detected" outcome (i.e., ACK or NACK); whereas, the Configured Grant PUSCH CRC
  /// can yield a not-detected outcome, e.g., when the SINR associated with its PUSCH is below the detection threshold.
  /// When PUSCH repetitions are scheduled, the concluded crc is returned only in last slot occasion.
  ///
  /// \return The outcome of the concluded transmission; see \ref crc_outcome. Return unexpected, when the CRC did not
  /// conclude a transmission; see \ref crc_not_concluded.
  expected<crc_outcome, crc_not_concluded> handle_crc_pdu(slot_point pusch_slot, const ul_crc_pdu_indication& crc_pdu);

  /// \brief Handle Sounding Reference Signal (SRS) channel matrix.
  void handle_srs_channel_matrix(const srs_channel_matrix& channel_matrix);

  /// Update UE with the latest CSI report for a given cell.
  void handle_csi_report(const csi_report_data& csi_report);

  sch_mcs_index get_ul_mcs(pusch_mcs_table mcs_table, bool use_transform_precoder) const
  {
    return components.ue_mcs_calculator->calculate_ul_mcs(mcs_table, use_transform_precoder);
  }

  /// \brief Get recommended aggregation level for PDCCH at a given CQI.
  aggregation_level get_aggregation_level(float cqi, const search_space_info& ss_info, bool is_dl) const;

  /// \brief Get list of recommended Search Spaces given the UE current state and channel quality.
  /// \param[in] required_dci_rnti_type Optional parameter to filter Search Spaces by DCI RNTI config type.
  /// \return List of SearchSpace configuration.
  static_vector<const search_space_info*, MAX_NOF_SEARCH_SPACE_PER_BWP>
  get_active_dl_search_spaces(slot_point                             pdcch_slot,
                              std::optional<dci_dl_rnti_config_type> required_dci_rnti_type = {}) const;
  static_vector<const search_space_info*, MAX_NOF_SEARCH_SPACE_PER_BWP>
  get_active_ul_search_spaces(slot_point                             pdcch_slot,
                              std::optional<dci_ul_rnti_config_type> required_dci_rnti_type = {}) const;

  /// \brief Get UE channel state handler.
  ue_channel_state_manager&       channel_state_manager() { return *components.channel_state; }
  const ue_channel_state_manager& channel_state_manager() const { return *components.channel_state; }

  const ue_link_adaptation_controller& link_adaptation_controller() const { return *components.ue_mcs_calculator; }

  pusch_power_controller&       get_pusch_power_controller() { return *components.pusch_pwr_controller; }
  const pusch_power_controller& get_pusch_power_controller() const { return *components.pusch_pwr_controller; }

  pucch_power_controller&       get_pucch_power_controller() { return *components.pucch_pwr_controller; }
  const pucch_power_controller& get_pucch_power_controller() const { return *components.pucch_pwr_controller; }

  ue_conf_grant_state_manager&       get_conf_grant_state_manager() { return *components.config_grant_state; }
  const ue_conf_grant_state_manager& get_conf_grant_state_manager() const { return *components.config_grant_state; }

  /// \brief Returns an estimated DL rate in bytes per slot based on the given input parameters.
  double get_estimated_dl_rate(const pdsch_config_params& pdsch_cfg, sch_mcs_index mcs, unsigned nof_prbs) const;
  /// \brief Returns an estimated UL rate in bytes per slot based on the given input parameters.
  double get_estimated_ul_rate(const pusch_config_params& pusch_cfg, sch_mcs_index mcs, unsigned nof_prbs) const;

  bool is_pcell() const { return components.pcell_state != nullptr; }

  /// Retrieve the current Pcell state of the UE, if applicable.
  const ue_pcell_state& get_pcell_state() const
  {
    ocudu_assert(components.pcell_state != nullptr, "Invalid access to Pcell state for SCell");
    return *components.pcell_state;
  }

private:
  /// Cancels the HARQ retxs, except while the UE is in RACH-less handover: the processes of its first-PUSCH grants must
  /// not be freed, see \c ue_fallback_scheduler.
  void cancel_harq_retxs();

  /// \brief Performs link adaptation procedures such as cancelling HARQs etc.
  void apply_link_adaptation_procedures(const csi_report_data& csi_report);

  rnti_t                            crnti_;
  const cell_configuration&         cell_cfg;
  const ue_cell_configuration*      ue_cfg;
  const scheduler_ue_expert_config& expert_cfg;
  ue_shared_context                 shared_ctx;
  ue_cell_components                components;
  ocudulog::basic_logger&           logger;

  /// Number of consecutive CRC KOs with a finite SINR below the noise floor.
  unsigned nof_consecutive_pusch_dtx = 0;

  /// \brief Whether cell is currently active.
  bool active = true;
};

} // namespace ocudu

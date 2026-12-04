// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "../config/sched_config_manager.h"
#include "logical_channel_system.h"
#include "ta_management_system.h"
#include "ue.h"
#include "ue_drx_controller.h"
#include "ue_fsm_states.h"
#include "ue_ta_report_tracker.h"
#include "ocudu/adt/ring_buffer.h"
#include "ocudu/ran/slot_point.h"

namespace ocudu {

class ue_cell_repository;

/// \brief Context describing how a UE is being created, passed to \c ue_repository::add_ue.
struct ue_creation_context {
  /// How this UE is being created; \c ue_creation_mode::skip_fallback means it does not start in fallback mode.
  ue_creation_mode creation_mode = ue_creation_mode::skip_fallback;
  /// Slot at which UL-CCCH message was received, in case of RA-based UE creation. \c std::nullopt, otherwise.
  std::optional<slot_point> ul_ccch_slot_rx;
  /// Slot at which the PRACH preamble was received, if this UE was created following a RACH tracked by the RA
  /// scheduler. \c std::nullopt, otherwise.
  std::optional<slot_point> prach_slot_rx;
};

/// Container that stores all scheduler UEs.
class ue_repository
{
  using ue_list = slotted_id_table<du_ue_index_t, ue, MAX_NOF_DU_UES>;

public:
  using value_type     = ue_list::value_type;
  using iterator       = ue_list::iterator;
  using const_iterator = ue_list::const_iterator;

  explicit ue_repository(const scheduler_ue_expert_config& cfg);
  ~ue_repository();

  /// \brief Mark start of new slot and update UEs states.
  void slot_indication(slot_point sl_tx);

  /// \brief Contains ue index.
  bool contains(du_ue_index_t ue_index) const { return ues.contains(ue_index); }

  ue&       operator[](du_ue_index_t ue_index) { return ues[ue_index]; }
  const ue& operator[](du_ue_index_t ue_index) const { return ues[ue_index]; }

  /// Register the UE repository of a cell. The repository must outlive this registration.
  void register_cell(ue_cell_repository& cell_ue_repo);

  /// Deregister the UE repository of a cell. The cell must have no UEs left.
  void deregister_cell(du_cell_index_t cell_index);

  /// \brief Search UE context based on TC-RNTI/C-RNTI.
  ue*       find_by_rnti(rnti_t rnti);
  const ue* find_by_rnti(rnti_t rnti) const;

  /// \brief Add new UE in the UE repository.
  void add_ue(const ue_configuration& ue_cfg, const ue_creation_context& creation_ctx);

  /// \brief Reconfigure existing UE.
  void reconfigure_ue(const ue_configuration& new_cfg, sched_ue_config_request::causes cause);

  /// \brief Called when UE configuration has been applied (e.g. after RRC ReconfigurationComplete).
  bool ue_config_applied(du_ue_index_t ue_index);

  /// \brief Called when C-RNTI CE is received.
  bool crnti_ce_received(du_ue_index_t ue_index);

  /// Applies the CRC outcome of the CFRA Msg3. \c dtx marks a CRC KO that is no evidence of the RAR reception, and
  /// \c prach_slot_rx identifies the RA attempt of the Msg3.
  bool handle_cfra_msg3_outcome(du_ue_index_t ue_index, bool success, bool dtx, slot_point prach_slot_rx);

  /// Completes a pending CFRA on an SR after a lost Msg3. \c prach_slot_rx identifies the ongoing RA attempt, and is
  /// invalid if there is none.
  bool cfra_sr_detected(du_ue_index_t ue_index, slot_point prach_slot_rx);

  /// Switches a UE awaiting its access to the PCell to a RACH-less handover.
  /// \return true if the UE now awaits its first PUSCH.
  bool rach_less_ho_started(du_ue_index_t ue_index);

  /// Completes the RACH-less handover of a UE whose first PUSCH was decoded.
  /// \return true if this completed the access of the UE to its PCell.
  bool rach_less_ho_first_pusch_received(du_ue_index_t ue_index);

  /// Applies the outcome of the ConRes CE, ACKed or timed out.
  bool handle_conres_ce_outcome(du_ue_index_t ue_index, bool success);

  /// \brief Initiate removal of existing UE from the repository.
  void schedule_ue_rem(ue_config_delete_event ev);

  /// \brief Deactivates the UE, which stops being scheduled in any of its cells.
  void deactivate_ue(du_ue_index_t ue_index);

  bounded_bitset<MAX_NOF_DU_UES> get_ues_with_pending_newtx_data(ran_slice_id_t slice_id, bool is_dl) const;

  /// Whether any active UE in fallback has the given cell as PCell.
  bool has_fallback_ues(du_cell_index_t pcell_index) const;

  /// Retrieves the HARQ processes of the given cell.
  cell_harq_manager& get_cell_harqs(du_cell_index_t cell_index);

  /// Retrieves the UEs in fallback with the given PCell and with pending newTx data.
  bounded_bitset<MAX_NOF_DU_UES> get_fallback_ues_with_pending_newtx_data(du_cell_index_t pcell_index,
                                                                          bool            is_dl) const;

  /// Retrieves the UEs configured in the given cell with pending newTx data for the given RAN slice.
  bounded_bitset<MAX_NOF_DU_UES>
  get_ues_with_pending_newtx_data(ran_slice_id_t slice_id, du_cell_index_t cell_index, bool is_dl) const;

  ue*       find(du_ue_index_t ue_index) { return ues.contains(ue_index) ? &ues[ue_index] : nullptr; }
  const ue* find(du_ue_index_t ue_index) const { return ues.contains(ue_index) ? &ues[ue_index] : nullptr; }

  size_t size() const { return ues.size(); }

  bool empty() const { return ues.empty(); }

  iterator       begin() { return ues.begin(); }
  iterator       end() { return ues.end(); }
  const_iterator begin() const { return ues.begin(); }
  const_iterator end() const { return ues.end(); }

  const_iterator lower_bound(du_ue_index_t ue_index) const { return ues.lower_bound(ue_index); }

  /// Handle cell deactivation by removing all UEs that are associated with the cell.
  void handle_cell_deactivation(du_cell_index_t cell_index);

private:
  /// Updates the masks of the UE in each of its cells, given the state of its PCell.
  void update_cell_ue_state(const ue& u);

  /// Moves the UE to fallback, where only its PCell schedules it.
  void enter_fallback(ue& u);

  /// Force the removal of the UE without waiting for the flushing of pending events.
  void rem_ue(const ue& u);

  /// Update UE config FSM. \c cfra_prach_slot identifies the RA attempt of a CFRA Msg3 or SR event.
  bool update_ue_fsm(du_ue_index_t ue_index, ue_fsm_config_event ev, slot_point cfra_prach_slot = {});

  ocudulog::basic_logger& logger;

  // Non-owning pointers to the UE repositories of the registered cells.
  slotted_id_table<du_cell_index_t, ue_cell_repository*, MAX_NOF_DU_CELLS> cell_ues;

  /// FSM of the UE configuration stages.
  slotted_id_table<du_ue_index_t, ue_pcell_state, MAX_NOF_DU_UES> ue_fsms;

  /// Management of all UE logical channels.
  logical_channel_system lc_ch_sys;

  /// DRX controllers per UE.
  slotted_id_table<du_ue_index_t, ue_drx_controller, MAX_NOF_DU_UES, false> ue_drx_controllers;

  /// Trackers of the uplink timing advance reported by each UE.
  slotted_id_table<du_ue_index_t, ue_ta_report_tracker, MAX_NOF_DU_UES, false> ue_ta_report_trackers;

  /// Trackers of the Differential Koffset each UE applies.
  slotted_id_table<du_ue_index_t, ue_koffset_tracker, MAX_NOF_DU_UES, false> ue_koffset_trackers;

  /// UE Timing Advance Manager.
  ta_management_system ta_mgr_sys;

  /// Lookup of UE cells per UE.
  slotted_id_table<du_ue_index_t, ue_cell_lookup, MAX_NOF_DU_UES, false> ue_cell_lookups;

  /// \brief Repository of UE objects.
  /// \note Declared after \c ta_mgr_sys, as releasing the TA manager handle of a UE reaches into it.
  ue_list ues;

  // Mapping of RNTIs to UE indexes.
  flat_map<rnti_t, du_ue_index_t> rnti_to_ue_index_lookup;

  // Queue of UEs marked for later removal. For each UE, we store the slot after which its removal can be safely
  // carried out, and the original UE removal command.
  ring_buffer<std::pair<slot_point, ue_config_delete_event>> ues_to_rem{MAX_NOF_DU_UES};

  // Last slot indication.
  slot_point last_sl_tx;
};

} // namespace ocudu

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/cu_cp/up_context.h"
#include "ocudu/ngap/ngap_pdu_session.h"
#include "ocudu/ran/cu_cp_pdu_session.h"
#include "ocudu/rrc/rrc_ue_capabilities.h"
#include <map>
#include <optional>

namespace ocudu::ocucp {

/// \brief Update for a PDU session.
struct up_pdu_session_context_update {
  up_pdu_session_context_update(pdu_session_id_t        id_,
                                pdu_session_type_t      type_,
                                up_transport_layer_info ul_ngu_up_tnl_info_) :
    id(id_), type(type_), ul_ngu_up_tnl_info(ul_ngu_up_tnl_info_)
  {
  }
  pdu_session_id_t                   id;
  pdu_session_type_t                 type;
  up_transport_layer_info            ul_ngu_up_tnl_info;
  std::map<drb_id_t, up_drb_context> drb_to_add;
  std::map<drb_id_t, up_drb_context> drb_to_modify;
  std::vector<drb_id_t>              drb_to_remove;

  // Security applied to this PDU session. Set once the CU-UP reports which protection it performed. Until then the
  // protected setting is assumed, so that a path that fails to report the result never disables protection.
  integrity_protection_result_t       integrity_protection_result = integrity_protection_result_t::performed;
  confidentiality_protection_result_t confidentiality_protection_result =
      confidentiality_protection_result_t::performed;
};

// Struct that contains all fields required to update the UP config based on an incoming
// PDU sessions resource setup request over NGAP. This config is then used to:
// * Initiate or modifiy the CU-UPs bearer context over E1AP
// * Modify the DU's UE context over F1AP
// * Modify the CU-UPs bearer context over E1AP (update TEIDs, etc)
// * Modify the UE's configuration over RRC signaling
// For PDU sessions to be setup the entire session context is included in the struct as this has been allocated by UP
// resource manager. For removal of PDU sessions or DRBs only the respective identifiers are included.
struct up_config_update {
  bool initial_context_creation = true; // True if this is the first PDU session to be created.
  std::map<pdu_session_id_t, up_pdu_session_context_update>
      pdu_sessions_to_setup_list; // List of PDU sessions to be added.
  std::map<pdu_session_id_t, up_pdu_session_context_update>
                                pdu_sessions_to_modify_list;        // List of PDU sessions to be modified.
  std::vector<pdu_session_id_t> pdu_sessions_to_remove_list;        // List of PDU sessions to be removed.
  std::vector<pdu_session_id_t> pdu_sessions_failed_to_modify_list; // List of PDU sessions that failed to be modified.
  std::vector<drb_id_t>         drb_to_remove_list;                 // List of DRBs to be removed.
};

/// Source DRB identity and optional PDCP SN lengths forwarded during handover.
struct up_old_drb_context {
  drb_id_t                    drb_id          = drb_id_t::invalid;
  std::optional<pdcp_sn_size> pdcp_sn_size_dl = std::nullopt;
  std::optional<pdcp_sn_size> pdcp_sn_size_ul = std::nullopt;
};

/// Maps each QoS flow, scoped to its PDU session, to its source DRB configuration.
using up_old_drb_association = std::map<pdu_session_id_t, std::map<qos_flow_id_t, up_old_drb_context>>;

// Response given back to the UP resource manager containing the full context
// that could be setup.
struct up_config_update_result {
  std::vector<up_pdu_session_context_update> pdu_sessions_added_list;    // List of sessions that have been added.
  std::vector<up_pdu_session_context_update> pdu_sessions_modified_list; // List of sessions that have been modified.
  std::vector<pdu_session_id_t>              pdu_sessions_removed_list;  // List of sessions that have been removed.
};

/// \brief Free function to convert existing UP context into config update (useful to setup new UEs).
up_config_update to_config_update(const up_context& old_context);

/// UP resource manager implementation
class up_resource_manager
{
public:
  up_resource_manager(const up_resource_manager_cfg& cfg);
  ~up_resource_manager() = default;

  bool validate_request(const slotted_id_vector<pdu_session_id_t, cu_cp_pdu_session_res_setup_item>& setup_items) const;
  bool validate_request(const ngap_pdu_session_resource_modify_request& pdu) const;
  bool validate_request(const ngap_pdu_session_resource_release_command& pdu) const;

  up_config_update
  calculate_update(const slotted_id_vector<pdu_session_id_t, cu_cp_pdu_session_res_setup_item>& setup_items,
                   const rrc_ue_capabilities_t&                                                 capabilities,
                   const up_old_drb_association& old_drb_association = {});
  up_config_update calculate_update(const ngap_pdu_session_resource_modify_request& pdu,
                                    const rrc_ue_capabilities_t&                    capabilities);
  up_config_update calculate_update(const ngap_pdu_session_resource_release_command& pdu);

  void apply_config_update(const up_config_update_result& result);
  void refresh_drb_id_after_key_change();
  /// \brief Replaces the UL F1-U tunnels of an existing DRB, e.g. after the CU-UP allocated new ones at an RRC
  /// reestablishment.
  void update_drb_ul_tnl_info(drb_id_t drb_id, const std::vector<up_transport_layer_info>& ul_tnl_info);
  bool key_refresh_required();
  bool key_refresh_useful();
  const up_pdu_session_context& get_pdu_session_context(pdu_session_id_t psi) const;
  const up_drb_context&         get_drb_context(drb_id_t drb_id) const;
  bool                          has_drb(drb_id_t drb_id) const;
  bool                          has_pdu_session(pdu_session_id_t pdu_session_id) const;
  bool                          has_qos_flow(pdu_session_id_t psi, qos_flow_id_t qfi) const;
  size_t                        get_nof_drbs() const;
  size_t                        get_nof_pdu_sessions() const;
  size_t                        get_nof_qos_flows(pdu_session_id_t psi) const;
  size_t                        get_total_nof_qos_flows() const;
  size_t                        get_nof_used_drb_ids() const;
  std::vector<pdu_session_id_t> get_pdu_sessions() const;
  std::vector<drb_id_t>         get_drbs() const;

  up_context get_up_context() const;
  bool       set_up_context(const up_context& ctx, const rrc_ue_capabilities_t& capabilities);

  /// Checks imported resources against UE capabilities and configured limits without changing the current context.
  /// Returns false if a RedCap DRB count or PDCP SN length is unsupported.
  bool validate_context(const up_context& ctx, const rrc_ue_capabilities_t& capabilities) const;

  const std::map<pdu_session_id_t, up_pdu_session_context>& get_pdu_sessions_map() const;

private:
  size_t get_nof_stale_drb_ids() const;
  size_t get_nof_available_drb_ids() const;

  up_resource_manager_cfg cfg;

  up_context context; // The currently active state.

  ocudulog::basic_logger& logger;
};

} // namespace ocudu::ocucp

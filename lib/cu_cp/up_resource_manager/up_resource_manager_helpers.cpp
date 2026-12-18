// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "up_resource_manager_helpers.h"

using namespace ocudu;
using namespace ocucp;

/// Verifies if any of the PDU sessions to be setup/modified already contains a DRB with the given ID.
static bool contains_drb(const up_config_update& config_update, drb_id_t drb_id)
{
  for (const auto& setup_item : config_update.pdu_sessions_to_setup_list) {
    for (const auto& drb_item : setup_item.second.drb_to_add) {
      if (drb_item.first == drb_id) {
        return true;
      }
    }
  }

  for (const auto& modify_item : config_update.pdu_sessions_to_modify_list) {
    for (const auto& drb_item : modify_item.second.drb_to_add) {
      if (drb_item.first == drb_id) {
        return true;
      }
    }
  }
  return false;
}

static bool contains_drb(const up_context& context, drb_id_t new_drb_id)
{
  for (const auto& drb : context.drb_map) {
    if (drb.first == new_drb_id) {
      return true;
    }
  }
  return false;
}

static bool contains_drb(const up_pdu_session_context_update& new_session_context, drb_id_t new_drb_id)
{
  return (new_session_context.drb_to_add.find(new_drb_id) != new_session_context.drb_to_add.end());
}

static bool is_drb_id_free(const up_context&                    context,
                           const up_config_update&              config_update,
                           const up_pdu_session_context_update& new_session_context,
                           drb_id_t                             drb_id)
{
  return !contains_drb(context, drb_id) && !contains_drb(config_update, drb_id) &&
         !contains_drb(new_session_context, drb_id) && !context.used_drb_ids[get_used_drb_index(drb_id)];
}

uint8_t ocudu::ocucp::get_max_nof_drbs(const up_resource_manager_cfg& cfg, const rrc_ue_capabilities_t& capabilities)
{
  return capabilities.redcap.has_value()
             ? std::min<uint8_t>(cfg.max_nof_drbs_per_ue, capabilities.redcap->support_of_16_drb ? 16 : 8)
             : cfg.max_nof_drbs_per_ue;
}

drb_id_t ocudu::ocucp::allocate_drb_id(const up_pdu_session_context_update& new_session_context,
                                       const up_context&                    context,
                                       const up_config_update&              config_update,
                                       uint8_t                              max_nof_drbs_per_ue,
                                       const ocudulog::basic_logger&        logger,
                                       std::optional<drb_id_t>              preferred_drb_id)
{
  size_t nof_drbs = context.drb_map.size() + new_session_context.drb_to_add.size();
  for (const auto& session : config_update.pdu_sessions_to_setup_list) {
    nof_drbs += session.second.drb_to_add.size();
  }
  // Modified sessions consume additional capacity only for newly added DRBs.
  for (const auto& session : config_update.pdu_sessions_to_modify_list) {
    nof_drbs += session.second.drb_to_add.size();
  }
  if (nof_drbs >= max_nof_drbs_per_ue) {
    logger.warning("DRB creation failed: effective DRB limit ({}) reached, including pending allocations",
                   max_nof_drbs_per_ue);
    return drb_id_t::invalid;
  }

  // Prefer reusing the DRB ID the source RAN node used for this QoS flow, if it's still free here. This keeps DRB
  // numbering consistent with the source whenever admission allows it, which downstream DRB-ID-keyed procedures
  // (e.g. SN/RAN Status Transfer, TS 38.300 Section 9.2.3.2.3) rely on to correlate the right bearer.
  if (preferred_drb_id.has_value() && preferred_drb_id.value() != drb_id_t::invalid &&
      is_drb_id_free(context, config_update, new_session_context, preferred_drb_id.value())) {
    return preferred_drb_id.value();
  }

  drb_id_t new_drb_id = drb_id_t::drb1;
  // The new DRB ID must not be allocated already.
  while (!is_drb_id_free(context, config_update, new_session_context, new_drb_id)) {
    // Try next.
    new_drb_id = uint_to_drb_id(to_underlying(new_drb_id) + 1);

    // Scanned all DRB IDs, none is available.
    if (new_drb_id == drb_id_t::invalid) {
      break;
    }
  }

  return new_drb_id;
}

bool ocudu::ocucp::is_valid(five_qi_t five_qi, const up_resource_manager_cfg& cfg, const ocudulog::basic_logger& logger)
{
  if (cfg.five_qi_config.find(five_qi) == cfg.five_qi_config.end()) {
    logger.warning("No config for {} present", five_qi);
    logger.warning("Currently configured 5QIs:");
    for (const auto& qos : cfg.five_qi_config) {
      logger.warning(" - {}: {}", qos.first, qos.second.pdcp);
    }
    return false;
  }
  return true;
}

bool ocudu::ocucp::is_valid(const slotted_id_vector<pdu_session_id_t, cu_cp_pdu_session_res_setup_item>& setup_items,
                            const up_context&                                                            context,
                            const up_resource_manager_cfg&                                               cfg,
                            const ocudulog::basic_logger&                                                logger)
{
  // Reject empty setup requests.
  if (setup_items.empty()) {
    logger.warning("Received empty setup list");
    return false;
  }

  // Reject request if PDU session with same ID already exists.
  for (const auto& pdu_session : setup_items) {
    if (context.pdu_sessions.find(pdu_session.pdu_session_id) != context.pdu_sessions.end()) {
      logger.info("PDU session ID {} already exists", pdu_session.pdu_session_id);
      return false;
    }

    // Reject request if OoS flow requirements can't be met.
    for (const auto& qos_flow : pdu_session.qos_flow_setup_request_items) {
      if (get_five_qi(qos_flow, cfg, logger) == five_qi_t::invalid) {
        logger.warning("Configuration for {} can't be derived", qos_flow.qos_flow_id);
        return false;
      }
    }
  }

  return true;
}

/// \brief Validates an incoming PDU session modify request.
bool ocudu::ocucp::is_valid(const ngap_pdu_session_resource_modify_request& pdu,
                            const up_context&                               context,
                            const up_resource_manager_cfg&                  cfg,
                            const ocudulog::basic_logger&                   logger)
{
  // Reject empty modification requests.
  if (pdu.pdu_session_res_modify_items.empty()) {
    return false;
  }

  // Iterate over all modification items.
  for (const auto& pdu_session : pdu.pdu_session_res_modify_items) {
    // Reject request if PDU session with same ID does not already exists.
    if (context.pdu_sessions.find(pdu_session.pdu_session_id) == context.pdu_sessions.end()) {
      logger.warning("Can't modify PDU session ID {} - session doesn't exist", pdu_session.pdu_session_id);
      return false;
    }

    // Reject request if QoS flow requirements can't be met.
    for (const auto& qos_flow : pdu_session.transfer.qos_flow_add_or_modify_request_list) {
      if (get_five_qi(qos_flow, cfg, logger) == five_qi_t::invalid) {
        logger.warning("QoS flow configuration for {} can't be derived", qos_flow.qos_flow_id);
        return false;
      }
    }

    // Reject request if a QoS flow to remove is not mapped on a DRB of this PDU session.
    const up_pdu_session_context& session_ctxt    = context.pdu_sessions.at(pdu_session.pdu_session_id);
    const auto&                   flows_to_remove = pdu_session.transfer.qos_flow_to_release_list;
    for (const auto& qos_flow : flows_to_remove) {
      auto flow_it = context.qos_flow_map.find(qos_flow.qos_flow_id);
      auto drb_it =
          flow_it != context.qos_flow_map.end() ? session_ctxt.drbs.find(flow_it->second) : session_ctxt.drbs.end();
      if (drb_it == session_ctxt.drbs.end() or
          drb_it->second.qos_flows.find(qos_flow.qos_flow_id) == drb_it->second.qos_flows.end()) {
        logger.warning("{} doesn't exist in {}", qos_flow.qos_flow_id, pdu_session.pdu_session_id);
        return false;
      }
    }

    // Reject request if it removes all existing QoS flows of the PDU session.
    size_t nof_session_flows = 0;
    for (const auto& [drb_id, drb] : session_ctxt.drbs) {
      nof_session_flows += drb.qos_flows.size();
    }
    if (flows_to_remove.size() >= nof_session_flows) {
      logger.warning("Modification request tries to remove {} from {} existing QoS flows of {}",
                     flows_to_remove.size(),
                     nof_session_flows,
                     pdu_session.pdu_session_id);
      return false;
    }
  }

  return true;
}

/// \brief Validates an incoming PDU session release command.
bool ocudu::ocucp::is_valid(const ngap_pdu_session_resource_release_command& pdu,
                            const up_context&                                context,
                            const up_resource_manager_cfg&                   cfg,
                            const ocudulog::basic_logger&                    logger)
{
  // Reject empty release requests.
  if (pdu.pdu_session_res_to_release_list_rel_cmd.empty()) {
    return false;
  }

  // Iterate over all release items.
  for (const auto& pdu_session : pdu.pdu_session_res_to_release_list_rel_cmd) {
    // Reject request if PDU session with same ID does not exist.
    if (context.pdu_sessions.find(pdu_session.pdu_session_id) == context.pdu_sessions.end()) {
      logger.warning("Can't release PDU session ID {} - session doesn't exist", pdu_session.pdu_session_id);
      return false;
    }
  }

  return true;
}

/// \brief Allocates a QoS flow to a new DRB. Inserts it in PDU session object.
static drb_id_t allocate_qos_flow(up_pdu_session_context_update&     new_session_context,
                                  const qos_flow_setup_request_item& qos_flow,
                                  const up_config_update&            config_update,
                                  const up_context&                  full_context,
                                  const up_resource_manager_cfg&     cfg,
                                  const rrc_ue_capabilities_t&       capabilities,
                                  const ocudulog::basic_logger&      logger,
                                  const up_old_drb_context*          source_drb = nullptr)
{
  five_qi_t five_qi = get_five_qi(qos_flow, cfg, logger);
  ocudu_assert(five_qi != five_qi_t::invalid, "5QI cannot be invalid.");

  const uint8_t max_nof_drbs     = get_max_nof_drbs(cfg, capabilities);
  const auto    preferred_drb_id = source_drb != nullptr ? std::optional<drb_id_t>{source_drb->drb_id} : std::nullopt;

  drb_id_t drb_id =
      allocate_drb_id(new_session_context, full_context, config_update, max_nof_drbs, logger, preferred_drb_id);
  if (drb_id == drb_id_t::invalid) {
    logger.warning("No more DRBs available");
    return drb_id;
  }

  up_drb_context drb_ctx;
  drb_ctx.drb_id                  = drb_id;
  drb_ctx.pdu_session_id          = new_session_context.id;
  drb_ctx.default_drb             = full_context.drb_map.empty(); // make first DRB the default
  drb_ctx.source_drb_id_confirmed = preferred_drb_id.has_value() && drb_id == preferred_drb_id.value();

  // Fill QoS (TODO: derive QoS params correctly).
  // As we currently map QoS flows to DRBs in a 1:1 manner, we can use the same values for both.
  drb_ctx.qos_params = qos_flow.qos_flow_level_qos_params;

  // Add flow.
  up_qos_flow_context flow_ctx;
  flow_ctx.qfi        = qos_flow.qos_flow_id;
  flow_ctx.qos_params = qos_flow.qos_flow_level_qos_params;
  drb_ctx.qos_flows.emplace(flow_ctx.qfi, flow_ctx);

  // Set PDCP/SDAP config.
  drb_ctx.pdcp_cfg = set_rrc_pdcp_config(five_qi,
                                         cfg,
                                         new_session_context.integrity_protection_result,
                                         new_session_context.confidentiality_protection_result);
  if (capabilities.redcap.has_value() and not capabilities.redcap->pdcp_long_sn_supported) {
    drb_ctx.pdcp_cfg.tx.sn_size = pdcp_sn_size::size12bits;
    drb_ctx.pdcp_cfg.rx.sn_size = pdcp_sn_size::size12bits;
  }
  if (drb_ctx.source_drb_id_confirmed) {
    // An existing source bearer retains its SN lengths even when the target has different QoS defaults.
    drb_ctx.pdcp_cfg.tx.sn_size = source_drb->pdcp_sn_size_dl.value_or(drb_ctx.pdcp_cfg.tx.sn_size);
    drb_ctx.pdcp_cfg.rx.sn_size = source_drb->pdcp_sn_size_ul.value_or(drb_ctx.pdcp_cfg.rx.sn_size);
    if (capabilities.redcap.has_value() and not capabilities.redcap->pdcp_long_sn_supported and
        (drb_ctx.pdcp_cfg.tx.sn_size != pdcp_sn_size::size12bits or
         drb_ctx.pdcp_cfg.rx.sn_size != pdcp_sn_size::size12bits)) {
      logger.warning("Cannot allocate {}: source PDCP SN lengths exceed the UE capabilities", qos_flow.qos_flow_id);
      return drb_id_t::invalid;
    }
  }
  drb_ctx.sdap_cfg = set_rrc_sdap_config(drb_ctx);
  drb_ctx.rlc_mod  = (drb_ctx.pdcp_cfg.rlc_mode == pdcp_rlc_mode::am) ? rlc_mode::am : rlc_mode::um_bidir;

  // Add new DRB to list.
  new_session_context.drb_to_add.emplace(drb_id, drb_ctx);

  return drb_id;
}

/// \brief Modifies a QoS flow for an existing DRB. Inserts it in PDU session object.
static drb_id_t modify_qos_flow(up_pdu_session_context_update&     new_session_context,
                                const qos_flow_setup_request_item& qos_flow,
                                const up_config_update&            config_update,
                                const up_context&                  full_context,
                                const up_resource_manager_cfg&     cfg,
                                const ocudulog::basic_logger&      logger)
{
  // Note: We map QoS flows to DRBs in a 1:1 manner meaning that each flow gets it's own DRB.
  // potential optimization to support more QoS flows is to map non-GPB flows onto existing DRBs.
  const auto session = full_context.pdu_sessions.find(new_session_context.id);
  if (session == full_context.pdu_sessions.end()) {
    logger.warning("Can't modify QoS flow: PDU session does not exist");
    return drb_id_t::invalid;
  }
  const auto previous_drb =
      std::find_if(session->second.drbs.begin(), session->second.drbs.end(), [&qos_flow](const auto& drb) {
        return drb.second.qos_flows.find(qos_flow.qos_flow_id) != drb.second.qos_flows.end();
      });
  if (previous_drb == session->second.drbs.end()) {
    logger.warning("Can't modify {}: no matching bearer in the PDU session", qos_flow.qos_flow_id);
    return drb_id_t::invalid;
  }
  drb_id_t drb_id = previous_drb->first;

  up_drb_context drb_ctx;
  drb_ctx.drb_id         = drb_id;
  drb_ctx.pdu_session_id = new_session_context.id;
  drb_ctx.qos_params     = qos_flow.qos_flow_level_qos_params;

  // Add flow.
  up_qos_flow_context flow_ctx;
  flow_ctx.qfi        = qos_flow.qos_flow_id;
  flow_ctx.qos_params = qos_flow.qos_flow_level_qos_params;
  drb_ctx.qos_flows.emplace(flow_ctx.qfi, flow_ctx);

  // Set PDCP/SDAP config.
  drb_ctx.pdcp_cfg = set_rrc_pdcp_config(qos_flow.qos_flow_level_qos_params.qos_desc.get_5qi(),
                                         cfg,
                                         new_session_context.integrity_protection_result,
                                         new_session_context.confidentiality_protection_result);
  drb_ctx.sdap_cfg = set_rrc_sdap_config(drb_ctx);
  drb_ctx.rlc_mod  = (drb_ctx.pdcp_cfg.rlc_mode == pdcp_rlc_mode::am) ? rlc_mode::am : rlc_mode::um_bidir;

  // An existing bearer keeps its sequence-number lengths across QoS changes.
  const auto& previous_pdcp   = previous_drb->second.pdcp_cfg;
  drb_ctx.pdcp_cfg.tx.sn_size = previous_pdcp.tx.sn_size;
  drb_ctx.pdcp_cfg.rx.sn_size = previous_pdcp.rx.sn_size;

  // Add modified DRB to list.
  new_session_context.drb_to_modify.emplace(drb_id, drb_ctx);

  return drb_id;
}

up_config_update
ocudu::ocucp::calculate_update(const slotted_id_vector<pdu_session_id_t, cu_cp_pdu_session_res_setup_item>& setup_items,
                               const up_context&                                                            context,
                               const up_resource_manager_cfg&                                               cfg,
                               const rrc_ue_capabilities_t&  capabilities,
                               const ocudulog::basic_logger& logger,
                               const up_old_drb_association& old_drb_association)
{
  up_config_update config;

  config.initial_context_creation = context.pdu_sessions.empty();

  // Look for existing DRB using the same FiveQI (does it need to be the same PDU session?).
  for (const auto& pdu_session : setup_items) {
    ocudu_assert(context.pdu_sessions.find(pdu_session.pdu_session_id) == context.pdu_sessions.end(),
                 "PDU session already exists");
    // Create new PDU session context.
    up_pdu_session_context_update new_ctxt(
        pdu_session.pdu_session_id, pdu_session.pdu_session_type, pdu_session.ul_ngu_up_tnl_info);

    auto old_drb_association_it = old_drb_association.find(pdu_session.pdu_session_id);
    const std::map<qos_flow_id_t, up_old_drb_context>* old_flow_to_drb_id =
        old_drb_association_it != old_drb_association.end() ? &old_drb_association_it->second : nullptr;

    for (const auto& flow_item : pdu_session.qos_flow_setup_request_items) {
      const up_old_drb_context* source_drb = nullptr;
      if (old_flow_to_drb_id != nullptr) {
        auto old_drb_id_it = old_flow_to_drb_id->find(flow_item.qos_flow_id);
        if (old_drb_id_it != old_flow_to_drb_id->end()) {
          source_drb = &old_drb_id_it->second;
        }
      }

      auto drb_id = allocate_qos_flow(new_ctxt, flow_item, config, context, cfg, capabilities, logger, source_drb);
      if (drb_id == drb_id_t::invalid) {
        logger.warning("Couldn't allocate {}", flow_item.qos_flow_id);
        continue;
      }
      // S-NSSAI
      new_ctxt.drb_to_add.at(drb_id).s_nssai = pdu_session.s_nssai;
      logger.debug("Allocated {} to {} with {}",
                   flow_item.qos_flow_id,
                   drb_id,
                   new_ctxt.drb_to_add.at(drb_id).qos_params.qos_desc.get_5qi());
    }
    if (!new_ctxt.drb_to_add.empty()) {
      config.pdu_sessions_to_setup_list.emplace(new_ctxt.id, new_ctxt);
    }
  }

  return config;
}

/// \brief Determines the 5QI to use for QoS flow.
five_qi_t ocudu::ocucp::get_five_qi(const ngap_qos_flow_add_or_mod_item& qos_flow,
                                    const up_resource_manager_cfg&       cfg,
                                    const ocudulog::basic_logger&        logger)
{
  five_qi_t   five_qi    = five_qi_t::invalid;
  const auto& qos_params = qos_flow.qos_flow_level_qos_params;

  five_qi = qos_params.qos_desc.get_5qi();
  if (five_qi == five_qi_t::invalid) {
    logger.warning("Dynamic 5QI without 5QI not supported");
    return five_qi_t::invalid;
  }

  // Check if we have a valid config for the selected 5QI.
  if (!is_valid(five_qi, cfg, logger)) {
    logger.warning("No valid config for {}", five_qi);
    return five_qi_t::invalid;
  }

  return five_qi;
}

up_config_update ocudu::ocucp::calculate_update(const ngap_pdu_session_resource_modify_request& pdu,
                                                const up_context&                               context,
                                                const up_resource_manager_cfg&                  cfg,
                                                const rrc_ue_capabilities_t&                    capabilities,
                                                const ocudulog::basic_logger&                   logger)
{
  up_config_update update;
  update.initial_context_creation = false;

  for (const auto& modify_item : pdu.pdu_session_res_modify_items) {
    ocudu_assert(context.pdu_sessions.find(modify_item.pdu_session_id) != context.pdu_sessions.end(),
                 "PDU session does not exist.");

    const up_pdu_session_context& old_ctxt = context.pdu_sessions.at(modify_item.pdu_session_id);
    up_pdu_session_context_update ctxt_update(modify_item.pdu_session_id,
                                              context.pdu_sessions.at(modify_item.pdu_session_id).type,
                                              context.pdu_sessions.at(modify_item.pdu_session_id).ul_ngu_up_tnl_info);

    ctxt_update.integrity_protection_result       = old_ctxt.integrity_protection_result;
    ctxt_update.confidentiality_protection_result = old_ctxt.confidentiality_protection_result;

    for (const auto& flow_item : modify_item.transfer.qos_flow_add_or_modify_request_list) {
      // If QoS flow already exists, modify it.
      if (context.qos_flow_map.find(flow_item.qos_flow_id) != context.qos_flow_map.end()) {
        auto drb_id = modify_qos_flow(ctxt_update, flow_item, update, context, cfg, logger);
        if (drb_id == drb_id_t::invalid) {
          logger.warning("Couldn't modify {}", flow_item.qos_flow_id);
          update.pdu_sessions_failed_to_modify_list.push_back(modify_item.pdu_session_id);
        } else {
          ocudu_assert(context.drb_map.find(drb_id) != context.drb_map.end() ||
                           ctxt_update.drb_to_modify.find(drb_id) != ctxt_update.drb_to_modify.end(),
                       "{} has to exist in current PDU session context or in context update",
                       drb_id);
          logger.debug("Modified {} on {}", flow_item.qos_flow_id, drb_id);
        }
      } else {
        auto drb_id = allocate_qos_flow(ctxt_update, flow_item, update, context, cfg, capabilities, logger);
        if (drb_id == drb_id_t::invalid) {
          logger.warning("Couldn't allocate {}", flow_item.qos_flow_id);
          update.pdu_sessions_failed_to_modify_list.push_back(modify_item.pdu_session_id);
        } else {
          ocudu_assert(context.drb_map.find(drb_id) != context.drb_map.end() ||
                           ctxt_update.drb_to_add.find(drb_id) != ctxt_update.drb_to_add.end(),
                       "{} has to exist in current PDU session context or in context update",
                       drb_id);
          logger.debug("Allocated {} to {}", flow_item.qos_flow_id, drb_id);
        }
      }
    }

    for (const auto& flow_item : modify_item.transfer.qos_flow_to_release_list) {
      auto drb_id = context.qos_flow_map.at(flow_item.qos_flow_id);
      logger.debug("Releasing {} on {}", flow_item.qos_flow_id, drb_id);

      // Release DRB if this is the only flow mapped to it.
      const auto& pdu_session_ctxt = context.pdu_sessions.at(modify_item.pdu_session_id);
      ocudu_assert(pdu_session_ctxt.drbs.at(drb_id).qos_flows.find(flow_item.qos_flow_id) !=
                       pdu_session_ctxt.drbs.at(drb_id).qos_flows.end(),
                   "{} not mapped on {}",
                   flow_item.qos_flow_id,
                   drb_id);
      if (pdu_session_ctxt.drbs.at(drb_id).qos_flows.size() == 1) {
        // Flow is the only active flow on this DRB - release it.
        logger.debug("Releasing {}", drb_id);
        ctxt_update.drb_to_remove.push_back(drb_id);
      }
    }

    update.pdu_sessions_to_modify_list.emplace(ctxt_update.id, ctxt_update);
  }

  return update;
}

up_config_update ocudu::ocucp::calculate_update(const ngap_pdu_session_resource_release_command& pdu,
                                                const up_context&                                context,
                                                const up_resource_manager_cfg&                   cfg,
                                                const ocudulog::basic_logger&                    logger)
{
  up_config_update update;

  for (const auto& release_item : pdu.pdu_session_res_to_release_list_rel_cmd) {
    // Release all DRBs.
    const auto& session_context = context.pdu_sessions.at(release_item.pdu_session_id);
    for (const auto& drb : session_context.drbs) {
      logger.debug("Removing {}", drb.first);
      update.drb_to_remove_list.push_back(drb.first);
    }
    update.pdu_sessions_to_remove_list.push_back(release_item.pdu_session_id);
  }

  return update;
}

sdap_config_t ocudu::ocucp::set_rrc_sdap_config(const up_drb_context& context)
{
  sdap_config_t sdap_cfg;
  sdap_cfg.pdu_session = context.pdu_session_id;
  sdap_cfg.default_drb = context.default_drb;
  sdap_cfg.sdap_hdr_dl = sdap_hdr_dl_cfg::absent;
  sdap_cfg.sdap_hdr_ul = sdap_hdr_ul_cfg::absent;
  for (const auto& qos_flow : context.qos_flows) {
    sdap_cfg.mapped_qos_flows_to_add.push_back(qos_flow.first);
  }
  return sdap_cfg;
}

pdcp_config ocudu::ocucp::set_rrc_pdcp_config(five_qi_t                           five_qi,
                                              const up_resource_manager_cfg&      cfg,
                                              integrity_protection_result_t       integrity,
                                              confidentiality_protection_result_t ciphering)
{
  ocudu_assert(cfg.five_qi_config.find(five_qi) != cfg.five_qi_config.end(),
               "Could not find PDCP configuration. 5QI {}",
               five_qi);

  pdcp_config pdcp_cfg                   = cfg.five_qi_config.at(five_qi).pdcp;
  pdcp_cfg.integrity_protection_required = (integrity == integrity_protection_result_t::performed);
  pdcp_cfg.ciphering_required            = (ciphering == confidentiality_protection_result_t::performed);

  return pdcp_cfg;
}

up_config_update ocudu::ocucp::to_config_update(const up_context& old_context)
{
  up_config_update config;

  for (const auto& pdu_session : old_context.pdu_sessions) {
    // Create new PDU session context.
    up_pdu_session_context_update new_ctxt(
        pdu_session.first, pdu_session.second.type, pdu_session.second.ul_ngu_up_tnl_info);
    for (const auto& drb : pdu_session.second.drbs) {
      // Add all existing DRBs.
      new_ctxt.drb_to_add.emplace(drb.first, drb.second);
    }
    config.pdu_sessions_to_setup_list.emplace(new_ctxt.id, new_ctxt);
  }

  return config;
}

unsigned ocudu::ocucp::get_used_drb_index(drb_id_t drb_id)
{
  unsigned index = to_underlying(drb_id) - 1;
  ocudu_assert(index < MAX_NOF_DRBS, "Invalid DRB ID when checking if DRB ID was already used");
  return index;
}

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ue_configuration_procedure.h"
#include "../converters/asn1_cell_group_release_helpers.h"
#include "../converters/asn1_rrc_config_helpers.h"
#include "../converters/rlc_config_helpers.h"
#include "../converters/scheduler_configuration_helpers.h"
#include "ocudu/adt/format.h"
#include "ocudu/mac/mac_ue_configurator.h"
#include "ocudu/rlc/rlc_factory.h"
#include <algorithm>

using namespace ocudu;
using namespace odu;

ue_configuration_procedure::ue_configuration_procedure(const f1ap_ue_context_update_request& request_,
                                                       du_ue_manager_repository&             ue_mng_,
                                                       const du_cell_manager&                cell_mng_,
                                                       const du_manager_params&              du_params_,
                                                       const du_manager_mem_resources&       du_mem_resources_) :
  request(request_),
  ue_mng(ue_mng_),
  cell_mng(cell_mng_),
  du_params(du_params_),
  du_mem_resources(du_mem_resources_),
  ue(ue_mng.find_ue(request.ue_index)),
  proc_logger(logger, name(), request.ue_index, ue != nullptr ? ue->rnti : rnti_t::INVALID_RNTI)
{
  ocudu_assert(ue != nullptr, "ueId={} not found", request.ue_index);
}

void ue_configuration_procedure::operator()(coro_context<async_task<f1ap_ue_context_update_response>>& ctx)
{
  CORO_BEGIN(ctx);

  proc_logger.log_proc_started();

  // > Flush any buffering F1-U bearers when HO is finalized.
  // > We do this before checking for changes in the config, as the RRC reconfiguration complete indicator
  // > may not change the configuration.
  if (request.rrc_recfg_complete_ind) {
    handle_rrc_reconfiguration_complete_ind();
  }

  if (not changed_detected()) {
    // Nothing to do (e.g. No SCells, DRBs or SRBs to setup or release)
    proc_logger.log_proc_completed();
    CORO_EARLY_RETURN(request.gnb_du_cfg_query ? make_ue_config_query_response() : make_empty_ue_config_response());
  }

  // > A failure reported to the CU means that none of the requested modifications was performed (TS 38.473 section
  // 8.3.4.3), so the request is checked before the UE is changed.
  if (not validate_request()) {
    CORO_EARLY_RETURN(make_ue_config_failure());
  }

  prev_ue_res_cfg = ue->resources.value();
  ue_res_cfg_resp = ue->resources.update(
      ue->pcell_index, request, ue->reestablished_cfg_pending.get(), ue->reestablished_ue_caps_summary.get());
  if (ue_res_cfg_resp.failed()) {
    proc_logger.log_proc_failure("Failed to allocate DU UE resources. Cause: {}",
                                 ue_res_cfg_resp.procedure_error.error());
    CORO_EARLY_RETURN(make_ue_config_failure());
  }

  // > The CHO state changes only once the resource update, the last step that can fail without releasing the UE,
  // succeeded.
  handle_conditional_mobility_request();

  // > Stop traffic in the DRBs that need to be removed.
  CORO_AWAIT(stop_drbs_to_rem());

  // > Update DU UE bearers.
  update_ue_context();

  // > Update MAC bearers.
  CORO_AWAIT_VALUE(mac_res, update_mac_and_sched(ue_res_cfg_resp.cs_rnti_requested));

  // > Store CS-RNTI allocated by MAC back into the UE resource configuration, so that it is included in the
  // > RRC cellGroupConfig sent to the CU in the F1AP response.
  if (mac_res.result) {
    if (mac_res.cs_rnti_allocated.has_value()) {
      ue->resources.set_cs_rnti(mac_res.cs_rnti_allocated.value());
    } else {
      ue->resources.clear_cs_rnti();
    }
  }

  // > Destroy old DU UE bearers that are now detached from remaining layers.
  clear_old_ue_context();

  if (not mac_res.result) {
    proc_logger.log_proc_failure("Failed to reconfigure the UE in the MAC");
    // The UE bearers no longer match the configuration the UE has, so the UE context is released.
    CORO_EARLY_RETURN(make_ue_config_failure(/*ue_release_required=*/true));
  }

  proc_logger.log_proc_completed();

  CORO_RETURN(make_ue_config_response());
}

async_task<void> ue_configuration_procedure::stop_drbs_to_rem()
{
  // Request traffic to stop for DRBs that are going to be removed.
  return ue->handle_drb_stop_request(request.drbs_to_rem);
}

void ue_configuration_procedure::update_ue_context()
{
  // > Create DU UE SRB objects.
  for (const auto& srb_cfg : ue->resources->srbs) {
    srb_id_t srbid = srb_cfg.srb_id;
    if (ue->bearers.srbs().contains(srbid)) {
      // >> In case the SRB already exists, we ignore the request for its reconfiguration.
      continue;
    }
    srbs_added.push_back(srbid);

    // >> Create SRB bearer.
    du_ue_srb& srb = ue->bearers.add_srb(srbid);

    // >> Create RLC SRB entity.
    srb.rlc_bearer = create_rlc_entity(make_rlc_entity_creation_message(du_params.ran.gnb_du_id,
                                                                        ue->ue_index,
                                                                        ue->pcell_index,
                                                                        srb,
                                                                        srb_cfg.rlc_cfg,
                                                                        du_params.services,
                                                                        ue->get_rlc_tx_rlf_notifier(),
                                                                        ue->get_rlc_rx_rlf_notifier(),
                                                                        du_params.rlc,
                                                                        du_mem_resources.rlc));
  }

  // > Create F1-C bearers.
  f1ap_ue_configuration_request req{};
  req.ue_index = ue->ue_index;
  for (const srb_id_t srb_id : srbs_added) {
    du_ue_srb& bearer = ue->bearers.srbs()[srb_id];
    req.f1c_bearers_to_add.emplace_back();
    req.f1c_bearers_to_add.back().srb_id          = srb_id;
    req.f1c_bearers_to_add.back().rx_sdu_notifier = &bearer.connector.f1c_rx_sdu_notif;
  }
  f1ap_ue_configuration_response resp = du_params.f1ap.ue_mng.handle_ue_configuration_request(req);

  // > Connect newly created F1-C bearers with RLC SRBs, and RLC SRBs with MAC logical channel notifiers.
  for (f1c_bearer_addmodded& bearer_added : resp.f1c_bearers_added) {
    du_ue_srb& srb = ue->bearers.srbs()[bearer_added.srb_id];
    srb.connector.connect(
        req.ue_index, bearer_added.srb_id, *bearer_added.bearer, *srb.rlc_bearer, du_params.rlc.mac_ue_info_handler);
  }

  // > Move DU UE DRBs to be removed out of the UE bearer manager.
  // Note: This DRB pointer will remain valid and accessible from other layers until we update the latter.
  for (const drb_id_t& drb_to_rem : request.drbs_to_rem) {
    if (ue->bearers.drbs().count(drb_to_rem) == 0) {
      proc_logger.log_proc_warning("Failed to release {}. Cause: DRB entity does not exist", drb_to_rem);
      continue;
    }
    drbs_to_rem.push_back(ue->bearers.remove_drb(drb_to_rem));
  }

  // > Create new DU UE DRB objects.
  auto& failed_drbs = ue_res_cfg_resp.failed_drbs;
  for (const f1ap_drb_to_setup& drbtoadd : request.drbs_to_setup) {
    if (std::find(failed_drbs.begin(), failed_drbs.end(), drbtoadd.drb_id) != failed_drbs.end()) {
      // >> In case it was not possible to setup DRB in the UE resources, we continue to the next DRB.
      continue;
    }
    if (ue->bearers.drbs().count(drbtoadd.drb_id) > 0) {
      proc_logger.log_proc_warning("Failed to setup {}. Cause: DRB setup for an already existing DRB.",
                                   drbtoadd.drb_id);
      failed_drbs.push_back(drbtoadd.drb_id);
      continue;
    }

    // Find the configurations for this DRB.
    const du_ue_drb_config& drb_cfg = ue->resources->drbs[drbtoadd.drb_id];

    // Create DU DRB instance.
    std::unique_ptr<du_ue_drb> drb = create_drb(drb_creation_info{ue->ue_index,
                                                                  ue->pcell_index,
                                                                  drbtoadd.drb_id,
                                                                  drb_cfg.lcid,
                                                                  drb_cfg.s_nssai,
                                                                  drb_cfg.qos.qos_desc.get_5qi(),
                                                                  drb_cfg.rlc_cfg,
                                                                  drb_cfg.f1u,
                                                                  not request.ho_prep_info.empty(),
                                                                  drbtoadd.uluptnl_info_list,
                                                                  ue_mng.get_f1u_teid_pool(),
                                                                  du_params,
                                                                  du_mem_resources,
                                                                  ue->get_rlc_tx_rlf_notifier(),
                                                                  ue->get_rlc_rx_rlf_notifier()});
    if (drb == nullptr) {
      failed_drbs.push_back(drbtoadd.drb_id);
      proc_logger.log_proc_warning("Failed to create {}. Cause: Failed to allocate DU UE resources.", drbtoadd.drb_id);
      continue;
    }
    ue->bearers.add_drb(std::move(drb));
  }

  // > Modify existing UE DRBs.
  for (const f1ap_drb_to_modify& drbtomod : request.drbs_to_mod) {
    if (std::find(failed_drbs.begin(), failed_drbs.end(), drbtomod.drb_id) != failed_drbs.end()) {
      // >> Failed to modify DRB, continue to next DRB.
      continue;
    }

    // Find the RLC configuration for this DRB.
    const du_ue_drb_config& drb_cfg = ue->resources->drbs[drbtomod.drb_id];

    auto drb_it = ue->bearers.drbs().find(drbtomod.drb_id);
    if (drb_it == ue->bearers.drbs().end()) {
      // >> It's a DRB modification after RRC Reestablishment. We need to create a new DRB instance.

      // Create DU DRB instance.
      std::unique_ptr<du_ue_drb> drb = create_drb(drb_creation_info{ue->ue_index,
                                                                    ue->pcell_index,
                                                                    drbtomod.drb_id,
                                                                    drb_cfg.lcid,
                                                                    drb_cfg.s_nssai,
                                                                    drb_cfg.qos.qos_desc.get_5qi(),
                                                                    drb_cfg.rlc_cfg,
                                                                    drb_cfg.f1u,
                                                                    false,
                                                                    drbtomod.uluptnl_info_list,
                                                                    ue_mng.get_f1u_teid_pool(),
                                                                    du_params,
                                                                    du_mem_resources,
                                                                    ue->get_rlc_tx_rlf_notifier(),
                                                                    ue->get_rlc_rx_rlf_notifier()});
      if (drb == nullptr) {
        proc_logger.log_proc_warning("Failed to create {}. Cause: Failed to allocate DU UE resources.",
                                     drbtomod.drb_id);
        failed_drbs.push_back(drbtomod.drb_id);
        continue;
      }
      ue->bearers.add_drb(std::move(drb));
    } else {
      // TODO: Support existing DRB entity modifications.
    }
  }
}

void ue_configuration_procedure::clear_old_ue_context()
{
  if (not drbs_to_rem.empty()) {
    // Dispatch DRB context destruction to the respective UE executor.
    task_executor& exec = du_params.services.ue_execs.ctrl_executor(ue->ue_index);
    if (not exec.defer([drbs = std::move(drbs_to_rem)]() mutable { drbs.clear(); })) {
      logger.warning("ue={}: Could not dispatch DRB removal task to UE executor. Destroying it the main DU manager "
                     "execution context",
                     ue->ue_index);
    }
  }
}

async_task<mac_ue_reconfiguration_response> ue_configuration_procedure::update_mac_and_sched(bool cs_rnti_requested)
{
  // Create Request to MAC to reconfigure existing UE.
  mac_ue_reconfiguration_request mac_ue_reconf_req;
  mac_ue_reconf_req.ue_index           = request.ue_index;
  mac_ue_reconf_req.crnti              = ue->rnti;
  mac_ue_reconf_req.pcell_index        = ue->pcell_index;
  mac_ue_reconf_req.mac_cell_group_cfg = ue->resources->cell_group.mcg_cfg;
  mac_ue_reconf_req.phy_cell_group_cfg = ue->resources->cell_group.pcg_cfg;

  for (const srb_id_t srbid : srbs_added) {
    du_ue_srb& bearer = ue->bearers.srbs()[srbid];
    mac_ue_reconf_req.bearers_to_addmod.emplace_back();
    auto& lc_ch     = mac_ue_reconf_req.bearers_to_addmod.back();
    lc_ch.lcid      = bearer.lcid();
    lc_ch.ul_bearer = &bearer.connector.mac_rx_sdu_notifier;
    lc_ch.dl_bearer = &bearer.connector.mac_tx_sdu_notifier;
  }

  for (const std::unique_ptr<du_ue_drb>& drb : drbs_to_rem) {
    mac_ue_reconf_req.bearers_to_rem.push_back(drb->lcid);
  }

  for (const auto& drb : request.drbs_to_setup) {
    if (ue->bearers.drbs().count(drb.drb_id) == 0) {
      // The DRB failed to be setup. Carry on with other DRBs.
      continue;
    }
    du_ue_drb& bearer = *ue->bearers.drbs().at(drb.drb_id);
    mac_ue_reconf_req.bearers_to_addmod.emplace_back();
    auto& lc_ch     = mac_ue_reconf_req.bearers_to_addmod.back();
    lc_ch.lcid      = bearer.lcid;
    lc_ch.ul_bearer = &bearer.connector.mac_rx_sdu_notifier;
    lc_ch.dl_bearer = &bearer.connector.mac_tx_sdu_notifier;
  }
  auto& failed_drbs = ue_res_cfg_resp.failed_drbs;
  for (const auto& drb : request.drbs_to_mod) {
    if (std::find(failed_drbs.begin(), failed_drbs.end(), drb.drb_id) != failed_drbs.end()) {
      // The DRB failed to be modified. Carry on with other DRBs.
      continue;
    }
    du_ue_drb& bearer = *ue->bearers.drbs().at(drb.drb_id);
    mac_ue_reconf_req.bearers_to_addmod.emplace_back();
    auto& lc_ch     = mac_ue_reconf_req.bearers_to_addmod.back();
    lc_ch.lcid      = bearer.lcid;
    lc_ch.ul_bearer = &bearer.connector.mac_rx_sdu_notifier;
    lc_ch.dl_bearer = &bearer.connector.mac_tx_sdu_notifier;
  }

  // Create Scheduler UE Reconfig Request that will be embedded in the MAC configuration request.
  mac_ue_reconf_req.sched_cfg       = create_scheduler_ue_config_request(*ue, *ue->resources);
  mac_ue_reconf_req.sched_cfg.cause = ue->reestablished_cfg_pending != nullptr
                                          ? sched_ue_config_request::causes::rrc_reconf_after_reest
                                          : sched_ue_config_request::causes::other_rrc_proc;

  mac_ue_reconf_req.cs_rnti_requested = cs_rnti_requested;

  return du_params.mac.mgr.get_ue_configurator().handle_ue_reconfiguration_request(mac_ue_reconf_req);
}

f1ap_ue_context_update_response ue_configuration_procedure::make_ue_config_response()
{
  f1ap_ue_context_update_response resp;
  resp.result = true;

  // > Handle DRBs that were setup or failed to be setup.
  for (const f1ap_drb_to_setup& drb_req : request.drbs_to_setup) {
    if (ue->bearers.drbs().count(drb_req.drb_id) == 0) {
      resp.failed_drbs_setups.push_back({drb_req.drb_id, f1ap_cause_radio_network_t::no_radio_res_available});
      continue;
    }
    du_ue_drb& drb_added = *ue->bearers.drbs().at(drb_req.drb_id);

    resp.drbs_setup.emplace_back();
    f1ap_drb_setupmod& drb_setup = resp.drbs_setup.back();
    drb_setup.drb_id             = drb_added.drb_id;
    drb_setup.dluptnl_info_list  = drb_added.dluptnl_info_list;
  }

  // > Handle DRBs that were modified or failed to be modified.
  for (const f1ap_drb_to_modify& drb_req : request.drbs_to_mod) {
    if (ue->bearers.drbs().count(drb_req.drb_id) == 0) {
      resp.failed_drb_mods.push_back({drb_req.drb_id, f1ap_cause_radio_network_t::unknown_drb_id});
      continue;
    }
    du_ue_drb& drb_modified = *ue->bearers.drbs().at(drb_req.drb_id);

    resp.drbs_mod.emplace_back();
    f1ap_drb_setupmod& drb_mod = resp.drbs_mod.back();
    drb_mod.drb_id             = drb_modified.drb_id;
    drb_mod.dluptnl_info_list  = drb_modified.dluptnl_info_list;
    drb_mod.rlc_reestablished  = ue->reestablished_cfg_pending != nullptr;
  }

  // > Calculate ASN.1 CellGroupConfig to be sent in DU-to-CU container.
  ue->reestablished_ue_caps_summary = nullptr;
  asn1::rrc_nr::cell_group_cfg_s                asn1_cell_group;
  std::optional<asn1::rrc_nr::cell_group_cfg_s> src_cell_group;
  const cell_rrm_config&                        pcell_rrm = cell_mng.get_cell_rrm_cfg(ue->pcell_index);
  if (ue->reestablished_cfg_pending != nullptr) {
    // In case of reestablishment, we send the full configuration to the UE but without an SRB1 and with SRB2 and DRBs
    // set to "RLCReestablish".
    ue->reestablished_cfg_pending = nullptr;

    calculate_cell_group_config_diff(asn1_cell_group, du_ue_resource_config{}, ue->resources.value(), pcell_rrm);
    auto it = std::find_if(asn1_cell_group.rlc_bearer_to_add_mod_list.begin(),
                           asn1_cell_group.rlc_bearer_to_add_mod_list.end(),
                           [](const auto& b) { return b.lc_ch_id == LCID_SRB1; });
    if (it != asn1_cell_group.rlc_bearer_to_add_mod_list.end()) {
      asn1_cell_group.rlc_bearer_to_add_mod_list.erase(it);
    }
    for (auto& b : asn1_cell_group.rlc_bearer_to_add_mod_list) {
      b.rlc_cfg_present         = false;
      b.mac_lc_ch_cfg_present   = false;
      b.reestablish_rlc_present = true;
    }
  } else if (request.full_config_required) {
    // The CU requested a full configuration of the UE cellGroupConfig.
    calculate_cell_group_config_diff(asn1_cell_group, {}, ue->resources.value(), pcell_rrm);
    resp.full_config_present = true;

  } else if (not request.source_cell_group_cfg.empty()) {
    // If the CU passes the source cell group configuration, generate a delta configuration to it.
    // [Implementation-defined] The delta contains the complete configuration of the UE and releases the elements that
    // only the source configures.
    calculate_cell_group_config_diff(asn1_cell_group, {}, ue->resources.value(), pcell_rrm);
    resp.full_config_present = false;
    src_cell_group.emplace();
    asn1::cbit_ref src_bref{request.source_cell_group_cfg};
    if (asn1::unpack(*src_cell_group, src_bref) == asn1::OCUDUASN_SUCCESS) {
      calculate_cell_group_config_release(asn1_cell_group, *src_cell_group);
    } else {
      // [Implementation-defined] Without the source configuration, the delta cannot release the source elements.
      proc_logger.log_proc_warning("Failed to unpack the source cellGroupConfig. Using full configuration");
      src_cell_group.reset();
      resp.full_config_present = true;
    }
    // For a handover, the handling of the HandoverPreparationInformation below sets the RLC bearers to re-establish,
    // SRB1 included.
    if (request.ho_prep_info.empty() and not resp.full_config_present) {
      auto* it = std::find_if(asn1_cell_group.rlc_bearer_to_add_mod_list.begin(),
                              asn1_cell_group.rlc_bearer_to_add_mod_list.end(),
                              [](const auto& b) { return b.lc_ch_id == LCID_SRB1; });
      if (it != asn1_cell_group.rlc_bearer_to_add_mod_list.end()) {
        asn1_cell_group.rlc_bearer_to_add_mod_list.erase(it);
      }
      set_rlc_bearers_to_reestablish(asn1_cell_group, src_cell_group);
    }

  } else {
    calculate_cell_group_config_diff(asn1_cell_group, prev_ue_res_cfg, ue->resources.value(), pcell_rrm);
  }

  // Include RRC ReconfigWithSync if HandoverPreparationInformation is included.
  if (not request.ho_prep_info.empty()) {
    // validate_request() checked the target cell.
    const du_cell_config& target_cell_cfg = cell_mng.get_cell_cfg(cell_mng.get_cell_index(*request.spcell_id));
    asn1_cell_group.sp_cell_cfg.recfg_with_sync_present = true;
    calculate_reconfig_with_sync_diff(
        asn1_cell_group.sp_cell_cfg.recfg_with_sync, target_cell_cfg, ue->resources.value(), ue->rnti);
    // Set the RLC bearers to reestablish for HO. With full configuration, the UE releases its RLC bearers and needs
    // their complete configuration (TS 38.331 section 5.3.5.11).
    if (not resp.full_config_present) {
      set_rlc_bearers_to_reestablish(asn1_cell_group, src_cell_group);
    }

    // Fill fields with -- Cond SyncAndCellAdd.
    asn1_cell_group.sp_cell_cfg.sp_cell_cfg_ded.first_active_dl_bwp_id_present        = true;
    asn1_cell_group.sp_cell_cfg.sp_cell_cfg_ded.first_active_dl_bwp_id                = 0;
    asn1_cell_group.sp_cell_cfg.sp_cell_cfg_ded.ul_cfg.first_active_ul_bwp_id_present = true;
    asn1_cell_group.sp_cell_cfg.sp_cell_cfg_ded.ul_cfg.first_active_ul_bwp_id         = 0;
  }

  // Set the servingCellMO if it is present in the request.
  if (request.serving_cell_mo.has_value()) {
    asn1_cell_group.sp_cell_cfg.sp_cell_cfg_ded.serving_cell_mo_present = true;
    asn1_cell_group.sp_cell_cfg.sp_cell_cfg_ded.serving_cell_mo         = *request.serving_cell_mo;
  }

  // > servingCellMO List IE.
  // [TS 38.473, 8.3.1.2] If the servingCellMO List IE is included in the UE CONTEXT SETUP REQUEST message, the gNB-DU
  // shall, if supported, select servingCellMO after determining the list of BWPs for the UE and include the list of
  // servingCellMOs that have been encoded in CellGroupConfig IE as ServingCellMO-encoded-in-CGC List IE in the UE
  // CONTEXT SETUP RESPONSE message.
  if (request.serving_cell_mo_list.has_value()) {
    const auto& serving_cell_mo_list = *request.serving_cell_mo_list;
    const auto& pcell_cfg            = du_params.ran.cells[ue->pcell_index];

    // Look for the SpCell ARFCN in the ServingCellMO List.
    const auto& serving_cell_mo_it =
        std::find_if(serving_cell_mo_list.begin(), serving_cell_mo_list.end(), [&pcell_cfg](const auto& item) {
          return item.ssb_freq == pcell_cfg.ran.dl_carrier.arfcn_f_ref;
        });

    if (serving_cell_mo_it != serving_cell_mo_list.end()) {
      // If the SpCell ARFCN is found, set the servingCellMO.
      asn1_cell_group.sp_cell_cfg.sp_cell_cfg_ded.serving_cell_mo_present = true;
      asn1_cell_group.sp_cell_cfg.sp_cell_cfg_ded.serving_cell_mo         = serving_cell_mo_it->serving_cell_mo;
      resp.serving_cell_mo_encoded_in_cgc_list.push_back(serving_cell_mo_it->serving_cell_mo);
    }
  }

  // Pack cellGroupConfig.
  {
    asn1::bit_ref       bref{resp.cell_group_cfg};
    asn1::OCUDUASN_CODE code = asn1::pack(bref, asn1_cell_group);
    ocudu_assert(code == asn1::OCUDUASN_SUCCESS, "Invalid cellGroupConfig");
  }

  // Calculate ASN.1 measGapConfig to be sent in DU-to-CU RRC container.
  if (prev_ue_res_cfg.meas_gap != ue->resources->meas_gap) {
    asn1::rrc_nr::meas_gap_cfg_s meas_gap;
    calculate_meas_gap_config_diff(meas_gap, prev_ue_res_cfg.meas_gap, ue->resources->meas_gap);

    // Pack measGapConfig.
    {
      asn1::bit_ref       bref{resp.meas_gap_cfg};
      asn1::OCUDUASN_CODE code = asn1::pack(bref, meas_gap);
      ocudu_assert(code == asn1::OCUDUASN_SUCCESS, "Invalid measGapConfig");
    }
  }

  return resp;
}

f1ap_ue_context_update_response ue_configuration_procedure::make_ue_config_query_response() const
{
  f1ap_ue_context_update_response resp;
  resp.result = true;

  // [Implementation-defined] Only a query without changes gets the complete cellGroupConfig. With changes, the
  // response carries their delta, because the CU-CP uses it for the RRC reconfiguration of the UE.
  asn1::rrc_nr::cell_group_cfg_s asn1_cell_group;
  calculate_cell_group_config_diff(
      asn1_cell_group, {}, ue->resources.value(), cell_mng.get_cell_rrm_cfg(ue->pcell_index));
  asn1::bit_ref       bref{resp.cell_group_cfg};
  asn1::OCUDUASN_CODE code = asn1::pack(bref, asn1_cell_group);
  ocudu_assert(code == asn1::OCUDUASN_SUCCESS, "Invalid cellGroupConfig");

  return resp;
}

f1ap_ue_context_update_response ue_configuration_procedure::make_ue_config_failure(bool ue_release_required)
{
  f1ap_ue_context_update_response resp;
  resp.result              = false;
  resp.ue_release_required = ue_release_required;
  return resp;
}

f1ap_ue_context_update_response ue_configuration_procedure::make_empty_ue_config_response()
{
  f1ap_ue_context_update_response resp;
  resp.result = true;
  return resp;
}

void ue_configuration_procedure::set_rlc_bearers_to_reestablish(
    asn1::rrc_nr::cell_group_cfg_s&                      cell_group,
    const std::optional<asn1::rrc_nr::cell_group_cfg_s>& src_cell_group)
{
  if (src_cell_group.has_value()) {
    calculate_rlc_bearer_reestablishment(cell_group, *src_cell_group);
    return;
  }
  for (auto& b : cell_group.rlc_bearer_to_add_mod_list) {
    b.rlc_cfg_present         = false;
    b.mac_lc_ch_cfg_present   = false;
    b.reestablish_rlc_present = true;
  }
}

bool ue_configuration_procedure::changed_detected() const
{
  return !request.drbs_to_setup.empty() || !request.drbs_to_mod.empty() || !request.srbs_to_setup.empty() ||
         !request.drbs_to_rem.empty() || !request.scells_to_setup.empty() || !request.scells_to_rem.empty() ||
         !request.ho_prep_info.empty() || request.full_config_required || request.cho_trigger.has_value() ||
         !request.ue_cap_rat_list.empty() || !request.meas_cfg.empty() || !request.location_meas_info.empty();
}

bool ue_configuration_procedure::validate_request()
{
  if (request.ho_prep_info.empty()) {
    return true;
  }
  if (not request.spcell_id.has_value()) {
    proc_logger.log_proc_failure("Failed to handle HandoverPreparation IE. Cause: No Spcell ID provided");
    return false;
  }
  if (cell_mng.get_cell_index(*request.spcell_id) == INVALID_DU_CELL_INDEX) {
    proc_logger.log_proc_failure("Failed to handle HandoverPreparation IE. Cause: No Spcell ID {}:{} found",
                                 request.spcell_id->plmn_id,
                                 request.spcell_id->nci);
    return false;
  }
  asn1::rrc_nr::ho_prep_info_s ho_prep_info;
  asn1::cbit_ref               bref{request.ho_prep_info};
  if (asn1::unpack(ho_prep_info, bref) != asn1::OCUDUASN_SUCCESS) {
    proc_logger.log_proc_failure("Failed to unpack HandoverPreparation IE");
    return false;
  }
  return true;
}

void ue_configuration_procedure::handle_conditional_mobility_request()
{
  if (request.cho_trigger.has_value()) {
    ue->cond_mobility.set_success_access_required();
  }
}

void ue_configuration_procedure::handle_rrc_reconfiguration_complete_ind()
{
  // Dispatch DRB context destruction to the respective UE executor.
  task_executor& exec = du_params.services.ue_execs.mac_ul_pdu_executor(ue->ue_index);
  if (not exec.defer([ue_ptr = ue]() mutable {
        for (const auto& [bearer_id, bearer] : ue_ptr->bearers.drbs()) {
          if (bearer != nullptr && bearer->drb_f1u != nullptr) {
            bearer->drb_f1u->get_tx_sdu_handler().flush_ul_buffer();
          }
        }
      })) {
    logger.warning("ue={}: Could not dispatch DRB removal task to UE executor. Destroying it the main DU manager "
                   "execution context",
                   ue->ue_index);
  }
}

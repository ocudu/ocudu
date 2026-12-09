// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "../du_cell_manager.h"
#include "../du_ue/du_ue_manager_repository.h"
#include "procedure_logger.h"
#include "ocudu/asn1/rrc_nr/cell_group_config.h"
#include "ocudu/du/du_high/du_manager/du_manager_mem_resources.h"
#include "ocudu/du/du_high/du_manager/du_manager_params.h"
#include "ocudu/mac/mac_ue_configurator.h"

namespace ocudu {
namespace odu {

class ue_configuration_procedure
{
public:
  ue_configuration_procedure(const f1ap_ue_context_update_request& request_,
                             du_ue_manager_repository&             ue_mng_,
                             const du_cell_manager&                cell_mng_,
                             const du_manager_params&              du_params_,
                             const du_manager_mem_resources&       du_mem_resources_);

  void operator()(coro_context<async_task<f1ap_ue_context_update_response>>& ctx);

  const char* name() const { return "UE Configuration"; }

private:
  bool changed_detected() const;
  /// Checks the parts of the request that the UE resource update does not check, before any change to the UE.
  bool validate_request();
  void handle_conditional_mobility_request();
  // Stop activity in DRBs that need to be replaced.
  async_task<void> stop_drbs_to_rem();
  // Update DU UE bearers. This stage includes the creation/modification/removal of SRBs/DRBs, creation of RLC
  // and F1-U bearers.
  void update_ue_context();
  void clear_old_ue_context();

  /// \brief Update MAC MUX and DEMUX tables of the respective UE, given the newly added/modified/removed bearers and
  /// the scheduler with the new UE config.
  async_task<mac_ue_reconfiguration_response> update_mac_and_sched(bool cs_rnti_requested = false);

  f1ap_ue_context_update_response        make_ue_config_response();
  f1ap_ue_context_update_response        make_ue_config_query_response() const;
  static f1ap_ue_context_update_response make_empty_ue_config_response();
  static f1ap_ue_context_update_response make_ue_config_failure(bool ue_release_required = false);
  /// Sets reestablishRLC for the RLC bearers that the source configures, or for all RLC bearers without the source.
  static void set_rlc_bearers_to_reestablish(asn1::rrc_nr::cell_group_cfg_s&                      cell_group,
                                             const std::optional<asn1::rrc_nr::cell_group_cfg_s>& src_cell_group);

  void handle_rrc_reconfiguration_complete_ind();

  const f1ap_ue_context_update_request request;
  du_ue_manager_repository&            ue_mng;
  const du_cell_manager&               cell_mng;
  const du_manager_params&             du_params;
  const du_manager_mem_resources&      du_mem_resources;

  ocudulog::basic_logger& logger = ocudulog::fetch_basic_logger("DU-MNG");
  du_ue*                  ue     = nullptr;
  ue_procedure_logger     proc_logger;

  // Snapshot of the UE resources at the start of the UE configuration procedure.
  du_ue_resource_config          prev_ue_res_cfg;
  du_ue_resource_update_response ue_res_cfg_resp;

  // MAC response to a config.
  mac_ue_reconfiguration_response mac_res;

  // SRBs that were actually added during the configuration.
  static_vector<srb_id_t, MAX_NOF_SRBS> srbs_added;

  std::vector<std::unique_ptr<du_ue_drb>> drbs_to_rem;
};

} // namespace odu
} // namespace ocudu

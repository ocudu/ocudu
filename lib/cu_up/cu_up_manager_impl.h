// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ngu_session_manager.h"
#include "ue_manager.h"
#include "xnu_session_manager.h"
#include "ocudu/cu_up/cu_up_config.h"
#include "ocudu/cu_up/cu_up_manager.h"
#include "ocudu/e1ap/cu_up/e1ap_cu_up.h"
#include "ocudu/gtpu/gtpu_teid_pool.h"
#include <memory>

namespace ocudu::ocuup {

/// CU-UP manager implementation configuration.
struct cu_up_manager_impl_config {
  gnb_cu_up_id_t                        cu_up_id;
  std::string                           cu_up_name;
  uint32_t                              max_nof_ues;
  uint32_t                              max_nof_drbs;
  std::vector<std::string>              plmns;
  std::map<five_qi_t, cu_up_qos_config> qos;
  ngu_interface_config                  ngu_cfg;
  cu_up_test_mode_config                test_mode_cfg;
};

/// CU-UP manager implementation dependencies.
struct cu_up_manager_impl_dependencies {
  std::atomic<bool>&                                  stop_command;
  std::vector<std::reference_wrapper<e1ap_interface>> e1aps;
  gtpu_demux&                                         ngu_demux;
  gtpu_demux&                                         xnu_demux;
  ngu_session_manager&                                ngu_session_mngr;
  gtpu_teid_pool&                                     ngu_teid_allocator;
  gtpu_teid_pool&                                     xnu_teid_allocator;
  xnu_session_manager*                                xnu_session_mngr;
  gtpu_teid_pool&                                     f1u_teid_allocator;
  cu_up_executor_mapper&                              exec_mapper;
  f1u_cu_up_gateway&                                  f1u_gateway;
  timer_manager&                                      timers;
  dlt_pcap&                                           ngu_gtpu_pcap;
  dlt_pcap&                                           xnu_gtpu_pcap;
  fifo_async_task_scheduler&                          cu_up_task_scheduler;
  cu_up_e1_setup_complete_notifier*                   e1_setup_notifier;
};

/// CU-UP manager implementation.
class cu_up_manager_impl final : public cu_up_manager
{
public:
  cu_up_manager_impl(const cu_up_manager_impl_config& config, const cu_up_manager_impl_dependencies& dependencies);

  // See interface for documentation.
  async_task<void> stop() override;

  // See interface for documentation.
  e1ap_bearer_context_setup_response
  handle_bearer_context_setup_request(const e1ap_bearer_context_setup_request& msg) override;

  // See interface for documentation.
  async_task<e1ap_bearer_context_modification_response>
  handle_bearer_context_modification_request(const e1ap_bearer_context_modification_request& msg) override;

  // See interface for documentation.
  async_task<void> handle_bearer_context_release_command(const e1ap_bearer_context_release_command& msg) override;

  // See interface for documentation.
  void handle_e1ap_connection_drop(cu_up_e1_index_t                    e1_index,
                                   std::optional<e1ap_cause_t>         setup_fail_cause,
                                   std::optional<std::chrono::seconds> time_to_wait) override;

  // See interface for documentation.
  async_task<void> handle_e1_reset(const e1ap_reset& msg) override;

  // See interface for documentation.
  [[nodiscard]] bool schedule_cu_up_async_task(async_task<void> task) override;

  // See interface for documentation.
  [[nodiscard]] bool schedule_ue_async_task(cu_up_ue_index_t ue_index, async_task<void> task) override;

  // See interface for documentation.
  size_t get_nof_ues() override { return ue_mng->get_nof_ues(); }

  // See interface for documentation.
  void handle_pdcp_protocol_failure(cu_up_ue_index_t ue_index) override;

  // See interface for documentation.
  void handle_pdcp_integrity_failure(cu_up_ue_index_t ue_index) override;

  // See interface for documentation.
  void handle_pdcp_max_count_reached(cu_up_ue_index_t ue_index) override;

  // See interface for documentation.
  void handle_pdcp_resume_required(cu_up_ue_index_t ue_index) override;
  /// Enables test mode.
  void trigger_enable_test_mode();

  /// Disables the test mode.
  void trigger_disable_test_mode();

  /// Re-establishes the test mode.
  void trigger_reestablish_test_mode();

private:
  /// On statistics report timer expired callback.
  void on_statistics_report_timer_expired() {}

  // See interface for documentation.
  async_task<void> enable_test_mode() override;

  /// Disables the test mode.
  async_task<void> disable_test_mode();

  /// Re-establishes the test mode.
  async_task<void> reestablish_test_mode();

  gnb_cu_up_id_t           cu_up_id;
  std::string              cu_up_name;
  std::vector<std::string> plmns;

  std::atomic<bool>&                                  stop_command;
  std::vector<std::reference_wrapper<e1ap_interface>> e1aps;
  std::map<five_qi_t, cu_up_qos_config>               qos;
  const network_interface_config                      net_cfg;
  const ngu_interface_config                          ngu_cfg;
  const cu_up_test_mode_config                        test_mode_cfg;
  gtpu_demux&                                         ngu_demux;
  cu_up_executor_mapper&                              exec_mapper;
  timer_manager&                                      timers;
  cu_up_e1_setup_complete_notifier*                   e1_setup_notifier;

  // Logger
  ocudulog::basic_logger& logger = ocudulog::fetch_basic_logger("CU-UP", false);

  // Components
  std::unique_ptr<ue_manager> ue_mng;

  unique_timer statistics_report_timer;

  // Test mode
  unique_timer test_mode_ue_timer;

  fifo_async_task_scheduler& cu_up_task_scheduler;
};

} // namespace ocudu::ocuup

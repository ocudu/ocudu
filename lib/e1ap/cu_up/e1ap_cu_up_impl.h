// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "cu_up/e1ap_cu_up_metrics_collector.h"
#include "e1ap_cu_up_connection_handler.h"
#include "ue_context/e1ap_cu_up_ue_context.h"
#include "ocudu/asn1/e1ap/e1ap.h"
#include "ocudu/e1ap/cu_up/e1ap_configuration.h"

namespace ocudu::ocuup {

class e1ap_event_manager;

/// E1AP CU-CP implementation.
class e1ap_cu_up_impl final : public e1ap_interface, public e1ap_event_handler
{
public:
  e1ap_cu_up_impl(const e1ap_configuration& e1ap_cfg_, const e1ap_cu_up_impl_dependencies& dependencies);
  ~e1ap_cu_up_impl() override;

  // See interface for documentation.
  [[nodiscard]] bool connect_to_cu_cp() override;

  // See interface for documentation.
  async_task<void>                    disconnect_from_cu_cp() override;
  async_task<cu_up_e1_setup_response> handle_cu_up_e1_setup_request(const cu_up_e1_setup_request& request) override;

  // See interface for documentation.
  async_task<void> handle_cu_up_e1ap_release_request() override;

  // See interface for documentation.
  void handle_message(const e1ap_message& msg) override;

  // See interface for documentation.
  void handle_connection_loss() override;

  // See interface for documentation.
  void handle_bearer_context_inactivity_notification(const e1ap_bearer_context_inactivity_notification& msg) override;

  // See interface for documentation.
  void handle_bearer_context_release_request_required(cu_up_ue_index_t ue_index) override;

  // See interface for documentation.
  void handle_dl_data_notification_required(cu_up_ue_index_t ue_index) override;

  // See interface for documentation.
  size_t get_nof_ues() const override { return ue_ctxt_list.size(); }

  // See interface for documentation.
  cu_up_e1_index_t get_e1_index() const override { return e1ap_cfg.e1_index; }

private:
  /// \brief Decorator of e1ap_message_notifier that logs the transmitted E1AP messages.
  class e1ap_message_notifier_with_logging final : public e1ap_message_notifier
  {
  public:
    e1ap_message_notifier_with_logging(e1ap_cu_up_impl& parent_, std::unique_ptr<e1ap_message_notifier> notifier_);

    // See interface for documentation.
    void on_new_message(const e1ap_message& msg) override;

  private:
    e1ap_cu_up_impl&                       parent;
    std::unique_ptr<e1ap_message_notifier> notifier;
  };

  /// \brief Log an E1AP Tx/Rx PDU.
  void log_pdu(bool is_rx, const e1ap_message& e1ap_pdu);

  /// \brief Notify about the reception of an initiating message.
  /// \param[in] msg The received initiating message.
  void handle_initiating_message(const asn1::e1ap::init_msg_s& msg);

  /// \brief Notify about the reception of a Bearer Context Setup Request message.
  /// This starts the UE context creation at the UE manager and E1.
  /// \param[in] msg The Bearer Context Setup message.
  void handle_bearer_context_setup_request(const asn1::e1ap::bearer_context_setup_request_s& msg);

  /// \brief Notify about the reception of a Bearer Context Modification Request message.
  /// This starts the UE context creation at the UE manager and E1.
  /// \param[in] msg The Bearer Context Modification message.
  void handle_bearer_context_modification_request(const asn1::e1ap::bearer_context_mod_request_s& msg);

  /// \brief Notify about the reception of a Bearer Context Release Command message.
  /// This starts the UE context release at the UE manager and E1.
  /// \param[in] msg The Bearer Context Release Command.
  void handle_bearer_context_release_command(const asn1::e1ap::bearer_context_release_cmd_s& msg);

  /// Sends a Bearer Context Release Complete for the given Bearer Context Release Command.
  void send_bearer_context_release_complete(const asn1::e1ap::bearer_context_release_cmd_s& msg);

  /// \brief Notify about the reception of a CU-UP E1AP reset.
  /// \param[in] msg The received outcome message.
  void handle_cu_up_e1ap_reset(const asn1::e1ap::reset_s& msg);

  /// \brief Notify about the reception of a successful outcome.
  /// \param[in] outcome The received successful outcome message.
  void handle_successful_outcome(const asn1::e1ap::successful_outcome_s& outcome);

  /// \brief Notify about the reception of an unsuccessful outcome.
  /// \param[in] outcome The received unsuccessful outcome message.
  void handle_unsuccessful_outcome(const asn1::e1ap::unsuccessful_outcome_s& outcome);

  const e1ap_configuration e1ap_cfg;
  e1ap_logger              logger;

  /// Notifiers and handles.
  e1ap_cu_up_manager_notifier& cu_up_notifier;

  timer_manager& timers;
  task_executor& cu_up_exec;

  /// Repository of UE Contexts.
  e1ap_ue_context_list ue_ctxt_list;

  e1ap_cu_up_connection_handler                       connection_handler;
  std::unique_ptr<e1ap_message_notifier_with_logging> pdu_notifier;

  std::unique_ptr<e1ap_event_manager> ev_mng;

  unique_timer metrics_timer;

  e1ap_cu_up_metrics_collector metrics;
};

} // namespace ocudu::ocuup

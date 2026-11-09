// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ngap/ngap_context.h"
#include "ocudu/ngap/ngap_handover.h"
#include "ocudu/ngap/ngap_init_context_setup.h"
#include "ocudu/ngap/ngap_metrics.h"
#include "ocudu/ngap/ngap_nas.h"
#include "ocudu/ngap/ngap_pdu_session.h"
#include "ocudu/ngap/ngap_rrc_inactive_transition.h"
#include "ocudu/ngap/ngap_setup.h"
#include "ocudu/ngap/ngap_types.h"
#include "ocudu/ngap/ngap_ue_context_mod.h"
#include "ocudu/ngap/ngap_ue_radio_capability_management.h"
#include "ocudu/ngap/ngap_warning.h"
#include "ocudu/ran/cu_cp_location_reporting_types.h"
#include "ocudu/ran/cu_cp_types.h"
#include "ocudu/ran/cu_cp_ue_context_release.h"
#include "ocudu/ran/inter_cu_handover_messages.h"
#include "ocudu/ran/plmn_identity.h"
#include "ocudu/support/async/async_task.h"

namespace ocudu::ocucp {

struct ngap_message;
struct up_pdu_session_context;

/// This interface is used to push NGAP messages to the NGAP interface.
class ngap_message_handler
{
public:
  virtual ~ngap_message_handler() = default;

  /// Handle the incoming NGAP message.
  virtual void handle_message(const ngap_message& msg) = 0;
};

/// Interface used by NGAP to inform about events.
class ngap_event_handler
{
public:
  virtual ~ngap_event_handler()         = default;
  virtual void handle_connection_loss() = 0;
};

/// This interface notifies the transmission of new NGAP messages over the NGAP interface.
class ngap_message_notifier
{
public:
  virtual ~ngap_message_notifier() = default;

  /// \brief This callback is invoked on each transmitted NGAP message.
  /// \param[in] msg The NGAP message to transmit.
  /// \return True if the message was successfully transmitted, false otherwise.
  [[nodiscard]] virtual bool on_new_message(const ngap_message& msg) = 0;
};

/// Handle NGAP interface management procedures as defined in TS 38.413 section 8.7.
class ngap_connection_manager
{
public:
  virtual ~ngap_connection_manager() = default;

  /// \brief Request a new TNL association to the AMF.
  virtual bool handle_amf_tnl_connection_request() = 0;

  /// \brief Request the NGAP handler to disconnect from the AMF.
  virtual async_task<void> handle_amf_disconnection_request() = 0;

  /// \brief Initiates the NG Setup procedure.
  /// \param[in] max_setup_retries The maximum number of setup retries.
  /// \return Returns a ngap_ng_setup_result struct.
  /// \remark The CU transmits the NGSetupRequest as per TS 38.413 section 8.7.1
  /// and awaits the response. If a NGSetupFailure is received the NGAP will handle the failure.
  virtual async_task<ngap_ng_setup_result> handle_ng_setup_request(unsigned max_setup_retries) = 0;

  /// \brief Initiates NG Reset procedure as per TS 38.413 section 8.7.4.2.2.
  /// \param[in] msg The ng reset message to transmit.
  virtual async_task<void> handle_ng_reset_message(const cu_cp_reset& msg) = 0;
};

/// Handle ue context removal.
class ngap_ue_context_removal_handler
{
public:
  virtual ~ngap_ue_context_removal_handler() = default;

  /// \brief Remove the context of an UE.
  /// \param[in] ue_index The index of the UE to remove.
  virtual void remove_ue_context(cu_cp_ue_index_t ue_index) = 0;
};

/// Notifier to the RRC UE.
class ngap_rrc_ue_notifier
{
public:
  virtual ~ngap_rrc_ue_notifier() = default;

  /// \brief Notify about the a new nas pdu.
  /// \param[in] nas_pdu The nas pdu.
  virtual void on_new_pdu(byte_buffer nas_pdu) = 0;

  /// \brief Get packed packed UE radio access capability info for UE radio capability info indication.
  virtual byte_buffer on_ue_radio_access_cap_info_required() = 0;

  /// \brief Get packed handover preparation message for inter-gNB handover.
  /// \param[in] master_cell_group The cellGroupConfig of the UE at the source DU, for the AS-Config.
  virtual byte_buffer on_handover_preparation_message_required(const byte_buffer& master_cell_group) = 0;
};

/// NGAP notifier to the CU-CP UE.
class ngap_cu_cp_ue_notifier
{
public:
  virtual ~ngap_cu_cp_ue_notifier() = default;

  /// \brief Get the UE index of the UE.
  virtual cu_cp_ue_index_t get_ue_index() = 0;

  /// \brief Schedule an async task for the UE.
  virtual bool schedule_async_task(async_task<void> task) = 0;

  /// \brief Get the RRC UE notifier of the UE.
  virtual ngap_rrc_ue_notifier& get_ngap_rrc_ue_notifier() = 0;

  /// \brief Notify the CU-CP about a security context.
  /// \param[in] sec_ctxt The received security context.
  /// \return True if the security context was successfully initialized, false otherwise.
  virtual bool init_security_context(const security::security_context& sec_ctxt) = 0;

  /// \brief Check if security is enabled.
  [[nodiscard]] virtual bool is_security_enabled() const = 0;

  /// \brief Set UE AMBR.
  /// \param[in] ue_ambr The AMBR to set for the UE.
  virtual void set_ue_ambr(aggregate_maximum_bit_rate_t ue_ambr) = 0;

  /// \brief Get UE AMBR.
  virtual aggregate_maximum_bit_rate_t get_ue_ambr() const = 0;

  // TODO: should location reporting control and other UE messages be moved here?
};

/// NGAP notifier to the CU-CP.
class ngap_cu_cp_notifier
{
public:
  virtual ~ngap_cu_cp_notifier() = default;

  /// \brief Notifies the CU-CP about a new NGAP UE.
  /// \param[in] ue_index The index of the new NGAP UE.
  /// \returns Pointer to the NGAP UE notifier.
  virtual ngap_cu_cp_ue_notifier* on_new_ngap_ue(cu_cp_ue_index_t ue_index) = 0;

  /// \brief Requests the transfer of a UE association that another NGAP instance of the CU-CP holds to this NGAP.
  ///
  /// A new AMF that takes over a UE uses the RAN UE NGAP ID that the CU-CP allocated over the NG interface instance
  /// of the old AMF (TS 38.413 sections 8.3.1.2 and 8.6.2.2).
  /// \param[in] ran_ue_id The RAN UE NGAP ID that the AMF sent.
  /// \returns The index of the UE, or cu_cp_ue_index_t::invalid if no other NGAP instance holds the UE association.
  virtual cu_cp_ue_index_t on_ue_association_transfer_required(ran_ue_id_t ran_ue_id) = 0;

  /// \brief Notifies the CU-CP that the source AMF requests to reroute the INITIAL UE MESSAGE of a UE to a target AMF.
  /// \param[in] request The REROUTE NAS REQUEST of the source AMF.
  /// \returns True if the NGAP of the target AMF sent the rerouted INITIAL UE MESSAGE.
  virtual bool on_reroute_nas_request(const ngap_reroute_nas_request& request) = 0;

  /// \brief Request scheduling a task for a UE.
  /// \param[in] ue_index The index of the UE.
  /// \param[in] task The task to schedule.
  /// \returns True if the task was successfully scheduled, false otherwise.
  virtual bool schedule_async_task(cu_cp_ue_index_t ue_index, async_task<void> task) = 0;

  /// \brief Notify the CU-CP about a handover request received.
  /// \param[in] ue_index Index of the UE.
  /// \param[in] sec_ctxt The received security context.
  /// \return True if the handover request handling is successful, false otherwise.
  virtual bool on_handover_request_received(cu_cp_ue_index_t ue_index, const security::security_context& sec_ctxt) = 0;

  /// \brief Notify about the reception of a new Initial Context Setup Request.
  /// \param[in] request The received Initial Context Setup Request.
  /// \returns The Initial Context Setup Response or the Initial Context Setup Failure.
  virtual async_task<expected<ngap_init_context_setup_response, ngap_init_context_setup_failure>>
  on_new_initial_context_setup_request(ngap_init_context_setup_request& request) = 0;

  /// \brief Notify about the reception of a new UE Context Modification Request.
  /// \param[in] request The received UE Context Modification Request.
  /// \returns The UE Context Modification Response or the UE Context Modification Failure.
  virtual async_task<expected<ngap_ue_context_modification_response, ngap_ue_context_modification_failure>>
  on_new_ue_context_modification_request(ngap_ue_context_modification_request& request) = 0;

  /// \brief Notify about the reception of a new PDU Session Resource Setup Request.
  /// \param[in] request The received PDU Session Resource Setup Request.
  /// \returns The PDU Session Resource Setup Response.
  virtual async_task<ngap_pdu_session_resource_setup_response>
  on_new_pdu_session_resource_setup_request(ngap_pdu_session_resource_setup_request& request) = 0;

  /// \brief Notify about the reception of a new PDU Session Resource Modify Request.
  /// \param[in] request The received PDU Session Resource Modify Request.
  /// \returns The PDU Session Resource Modify Response.
  virtual async_task<ngap_pdu_session_resource_modify_response>
  on_new_pdu_session_resource_modify_request(ngap_pdu_session_resource_modify_request& request) = 0;

  /// \brief Notify about the reception of a new PDU Session Resource Release Command.
  /// \param[in] command The received PDU Session Resource Release Command.
  /// \returns The PDU Session Resource Release Response.
  virtual async_task<ngap_pdu_session_resource_release_response>
  on_new_pdu_session_resource_release_command(ngap_pdu_session_resource_release_command& command) = 0;

  /// \brief Notify about the reception of a new UE Context Release Command.
  /// \param[in] command the UE Context Release Command.
  /// \returns The UE Context Release Complete.
  virtual async_task<cu_cp_ue_context_release_complete>
  on_new_ue_context_release_command(const cu_cp_ue_context_release_command& command) = 0;

  /// \brief Notifiy about the transmission of a handover required message to the AMF.
  virtual void on_transmission_of_handover_required() = 0;

  /// \brief Notify about the reception of a new RRC Handover Command (TS 38.331 section 11.2.2).
  /// \param[in] command The Handover Command, including the data forwarding tunnels of the target.
  /// \returns True if the Handover command is valid and was successfully handled by the DU.
  virtual async_task<bool> on_new_rrc_handover_command(cu_cp_rrc_handover_command command) = 0;

  /// \brief Notify the CU-CP to await the RRC Reconfiguration Complete and the DL Status Transfer.
  /// \param[in] ue_index The index of the UE.
  virtual void on_n2_handover_execution(cu_cp_ue_index_t ue_index) = 0;

  /// \brief Notify that the TNL connection to the AMF was lost.
  /// \param[in] amf_index The index of the lost AMF.
  virtual void on_n2_disconnection(cu_cp_amf_index_t amf_index) = 0;

  /// \brief Notifies the CU-CP about a Paging message.
  /// \return True if the CU-CP sent the paging message to at least one DU, false if it discarded the paging message.
  virtual bool on_paging_message(cu_cp_paging_message& msg) = 0;

  /// \brief Notifies the CU-CP about a Write-Replace Warning Request (TS 38.413 section 8.9.1).
  /// \param[in] request The decoded Write-Replace Warning Request.
  /// \returns The Write-Replace Warning Response to send back to the AMF.
  virtual async_task<ngap_write_replace_warning_response>
  on_write_replace_warning_request(const ngap_write_replace_warning_request& request) = 0;

  /// \brief Request scheduling of an async task tied to the AMF, rather than to a specific UE.
  /// \param[in] task The task to schedule.
  /// \returns True if the task was successfully scheduled, false otherwise.
  virtual bool schedule_async_task(async_task<void> task) = 0;

  /// \brief Request UE index allocation on the CU-CP on N2 handover request.
  virtual cu_cp_ue_index_t request_new_ue_index_allocation(nr_cell_global_id_t cgi, const plmn_identity& plmn) = 0;

  /// \brief Notifies the CU-CP about a Handover Request.
  virtual async_task<cu_cp_handover_resource_allocation_response>
  on_ngap_handover_request(const ngap_handover_request& request) = 0;

  /// \brief Notifies the CU-CP about a DL UE associated NRPPa transport.
  virtual void on_dl_ue_associated_nrppa_transport_pdu(cu_cp_ue_index_t ue_index, const byte_buffer& nrppa_pdu) = 0;

  /// \brief Notifies the CU-CP about a DL non UE associated NRPPa transport.
  /// \param[in] amf_index The index of the AMF that received the NRPPa transport.
  /// \param[in] nrppa_pdu The NRPPa transport PDU.
  virtual void on_dl_non_ue_associated_nrppa_transport_pdu(cu_cp_amf_index_t  amf_index,
                                                           const byte_buffer& nrppa_pdu) = 0;

  /// \brief Notifies the CU-CP about a Location Reporting Control message.
  virtual void on_location_reporting_control_message(cu_cp_ue_index_t ue_index, const location_report_request& msg) = 0;
};

/// Handle NGAP NAS Message procedures as defined in TS 38.413 section 8.6.
class ngap_nas_message_handler
{
public:
  virtual ~ngap_nas_message_handler() = default;

  /// \brief Initiates Initial UE message procedure as per TS 38.413 section 8.6.1.
  /// \param[in] msg The initial UE message to transmit.
  virtual void handle_initial_ue_message(const cu_cp_initial_ue_message& msg) = 0;

  /// \brief Initiates Uplink NAS transport procedure as per TS 38.413 section 8.6.3.
  /// \param[in] msg The ul nas transfer message to transmit.
  virtual void handle_ul_nas_transport_message(const cu_cp_ul_nas_transport& msg) = 0;

  /// \brief Sends the rerouted INITIAL UE MESSAGE of a UE to the target AMF (TS 38.413 section 8.6.5).
  /// \param[in] request The REROUTE NAS REQUEST of the source AMF.
  /// \returns True if the rerouted INITIAL UE MESSAGE was sent.
  virtual bool handle_rerouted_initial_ue_message(const ngap_reroute_nas_request& request) = 0;
};

/// Handle NGAP Location Reporting procedures as defined in TS 38.413 section 8.12.
class ngap_location_reporting_handler
{
public:
  virtual ~ngap_location_reporting_handler() = default;
  /// \brief Initiates Location Report procedure as per TS 38.413 section 8.12.3.
  virtual void handle_location_report_transmission(const location_report& msg) = 0;
  /// \brief Initiates Location Reporting Failure Indication procedure as per TS 38.413 section 8.12.2.
  virtual void
  handle_location_reporting_failure_indication_transmission(const location_report_failure_indication& msg) = 0;
};

/// Handle NGAP UE Radio Capability Management Messages as per TS 38.413 section 8.14.
class ngap_ue_radio_capability_management_handler
{
public:
  virtual ~ngap_ue_radio_capability_management_handler() = default;

  /// \brief Initiates the UE Radio Capability Info Indication procedure as per TS 38.413 section 8.14.1.
  /// \param[in] msg The ue radio capability info indication to transmit.
  virtual void
  handle_tx_ue_radio_capability_info_indication_required(const ngap_ue_radio_capability_info_indication& msg) = 0;
};

class ngap_control_message_handler
{
public:
  virtual ~ngap_control_message_handler() = default;

  /// \brief Initiates a UE Context Release Request procedure TS 38.413 section 8.3.2.
  /// \param[in] msg The ue context release request to transmit.
  /// \returns True if if a UeContextReleaseRequest was sent to the AMF, false if the UeContextReleaseRequest could not
  /// be sent e.g. because the UE didn't exist in the NGAP.
  virtual async_task<bool> handle_ue_context_release_request(const cu_cp_ue_context_release_request& msg) = 0;

  /// \brief Initiates a Handover Preparation procedure TS 38.413 section 8.4.1.
  virtual async_task<ngap_handover_preparation_response>
  handle_handover_preparation_request(const ngap_handover_preparation_request& msg) = 0;

  /// \brief Initiates the transmission of an UL RAN status transfer message.
  virtual void handle_ul_ran_status_transfer(const cu_cp_status_transfer& ul_status_transfer) = 0;

  /// \brief Prepares the reception of a DL RAN status transfer message.
  virtual async_task<expected<cu_cp_status_transfer>>
  handle_dl_ran_status_transfer_required(cu_cp_ue_index_t ue_index) = 0;

  /// \brief Handle the reception of an inter CU handover related RRC Reconfiguration Complete.
  virtual void handle_inter_cu_ho_rrc_recfg_complete(cu_cp_ue_index_t                   ue_index,
                                                     const cu_cp_user_location_info_nr& user_location_info) = 0;

  /// \brief Get the supported PLMNs.
  virtual const ngap_context_t& get_ngap_context() const = 0;

  /// \brief Handle the reception of a UL UE associated NRPPa message.
  virtual void handle_ul_ue_associated_nrppa_transport(cu_cp_ue_index_t ue_index, const byte_buffer& nrppa_pdu) = 0;

  /// \brief Handle the reception of a UL non UE associated NRPPa message.
  virtual async_task<void> handle_ul_non_ue_associated_nrppa_transport(const byte_buffer& nrppa_pdu) = 0;

  /// \brief Initiates the transmission of a RRC inactive transition report.
  virtual async_task<bool>
  handle_rrc_inactive_transition_report_required(const ngap_rrc_inactive_transition_report& report) = 0;

  /// \brief Initiates the transmission of a Path Switch Request message.
  /// \param[in] path_switch_request The information about the Path Switch Request to send.
  /// \param[in] serving_guami The GUAMI of the AMF that serves the UE, as the source NG-RAN node reported it.
  /// \returns The response of the Path Switch Request procedure.
  virtual async_task<cu_cp_path_switch_response>
  handle_path_switch_request_required(const cu_cp_path_switch_request& request, const guami_t& serving_guami) = 0;
};

/// Interface to control the NGAP.
class ngap_ue_control_manager
{
public:
  virtual ~ngap_ue_control_manager() = default;

  /// \brief Updates the NGAP UE context with a new UE index.
  /// \param[in] new_ue_index The new index of the UE.
  /// \param[in] old_ue_index The old index of the UE.
  /// \param[in] new_ue_notifier The notifier to the new UE.
  /// \returns True if the update was successful, false otherwise.
  virtual bool update_ue_index(cu_cp_ue_index_t        new_ue_index,
                               cu_cp_ue_index_t        old_ue_index,
                               ngap_cu_cp_ue_notifier& new_ue_notifier) = 0;

  /// \brief Get the core network assist info for inactive.
  /// \param[in] ue_index The index of the UE.
  /// \returns The core network assist info for inactive if available.
  virtual std::optional<cu_cp_core_network_assist_info_for_inactive>
  get_cn_assist_info_for_inactive(cu_cp_ue_index_t ue_index) = 0;

  /// Returns the GUAMI of the AMF that serves the UE, if the AMF has signalled it.
  virtual std::optional<guami_t> get_serving_guami(cu_cp_ue_index_t ue_index) = 0;

  /// Returns the Allowed NSSAI of the UE, if the AMF has signalled it.
  virtual std::vector<s_nssai_t> get_allowed_nssai(cu_cp_ue_index_t ue_index) = 0;

  /// Returns the last Redirection for Voice EPS Fallback of the UE, if the AMF has signalled it.
  virtual std::optional<cu_cp_redirection_voice_fallback> get_redirection_voice_fallback(cu_cp_ue_index_t ue_index) = 0;

  /// \brief Removes a UE association without signalling, because a new AMF serves the UE.
  ///
  /// The NGAP removes the UE association only if it sent the INITIAL UE MESSAGE of the UE, the UE got no INITIAL
  /// CONTEXT SETUP REQUEST yet, no release of the UE is ongoing, and the UE task queue has space.
  /// \param[in] ran_ue_id The RAN UE NGAP ID of the UE association.
  /// \returns The index of the UE, or cu_cp_ue_index_t::invalid if this NGAP keeps the UE association.
  virtual cu_cp_ue_index_t remove_ue_association(ran_ue_id_t ran_ue_id) = 0;
};

/// Interface to map between ue_index and amf_ue_id.
class ngap_ue_id_translator
{
public:
  virtual ~ngap_ue_id_translator() = default;

  /// \brief Map amf_ue_id to ue_index.
  /// \param[in] amf_ue_id of a given UE.
  /// \param[out] ue_index of the given UE.
  virtual cu_cp_ue_index_t get_ue_index(const amf_ue_id_t& amf_ue_id) = 0;

  /// \brief Map ue_index to amf_ue_id.
  /// \param[in] ue_index of a given UE.
  /// \param[out] amf_ue_id of the given UE.
  virtual amf_ue_id_t get_amf_ue_id(const cu_cp_ue_index_t& ue_index) = 0;
};

/// Interface used to capture the NGAP metrics from a single CU-CP NGAP.
class ngap_metrics_handler
{
public:
  virtual ~ngap_metrics_handler() = default;

  /// \brief Handle new request for metrics relative to a connected AMF.
  virtual ngap_info handle_ngap_metrics_report_request() const = 0;
};

/// \brief Interface to query statistics from the NGAP interface.
class ngap_statistics_handler
{
public:
  virtual ~ngap_statistics_handler() = default;

  /// \brief Get the number of UEs registered at the NGAP.
  /// \return The number of UEs.
  virtual size_t get_nof_ues() const = 0;
};

/// Combined entry point for the NGAP object.
class ngap_interface : public ngap_message_handler,
                       public ngap_event_handler,
                       public ngap_connection_manager,
                       public ngap_nas_message_handler,
                       public ngap_location_reporting_handler,
                       public ngap_ue_radio_capability_management_handler,
                       public ngap_control_message_handler,
                       public ngap_ue_control_manager,
                       public ngap_statistics_handler,
                       public ngap_ue_context_removal_handler,
                       public ngap_metrics_handler,
                       public ngap_ue_id_translator
{
public:
  virtual ~ngap_interface() = default;

  virtual ngap_message_handler&                        get_ngap_message_handler()                 = 0;
  virtual ngap_event_handler&                          get_ngap_event_handler()                   = 0;
  virtual ngap_connection_manager&                     get_ngap_connection_manager()              = 0;
  virtual ngap_nas_message_handler&                    get_ngap_nas_message_handler()             = 0;
  virtual ngap_location_reporting_handler&             get_ngap_location_reporting_handler()      = 0;
  virtual ngap_ue_radio_capability_management_handler& get_ngap_ue_radio_cap_management_handler() = 0;
  virtual ngap_control_message_handler&                get_ngap_control_message_handler()         = 0;
  virtual ngap_ue_control_manager&                     get_ngap_ue_control_manager()              = 0;
  virtual ngap_metrics_handler&                        get_metrics_handler()                      = 0;
  virtual ngap_statistics_handler&                     get_ngap_statistics_handler()              = 0;
  virtual ngap_ue_context_removal_handler&             get_ngap_ue_context_removal_handler()      = 0;
  virtual ngap_ue_id_translator&                       get_ngap_ue_id_translator()                = 0;
};

} // namespace ocudu::ocucp

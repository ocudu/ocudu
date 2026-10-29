// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/arfcn.h"
#include "ocudu/ran/cause/common.h"
#include "ocudu/ran/cu_cp_cell_configuration.h"
#include "ocudu/ran/plmn_identity.h"
#include "ocudu/rrc/rrc_cell_context.h"
#include "ocudu/rrc/rrc_metrics.h"
#include "ocudu/rrc/rrc_ue.h"
#include <chrono>
#include <optional>
#include <variant>

namespace ocudu::ocucp {

/// RRC DU cell information extracted from the SIB1 message.
struct rrc_cell_info {
  nr_band                      band;
  pci_t                        nr_pci;
  std::vector<rrc_meas_timing> meas_timings;
  rrc_timers_t                 timers;
  // > PLMN identities broadcasted in SIB1. Max 12 as per TS 38.331 section 6.4.
  std::vector<plmn_identity> plmn_identity_list;
};

class rrc_du_cell_manager
{
public:
  rrc_du_cell_manager()          = default;
  virtual ~rrc_du_cell_manager() = default;

  /// \brief Get information about the cells served by this DU.
  /// \param[in] served_cell_list The list of served cells received from the DU in the F1 Setup Request.
  /// \return A map of cell id to cell information for all served cells or an empty map on error.
  virtual std::map<nr_cell_global_id_t, rrc_cell_info>
  get_cell_info(const std::vector<cu_cp_du_served_cells_item>& served_cell_list) const = 0;

  virtual std::vector<rrc_plmn_ran_area_cell_t> get_ran_area_cells() = 0;

  virtual void store_cell_info_db(const std::map<nr_cell_global_id_t, rrc_cell_info>& cell_infos) = 0;

  /// Removes the stored information of a cell.
  virtual void remove_cell_info(const nr_cell_global_id_t& cgi) = 0;

  /// \brief Decodes a PER-encoded ReferenceTime-r16 octet string (TS 38.331 section 6.3.2) into a UTC time point,
  /// as carried opaquely in the ref_time field of the F1AP TimeReferenceInformation IE (TS 38.473 section 9.3.1.148).
  ///
  /// \param encoded The ref_time field of the F1AP TimeReferenceInformation IE.
  /// \param is_local_clock When true, the counter is relative to the Unix epoch (TS 38.331 leaves the localClock
  ///        epoch unspecified); otherwise it is relative to the GPS epoch (00:00:00 UTC 6 January 1980).
  /// \return The decoded time point, or \c std::nullopt if \c encoded is not a valid ReferenceTime-r16 encoding.
  virtual std::optional<std::chrono::system_clock::time_point> get_ref_time_r16(const byte_buffer& encoded,
                                                                                bool               is_local_clock) = 0;

  /// \brief Decodes the SSB ARFCN of a cell from a PER-encoded MeasurementTimingConfiguration (TS 38.331 section
  /// 6.2.2), as carried opaquely in the Measurement Timing Configuration IE of the XnAP Served Cell Information
  /// (TS 38.423 section 9.2.2.11).
  ///
  /// \param[in] encoded The packed MeasurementTimingConfiguration advertised by an Xn-C peer for one of its cells.
  /// \return The SSB ARFCN, or \c std::nullopt if \c encoded is not a valid MeasurementTimingConfiguration or carries
  /// no frequency and timing information.
  virtual std::optional<arfcn_t> get_ssb_arfcn(const byte_buffer& encoded) = 0;
};

struct rrc_resume_context_t {
  bool                                                       is_resume;
  std::optional<std::variant<short_i_rnti_t, full_i_rnti_t>> rrc_resume_id = std::nullopt;
  std::optional<resume_cause_t>                              resume_cause  = std::nullopt;
  /// ResumeMAC-I of the request, which the CU-CP verifies before it resumes a local UE context.
  security::sec_short_mac_i resume_mac_i = {};
};

/// Identify RRCReestablishmentRequest, which carries no extra fields.
struct rrc_reest_request_t {};

/// Parsing an UL-CCCH message to link a subsequent UE context creation failure to the correct RRC procedure and metric.
/// Exactly one alternative is active: the establishment cause for an RRCSetupRequest, an RRCReestablishmentRequest
/// indicator, or the context of an RRCResumeRequest/RRCResumeRequest1.
using ul_ccch_msg_info_t = std::variant<establishment_cause_t, rrc_reest_request_t, rrc_resume_context_t>;

struct rrc_ue_creation_message {
  cu_cp_ue_index_t                       ue_index;
  rnti_t                                 c_rnti;
  bool                                   is_redcap = false;
  rrc_cell_context                       cell;
  rrc_pdu_f1ap_notifier*                 f1ap_pdu_notifier;
  rrc_ue_ngap_notifier*                  ngap_notifier;
  rrc_ue_context_update_notifier*        rrc_ue_cu_cp_notifier;
  rrc_ue_measurement_notifier*           measurement_notifier;
  rrc_ue_cu_cp_ue_notifier*              cu_cp_ue_notifier;
  rrc_ue_srb_pdcp_manager*               pdcp_manager;
  byte_buffer                            du_to_cu_container;
  std::optional<rrc_ue_transfer_context> rrc_context;
  /// Resume identity the UE presented, when the UL CCCH message was an RRCResumeRequest whose I-RNTI matched no local
  /// UE. The RRC UE asks the peer that allocated the I-RNTI for the context.
  std::optional<rrc_resume_context_t> remote_resume_context;
};

/// \brief Interface class to the main RRC DU object to manage RRC UEs.
/// This interface provides functions to add, remove and release UEs.
class rrc_du_ue_repository
{
public:
  rrc_du_ue_repository()          = default;
  virtual ~rrc_du_ue_repository() = default;

  /// \brief Get the RRC Reject message to send to the UE.
  virtual byte_buffer get_rrc_reject() = 0;

  /// \brief Pack the RRC MeasConfig into ASN.1 PDU forwarded to the DU via F1AP CUtoDURRCInformation.
  ///
  /// Used on the target node of an inter-CU handover, where the MeasConfig must be delivered before the RRC UE
  /// context exists. Returns an empty buffer on packing failure.
  virtual byte_buffer pack_meas_config(const rrc_meas_cfg& meas_cfg) = 0;

  /// \brief Parse an UL-CCCH message and notify metrics about the attempted RRC procedure it starts.
  /// \param[in] rrc_container The RRC container from the DU.
  /// \returns Information about the parsed message, or std::nullopt if an error occured e.g. during unpacking.
  virtual std::optional<ul_ccch_msg_info_t> parse_ul_ccch_msg(byte_buffer rrc_container) = 0;

  /// Creates a new RRC UE object and returns a handle to it.
  virtual rrc_ue_interface* add_ue(const rrc_ue_creation_message& msg) = 0;

  /// Send RRC Release to all UEs connected to this DU.
  virtual void release_ues() = 0;

  /// \brief Get the number of UEs registered at the RRC DU.
  /// \return The number of UEs.
  virtual size_t get_nof_ues() const = 0;
};

/// Handle RRC UE removal
class rrc_ue_handler
{
public:
  virtual ~rrc_ue_handler() = default;

  virtual rrc_ue_interface* find_ue(cu_cp_ue_index_t ue_index) = 0;

  /// Remove a RRC UE object.
  /// \param[in] ue_index The index of the UE object to remove.
  virtual void remove_ue(cu_cp_ue_index_t ue_index) = 0;
};

class rrc_du_connection_event_handler
{
public:
  virtual ~rrc_du_connection_event_handler() = default;

  /// \brief Add the successful RRC setup to the metrics.
  /// \param[in] cause The establishment cause of the RRC connection. If this is given the connection establishment
  /// metrics are increased. Otherwise the connection metrics are increased.
  virtual void handle_successful_rrc_setup(std::optional<establishment_cause_t> cause = std::nullopt) = 0;

  /// \brief Add the RRC inactive transition to the metrics.
  virtual void handle_rrc_inactive() = 0;

  /// \brief Add the RRC connection setup time to the metrics.
  /// \param[in] setup_time The time from the reception of the RRCSetupRequest to the reception of the RRCSetupComplete.
  virtual void handle_rrc_connection_setup_time(std::chrono::milliseconds setup_time) = 0;

  /// \brief Add the attempted RRC connection establishment to the metrics.
  /// \param[in] cause The establishment cause of the RRC connection.
  virtual void handle_attempted_rrc_setup(establishment_cause_t cause) = 0;

  /// \brief Add the attempted RRC connection re-establishment to the metrics.
  virtual void handle_attempted_rrc_reestablishment() = 0;

  /// \brief Add the failed RRC connection establishment to the metrics.
  virtual void handle_failed_rrc_connection_establishment(establishment_fail_cause_t cause) = 0;

  /// \brief Add the idle-state RRC release message, sent without a suspend configuration, to the metrics.
  virtual void handle_idle_state_rrc_release_without_suspend_config() = 0;

  /// \brief Add the successful RRC connection re-establishment to the metrics.
  virtual void handle_successful_rrc_reestablishment() = 0;

  /// \brief Add the successful RRC connection re-establishment fallback to the metrics.
  virtual void handle_successful_rrc_reestablishment_fallback() = 0;

  /// \brief Add the RRC connection re-establishment attempt that falls back to RRC Setup to the metrics.
  virtual void handle_attempted_rrc_reestablishment_followed_by_rrc_setup() = 0;

  /// \brief Add the attempted RRC connection resume to the metrics.
  virtual void handle_attempted_rrc_resume(resume_cause_t cause) = 0;

  /// \brief Add the RRC resume to the metrics.
  /// \param[in] cause The resume cause of the RRC connection resume.
  virtual void handle_successful_rrc_resume(resume_cause_t cause) = 0;

  /// \brief Add the successful RRC connection resume with fallback to the metrics.
  virtual void handle_successful_rrc_resume_with_fallback(resume_cause_t cause) = 0;

  /// \brief Add the RRC connection resume followed by network release to the metrics.
  virtual void handle_rrc_resume_followed_by_network_release(resume_cause_t cause) = 0;

  /// \brief Add the RRC connection resume followed by an RRCRelease with suspend configuration to the metrics.
  virtual void handle_rrc_resume_followed_by_suspension(resume_cause_t cause) = 0;

  /// \brief Add the attempted RRC connection resume followed by RRC setup to the metrics.
  virtual void handle_attempted_rrc_resume_followed_by_rrc_setup(resume_cause_t cause) = 0;

  /// \brief Add the RRC release with redirection for the EPS fallback to the metrics.
  virtual void handle_eps_fallback_redirection() = 0;
};

class rrc_du_metrics_collector
{
public:
  virtual ~rrc_du_metrics_collector() = default;

  /// \brief Collect the metrics of this RRC DU.
  /// \param[out] metrics The metrics to collect.
  virtual void collect_metrics(rrc_du_metrics& metrics) = 0;
};

/// Combined entry point for the RRC DU handling.
class rrc_du : public rrc_du_cell_manager,
               public rrc_du_ue_repository,
               public rrc_ue_handler,
               public rrc_du_connection_event_handler
{
public:
  virtual ~rrc_du() = default;

  virtual rrc_du_cell_manager&             get_rrc_du_cell_manager()             = 0;
  virtual rrc_du_ue_repository&            get_rrc_du_ue_repository()            = 0;
  virtual rrc_ue_handler&                  get_rrc_ue_handler()                  = 0;
  virtual rrc_du_connection_event_handler& get_rrc_du_connection_event_handler() = 0;
  virtual rrc_du_metrics_collector&        get_rrc_du_metrics_collector()        = 0;
};

} // namespace ocudu::ocucp

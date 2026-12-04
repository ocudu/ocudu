// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/cu_cp/cell_meas_manager_config.h"
#include "ocudu/cu_cp/cell_state.h"
#include "ocudu/cu_cp/cu_cp_metrics_notifier.h"
#include "ocudu/cu_cp/cu_cp_qos_config_helpers.h"
#include "ocudu/cu_cp/cu_cp_types.h"
#include "ocudu/cu_cp/mobility_manager_config.h"
#include "ocudu/cu_cp/ue_configuration.h"
#include "ocudu/e1ap/cu_cp/e1ap_configuration.h"
#include "ocudu/f1ap/cu_cp/f1ap_configuration.h"
#include "ocudu/ntn/ntn_configuration_manager_config.h"
#include "ocudu/ran/cu_cp_types.h"
#include "ocudu/ran/cu_types.h"
#include "ocudu/ran/ntn_location_mapping.h"
#include "ocudu/ran/supported_tracking_area.h"
#include "ocudu/rrc/rrc_ue_config.h"
#include "ocudu/security/security.h"
#include "ocudu/support/io/transport_layer_address.h"

namespace ocudu::ocucp {

class cu_cp_ng_setup_complete_notifier;
class n2_connection_client;
class xnc_connection_gateway;

/// Defines the RRC version.
constexpr unsigned RRC_VERSION = 2U;

/// Parameters of the CU-CP that will report to the 5G core.
struct ran_node_configuration {
  /// The gNodeB identifier.
  gnb_id_t    gnb_id{411, 22};
  std::string ran_node_name = "gnb01";
};

struct mobility_configuration {
  cell_meas_manager_config meas_mgr_config;
  mobility_manager_config  mobility_mgr_config;
};

/// E-UTRA neighbor cell of an NR cell.
struct eutra_neighbor_cell_configuration {
  /// E-UTRA downlink EARFCN.
  uint32_t dl_earfcn;
  /// E-UTRA operating band.
  uint16_t band;
};

/// EPS fallback for IMS voice configuration (TS 23.502 section 4.13.6.1).
struct eps_fallback_configuration {
  /// E-UTRA neighbor cells of each NR cell, in order of preference.
  std::map<nr_cell_identity, std::vector<eutra_neighbor_cell_configuration>> eutra_ncells;
};

/// Operator-declared configuration of one CU-CP logical cell.
///
/// A logical cell is the CU-CP-side managed object for a cell: it carries the operator's administrative
/// intent and exists independently of any DU connection. It is realized when a connected DU reports the
/// corresponding NR Cell Identity in the F1 Setup procedure, and the intent below survives DU restarts.
struct cu_cp_logical_cell_configuration {
  /// NR Cell Identity of the cell.
  nr_cell_identity nci;
  /// Administrative state: when locked, the CU-CP does not activate the cell (neither at F1 setup nor on
  /// AMF reconnection) until it is unlocked by command. Configuration declares unlocked or locked;
  /// shutting_down is held by the CU-CP itself during a graceful stop.
  cell_admin_state admin_state = cell_admin_state::unlocked;
  /// Intended MIB cellBarred state: when true, the CU-CP bars the cell (TS 38.473 Cells to be Barred List)
  /// whenever it is active.
  bool barred = false;
};

/// Configuration passed to CU-CP.
struct cu_cp_configuration {
  struct admission_configuration {
    /// Maximum number of DU connections that the CU-CP may accept.
    unsigned max_nof_dus = 6;
    /// Maximum number of CU-UP connections that the CU-CP may accept.
    unsigned max_nof_cu_ups = 6;
    /// Time after which the CU-CP closes a DU connection that has not completed the F1 Setup, so that it does not
    /// hold a DU connection slot.
    std::chrono::milliseconds f1_setup_timeout{10000};
    /// Time after which the CU-CP closes a CU-UP connection that has not completed the E1 Setup, so that it does not
    /// hold a CU-UP connection slot.
    std::chrono::milliseconds e1_setup_timeout{10000};
    /// Maximum number of UEs that the CU-CP may accept.
    uint32_t max_nof_ues = 8192;
    /// Maximum number of DRBs per UE that the CU-CP will configure.
    uint8_t max_nof_drbs_per_ue = 8;
  };

  struct amf_configuration {
    /// Supported TAs for each AMF.
    std::vector<supported_tracking_area> supported_tas;
    /// Address of the SCTP association with the AMF.
    transport_layer_address amf_addr = transport_layer_address::create_from_string("127.0.0.1");
  };

  struct ngap_configuration {
    /// AMF connection configurations.
    std::vector<amf_configuration> amfs;
    /// Time to wait after a failed AMF reconnection attempt in ms.
    std::chrono::milliseconds amf_reconnection_retry_time = std::chrono::milliseconds{1000};
    /// Time that the NGAP waits for a response from the AMF in milliseconds.
    std::chrono::milliseconds procedure_timeout = std::chrono::milliseconds{5000};
    /// Option to run CU-CP without a core.
    bool no_core = false;
  };

  struct xnc_peer_configuration {
    /// Xn-C peer addresses. Multiple addresses can be provided for SCTP multihoming.
    std::vector<transport_layer_address> peer_addrs;
  };

  struct xnap_configuration {
    /// Time that the XNAP waits for a response in milliseconds (Implementation-defined).
    std::chrono::milliseconds procedure_timeout{1000};
    /// Time that the XNAP waits before retrying the reconnection in milliseconds.
    std::chrono::milliseconds reconnect_timer{10000};
    /// When true, the CU-CP will not initiate outbound XNAP connections but will accept inbound ones.
    bool no_connection_init = false;
    /// XnAP peer configuration.
    std::vector<xnc_peer_configuration> peers;
    /// XnAP peer to Xn-C gateway mapping.
    std::map<xnc_peer_index_t, xnc_gateway_index_t> peer_to_gateway;
  };

  struct rrc_configuration {
    /// Force re-establishment fallback.
    bool force_reestablishment_fallback = false;
    /// Force resume fallback.
    bool force_resume_fallback = false;
    /// Guard time for RRC procedures.
    std::chrono::milliseconds rrc_procedure_guard_time_ms{1000};
    /// Version of the RRC.
    unsigned rrc_version = RRC_VERSION;
    /// Wait time (1..16 s) in the waitTime field of the RRC Reject. This field is mandatory
    /// (TS 38.331 section 6.2.2, RRCReject-IEs field descriptions).
    std::chrono::seconds rrc_reject_wait_time{1};
  };

  struct security_configuration {
    /// Integrity protection algorithms preference list
    security::preferred_integrity_algorithms int_algo_pref_list{security::integrity_algorithm::nia2,
                                                                security::integrity_algorithm::nia1,
                                                                security::integrity_algorithm::nia3,
                                                                security::integrity_algorithm::nia0};
    /// Encryption algorithms preference list
    security::preferred_ciphering_algorithms enc_algo_pref_list{security::ciphering_algorithm::nea0,
                                                                security::ciphering_algorithm::nea2,
                                                                security::ciphering_algorithm::nea1,
                                                                security::ciphering_algorithm::nea3};
    /// Default security if not signaled via NGAP.
    security_indication_t default_security_indication;
  };

  struct bearer_configuration {
    /// PDCP config to use when UE SRB2 are configured.
    srb_pdcp_config srb2_cfg;
    /// Configuration for available 5QI.
    std::unordered_map<five_qi_t, cu_cp_qos_config> drb_config = config_helpers::make_default_cu_cp_qos_config_list();
  };

  struct metrics_layers_configuration {
    /// Enable NGAP metrics.
    bool enable_ngap_metrics = false;
    /// Enable RRC metrics.
    bool enable_rrc_metrics = false;
  };

  struct metrics_configuration {
    /// CU-CP statistics report period.
    std::chrono::seconds         statistics_report_period{1};
    std::chrono::milliseconds    metrics_report_period{0};
    metrics_layers_configuration layers_cfg = {};
  };

  struct pws_configuration {
    /// Maximum number of bytes per SIB7/SIB8 warning message segment (TS 38.473 section 9.3.1.86).
    /// The Warning Message Contents (up to 9600 bytes per TS 38.413 section 9.3.1.37) is split into
    /// chunks of this size; each chunk is encoded as a separate SIB. Must be >= 1.
    uint32_t max_warning_message_segment_size = 150;
  };

  /// NG-RAN node parameters.
  ran_node_configuration node;
  /// Parameters to determine the admission of new CU-UP, DU and UE connections.
  admission_configuration admission;
  /// NGAP layer-specific parameters.
  ngap_configuration ngap;
  /// XNAP layer-specific parameters.
  xnap_configuration xnap;
  /// RRC layer-specific parameters.
  rrc_configuration rrc;
  /// F1AP layer-specific parameters.
  f1ap_configuration f1ap;
  /// E1AP layer-specific parameters.
  e1ap_configuration e1ap;
  /// UE Security-specific parameters.
  security_configuration security;
  /// SRB and DRB configuration of created UEs.
  bearer_configuration bearers;
  /// UE-specific parameters.
  ue_configuration ue;
  /// Parameters related with the mobility of UEs.
  mobility_configuration mobility;
  /// Operator-declared logical cells (see \ref cu_cp_logical_cell_config). Cells reported by DUs that are
  /// not declared here are added dynamically with default (unlocked, unbarred) intent.
  std::vector<cu_cp_logical_cell_configuration> cells;
  /// Parameters related with CU-CP metrics.
  metrics_configuration metrics;
  /// Public Warning System parameters.
  pws_configuration pws;
  /// EPS fallback for IMS voice. Present if EPS fallback is enabled.
  std::optional<eps_fallback_configuration> eps_fallback;
  /// Optional NTN configuration. When present with at least one cell, the CU-CP creates an NTN configuration manager
  /// that periodically refreshes the NTN neighbour cell info of the measurement configuration, fed by DU reference
  /// time reports.
  std::optional<ocudu_ntn::ntn_configuration_manager_config> ntn;
  /// \brief Coarse UE location to TAC mappings, one entry per NTN cell.
  ///
  /// Feeds the UE Location Derived TAC in NR NTN IE of TS 38.413. A cell without an entry never reports a derived
  /// TAC.
  std::vector<ntn_cell_location_mapping> ntn_location_mappings;
};

/// Holds the CU-CP dependencies.
struct cu_cp_dependencies {
  /// N2 connection clients.
  std::vector<n2_connection_client*> n2_gws;
  /// Optional notifier invoked once after a successful NG Setup.
  cu_cp_ng_setup_complete_notifier* ng_setup_notifier = nullptr;
  /// Xn-C gateways.
  std::vector<xnc_connection_gateway*> xnc_gws;
  /// Executor used by the CU-CP.
  task_executor& cu_cp_executor;
  /// Timers used by the CU-CP.
  timer_manager& timers;
  /// CU-CP metrics notifier.
  cu_cp_metrics_report_notifier* metrics_notifier = nullptr;
};

} // namespace ocudu::ocucp

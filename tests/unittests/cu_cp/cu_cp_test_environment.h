// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "../../../lib/cu_cp/cu_cp_controller/amf_connection_manager.h"
#include "test_doubles/mock_amf.h"
#include "test_doubles/mock_cu_up.h"
#include "test_doubles/mock_du.h"
#include "tests/test_doubles/e1ap/e1ap_cu_cp_test_messages.h"
#include "tests/test_doubles/f1ap/f1ap_test_messages.h"
#include "tests/test_doubles/rrc/rrc_test_messages.h"
#include "tests/unittests/cu_cp/test_doubles/mock_xnc_cu_cp.h"
#include "ocudu/cu_cp/cu_cp.h"
#include "ocudu/cu_cp/cu_cp_configuration.h"
#include "ocudu/ran/cu_cp_location_reporting_types.h"
#include "ocudu/ran/ntn_location_mapping.h"
#include "ocudu/ran/plmn_identity.h"
#include "ocudu/support/async/async_test_utils.h"
#include "ocudu/xnap/xnap_message.h"
#include <optional>
#include <unordered_map>

namespace ocudu::ocucp {

struct cu_cp_test_amf_config {
  std::vector<supported_tracking_area> supported_tas;
  /// Injected AMF stub to handle CU-CP PDUs.
  std::unique_ptr<mock_amf> amf_stub;
};

static s_nssai_t               default_s_nssai{slice_service_type{1}, slice_differentiator{}};
static plmn_item               default_plmn_item{plmn_identity::test_value(), std::vector<s_nssai_t>{default_s_nssai}};
static supported_tracking_area default_supported_tracking_area{7, {default_plmn_item}};

struct cu_cp_test_env_params {
  cu_cp_test_env_params(
      unsigned                                                 max_nof_cu_ups_      = 8,
      unsigned                                                 max_nof_dus_         = 8,
      unsigned                                                 max_nof_ues_         = 8192,
      unsigned                                                 max_nof_drbs_per_ue_ = 8,
      const std::vector<std::vector<supported_tracking_area>>& amf_config_ = {{default_supported_tracking_area}},
      bool                                                     trigger_ho_from_measurements_ = true,
      bool                                                     enable_rrc_inactive_          = false,
      bool                                                     enable_xnc_peer_              = false,
      std::chrono::seconds                                     rrc_reject_wait_time_         = std::chrono::seconds{1},
      std::vector<ocucp::cu_cp_logical_cell_configuration>     logical_cells_                = {},
      bool                                                     add_cho_cond_trigger_         = false) :
    max_nof_cu_ups(max_nof_cu_ups_),
    max_nof_dus(max_nof_dus_),
    max_nof_ues(max_nof_ues_),
    max_nof_drbs_per_ue(max_nof_drbs_per_ue_),
    trigger_ho_from_measurements(trigger_ho_from_measurements_),
    enable_rrc_inactive(enable_rrc_inactive_),
    rrc_reject_wait_time(rrc_reject_wait_time_),
    add_cho_cond_trigger(add_cho_cond_trigger_),
    logical_cells(std::move(logical_cells_))
  {
    uint16_t amf_idx = 0;
    for (const auto& supported_tas : amf_config_) {
      amf_configs.emplace(amf_idx, cu_cp_test_amf_config{supported_tas, create_mock_amf()});
      amf_idx++;
    }

    // TODO: support multiple peers.
    if (enable_xnc_peer_) {
      peer_xnc_configs.emplace(0, create_mock_xnc_cu_cp());
    }
  }
  unsigned                                            max_nof_cu_ups;
  unsigned                                            max_nof_dus;
  unsigned                                            max_nof_ues;
  unsigned                                            max_nof_drbs_per_ue;
  std::map<unsigned, cu_cp_test_amf_config>           amf_configs;
  bool                                                trigger_ho_from_measurements;
  bool                                                enable_rrc_inactive;
  std::map<unsigned, std::unique_ptr<mock_xnc_cu_cp>> peer_xnc_configs;
  std::chrono::seconds                                rrc_reject_wait_time;
  /// Add a CHO conditional trigger report config to the neighbour cells of cell 1.
  bool add_cho_cond_trigger;
  /// Prepare a CHO for each UE once it has a DRB (mobility manager trigger_cho_on_ue_setup).
  bool     trigger_cho_on_ue_setup              = false;
  uint32_t pws_max_warning_message_segment_size = 150;
  /// Operator-declared logical cells passed to the CU-CP configuration.
  std::vector<ocucp::cu_cp_logical_cell_configuration> logical_cells;
  /// Coarse UE location to TAC and Mapped Cell ID mapping, per NTN cell.
  std::vector<ntn_cell_location_mapping> ntn_location_mappings;
  /// EPS fallback for IMS voice configuration passed to the CU-CP configuration.
  std::optional<eps_fallback_configuration> eps_fallback;
  /// E-UTRA bands that the UEs report in their UE capabilities.
  std::vector<uint16_t> ue_supported_eutra_bands;
};

class cu_cp_test_environment
{
public:
  struct ue_context {
    rnti_t                                crnti = rnti_t::INVALID_RNTI;
    std::optional<gnb_du_ue_f1ap_id_t>    du_ue_id;
    std::optional<gnb_cu_ue_f1ap_id_t>    cu_ue_id;
    std::optional<ran_ue_id_t>            ran_ue_id;
    std::optional<amf_ue_id_t>            amf_ue_id;
    std::optional<gnb_cu_cp_ue_e1ap_id_t> cu_cp_e1ap_id;
    std::optional<gnb_cu_up_ue_e1ap_id_t> cu_up_e1ap_id;
  };

  explicit cu_cp_test_environment(cu_cp_test_env_params params = {});
  ~cu_cp_test_environment();

  ocudulog::basic_logger& test_logger  = ocudulog::fetch_basic_logger("TEST");
  ocudulog::basic_logger& cu_cp_logger = ocudulog::fetch_basic_logger("CU-CP");

  /// PLMN of the cell in which attach_ue() and reestablish_ue() connect UEs.
  plmn_identity ue_plmn = plmn_identity::test_value();

  cu_cp&          get_cu_cp() { return *cu_cp_inst; }
  mock_amf&       get_amf(size_t amf_index = 0) { return *amf_configs.at(amf_index).amf_stub; }
  mock_du&        get_du(size_t du_index) { return *dus.at(du_index); }
  mock_cu_up&     get_cu_up(size_t cu_up_index) { return *cu_ups.at(cu_up_index); }
  mock_xnc_cu_cp& get_xnc_cu_cp(size_t xnc_index = 0) { return *xnc_peers.at(xnc_index); }

  /// Address of the SCTP association with the AMF, which the CU-CP reports to an Xn-C peer that takes over a UE.
  const transport_layer_address amf_addr = transport_layer_address::create_from_string("10.12.1.100");

  /// PCI of the cell each Xn-C peer advertises at XN setup. A UE reporting this PCI as its failure cell resolves to
  /// the peer, which is what a UE context retrieval relies on.
  static constexpr pci_t xnc_peer_served_pci = 42;

  /// Identity of that same cell. A peer retrieving one of our UEs reports it as the cell the UE accessed, and this
  /// node has to resolve it to derive KgNB* for the target.
  static nr_cell_identity xnc_peer_served_nci() { return nr_cell_identity::create(0x19b0).value(); }

  /// gNB ID each Xn-C peer reports at XN setup. A resuming UE's I-RNTI has to encode it for the peer holding the
  /// context to be resolvable.
  gnb_id_t get_xnc_peer_gnb_id() const
  {
    return gnb_id_t{cu_cp_cfg.node.gnb_id.id + 2, cu_cp_cfg.node.gnb_id.bit_length};
  }

  /// Enqueue PDUs to automatically respond to NG/XN setup procedures and starts the CU-CP.
  void enqueue_procedure_outcome_pdus_and_start_cu_cp();

  /// Start CU-CP connection to AMF and run NG setup procedure to completion.
  void run_ng_setup();

  /// Drop TNL connection between the AMF and the CU-CP.
  bool drop_amf_connection(unsigned amf_idx);

  /// Simulate AMF becoming reachable again and complete the NG Setup procedure.
  /// Returns true if the AMF is successfully reconnected.
  bool reconnect_amf(unsigned amf_idx);

  /// Start CU-CP connection to Xn-C peer CU-CP and run XN setup procedure to completion.
  void run_xn_setup();

  /// Run to completion the NG-RAN Node Configuration Update the CU-CP sends to each Xn-C peer when the cells it serves
  /// change, checking that it reports the given cells as added.
  void run_ngran_node_cfg_update(span<const test_helpers::served_cell_item_info> added_cells);

  /// Establish a TNL connection between a DU and the CU-CP.
  std::optional<unsigned> connect_new_du();

  /// Drop TNL connection between a DU and the CU-CP.
  bool drop_du_connection(unsigned du_idx);

  /// Run F1 setup procedure to completion.
  bool run_f1_setup(unsigned                                                du_idx,
                    gnb_du_id_t                                             gnb_du_id = int_to_gnb_du_id(0x11),
                    const std::vector<test_helpers::served_cell_item_info>& cells     = {
                        test_helpers::served_cell_item_info{}});

  /// Establish a TNL connection between a CU-UP and the CU-CP.
  std::optional<unsigned> connect_new_cu_up();

  /// Drop TNL connection between a CU-UP and the CU-CP.
  bool drop_cu_up_connection(unsigned cu_up_idx);

  /// Run E1 setup procedure to completion
  bool run_e1_setup(unsigned cu_up_idx);

  /// Connect a new UE to CU-CP through a provided DU. It runs the full RRC setup procedure.
  [[nodiscard]] bool connect_new_ue(
      unsigned            du_idx,
      gnb_du_ue_f1ap_id_t du_ue_id,
      rnti_t              crnti,
      plmn_identity       plmn       = plmn_identity::test_value(),
      byte_buffer rrc_setup_complete = test_helpers::pack_ul_dcch_msg(test_helpers::create_rrc_setup_complete()));
  /// Runs the NAS Authentication for a given UE.
  [[nodiscard]] bool authenticate_ue(unsigned du_idx, gnb_du_ue_f1ap_id_t du_ue_id, amf_ue_id_t amf_ue_id);

  /// Runs the Security Mode procedure for a given UE.
  [[nodiscard]] bool setup_ue_security_and_ue_capabilities(
      unsigned                                                   du_idx,
      gnb_du_ue_f1ap_id_t                                        du_ue_id,
      std::optional<cu_cp_core_network_assist_info_for_inactive> cn_assist_info_for_inactive = std::nullopt,
      bool                                                       rrc_inactive_supported      = true,
      std::optional<location_report_request>                     location_reporting_request  = std::nullopt,
      std::optional<byte_buffer>                                 nr_capabilities             = std::nullopt);

  /// Get a Location Report, if one is awaited for.
  std::optional<ngap_message>
  get_location_report_if_required(const std::optional<location_report_request>& location_reporting_request);

  /// Finishes the registration for a given UE.
  [[nodiscard]] bool finish_ue_registration(unsigned du_idx, unsigned cu_up_idx, gnb_du_ue_f1ap_id_t du_ue_id);

  /// Requests PDU Session Resource Setup
  [[nodiscard]] bool
  request_pdu_session_resource_setup(unsigned du_idx, unsigned cu_up_idx, gnb_du_ue_f1ap_id_t du_ue_id);
  /// Runs PDU Session Resource Setup for a given UE.
  [[nodiscard]] bool
  setup_pdu_session(unsigned               du_idx,
                    unsigned               cu_up_idx,
                    gnb_du_ue_f1ap_id_t    du_ue_id,
                    rnti_t                 crnti,
                    gnb_cu_up_ue_e1ap_id_t cu_up_e1ap_id,
                    pdu_session_id_t       psi                          = pdu_session_id_t::min,
                    drb_id_t               drb_id                       = drb_id_t::drb1,
                    qos_flow_id_t          qfi                          = qos_flow_id_t::min,
                    byte_buffer            rrc_reconfiguration_complete = make_byte_buffer("00070e00cc6fcda5").value(),
                    bool                   is_initial_session           = true,
                    std::optional<security_indication_t> security_indication = std::nullopt);

  /// Runs RRC setup, authentication, security, RRC Reconfiguration, PDU session setup for a given UE.
  [[nodiscard]] bool
  attach_ue(unsigned               du_idx,
            unsigned               cu_up_idx,
            gnb_du_ue_f1ap_id_t    du_ue_id,
            rnti_t                 crnti,
            amf_ue_id_t            amf_ue_id,
            gnb_cu_up_ue_e1ap_id_t cu_up_e1ap_id,
            pdu_session_id_t       psi     = pdu_session_id_t::min,
            drb_id_t               drb_id  = drb_id_t::drb1,
            qos_flow_id_t          qfi     = qos_flow_id_t::min,
            byte_buffer rrc_setup_complete = test_helpers::pack_ul_dcch_msg(test_helpers::create_rrc_setup_complete()),
            byte_buffer rrc_reconfiguration_complete = make_byte_buffer("00070e00cc6fcda5").value(),
            std::optional<cu_cp_core_network_assist_info_for_inactive> cn_assist_info_for_inactive = std::nullopt,
            bool                                                       rrc_inactive_supported      = true,
            std::optional<location_report_request>                     location_reporting_request  = std::nullopt,
            std::optional<security_indication_t>                       security_indication         = std::nullopt);

  /// Reestablishes a UE connection, including RRC Reestablishment and RRC Reconfiguration procedures.
  /// \return True if the reestablishment was successful, false if RRC Setup/Reject was performed instead.
  [[nodiscard]] bool reestablish_ue(unsigned            du_idx,
                                    unsigned            cu_up_idx,
                                    gnb_du_ue_f1ap_id_t new_du_ue_id,
                                    rnti_t              new_crnti,
                                    rnti_t              old_crnti,
                                    pci_t               old_pci);

  /// Sends the RRC Reestablishment Request that starts reestablish_ue().
  void send_rrc_reestablishment_request(unsigned            du_idx,
                                        gnb_du_ue_f1ap_id_t new_du_ue_id,
                                        rnti_t              new_crnti,
                                        rnti_t              old_crnti,
                                        pci_t               old_pci);

  /// Runs the reestablishment that send_rrc_reestablishment_request() started, until the CU-CP sends the RRC
  /// Reconfiguration.
  /// \return True if the CU-CP sent the RRC Reconfiguration, false if RRC Setup/Reject was performed instead.
  [[nodiscard]] bool run_reestablishment_until_rrc_reconfiguration(unsigned            du_idx,
                                                                   unsigned            cu_up_idx,
                                                                   gnb_du_ue_f1ap_id_t new_du_ue_id,
                                                                   rnti_t              new_crnti);

  /// Sends the RRC Reconfiguration Complete that ends reestablish_ue().
  void send_rrc_reconfiguration_complete_after_reestablishment(unsigned du_idx, gnb_du_ue_f1ap_id_t new_du_ue_id);

  /// Tick the CU-CP clock.
  void tick();

  /// Keep ticking the CU-CP clock until the condition provided returns true.
  bool
  tick_until(std::chrono::milliseconds timeout, const std::function<bool()>& stop_condition, bool real_time = true);

  /// \brief Ticks the CU-CP clock until \c is_ready returns true, evaluating \c is_ready on the CU-CP worker
  /// thread rather than the calling thread.
  ///
  /// Use this (instead of \c tick_until) when the condition reads state that is only safe to observe from the
  /// CU-CP worker thread, e.g. an async task's completion flag. Unlike \c tick_until, \c is_ready must NOT call
  /// tick_until() or any of the wait_for_*_tx_pdu() helpers (directly or indirectly): those recursively dispatch
  /// a blocking task to this same worker and would deadlock if invoked while already running on it.
  bool wait_ready_on_cu_cp_worker(std::chrono::milliseconds timeout, const std::function<bool()>& is_ready);

  /// \brief Runs \c task on the CU-CP worker thread and blocks until it has completed.
  void run_on_cu_cp_worker(const std::function<void()>& task);

  /// \brief A CU-CP task that is created, launched and destroyed on the CU-CP worker thread.
  ///
  /// The CU-CP command handlers read and mutate CU-CP state both when their task is created and while it runs, so
  /// the task is kept on the CU-CP worker for its whole lifetime. Pass the object to \c wait_for_task_result to
  /// get the result of the task, once the DU/CU-UP/AMF interaction the task needs to complete has been performed.
  template <typename T>
  class launched_cu_cp_task
  {
  public:
    launched_cu_cp_task(cu_cp_test_environment& env_, const std::function<async_task<T>()>& make_task) : env(env_)
    {
      env.run_on_cu_cp_worker([this, &make_task]() {
        task.emplace(make_task());
        launcher.emplace(task.value());
      });
    }
    launched_cu_cp_task(const launched_cu_cp_task&)            = delete;
    launched_cu_cp_task& operator=(const launched_cu_cp_task&) = delete;
    ~launched_cu_cp_task()
    {
      env.run_on_cu_cp_worker([this]() {
        launcher.reset();
        task.reset();
      });
    }

    lazy_task_launcher<T>& get_launcher() { return launcher.value(); }

  private:
    cu_cp_test_environment&              env;
    std::optional<async_task<T>>         task;
    std::optional<lazy_task_launcher<T>> launcher;
  };

  /// \brief Waits for a previously launched CU-CP task to complete, ticking the CU-CP clock as needed, and
  /// returns its result. Callers are expected to have already launched \c launcher (e.g. via a
  /// \c lazy_task_launcher wrapping the task returned by a CU-CP command handler) and to have performed any
  /// DU/CU-UP/AMF interaction required for the task to reach completion.
  template <typename T>
  T wait_for_task_result(lazy_task_launcher<T>&    launcher,
                         std::chrono::milliseconds timeout = std::chrono::milliseconds{500})
  {
    bool ready = wait_ready_on_cu_cp_worker(timeout, [&launcher]() { return launcher.ready(); });
    ocudu_assert(ready, "CU-CP task did not complete within {}ms", timeout.count());
    if constexpr (not std::is_void_v<T>) {
      ocudu_assert(launcher.result.has_value(), "CU-CP task completed without a result");
      return std::move(launcher.result).value();
    }
  }

  /// \brief Waits for a CU-CP task launched on the CU-CP worker to complete and returns its result.
  template <typename T>
  T wait_for_task_result(launched_cu_cp_task<T>&   task,
                         std::chrono::milliseconds timeout = std::chrono::milliseconds{500})
  {
    return wait_for_task_result(task.get_launcher(), timeout);
  }

  /// Tick CU-CP timer until a NGAP PDU is sent.
  bool wait_for_ngap_tx_pdu(ngap_message&             ngap_pdu,
                            std::chrono::milliseconds timeout = std::chrono::milliseconds{500},
                            unsigned                  amf_idx = 0);

  bool wait_for_xnap_tx_pdu(unsigned                  xnc_peer_idx,
                            xnap_message&             xnap_pdu,
                            std::chrono::milliseconds timeout = std::chrono::milliseconds{500});

  bool wait_for_e1ap_tx_pdu(unsigned                  cu_up_idx,
                            e1ap_message&             e1ap_pdu,
                            std::chrono::milliseconds timeout = std::chrono::milliseconds{500});

  bool wait_for_f1ap_tx_pdu(unsigned                  du_idx,
                            f1ap_message&             f1ap_pdu,
                            std::chrono::milliseconds timeout = std::chrono::milliseconds{500});

  const cu_cp_test_env_params& get_test_env_params() const { return params; }

  const ue_context* find_ue_context(unsigned du_idx, gnb_du_ue_f1ap_id_t du_ue_id) const;

  /// Stores the F1AP IDs of the new UE-associated logical F1-connection of a UE, e.g. after an RRC Resume.
  void update_ue_f1ap_ids(unsigned            du_idx,
                          gnb_du_ue_f1ap_id_t old_du_ue_id,
                          gnb_du_ue_f1ap_id_t new_du_ue_id,
                          gnb_cu_ue_f1ap_id_t new_cu_ue_id);

  /// Get CU-CP configuration used to instantiate CU-CP.
  const cu_cp_configuration& get_cu_cp_cfg() const { return cu_cp_cfg; }

  // Helper functions
  [[nodiscard]] expected<e1ap_message> send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(
      const ngap_message& pdu_session_resource_setup_request,
      unsigned            du_idx,
      unsigned            cu_up_idx,
      gnb_du_ue_f1ap_id_t du_ue_id);

  [[nodiscard]] bool send_pdu_session_resource_setup_request_and_await_bearer_context_modification_request(
      const ngap_message& pdu_session_resource_setup_request,
      unsigned            cu_up_idx);

  /// \brief Waits for the UE Context Modification Request with the gNB-DU Configuration Query that the CU-CP sends to
  /// the source DU of a handover, and answers it with the cellGroupConfig of the UE.
  [[nodiscard]] bool await_gnb_du_cfg_query_and_send_ue_context_modification_response(
      unsigned    du_idx,
      byte_buffer cell_group_cfg = test_helpers::create_cell_group_config());

  [[nodiscard]] bool send_bearer_context_setup_response_and_await_ue_context_modification_request(
      unsigned                                                        du_idx,
      unsigned                                                        cu_up_idx,
      gnb_du_ue_f1ap_id_t                                             du_ue_id,
      gnb_cu_up_ue_e1ap_id_t                                          cu_up_e1ap_id,
      const std::map<pdu_session_id_t, std::vector<drb_test_params>>& pdu_sessions_to_add =
          {{uint_to_pdu_session_id(1), {drb_test_params{drb_id_t::drb1, uint_to_qos_flow_id(1)}}}},
      const std::vector<pdu_session_id_t>& pdu_sessions_to_fail = {});

  [[nodiscard]] bool
  send_bearer_context_modification_response_and_await_ue_context_modification_request(unsigned            du_idx,
                                                                                      unsigned            cu_up_idx,
                                                                                      gnb_du_ue_f1ap_id_t du_ue_id,
                                                                                      pdu_session_id_t    psi,
                                                                                      drb_id_t            drb_id,
                                                                                      qos_flow_id_t       qfi);

  [[nodiscard]] bool
  send_ue_context_modification_response_and_await_bearer_context_modification_request(unsigned            du_idx,
                                                                                      unsigned            cu_up_idx,
                                                                                      gnb_du_ue_f1ap_id_t du_ue_id,
                                                                                      rnti_t              crnti);

  [[nodiscard]] bool send_bearer_context_modification_response_and_await_rrc_reconfiguration(
      unsigned                                           du_idx,
      unsigned                                           cu_up_idx,
      gnb_du_ue_f1ap_id_t                                du_ue_id,
      const std::map<pdu_session_id_t, drb_test_params>& pdu_sessions_to_add = {},
      const std::map<pdu_session_id_t, drb_id_t>& pdu_sessions_to_modify   = {{pdu_session_id_t::min, drb_id_t::drb1}},
      const std::optional<std::vector<srb_id_t>>& expected_srbs_to_add_mod = std::nullopt,
      const std::optional<std::vector<drb_id_t>>& expected_drbs_to_add_mod = std::nullopt,
      const std::vector<pdu_session_id_t>&        pdu_sessions_failed_to_modify = {});

  [[nodiscard]] bool send_rrc_reconfiguration_complete_and_await_pdu_session_setup_response(
      unsigned                             du_idx,
      gnb_du_ue_f1ap_id_t                  du_ue_id,
      byte_buffer                          rrc_reconfiguration_complete,
      const std::vector<pdu_session_id_t>& expected_pdu_sessions_to_setup,
      const std::vector<pdu_session_id_t>& expected_pdu_sessions_failed_to_setup);

  rrc_timers_t rrc_test_timer_values;

  /// Last NG-RAN Node Configuration Update the CU-CP sent to an Xn-C peer.
  xnap_message last_ngran_node_cfg_update;

private:
  class worker_manager;

  /// Generates the NG Setup Response of an AMF, which supports every PLMN that the CU-CP configures for the AMF.
  ngap_message generate_amf_ng_setup_response(unsigned amf_idx) const;

  cu_cp_test_env_params params;
  cu_cp_configuration   cu_cp_cfg;

  /// Workers for CU-CP.
  std::unique_ptr<worker_manager> cu_cp_workers;

  /// Timers for CU-CP.
  timer_manager timers;

  cu_cp_dependencies cu_cp_deps;

  /// Notifiers for the CU-CP interface.
  std::map<unsigned, cu_cp_test_amf_config> amf_configs;

  // Emulated Xn-C peer CU-CP nodes.
  std::map<unsigned, std::unique_ptr<mock_xnc_cu_cp>> xnc_peers;
  unsigned                                            next_xnc_peer_idx = 0;

  // Emulated CU-UP nodes.
  std::unordered_map<unsigned, std::unique_ptr<mock_cu_up>> cu_ups;
  unsigned                                                  next_cu_up_idx = 0;

  // Emulated DU nodes.
  std::unordered_map<unsigned, std::unique_ptr<mock_du>> dus;
  unsigned                                               next_du_idx = 0;

  // Attached UEs.
  std::unordered_map<ran_ue_id_t, ue_context>                              attached_ues;
  std::map<unsigned, std::unordered_map<gnb_du_ue_f1ap_id_t, ran_ue_id_t>> du_ue_id_to_ran_ue_id_map;

  /// CU-CP instance.
  std::unique_ptr<cu_cp> cu_cp_inst;
};

} // namespace ocudu::ocucp

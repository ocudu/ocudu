// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// Shared CU-CP fuzzing environment.
///
/// Builds a real CU-CP with stub AMF, CU-UP and DU peers attached, and brings UEs up on it, so that
/// a harness only has to describe what it injects and where. The stubs hold no per-UE state: the
/// identifiers and PDCP state belong to the UE object, which is created and released per input so
/// that a crash reproduces from its input file alone.
///
/// See tests/fuzz/README.md for build instructions and run commands.

#pragma once

#include "lib/xnap/procedures/ngran_node_cfg_update_asn1_helpers.h"
#include "tests/test_doubles/e1ap/e1ap_cu_cp_test_messages.h"
#include "tests/test_doubles/f1ap/f1ap_test_message_validators.h"
#include "tests/test_doubles/f1ap/f1ap_test_messages.h"
#include "tests/test_doubles/rrc/rrc_test_messages.h"
#include "tests/test_doubles/security/security_test_keys.h"
#include "tests/unittests/ngap/ngap_test_messages.h"
#include "tests/unittests/xnap/xnap_test_messages.h"
#include "ocudu/adt/byte_buffer.h"
#include "ocudu/adt/mutexed_mpmc_queue.h"
#include "ocudu/asn1/asn1_dispatch.h"
#include "ocudu/asn1/f1ap/f1ap_pdu_contents_ue.h"
#include "ocudu/asn1/ngap/common.h"
#include "ocudu/asn1/ngap/ngap.h"
#include "ocudu/asn1/ngap/ngap_ies.h"
#include "ocudu/asn1/ngap/ngap_pdu_contents.h"
#include "ocudu/asn1/rrc_nr/cell_group_config.h"
#include "ocudu/asn1/rrc_nr/dl_dcch_msg.h"
#include "ocudu/asn1/xnap/xnap_pdu_contents.h"
#include "ocudu/cu_cp/cu_cp.h"
#include "ocudu/cu_cp/cu_cp_configuration_helpers.h"
#include "ocudu/cu_cp/cu_cp_factory.h"
#include "ocudu/e1ap/common/e1ap_message.h"
#include "ocudu/e1ap/cu_cp/cu_cp_e1_handler.h"
#include "ocudu/f1ap/cu_cp/cu_cp_f1c_handler.h"
#include "ocudu/f1ap/f1ap_message.h"
#include "ocudu/ngap/gateways/n2_connection_client.h"
#include "ocudu/ngap/ngap_message.h"
#include "ocudu/ocudulog/ocudulog.h"
#include "ocudu/pcap/dlt_pcap.h"
#include "ocudu/pdcp/pdcp_config.h"
#include "ocudu/pdcp/pdcp_factory.h"
#include "ocudu/pdcp/pdcp_rx.h"
#include "ocudu/pdcp/pdcp_tx.h"
#include "ocudu/ran/plmn_identity.h"
#include "ocudu/security/security.h"
#include "ocudu/support/async/async_no_op_task.h"
#include "ocudu/support/executors/inline_task_executor.h"
#include "ocudu/support/executors/task_worker.h"
#include "ocudu/support/timers.h"
#include "ocudu/xnap/cu_cp_xnc_handler.h"
#include "ocudu/xnap/gateways/xnc_connection_gateway.h"
#include "ocudu/xnap/xnap_message.h"
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <set>
#include <string_view>
#include <thread>

namespace ocudu::ocucp::fuzz {

/// UE state reached before a harness injects its payload.
enum class ue_state : uint8_t {
  /// UE created by an Initial UL RRC Message Transfer, awaiting RRCSetupComplete.
  awaiting_setup_complete = 0,
  /// RRCSetupComplete handled. SRB1 is up, AS security is not active.
  connected = 1,
  /// AS security activated on SRB1, UE capabilities transferred and SRB2 created.
  secured = 2,
  /// Secured, and a PDU session setup run up to the RRCReconfiguration adding its DRB, which awaits the
  /// RRCReconfigurationComplete.
  awaiting_reconfiguration_complete = 3,
};

// ---------------------------------------------------------------------------
// fuzz_amf - replaces the SCTP N2 gateway
// ---------------------------------------------------------------------------

/// Thread-safe N2 connection client used instead of a real SCTP gateway.
class fuzz_amf : public n2_connection_client
{
  using pdu_queue = concurrent_queue<ngap_message,
                                     concurrent_queue_policy::locking_mpmc,
                                     concurrent_queue_wait_policy::condition_variable>;

public:
  fuzz_amf() : rx_pdus(512), pending_auto_tx(16) {}

  std::unique_ptr<ngap_message_notifier>
  handle_cu_cp_connection_request(std::unique_ptr<ngap_rx_message_notifier> notifier) override
  {
    rx_pdu_notifier = std::move(notifier);
    return std::make_unique<tx_notifier>(*this);
  }

  /// Deliver a decoded NGAP message to the CU-CP (AMF to CU-CP direction).
  void push_tx_pdu(const ngap_message& msg)
  {
    if (rx_pdu_notifier) {
      rx_pdu_notifier->on_new_message(msg);
    }
  }

  /// Pre-queue a response the AMF sends in reply to the next CU-CP message.
  void enqueue_auto_response(const ngap_message& msg) { pending_auto_tx.push_blocking(msg); }

  /// Pop the next PDU sent by the CU-CP to the AMF. Returns false if empty.
  bool try_pop_rx_pdu(ngap_message& pdu) { return rx_pdus.try_pop(pdu); }

private:
  class tx_notifier : public ngap_message_notifier
  {
  public:
    explicit tx_notifier(fuzz_amf& parent_) : parent(parent_) {}
    ~tx_notifier() override { parent.rx_pdu_notifier.reset(); }

    [[nodiscard]] bool on_new_message(const ngap_message& msg) override
    {
      ngap_message auto_resp;
      if (parent.pending_auto_tx.try_pop(auto_resp)) {
        parent.push_tx_pdu(auto_resp);
      }
      parent.rx_pdus.push_blocking(msg);
      return true;
    }

  private:
    fuzz_amf& parent;
  };

  std::unique_ptr<ngap_rx_message_notifier> rx_pdu_notifier;
  pdu_queue                                 rx_pdus;
  pdu_queue                                 pending_auto_tx;
};

/// Build the answer the AMF gives to a UE-associated request of the CU-CP. Returns nothing for any other message.
///
/// A UE Context Release Request is answered with a UE Context Release Command, as in TS 38.413 section 8.3.2. A
/// Handover Required is answered with a Handover Command, as in TS 38.413 section 8.4.1, so that the UE is handed over
/// to the cell of another gNB.
inline std::optional<ngap_message> make_amf_answer(const ngap_message& msg)
{
  if (msg.pdu.type().value != asn1::ngap::ngap_pdu_c::types_opts::init_msg) {
    return std::nullopt;
  }
  using init_types = asn1::ngap::ngap_elem_procs_o::init_msg_c::types_opts;
  if (msg.pdu.init_msg().value.type().value == init_types::ho_required) {
    const auto& req = msg.pdu.init_msg().value.ho_required();
    return generate_valid_handover_command(uint_to_amf_ue_id(req->amf_ue_ngap_id),
                                           uint_to_ran_ue_id(req->ran_ue_ngap_id));
  }
  if (msg.pdu.init_msg().value.type().value != init_types::ue_context_release_request) {
    return std::nullopt;
  }
  const auto& req = msg.pdu.init_msg().value.ue_context_release_request();

  ngap_message cmd = {};
  cmd.pdu.set_init_msg();
  cmd.pdu.init_msg().load_info_obj(ASN1_NGAP_ID_UE_CONTEXT_RELEASE);
  auto& release_cmd                      = cmd.pdu.init_msg().value.ue_context_release_cmd();
  auto& ue_id_pair                       = release_cmd->ue_ngap_ids.set_ue_ngap_id_pair();
  ue_id_pair.amf_ue_ngap_id              = req->amf_ue_ngap_id;
  ue_id_pair.ran_ue_ngap_id              = req->ran_ue_ngap_id;
  release_cmd->cause.set_radio_network() = asn1::ngap::cause_radio_network_opts::options::radio_conn_with_ue_lost;
  return cmd;
}

// ---------------------------------------------------------------------------
// fuzz_xnc_peer - replaces the SCTP Xn-C gateway
// ---------------------------------------------------------------------------

/// Thread-safe Xn-C peer gNB, which the CU-CP connects to when it starts.
class fuzz_xnc_peer : public xnc_connection_gateway
{
  using pdu_queue = concurrent_queue<xnap_message,
                                     concurrent_queue_policy::locking_mpmc,
                                     concurrent_queue_wait_policy::condition_variable>;

public:
  fuzz_xnc_peer() : rx_pdus(512), pending_auto_tx(16) {}

  async_task<bool> connect_to_peer(std::vector<transport_layer_address> /*peer_addrs*/) override
  {
    // The association comes up at once, as a real gateway reports SCTP_COMM_UP.
    if (xnc_handler != nullptr and rx_pdu_notifier == nullptr) {
      rx_pdu_notifier = xnc_handler->handle_new_xnc_cu_cp_connection(
          std::make_unique<tx_notifier>(*this),
          sctp_association_info{.assoc_id = 1, .peer_addr = transport_layer_address::create_from_string("127.0.0.2")});
    }
    return launch_no_op_task(true);
  }
  void                    attach_cu_cp(cu_cp_xnc_handler& handler) override { xnc_handler = &handler; }
  bool                    listen() override { return true; }
  void                    stop() override {}
  std::optional<uint16_t> get_listen_port() const override { return std::nullopt; }

  bool connected() const { return rx_pdu_notifier != nullptr; }

  /// Close the association, as the CU-CP sees the peer go away.
  void disconnect() { rx_pdu_notifier.reset(); }

  /// Deliver a decoded XnAP message to the CU-CP (peer to CU-CP direction).
  void push_tx_pdu(const xnap_message& msg)
  {
    if (rx_pdu_notifier) {
      rx_pdu_notifier->on_new_message(msg);
    }
  }

  /// Pre-queue a response the peer sends in reply to the next CU-CP message.
  void enqueue_auto_response(const xnap_message& msg) { pending_auto_tx.push_blocking(msg); }

  /// Whether the peer sent every pre-queued response.
  bool auto_responses_sent() const { return pending_auto_tx.empty(); }

  /// Pop the next PDU sent by the CU-CP to the peer. Returns false if empty.
  bool try_pop_rx_pdu(xnap_message& pdu) { return rx_pdus.try_pop(pdu); }

private:
  class tx_notifier : public xnap_message_notifier
  {
  public:
    explicit tx_notifier(fuzz_xnc_peer& parent_) : parent(parent_) {}
    ~tx_notifier() override { parent.rx_pdu_notifier.reset(); }

    [[nodiscard]] bool on_new_message(const xnap_message& msg) override
    {
      xnap_message auto_resp;
      if (parent.pending_auto_tx.try_pop(auto_resp)) {
        parent.push_tx_pdu(auto_resp);
      }
      parent.rx_pdus.push_blocking(msg);
      return true;
    }

  private:
    fuzz_xnc_peer& parent;
  };

  cu_cp_xnc_handler*                     xnc_handler = nullptr;
  std::unique_ptr<xnap_message_notifier> rx_pdu_notifier;
  pdu_queue                              rx_pdus;
  pdu_queue                              pending_auto_tx;
};

// ---------------------------------------------------------------------------
// du_srb_pdcp_tx - DU-side PDCP TX entity for one SRB
// ---------------------------------------------------------------------------

/// K_gNB carried by the Initial Context Setup Request the harness injects.
constexpr std::string_view k_gnb_hex = "fe0d9f168ecba3379d8d9a1830b8230a07f827ac3c35c8a2a8b2c80e1118dd66";

/// Derive the security context the CU-CP arrives at for this UE.
///
/// The CU-CP runs the same derivation over the K_gNB and the UE security capabilities of the
/// Initial Context Setup Request, using the algorithm preferences configured below, so both sides
/// end up with the same keys and algorithms. A mismatch is not silent: the CU-CP would reject the
/// SecurityModeComplete on integrity failure and the UE bring-up would fail.
inline security::security_context make_security_context()
{
  security::security_context sec_ctxt = {};
  sec_ctxt.k                          = test_helpers::make_sec_key(std::string{k_gnb_hex});
  std::fill(sec_ctxt.supported_int_algos.begin(), sec_ctxt.supported_int_algos.end(), true);
  std::fill(sec_ctxt.supported_enc_algos.begin(), sec_ctxt.supported_enc_algos.end(), true);

  sec_ctxt.select_algorithms({security::integrity_algorithm::nia2,
                              security::integrity_algorithm::nia1,
                              security::integrity_algorithm::nia3,
                              security::integrity_algorithm::nia0},
                             {security::ciphering_algorithm::nea0,
                              security::ciphering_algorithm::nea2,
                              security::ciphering_algorithm::nea1,
                              security::ciphering_algorithm::nea3});
  sec_ctxt.generate_as_keys();
  return sec_ctxt;
}

/// PDCP TX entity that packs RRC messages the way the UE does, so that the CU-CP's SRB RX entity
/// accepts them once security is active.
///
/// Without this the RRC container would carry a zero MAC-I, which the CU-CP drops on integrity
/// failure before RRC sees it, and the UE would be released.
///
/// The RX side of the entity is never used, but the factory binds its notifiers to references, so
/// they are implemented here as no-ops instead of passing null pointers.
class du_srb_pdcp_tx : public pdcp_tx_lower_notifier,
                       public pdcp_tx_upper_control_notifier,
                       public pdcp_rx_upper_data_notifier,
                       public pdcp_rx_upper_control_notifier
{
public:
  du_srb_pdcp_tx(srb_id_t srb_id, uint32_t ue_index, timer_factory timers, task_executor& ctrl_exec)
  {
    pdcp_entity_creation_message msg{};
    msg.ue_index = ue_index;
    msg.rb_id    = srb_id;
    msg.config   = pdcp_make_default_srb_config();
    // The CU-CP's SRB entity receives in the uplink direction, so this one transmits in it.
    msg.config.tx.direction    = pdcp_security_direction::uplink;
    msg.tx_lower               = this;
    msg.tx_upper_cn            = this;
    msg.rx_upper_dn            = this;
    msg.rx_upper_cn            = this;
    msg.ue_ctrl_timer_factory  = timers;
    msg.ue_dl_executor         = &inline_executor;
    msg.ue_ul_executor         = &inline_executor;
    msg.ue_ctrl_executor       = &ctrl_exec;
    msg.crypto_executor        = &inline_executor;
    msg.max_nof_crypto_workers = 1;

    entity = create_pdcp_entity(msg);
  }

  /// Apply the AS security configuration, mirroring what the UE does on SecurityModeCommand.
  ///
  /// SRBs are integrity protected but never ciphered by the CU-CP's SRB entities, so ciphering
  /// stays off on this side too.
  void enable_security(const security::sec_128_as_config& sec_cfg)
  {
    entity->get_tx_upper_control_interface().configure_security(
        sec_cfg, security::integrity_enabled::on, security::ciphering_enabled::off);
  }

  /// Pack an RRC message into a PDCP PDU. Returns an empty buffer if the entity produced nothing.
  byte_buffer pack(byte_buffer rrc_pdu)
  {
    packed_pdu.clear();
    entity->get_tx_upper_data_interface().handle_sdu(std::move(rrc_pdu));
    return std::move(packed_pdu);
  }

  // pdcp_tx_lower_notifier
  void on_new_pdu(byte_buffer pdu, bool /*is_retx*/) override { packed_pdu = std::move(pdu); }
  void on_discard_pdu(uint32_t /*pdcp_sn*/) override {}

  // pdcp_tx_upper_control_notifier and pdcp_rx_upper_control_notifier
  void on_protocol_failure() override {}
  void on_max_count_reached() override {}
  void on_resume_required() override {}
  void on_integrity_failure() override {}

  // pdcp_rx_upper_data_notifier
  void on_new_sdu(byte_buffer /*sdu*/, bool /*integrity_verified*/) override {}

private:
  inline_task_executor         inline_executor;
  std::unique_ptr<pdcp_entity> entity;
  byte_buffer                  packed_pdu;
};

// ---------------------------------------------------------------------------
// fuzz_du - replaces the SCTP F1-C gateway
// ---------------------------------------------------------------------------

/// Thread-safe DU stub attached to the CU-CP's F1-C handler.
///
/// Holds no per-UE state: the harness tracks the UE identifiers it allocates, so that nothing
/// accumulates across inputs.
class fuzz_du
{
  using pdu_queue = concurrent_queue<f1ap_message,
                                     concurrent_queue_policy::locking_mpmc,
                                     concurrent_queue_wait_policy::condition_variable>;

public:
  explicit fuzz_du(cu_cp_f1c_handler& cu_cp_f1c) : dl_pdus(1024), requests(64)
  {
    tx_pdu_notifier = cu_cp_f1c.handle_new_du_connection(std::make_unique<rx_pdu_notifier>(*this));
  }

  bool connected() const { return tx_pdu_notifier != nullptr; }

  /// Deliver an F1AP message to the CU-CP (DU to CU-CP direction).
  void push_ul_pdu(const f1ap_message& msg)
  {
    if (tx_pdu_notifier) {
      tx_pdu_notifier->on_new_message(msg);
    }
  }

  /// Pop the next PDU sent by the CU-CP to the DU. Returns false if empty.
  bool try_pop_dl_pdu(f1ap_message& msg) { return dl_pdus.try_pop(msg); }

  /// Pop the next UE Context Modification Request, Release Command or handover UE Context Setup Request the DU has not
  /// answered yet. Returns false if empty.
  bool try_pop_request(f1ap_message& msg) { return requests.try_pop(msg); }

private:
  class rx_pdu_notifier : public f1ap_message_notifier
  {
  public:
    explicit rx_pdu_notifier(fuzz_du& parent_) : parent(parent_) {}

    void on_new_message(const f1ap_message& msg) override
    {
      // The requests are also left in the DL queue, since they can carry an RRC message.
      if (is_request(msg)) {
        parent.requests.push_blocking(msg);
      }
      parent.dl_pdus.push_blocking(msg);
    }

  private:
    static bool is_request(const f1ap_message& msg)
    {
      if (msg.pdu.type().value != asn1::f1ap::f1ap_pdu_c::types_opts::init_msg) {
        return false;
      }
      using init_types = asn1::f1ap::f1ap_elem_procs_o::init_msg_c::types_opts;
      switch (msg.pdu.init_msg().value.type().value) {
        case init_types::ue_context_mod_request:
        case init_types::ue_context_release_cmd:
          return true;
        case init_types::ue_context_setup_request:
          // A UE Context Setup Request names a DU UE only when it is for a UE the DU already serves. One that doesn't
          // creates the target UE of a handover, which no UE steps through.
          return not msg.pdu.init_msg().value.ue_context_setup_request()->gnb_du_ue_f1ap_id_present;
        default:
          return false;
      }
    }

  private:
    fuzz_du& parent;
  };

  std::unique_ptr<f1ap_message_notifier> tx_pdu_notifier;
  pdu_queue                              dl_pdus;
  pdu_queue                              requests;
};

/// Build the UE Context Modification Response a DU sends when it accepts the request, as in TS 38.473
/// section 8.3.4.2.
inline f1ap_message make_ue_context_modification_response(const f1ap_message& msg)
{
  const auto& req = msg.pdu.init_msg().value.ue_context_mod_request();
  return test_helpers::generate_ue_context_modification_response(int_to_gnb_du_ue_f1ap_id(req->gnb_du_ue_f1ap_id),
                                                                 int_to_gnb_cu_ue_f1ap_id(req->gnb_cu_ue_f1ap_id));
}

// ---------------------------------------------------------------------------
// Cells and measurement configuration
// ---------------------------------------------------------------------------

/// gNB of the CU-CP, which is also the gNB of the cells the mock DU serves.
constexpr gnb_id_t fuzz_gnb_id = {411, 22};

/// Cells the mock DU serves. UEs are created on the first one; the second one is the target of intra-CU handovers.
inline std::vector<test_helpers::served_cell_item_info> make_du_cells()
{
  std::vector<test_helpers::served_cell_item_info> cells(2);
  cells[0].nci = nr_cell_identity::create(fuzz_gnb_id, 0).value();
  cells[0].pci = 0;
  cells[1].nci = nr_cell_identity::create(fuzz_gnb_id, 1).value();
  cells[1].pci = 2;
  return cells;
}

/// PCI of a cell of another gNB, which the UE can report as a neighbour so that the CU-CP starts an inter-CU handover
/// over NGAP.
constexpr pci_t external_cell_pci = 3;

/// gNB of the Xn-C peer.
constexpr gnb_id_t xn_peer_gnb_id = {fuzz_gnb_id.id + 2, fuzz_gnb_id.bit_length};

/// PCI of the cell of the Xn-C peer, which the UE can report as a neighbour so that the CU-CP starts an inter-CU
/// handover over XnAP.
constexpr pci_t xn_peer_cell_pci = 4;

/// Cell of the Xn-C peer.
inline nr_cell_identity make_xn_peer_nci()
{
  return nr_cell_identity::create(xn_peer_gnb_id, 0).value();
}

/// Report configurations of the measurement configuration.
inline const report_cfg_id_t periodic_report_cfg_id = uint_to_report_cfg_id(1);
inline const report_cfg_id_t event_a3_report_cfg_id = uint_to_report_cfg_id(2);

/// Measurement configuration that makes each DU cell a neighbour of the other and the external cell a neighbour of the
/// first one, as cu_cp_test_environment does. A MeasurementReport naming a neighbour then triggers a handover to it.
inline cell_meas_manager_config make_meas_config()
{
  const std::vector<test_helpers::served_cell_item_info> du_cells        = make_du_cells();
  const gnb_id_t                                         external_gnb_id = {fuzz_gnb_id.id + 1, fuzz_gnb_id.bit_length};
  const nr_cell_identity external_nci = nr_cell_identity::create(external_gnb_id, 0).value();

  cell_meas_manager_config cfg;

  // The DU cells are completed by the F1 Setup, which reports their PCI, band and SSB.
  cell_meas_config cell_1;
  cell_1.periodic_report_cfg_id             = periodic_report_cfg_id;
  cell_1.serving_cell_cfg.gnb_id_bit_length = fuzz_gnb_id.bit_length;
  cell_1.serving_cell_cfg.nci               = du_cells[0].nci;
  cell_1.ncells.push_back({du_cells[1].nci, {event_a3_report_cfg_id}});
  cell_1.ncells.push_back({external_nci, {event_a3_report_cfg_id}});
  cell_1.ncells.push_back({make_xn_peer_nci(), {event_a3_report_cfg_id}});
  cfg.cells.emplace(du_cells[0].nci, cell_1);

  cell_meas_config cell_2;
  cell_2.periodic_report_cfg_id             = periodic_report_cfg_id;
  cell_2.serving_cell_cfg.gnb_id_bit_length = fuzz_gnb_id.bit_length;
  cell_2.serving_cell_cfg.nci               = du_cells[1].nci;
  cell_2.ncells.push_back({du_cells[0].nci, {event_a3_report_cfg_id}});
  cfg.cells.emplace(du_cells[1].nci, cell_2);

  // No DU reports the external cell, so its configuration is complete from the start.
  cell_meas_config external_cell;
  external_cell.periodic_report_cfg_id             = periodic_report_cfg_id;
  external_cell.serving_cell_cfg.gnb_id_bit_length = external_gnb_id.bit_length;
  external_cell.serving_cell_cfg.nci               = external_nci;
  external_cell.serving_cell_cfg.pci               = external_cell_pci;
  external_cell.serving_cell_cfg.plmn              = plmn_identity::test_value();
  external_cell.serving_cell_cfg.tac               = 7;
  external_cell.serving_cell_cfg.ssb_arfcn         = 632628;
  external_cell.serving_cell_cfg.band              = nr_band::n78;
  external_cell.serving_cell_cfg.ssb_scs           = subcarrier_spacing::kHz15;
  external_cell.serving_cell_cfg.ssb_mtc = rrc_ssb_mtc{{rrc_periodicity_and_offset::periodicity_t::sf20, 0}, 5};
  external_cell.ncells.push_back({du_cells[0].nci, {event_a3_report_cfg_id}});
  cfg.cells.emplace(external_nci, external_cell);

  // The cell of the Xn-C peer is on a frequency of its own: the CU-CP hands a UE over to the gNB of the cell whose
  // frequency an A3 report is for, rather than to the gNB of the cell it names.
  cell_meas_config xn_peer_cell                   = external_cell;
  xn_peer_cell.serving_cell_cfg.gnb_id_bit_length = xn_peer_gnb_id.bit_length;
  xn_peer_cell.serving_cell_cfg.nci               = make_xn_peer_nci();
  xn_peer_cell.serving_cell_cfg.pci               = xn_peer_cell_pci;
  xn_peer_cell.serving_cell_cfg.ssb_arfcn         = 621300;
  xn_peer_cell.serving_cell_cfg.ssb_scs           = subcarrier_spacing::kHz30;
  cfg.cells.emplace(make_xn_peer_nci(), xn_peer_cell);

  // A periodic report triggers a handover to a neighbour reported stronger than the serving cell.
  rrc_periodical_report_cfg periodical = {};
  periodical.rs_type                   = rrc_nr_rs_type::ssb;
  periodical.report_interv             = 1024;
  periodical.report_amount             = -1;
  periodical.report_quant_cell.rsrp    = true;
  periodical.report_quant_cell.rsrq    = true;
  periodical.report_quant_cell.sinr    = true;
  periodical.max_report_cells          = 4;
  periodical.include_beam_meass        = true;
  periodical.periodic_ho_rsrp_offset   = 2;
  cfg.report_config_ids.emplace(periodic_report_cfg_id, rrc_report_cfg_nr{periodical});

  // An A3 report triggers a handover to the best neighbour it names.
  rrc_event_trigger_cfg event_trigger = {};
  rrc_event_id&         event_a3      = event_trigger.event_id;
  event_a3.id                         = rrc_event_id::event_id_t::a3;
  event_a3.meas_trigger_quant_thres_or_offset.emplace();
  event_a3.meas_trigger_quant_thres_or_offset->rsrp.emplace() = 6;
  event_a3.hysteresis                                         = 0;
  event_a3.time_to_trigger                                    = 100;
  event_a3.use_allowed_cell_list                              = false;
  event_trigger.rs_type                                       = rrc_nr_rs_type::ssb;
  event_trigger.report_interv                                 = 1024;
  event_trigger.report_amount                                 = -1;
  event_trigger.report_quant_cell.rsrp                        = true;
  event_trigger.report_quant_cell.rsrq                        = true;
  event_trigger.report_quant_cell.sinr                        = true;
  event_trigger.max_report_cells                              = 4;
  event_trigger.include_beam_meass                            = true;
  event_trigger.report_quant_rs_idxes.emplace();
  event_trigger.report_quant_rs_idxes->rsrp = true;
  event_trigger.report_quant_rs_idxes->rsrq = true;
  event_trigger.report_quant_rs_idxes->sinr = true;
  cfg.report_config_ids.emplace(event_a3_report_cfg_id, rrc_report_cfg_nr{event_trigger});

  return cfg;
}

/// Target UE of a handover into a DU cell, created by the mock DU on the CU-CP's request.
struct handover_target {
  gnb_du_ue_f1ap_id_t du_ue_id;
  gnb_cu_ue_f1ap_id_t cu_ue_id;
  /// PCI and SSB ARFCN of the target cell, from which the UE derives the keys it uses there.
  pci_t    pci;
  unsigned ssb_arfcn;
  /// Whether a HandoverRequest of the AMF or the Xn-C peer created the target, for a handover from another gNB that
  /// the UE takes no part in.
  bool from_peer = false;
};

/// XnAP IDs of the handovers between the CU-CP and the Xn-C peer, which the messages of the peer address.
struct xn_handover_ids {
  /// NG-RAN node UE XnAP ID the CU-CP allocated for a handover of the UE to the peer.
  std::optional<uint64_t> outgoing_local_id;
  /// NG-RAN node UE XnAP IDs of the peer and of the CU-CP for a handover from the peer into the CU-CP.
  std::optional<std::pair<uint64_t, uint64_t>> incoming_ids;
};

/// NG-RAN node UE XnAP ID the peer gives to a UE handed over to it.
constexpr uint64_t xn_peer_ue_id = 1;

/// Build the XN Setup Response of the peer, which serves its single cell (TS 38.423 section 8.4.1).
inline xnap_message make_xn_setup_response()
{
  s_nssai_t               nssai{slice_service_type{1}, slice_differentiator{}};
  supported_tracking_area ta{7, {plmn_item{plmn_identity::test_value(), {nssai}}}};
  return generate_xn_setup_response_with_served_cell(
      xnap_configuration{.gnb_id = xn_peer_gnb_id, .tai_support_list = {ta}},
      xn_peer_cell_pci,
      nr_cell_global_id_t{plmn_identity::test_value(), make_xn_peer_nci()});
}

/// Build the answer the peer gives to a non UE-associated request of the CU-CP. Returns nothing for any other message.
///
/// An NG-RAN Node Configuration Update, which the CU-CP sends when the cells of its DUs change, is acknowledged, as in
/// TS 38.423 section 8.4.2. Unanswered, it would stay pending until its guard timer expires, so an injected
/// acknowledgement would reach it or not depending on the inputs run before.
inline std::optional<xnap_message> make_xnc_peer_answer(const xnap_message& msg)
{
  if (msg.pdu.type().value == asn1::xnap::xnap_pdu_c::types_opts::init_msg and
      msg.pdu.init_msg().value.type().value ==
          asn1::xnap::xnap_elem_procs_o::init_msg_c::types_opts::ngran_node_cfg_upd) {
    return generate_asn1_ngran_node_cfg_update_ack();
  }
  return std::nullopt;
}

/// Build the CellGroupConfig a DU reports for the target UE of a handover: the one of the test helpers, with the
/// reconfigurationWithSync that moves the UE to the target cell (TS 38.331 section 5.3.5.5.2).
inline byte_buffer make_handover_cell_group_config(rnti_t crnti)
{
  byte_buffer                    packed = test_helpers::create_cell_group_config();
  asn1::rrc_nr::cell_group_cfg_s cell_group;
  asn1::cbit_ref                 bref{packed};
  if (asn1::unpack(cell_group, bref) != asn1::OCUDUASN_SUCCESS) {
    return packed;
  }
  cell_group.sp_cell_cfg_present                    = true;
  cell_group.sp_cell_cfg.recfg_with_sync_present    = true;
  cell_group.sp_cell_cfg.recfg_with_sync.new_ue_id  = to_underlying(crnti);
  cell_group.sp_cell_cfg.recfg_with_sync.t304.value = asn1::rrc_nr::recfg_with_sync_s::t304_opts::ms1000;

  byte_buffer   out;
  asn1::bit_ref out_bref{out};
  if (asn1::pack(out_bref, cell_group) != asn1::OCUDUASN_SUCCESS) {
    return packed;
  }
  return out;
}

/// Build the UE Context Setup Response a DU sends when it accepts the target UE of a handover, as in TS 38.473 section
/// 8.3.1.2. Every DRB the request lists is set up.
inline f1ap_message make_handover_ue_context_setup_response(const f1ap_message& msg, const handover_target& target)
{
  const auto&           req = msg.pdu.init_msg().value.ue_context_setup_request();
  std::vector<drb_id_t> drbs;
  for (const auto& item : req->drbs_to_be_setup_list) {
    drbs.push_back(uint_to_drb_id(item.value().drbs_to_be_setup_item().drb_id));
  }
  // C-RNTI derived from the DU UE ID, so that no two UEs share one.
  const rnti_t crnti = to_rnti(0x5000 + to_underlying(target.du_ue_id) % 0x1000);
  return test_helpers::generate_ue_context_setup_response(
      target.cu_ue_id, target.du_ue_id, crnti, make_handover_cell_group_config(crnti), drbs);
}

// ---------------------------------------------------------------------------
// fuzz_cu_up - replaces the SCTP E1 gateway
// ---------------------------------------------------------------------------

/// CU-UP stub attached to the CU-CP's E1 handler.
///
/// The CU-CP rejects every RRC connection while no CU-UP is connected
/// (cu_cp_controller::request_ue_setup()), so one has to be attached for UEs to get past RRC Setup.
class fuzz_cu_up
{
  using pdu_queue = concurrent_queue<e1ap_message,
                                     concurrent_queue_policy::locking_mpmc,
                                     concurrent_queue_wait_policy::condition_variable>;

public:
  explicit fuzz_cu_up(cu_cp_e1_handler& cu_cp_e1) : rx_pdus(64)
  {
    tx_pdu_notifier = cu_cp_e1.handle_new_cu_up_connection(std::make_unique<rx_pdu_notifier>(*this));
  }

  bool connected() const { return tx_pdu_notifier != nullptr; }

  void push_ul_pdu(const e1ap_message& msg)
  {
    if (tx_pdu_notifier) {
      tx_pdu_notifier->on_new_message(msg);
    }
  }

  bool try_pop_rx_pdu(e1ap_message& msg) { return rx_pdus.try_pop(msg); }

private:
  class rx_pdu_notifier : public e1ap_message_notifier
  {
  public:
    explicit rx_pdu_notifier(fuzz_cu_up& parent_) : parent(parent_) {}

    void on_new_message(const e1ap_message& msg) override { parent.rx_pdus.push_blocking(msg); }

  private:
    fuzz_cu_up& parent;
  };

  std::unique_ptr<e1ap_message_notifier> tx_pdu_notifier;
  pdu_queue                              rx_pdus;
};

/// Build the answer a CU-UP gives to a Bearer Context Setup, Modification or Release, as in TS 38.463
/// section 8.3. Returns nothing for any other message.
///
/// The responses set up PDU session 1 with DRB 1 and QoS flow 1, which is what the PDU session
/// harness steps request. A request for anything else is answered the same way, and the CU-CP then
/// runs its failure handling instead.
inline std::optional<e1ap_message> make_bearer_context_answer(const e1ap_message& msg)
{
  if (msg.pdu.type().value != asn1::e1ap::e1ap_pdu_c::types_opts::init_msg) {
    return std::nullopt;
  }
  const auto& init_msg = msg.pdu.init_msg();
  using init_types     = asn1::e1ap::e1ap_elem_procs_o::init_msg_c::types_opts;
  switch (init_msg.value.type().value) {
    case init_types::bearer_context_setup_request: {
      const uint64_t cu_cp_id = init_msg.value.bearer_context_setup_request()->gnb_cu_cp_ue_e1ap_id;
      // The CU-UP picks its own UE identifier; reusing the CU-CP one keeps it unique per UE.
      return generate_bearer_context_setup_response(int_to_gnb_cu_cp_ue_e1ap_id(cu_cp_id),
                                                    int_to_gnb_cu_up_ue_e1ap_id(cu_cp_id));
    }
    case init_types::bearer_context_mod_request: {
      const auto& req = init_msg.value.bearer_context_mod_request();
      return generate_bearer_context_modification_response(int_to_gnb_cu_cp_ue_e1ap_id(req->gnb_cu_cp_ue_e1ap_id),
                                                           int_to_gnb_cu_up_ue_e1ap_id(req->gnb_cu_up_ue_e1ap_id),
                                                           {},
                                                           {{uint_to_pdu_session_id(1), drb_id_t::drb1}});
    }
    case init_types::bearer_context_release_cmd: {
      const auto& cmd = init_msg.value.bearer_context_release_cmd();
      return generate_bearer_context_release_complete(int_to_gnb_cu_cp_ue_e1ap_id(cmd->gnb_cu_cp_ue_e1ap_id),
                                                      int_to_gnb_cu_up_ue_e1ap_id(cmd->gnb_cu_up_ue_e1ap_id));
    }
    default:
      return std::nullopt;
  }
}

// ---------------------------------------------------------------------------
// Persistent harness state
// ---------------------------------------------------------------------------

/// Number of 1ms timer ticks executed after each injection.
///
/// Advancing the clock lets timers armed while handling the message fire. Kept small on purpose:
/// each tick costs throughput, and the long CU-CP guard timers are out of reach at this granularity
/// by design.
constexpr unsigned nof_timer_ticks = 4;

/// Worker thread, executor and clock of the CU-CP. They outlive the CU-CP, which a harness can rebuild between inputs.
struct fuzz_runtime {
  task_worker                    worker{"cu_cp_fuzz_wrkr", 1024};
  std::unique_ptr<task_executor> exec{std::make_unique<task_worker_executor>(worker)};
  timer_manager                  timers{64};
};

/// CU-CP, AMF stub and mock DU.
///
/// Building a CU-CP and running F1 Setup costs far more than handling a message, so a harness keeps one across inputs
/// and rebuilds only the UE, unless an input changed the state of the CU-CP that later inputs would see.
struct fuzz_state {
  task_worker&   worker;
  task_executor* exec;
  timer_manager& timers;

  fuzz_amf      amf;
  fuzz_xnc_peer xnc_peer;
  null_dlt_pcap pcap;

  std::unique_ptr<cu_cp>      cu_cp_inst;
  std::unique_ptr<fuzz_du>    du;
  std::unique_ptr<fuzz_cu_up> cu_up;

  /// Monotonic DU UE F1AP ID, so that a released UE's identifier is never reused.
  uint64_t next_du_ue_id = 0;

  /// DU UE F1AP IDs of the UEs whose UE Context Release the DU completed, until the UE that waits for it collects them.
  std::set<uint64_t> released_du_ue_ids;

  /// Handover target UEs the DU created, until the UE that moves to them collects them.
  std::vector<handover_target> handover_targets;

  /// XnAP IDs of the handovers of the input, which the messages of the Xn-C peer are pointed at.
  xn_handover_ids xn_ids;

  /// Number of non UE-associated requests of the CU-CP the Xn-C peer answered.
  unsigned nof_xnc_peer_answers = 0;

  /// Security context matching the one the CU-CP derives for every UE.
  security::security_context sec_ctxt = make_security_context();

  explicit fuzz_state(fuzz_runtime& runtime) : worker(runtime.worker), exec(runtime.exec.get()), timers(runtime.timers)
  {
    cu_cp_configuration cfg;

    // Keep the UE pool small: the harness holds at most one UE at a time, so a pool this size also
    // makes a UE that is not released show up immediately as a failure to create the next one.
    cfg.admission.max_nof_ues = 8;

    cfg.node.gnb_id = fuzz_gnb_id;

    // Configure measurements, so that the UE can report neighbours and be handed over to them.
    cfg.mobility.meas_mgr_config                                        = make_meas_config();
    cfg.mobility.mobility_mgr_config.trigger_handover_from_measurements = true;

    // Attach the stub AMF as the only NGAP peer.
    s_nssai_t               nssai{slice_service_type{1}, slice_differentiator{}};
    plmn_item               plmn{plmn_identity::test_value(), {nssai}};
    supported_tracking_area ta{7, {plmn}};

    cfg.ngap.amfs.push_back(cu_cp_configuration::amf_configuration{.supported_tas = {ta}});

    std::vector<n2_connection_client*> n2_gws;
    n2_gws.push_back(&amf);

    // Attach the stub Xn-C peer as the only XnAP peer.
    cfg.xnap.peers.push_back(cu_cp_configuration::xnc_peer_configuration{
        .peer_addrs = {transport_layer_address::create_from_string("127.0.0.2")}});
    cfg.xnap.peer_to_gateway[uint_to_xnc_peer_index(0)] = uint_to_xnc_gateway_index(0);

    std::vector<xnc_connection_gateway*> xnc_gws;
    xnc_gws.push_back(&xnc_peer);

    cu_cp_dependencies deps{.n2_gws            = std::move(n2_gws),
                            .ng_setup_notifier = nullptr,
                            .xnc_gws           = std::move(xnc_gws),
                            .cu_cp_executor    = *exec,
                            .timers            = timers,
                            .metrics_notifier  = nullptr};

    cu_cp_inst = create_cu_cp(cfg, deps);

    // Pre-queue the NGSetupResponse and the XN Setup Response so cu_cp->start() can complete both setups.
    amf.enqueue_auto_response(generate_ng_setup_response());
    xnc_peer.enqueue_auto_response(make_xn_setup_response());
    xnc_peer.attach_cu_cp(cu_cp_inst->get_xnc_handler());

    cu_cp_inst->start();
    if (!cu_cp_inst->get_ng_handler().amfs_are_connected()) {
      // Should not happen with the auto-response above; abort to make initialization failures
      // visible during corpus refinement.
      std::abort();
    }

    // A CU-UP has to be attached before any UE can be admitted.
    cu_up = std::make_unique<fuzz_cu_up>(cu_cp_inst->get_e1_handler());
    if (!cu_up->connected()) {
      std::abort();
    }
    cu_up->push_ul_pdu(generate_valid_cu_up_e1_setup_request());
    drain();

    du = std::make_unique<fuzz_du>(cu_cp_inst->get_f1c_handler());
    if (!du->connected()) {
      std::abort();
    }

    // Run F1 Setup so that the DU's cells are served and UEs can be created on them.
    du->push_ul_pdu(test_helpers::generate_f1_setup_request(int_to_gnb_du_id(0x11), make_du_cells()));
    drain();

    f1ap_message f1ap_dummy;
    while (du->try_pop_dl_pdu(f1ap_dummy)) {
    }
    ngap_message ngap_dummy;
    while (amf.try_pop_rx_pdu(ngap_dummy)) {
    }
    e1ap_message e1ap_dummy;
    while (cu_up->try_pop_rx_pdu(e1ap_dummy)) {
    }
    xnap_message xnap_dummy;
    while (xnc_peer.try_pop_rx_pdu(xnap_dummy)) {
    }
    // Without the XN Setup, a MeasurementReport naming the cell of the peer would start an NG handover instead. The
    // NG-RAN Node Configuration Update reporting the cells of the DU has to be acknowledged, so that every CU-CP
    // starts with no XnAP procedure pending.
    if (!xnc_peer.connected() or !xnc_peer.auto_responses_sent() or nof_xnc_peer_answers != 1) {
      std::abort();
    }
  }

  ~fuzz_state()
  {
    // As cu_cp_test_environment does: the peers disconnect from a stopped CU-CP, which is still there to see it.
    // The clock keeps running while the CU-CP stops, as it does in a deployment. Stopping a CU-CP that still has a UE
    // runs an NG Reset, which the AMF never acknowledges and only ends when its guard timer expires.
    std::atomic<bool> stopped{false};
    std::thread       stopper([this, &stopped]() {
      cu_cp_inst->stop();
      stopped = true;
    });
    while (not stopped) {
      // One tick at a time, so that the ticks never fill the queue of the worker the CU-CP dispatches its stop to.
      worker.push_task_blocking([this]() { timers.tick(); });
      worker.wait_pending_tasks();
    }
    stopper.join();
    du.reset();
    cu_up.reset();
    xnc_peer.disconnect();
    cu_cp_inst.reset();
    worker.wait_pending_tasks();
  }

  fuzz_state(const fuzz_state&)            = delete;
  fuzz_state& operator=(const fuzz_state&) = delete;

  /// Run queued CU-CP tasks, answer the peers' requests and advance the clock so that armed timers fire.
  void drain()
  {
    run_pending_tasks();
    for (unsigned i = 0; i != nof_timer_ticks; ++i) {
      worker.push_task_blocking([this]() { timers.tick(); });
      run_pending_tasks();
    }
  }

  /// Advance the clock by \c nof_ticks milliseconds, so that procedure guard timers expire.
  ///
  /// The ticks run in batches, each followed by the tasks the expired timers queued. That keeps a long
  /// advance cheap, at the cost of running the tasks of timers that expire in one batch only after it.
  void advance_time(unsigned nof_ticks)
  {
    static constexpr unsigned batch_size = 16;
    while (nof_ticks != 0) {
      const unsigned batch = std::min(nof_ticks, batch_size);
      worker.push_task_blocking([this, batch]() {
        for (unsigned i = 0; i != batch; ++i) {
          timers.tick();
        }
      });
      run_pending_tasks();
      nof_ticks -= batch;
    }
  }

private:
  /// Upper bound on the request-answer rounds of one drain. A PDU session setup takes four, and the bound only stops a
  /// CU-CP that keeps asking forever from hanging the harness.
  static constexpr unsigned max_nof_answer_rounds = 16;

  void run_pending_tasks()
  {
    worker.wait_pending_tasks();
    worker.wait_pending_tasks();
    for (unsigned i = 0; i != max_nof_answer_rounds and answer_peers(); ++i) {
      worker.wait_pending_tasks();
      worker.wait_pending_tasks();
    }
  }

  /// Answer the CU-UP and DU requests the CU-CP sent, so that the procedures waiting on them run to their end. Returns
  /// whether anything was answered.
  ///
  /// The UE Context Setup Request of the Initial Context Setup is left to the UE, which steps through it itself. The
  /// one creating the target UE of a handover is answered here, and the UE moves to the target once it is set up.
  /// Release Commands are answered here rather than by the UE, because the CU-CP also releases UEs of its own accord,
  /// and late: on a message it rejects, or once a procedure that blocks the release times out. A command left
  /// unanswered keeps the UE in the CU-CP, and the leaked UEs fill the UE pool until every later input is rejected at
  /// admission.
  bool answer_peers()
  {
    bool answered = false;
    if (cu_up != nullptr) {
      e1ap_message e1ap_pdu;
      while (cu_up->try_pop_rx_pdu(e1ap_pdu)) {
        if (std::optional<e1ap_message> answer = make_bearer_context_answer(e1ap_pdu); answer.has_value()) {
          cu_up->push_ul_pdu(answer.value());
          answered = true;
        }
      }
    }
    xnap_message xnap_pdu;
    while (xnc_peer.try_pop_rx_pdu(xnap_pdu)) {
      record_xn_handover_ids(xnap_pdu);
      if (std::optional<xnap_message> answer = make_xnc_peer_answer(xnap_pdu); answer.has_value()) {
        xnc_peer.push_tx_pdu(answer.value());
        ++nof_xnc_peer_answers;
        answered = true;
      }
    }
    if (du != nullptr) {
      f1ap_message f1ap_pdu;
      while (du->try_pop_request(f1ap_pdu)) {
        using init_types = asn1::f1ap::f1ap_elem_procs_o::init_msg_c::types_opts;
        switch (f1ap_pdu.pdu.init_msg().value.type().value) {
          case init_types::ue_context_mod_request:
            du->push_ul_pdu(make_ue_context_modification_response(f1ap_pdu));
            break;
          case init_types::ue_context_setup_request:
            answer_handover_target(f1ap_pdu);
            break;
          default:
            released_du_ue_ids.insert(f1ap_pdu.pdu.init_msg().value.ue_context_release_cmd()->gnb_du_ue_f1ap_id);
            du->push_ul_pdu(test_helpers::generate_ue_context_release_complete(f1ap_pdu));
            break;
        }
        answered = true;
      }
    }
    return answered;
  }

  /// Record the XnAP IDs of a handover the CU-CP starts or accepts. The rest of the handover is up to the input.
  void record_xn_handover_ids(const xnap_message& msg)
  {
    if (msg.pdu.type().value == asn1::xnap::xnap_pdu_c::types_opts::init_msg and
        msg.pdu.init_msg().value.type().value == asn1::xnap::xnap_elem_procs_o::init_msg_c::types_opts::ho_request) {
      xn_ids.outgoing_local_id = msg.pdu.init_msg().value.ho_request()->source_ng_ran_node_ue_xnap_id;
    }
    if (msg.pdu.type().value == asn1::xnap::xnap_pdu_c::types_opts::successful_outcome and
        msg.pdu.successful_outcome().value.type().value ==
            asn1::xnap::xnap_elem_procs_o::successful_outcome_c::types_opts::ho_request_ack) {
      const auto& ack     = msg.pdu.successful_outcome().value.ho_request_ack();
      xn_ids.incoming_ids = {ack->source_ng_ran_node_ue_xnap_id, ack->target_ng_ran_node_ue_xnap_id};
    }
  }

  /// Create the target UE of a handover in the target cell the request names.
  void answer_handover_target(const f1ap_message& msg)
  {
    const auto&                                            req   = msg.pdu.init_msg().value.ue_context_setup_request();
    const uint64_t                                         nci   = req->sp_cell_id.nr_cell_id.to_number();
    const std::vector<test_helpers::served_cell_item_info> cells = make_du_cells();
    const auto cell = std::find_if(cells.begin(), cells.end(), [nci](const auto& c) { return c.nci.value() == nci; });
    if (cell == cells.end()) {
      du->push_ul_pdu(test_helpers::generate_ue_context_setup_failure(int_to_gnb_cu_ue_f1ap_id(req->gnb_cu_ue_f1ap_id),
                                                                      int_to_gnb_du_ue_f1ap_id(next_du_ue_id++)));
      return;
    }
    const handover_target target{int_to_gnb_du_ue_f1ap_id(next_du_ue_id++),
                                 int_to_gnb_cu_ue_f1ap_id(req->gnb_cu_ue_f1ap_id),
                                 cell->pci,
                                 cell->meas_timing_cfg.carrier_freq};
    handover_targets.push_back(target);
    du->push_ul_pdu(make_handover_ue_context_setup_response(msg, target));
  }
};

/// One UE on the mock DU, created and released around a single input.
class fuzz_ue
{
public:
  explicit fuzz_ue(fuzz_state& state_) : state(state_), du_ue_id(int_to_gnb_du_ue_f1ap_id(state_.next_du_ue_id++))
  {
    // Create the UE with an RRCSetupRequest, as the DU does for a UE arriving on SRB0.
    state.du->push_ul_pdu(test_helpers::generate_init_ul_rrc_message_transfer(
        du_ue_id,
        to_rnti(0x4601),
        plmn_identity::test_value(),
        byte_buffer{},
        test_helpers::pack_ul_ccch_msg(test_helpers::create_rrc_setup_request())));
    state.drain();

    // Pick up the CU-CP UE ID from the DL RRC Message Transfer carrying the RRC Setup.
    cu_ue_id = pop_cu_ue_id(du_ue_id);

    srb1_pdcp = std::make_unique<du_srb_pdcp_tx>(
        srb_id_t::srb1, to_underlying(du_ue_id), timer_factory{state.timers, *state.exec}, *state.exec);
  }

  ~fuzz_ue()
  {
    if (not du_release_requested) {
      request_release(du_ue_id, cu_ue_id);
    }
    // The CU-CP releases the source UE of a handover once the handover ends, which a handover that never completes can
    // hold back past the input.
    for (const auto& [source_du_ue_id, source_cu_ue_id] : source_ues) {
      request_release(source_du_ue_id, source_cu_ue_id);
    }
    // The UE follows only the handovers of the RRC fuzzer. A target the UE didn't move to, such as the one of a
    // HandoverRequest of the AMF or the Xn-C peer, stays in the CU-CP until it is released.
    for (const handover_target& target : state.handover_targets) {
      request_release(target.du_ue_id, target.cu_ue_id);
    }
    finish_release(du_ue_id, cu_ue_id);
    for (const auto& [source_du_ue_id, source_cu_ue_id] : source_ues) {
      finish_release(source_du_ue_id, source_cu_ue_id);
    }
    for (const handover_target& target : state.handover_targets) {
      finish_release(target.du_ue_id, target.cu_ue_id);
    }
    state.handover_targets.clear();
    state.xn_ids = {};
    drain_dl_pdus();
    // A release the CU-CP completes after its UE stopped waiting for it leaves its ID behind.
    state.released_du_ue_ids.clear();
  }

  bool is_valid() const { return cu_ue_id.has_value(); }

  /// Whether AS security was activated, which is what lets a mutated payload reach RRC on a secured UE.
  bool is_secured() const { return security_activated; }

  /// Whether the PDU session setup reached the RRCReconfiguration, which is what lets a mutated payload answer it.
  bool is_awaiting_reconfiguration_complete() const { return reconfig_transaction_id.has_value(); }

  /// Identifiers naming this UE over NGAP, once it has sent its Initial UE Message.
  std::optional<ran_ue_id_t> get_ran_ue_id() const { return ran_ue_id; }
  static amf_ue_id_t         get_amf_ue_id() { return amf_ue_id; }

  /// Drive the UE into \c target by replaying the canned setup exchange.
  void drive_to(ue_state target)
  {
    if (target == ue_state::awaiting_setup_complete) {
      return;
    }
    inject_dcch(srb_id_t::srb1, test_helpers::pack_ul_dcch_msg(test_helpers::create_rrc_setup_complete()));
    if (target == ue_state::connected) {
      return;
    }
    activate_security();
    if (target == ue_state::secured) {
      return;
    }
    start_pdu_session_setup();
  }

  void inject_ccch(span<const uint8_t> pdu)
  {
    // A UL-CCCH message reaches the CU-CP as an Initial UL RRC Message Transfer, which allocates a
    // UE of its own and is routed to an existing one only by the resume identity the payload
    // carries.
    const gnb_du_ue_f1ap_id_t ccch_du_ue_id = int_to_gnb_du_ue_f1ap_id(state.next_du_ue_id++);
    state.du->push_ul_pdu(test_helpers::generate_init_ul_rrc_message_transfer(
        ccch_du_ue_id, to_rnti(0x4602), plmn_identity::test_value(), byte_buffer{}, make_buffer(pdu)));
    state.drain();
    drain_ngap_pdus();
    release(ccch_du_ue_id, pop_cu_ue_id(ccch_du_ue_id));
    drain_dl_pdus();
  }

  /// Inject a UL-DCCH message. An \c unprotected message carries a zero MAC-I, as the SecurityModeFailure a UE sends
  /// without integrity protection (TS 38.331 section 5.3.4.3).
  void inject_dcch(srb_id_t srb_id, byte_buffer pdu, bool unprotected = false)
  {
    if (!cu_ue_id.has_value()) {
      return;
    }
    du_srb_pdcp_tx* pdcp = srb_id == srb_id_t::srb2 ? srb2_pdcp.get() : srb1_pdcp.get();
    if (pdcp == nullptr) {
      // SRB2 only exists once security is active; an input selecting it earlier has nothing to send on.
      return;
    }

    // The CU-CP's SRB entity expects a PDCP PDU, so the RRC message is packed the way the UE packs
    // it. Once security is active this is what produces the MAC-I the CU-CP verifies.
    byte_buffer pdcp_pdu = pdcp->pack(std::move(pdu));
    if (pdcp_pdu.empty()) {
      return;
    }
    // The MAC-I is the last field of an SRB PDCP PDU. The entity still packs the PDU, so that the sequence number
    // advances as for any other message.
    if (unprotected and pdcp_pdu.length() >= security::sec_mac_len) {
      static constexpr security::sec_mac zero_mac = {};
      pdcp_pdu.trim_tail(security::sec_mac_len);
      if (not pdcp_pdu.append(span<const uint8_t>(zero_mac))) {
        return;
      }
    }
    state.du->push_ul_pdu(
        test_helpers::generate_ul_rrc_message_transfer(du_ue_id, cu_ue_id.value(), srb_id, std::move(pdcp_pdu)));
    state.drain();
    // Only the NGAP queue is drained here: the bring-up reads the CU-CP's F1AP answers out of the DU
    // queue, so that one is left alone until the input has been handled.
    drain_ngap_pdus();
    // A MeasurementReport can start a handover, after which the UE sends from the target cell.
    follow_handover();
  }

  static byte_buffer make_buffer(span<const uint8_t> bytes)
  {
    auto buf = byte_buffer::create(bytes);
    return buf.has_value() ? std::move(buf.value()) : byte_buffer{};
  }

  // -------------------------------------------------------------------------
  // Events from the AMF and the DU
  // -------------------------------------------------------------------------
  //
  // Each starts a CU-CP procedure that the UE then answers, or tears the UE down. They leave the
  // procedure waiting on the UE, so that the next UL-DCCH message an input injects reaches it.

  /// Run the Initial Context Setup up to the SecurityModeCommand, and key the DU-side PDCP entities
  /// as the UE does on receiving it. Returns the transaction ID of the SecurityModeCommand, if it
  /// was sent.
  std::optional<uint8_t> start_initial_context_setup()
  {
    if (!has_ngap_context()) {
      return std::nullopt;
    }

    // The Initial Context Setup Request carries the K_gNB the DU-side PDCP entities are keyed with.
    state.amf.push_tx_pdu(generate_valid_initial_context_setup_request_message(amf_ue_id, ran_ue_id.value()));
    state.drain();

    // The CU-CP answers with a UE Context Setup Request carrying the SecurityModeCommand.
    std::optional<f1ap_message> ue_ctxt_setup =
        pop_dl_pdu(asn1::f1ap::f1ap_elem_procs_o::init_msg_c::types_opts::ue_context_setup_request);
    if (!ue_ctxt_setup.has_value()) {
      return std::nullopt;
    }
    std::optional<uint8_t> smc_transaction_id = get_transaction_id(
        ue_ctxt_setup.value(), asn1::rrc_nr::dl_dcch_msg_type_c::c1_c_::types_opts::security_mode_cmd);
    if (!smc_transaction_id.has_value()) {
      return std::nullopt;
    }
    state.du->push_ul_pdu(test_helpers::generate_ue_context_setup_response(cu_ue_id.value(), du_ue_id));
    state.drain();
    drain_ngap_pdus();

    // From here the CU-CP verifies the MAC-I of everything arriving on SRB1. SRB2 is set up by the
    // CU-CP once the UE is registered, and is keyed from the start.
    srb1_pdcp->enable_security(sec_ctxt.get_128_as_config(security::sec_domain::rrc));
    if (srb2_pdcp == nullptr) {
      srb2_pdcp = make_srb_pdcp(srb_id_t::srb2);
    }
    return smc_transaction_id;
  }

  /// Run a PDU Session Resource Setup for PDU session 1 up to the RRCReconfiguration that adds its DRB.
  ///
  /// The CU-UP and DU stubs answer the E1AP Bearer Context and F1AP UE Context Modification exchanges in between. The
  /// RRCReconfigurationComplete is left to the input, so that it reaches the procedure that waits for it.
  void start_pdu_session_setup()
  {
    if (!has_ngap_context()) {
      return;
    }
    send_from_amf(generate_valid_pdu_session_resource_setup_request_message(
        amf_ue_id,
        ran_ue_id.value(),
        {{uint_to_pdu_session_id(1), {pdu_session_type_t::ipv4, {{uint_to_qos_flow_id(1), 9}}}}}));

    std::optional<f1ap_message> dl_rrc =
        pop_dl_pdu(asn1::f1ap::f1ap_elem_procs_o::init_msg_c::types_opts::dl_rrc_msg_transfer);
    if (dl_rrc.has_value()) {
      reconfig_transaction_id =
          get_transaction_id(dl_rrc.value(), asn1::rrc_nr::dl_dcch_msg_type_c::c1_c_::types_opts::rrc_recfg);
    }
  }

  /// Modify the QoS flow of PDU session 1, which runs an RRCReconfiguration for the session.
  void modify_pdu_session()
  {
    if (has_ngap_context()) {
      send_from_amf(generate_valid_pdu_session_resource_modify_request_message(
          amf_ue_id, ran_ue_id.value(), uint_to_pdu_session_id(1)));
    }
  }

  /// Release PDU session 1, which runs an RRCReconfiguration removing its DRB.
  void release_pdu_session()
  {
    if (has_ngap_context()) {
      send_from_amf(
          generate_valid_pdu_session_resource_release_command(amf_ue_id, ran_ue_id.value(), uint_to_pdu_session_id(1)));
    }
  }

  /// Deliver a NAS PDU, which the CU-CP forwards in a DLInformationTransfer.
  void send_dl_nas_transport()
  {
    // Configuration Update Command, from cu_cp_test_environment::request_pdu_session_resource_setup().
    static constexpr uint8_t nas_pdu[] = {0x7e, 0x02, 0x05, 0x54, 0x5b, 0xfc, 0x02, 0x7e, 0x00, 0x54,
                                          0x43, 0x0f, 0x90, 0x00, 0x4f, 0x00, 0x70, 0x00, 0x65, 0x00,
                                          0x6e, 0x00, 0x35, 0x00, 0x47, 0x00, 0x53, 0x46, 0x00, 0x47,
                                          0x32, 0x80, 0x01, 0x31, 0x23, 0x52, 0x00, 0x49, 0x01, 0x00};
    if (has_ngap_context()) {
      send_from_amf(generate_downlink_nas_transport_message(amf_ue_id, ran_ue_id.value(), make_buffer(nas_pdu)));
    }
  }

  /// Modify the UE context from the AMF, as for a new UE-AMBR.
  void modify_ue_context()
  {
    if (has_ngap_context()) {
      send_from_amf(generate_valid_ue_context_modification_request_message(amf_ue_id, ran_ue_id.value()));
    }
  }

  /// Release the UE from the AMF, which runs the RRCRelease and the F1AP UE Context Release.
  void release_from_amf()
  {
    if (has_ngap_context()) {
      send_from_amf(generate_valid_ue_context_release_command_with_ue_ngap_id_pair(amf_ue_id, ran_ue_id.value()));
      await_release(du_ue_id);
      state.released_du_ue_ids.erase(to_underlying(du_ue_id));
      cu_ue_id.reset();
    }
  }

  /// Request the release of the UE from the DU, as on a radio link failure.
  ///
  /// The release is only awaited when the input ends, so that the steps after this one run while the CU-CP releases
  /// the UE, and can answer a procedure that holds the release back.
  void release_from_du()
  {
    if (not du_release_requested) {
      request_release(du_ue_id, cu_ue_id);
      du_release_requested = true;
    }
  }

private:
  /// Create the DU-side PDCP entity of an SRB, keyed with the current keys of the UE.
  std::unique_ptr<du_srb_pdcp_tx> make_srb_pdcp(srb_id_t srb_id) const
  {
    auto pdcp = std::make_unique<du_srb_pdcp_tx>(
        srb_id, to_underlying(du_ue_id), timer_factory{state.timers, *state.exec}, *state.exec);
    pdcp->enable_security(sec_ctxt.get_128_as_config(security::sec_domain::rrc));
    return pdcp;
  }

  /// Move the UE to the target UE of a handover the DU set up, as the UE does on the RRCReconfiguration with sync.
  ///
  /// The UE then sends on the target UE, with keys derived for the target cell (TS 33.501 section 6.9.2.3.1) and SRB
  /// PDCP entities that start over, which is what the CU-CP expects from the RRCReconfigurationComplete on.
  void follow_handover()
  {
    std::vector<handover_target> peer_targets;
    for (const handover_target& target : state.handover_targets) {
      if (target.from_peer) {
        peer_targets.push_back(target);
        continue;
      }
      if (not cu_ue_id.has_value() or state.released_du_ue_ids.count(to_underlying(target.du_ue_id)) != 0) {
        // The handover failed before the UE could move.
        continue;
      }
      source_ues.emplace_back(du_ue_id, cu_ue_id);
      du_ue_id             = target.du_ue_id;
      cu_ue_id             = target.cu_ue_id;
      du_release_requested = false;
      sec_ctxt.horizontal_key_derivation(target.pci, target.ssb_arfcn);
      srb1_pdcp = make_srb_pdcp(srb_id_t::srb1);
      if (srb2_pdcp != nullptr) {
        srb2_pdcp = make_srb_pdcp(srb_id_t::srb2);
      }
    }
    // The targets of the peers stay until the UE is destroyed, which releases them.
    state.handover_targets = std::move(peer_targets);
  }

  /// Whether the UE is still up and known to the AMF, so that an AMF message can address it.
  bool has_ngap_context() const { return cu_ue_id.has_value() and ran_ue_id.has_value(); }

  /// Deliver an AMF message addressed to this UE.
  void send_from_amf(const ngap_message& msg)
  {
    state.amf.push_tx_pdu(msg);
    state.drain();
    drain_ngap_pdus();
  }

  /// Run the Initial Context Setup exchange, which activates AS security and transfers the UE capabilities.
  ///
  /// This mirrors cu_cp_test_environment::setup_ue_security_and_ue_capabilities(), except that the
  /// SecurityModeComplete and the UE capabilities are packed by the DU-side PDCP entity rather than
  /// replayed from a captured PDU.
  void activate_security()
  {
    std::optional<uint8_t> smc_transaction_id = start_initial_context_setup();
    if (!smc_transaction_id.has_value()) {
      return;
    }
    inject_dcch(
        srb_id_t::srb1,
        test_helpers::pack_ul_dcch_msg(test_helpers::create_security_mode_complete(smc_transaction_id.value())));

    // A UE Capability Enquiry proves the SecurityModeComplete passed the integrity check: had it
    // failed, the CU-CP would have released the UE instead of asking for capabilities.
    std::optional<f1ap_message> cap_enquiry =
        pop_dl_pdu(asn1::f1ap::f1ap_elem_procs_o::init_msg_c::types_opts::dl_rrc_msg_transfer);
    if (!cap_enquiry.has_value()) {
      return;
    }
    std::optional<uint8_t> cap_transaction_id =
        get_transaction_id(cap_enquiry.value(), asn1::rrc_nr::dl_dcch_msg_type_c::c1_c_::types_opts::ue_cap_enquiry);
    if (!cap_transaction_id.has_value()) {
      return;
    }
    inject_dcch(srb_id_t::srb1,
                test_helpers::pack_ul_dcch_msg(test_helpers::create_ue_capability_info(cap_transaction_id.value())));
    security_activated = true;
  }

  /// Read the RRC transaction ID out of the DL-DCCH message an F1AP PDU carries, when it is of the
  /// expected type. The CU-CP drops a response that answers a transaction it did not open.
  static std::optional<uint8_t> get_transaction_id(const f1ap_message&                                          pdu,
                                                   asn1::rrc_nr::dl_dcch_msg_type_c::c1_c_::types_opts::options wanted)
  {
    const byte_buffer& rrc_container = test_helpers::get_rrc_container(pdu);
    if (rrc_container.empty()) {
      return std::nullopt;
    }
    const byte_buffer dl_dcch_pdu = test_helpers::extract_dl_dcch_msg(rrc_container);

    asn1::cbit_ref              bref{dl_dcch_pdu};
    asn1::rrc_nr::dl_dcch_msg_s dl_dcch_msg;
    if (asn1::unpack(dl_dcch_msg, bref) != asn1::OCUDUASN_SUCCESS or
        dl_dcch_msg.msg.type().value != asn1::rrc_nr::dl_dcch_msg_type_c::types_opts::c1 or
        dl_dcch_msg.msg.c1().type().value != wanted) {
      return std::nullopt;
    }

    switch (wanted) {
      case asn1::rrc_nr::dl_dcch_msg_type_c::c1_c_::types_opts::security_mode_cmd:
        return dl_dcch_msg.msg.c1().security_mode_cmd().rrc_transaction_id;
      case asn1::rrc_nr::dl_dcch_msg_type_c::c1_c_::types_opts::ue_cap_enquiry:
        return dl_dcch_msg.msg.c1().ue_cap_enquiry().rrc_transaction_id;
      case asn1::rrc_nr::dl_dcch_msg_type_c::c1_c_::types_opts::rrc_recfg:
        return dl_dcch_msg.msg.c1().rrc_recfg().rrc_transaction_id;
      default:
        return std::nullopt;
    }
  }

  /// Drain DL PDUs and return the last one of the given initiating-message type, if any.
  std::optional<f1ap_message> pop_dl_pdu(asn1::f1ap::f1ap_elem_procs_o::init_msg_c::types_opts::options wanted)
  {
    std::optional<f1ap_message> found;
    f1ap_message                pdu;
    while (state.du->try_pop_dl_pdu(pdu)) {
      if (pdu.pdu.type().value == asn1::f1ap::f1ap_pdu_c::types_opts::init_msg and
          pdu.pdu.init_msg().value.type().value == wanted) {
        found = pdu;
      }
    }
    return found;
  }

  /// Release a UE from the DU side and wait until the CU-CP has released it, so that UE contexts do not accumulate
  /// across inputs.
  void release(gnb_du_ue_f1ap_id_t released_du_ue_id, std::optional<gnb_cu_ue_f1ap_id_t> released_cu_ue_id)
  {
    request_release(released_du_ue_id, released_cu_ue_id);
    finish_release(released_du_ue_id, released_cu_ue_id);
  }

  /// Send the UE Context Release Request of the DU for a UE that is not released yet.
  void request_release(gnb_du_ue_f1ap_id_t released_du_ue_id, std::optional<gnb_cu_ue_f1ap_id_t> released_cu_ue_id)
  {
    if (released_cu_ue_id.has_value() and state.released_du_ue_ids.count(to_underlying(released_du_ue_id)) == 0) {
      state.du->push_ul_pdu(
          test_helpers::generate_ue_context_release_request(released_cu_ue_id.value(), released_du_ue_id));
      state.drain();
      drain_ngap_pdus();
    }
  }

  /// Wait until the CU-CP has released a UE whose release was requested.
  void finish_release(gnb_du_ue_f1ap_id_t released_du_ue_id, std::optional<gnb_cu_ue_f1ap_id_t> released_cu_ue_id)
  {
    if (released_cu_ue_id.has_value()) {
      await_release(released_du_ue_id);
    }
    state.released_du_ue_ids.erase(to_underlying(released_du_ue_id));
  }

  /// Longest wait for the CU-CP to release a UE, in milliseconds. It covers the RRC procedure guard timers, the
  /// longest of which is the 4 s of the RRCReconfiguration.
  static constexpr unsigned max_release_wait_ms  = 8192;
  static constexpr unsigned release_wait_step_ms = 64;

  /// Advance the clock until the DU has completed the release of the UE, or the wait is over.
  ///
  /// A procedure in progress, such as an RRCReconfiguration waiting for the UE, holds the release back until it
  /// ends, which takes until its guard timer expires when the input never answers it.
  void await_release(gnb_du_ue_f1ap_id_t released_du_ue_id)
  {
    for (unsigned waited = 0;
         state.released_du_ue_ids.count(to_underlying(released_du_ue_id)) == 0 and waited < max_release_wait_ms;
         waited += release_wait_step_ms) {
      state.advance_time(release_wait_step_ms);
      drain_ngap_pdus();
    }
  }

  /// Drain DL PDUs until the one carrying the CU-CP UE ID for the given UE is found.
  std::optional<gnb_cu_ue_f1ap_id_t> pop_cu_ue_id(gnb_du_ue_f1ap_id_t wanted_du_ue_id)
  {
    std::optional<gnb_cu_ue_f1ap_id_t> found;
    f1ap_message                       pdu;
    while (state.du->try_pop_dl_pdu(pdu)) {
      if (pdu.pdu.type().value != asn1::f1ap::f1ap_pdu_c::types_opts::init_msg or
          pdu.pdu.init_msg().value.type().value !=
              asn1::f1ap::f1ap_elem_procs_o::init_msg_c::types_opts::dl_rrc_msg_transfer) {
        continue;
      }
      const auto& dl_rrc = pdu.pdu.init_msg().value.dl_rrc_msg_transfer();
      if (int_to_gnb_du_ue_f1ap_id(dl_rrc->gnb_du_ue_f1ap_id) == wanted_du_ue_id) {
        found = int_to_gnb_cu_ue_f1ap_id(dl_rrc->gnb_cu_ue_f1ap_id);
      }
    }
    return found;
  }

  void drain_dl_pdus()
  {
    f1ap_message f1ap_pdu;
    while (state.du->try_pop_dl_pdu(f1ap_pdu)) {
    }
    e1ap_message e1ap_pdu;
    while (state.cu_up->try_pop_rx_pdu(e1ap_pdu)) {
    }
    drain_ngap_pdus();
  }

  /// Drain the NGAP queue, picking up the UE's RAN-UE-NGAP-ID and answering the UE Context Release Requests and the
  /// Handover Required on the way.
  ///
  /// A UE the AMF knows about is released over NGAP first, whether the DU or the CU-CP started the release. The
  /// requests are answered from here rather than from the AMF stub's notifier, which runs on the CU-CP worker thread
  /// inside the CU-CP's own Tx path.
  void drain_ngap_pdus()
  {
    ngap_message ngap_pdu;
    while (state.amf.try_pop_rx_pdu(ngap_pdu)) {
      if (std::optional<ngap_message> answer = make_amf_answer(ngap_pdu); answer.has_value()) {
        state.amf.push_tx_pdu(answer.value());
        state.drain();
        continue;
      }
      // The Initial UE Message names the UE over NGAP, which the Initial Context Setup Request has to
      // address to reach this UE.
      if (ngap_pdu.pdu.type().value == asn1::ngap::ngap_pdu_c::types_opts::init_msg and
          ngap_pdu.pdu.init_msg().value.type().value ==
              asn1::ngap::ngap_elem_procs_o::init_msg_c::types_opts::init_ue_msg) {
        ran_ue_id = uint_to_ran_ue_id(ngap_pdu.pdu.init_msg().value.init_ue_msg()->ran_ue_ngap_id);
      }
    }
  }

  fuzz_state&                        state;
  gnb_du_ue_f1ap_id_t                du_ue_id;
  std::optional<gnb_cu_ue_f1ap_id_t> cu_ue_id;
  /// UEs the UE left in handovers.
  std::vector<std::pair<gnb_du_ue_f1ap_id_t, std::optional<gnb_cu_ue_f1ap_id_t>>> source_ues;
  /// Security context of the UE, which every handover rekeys.
  security::security_context      sec_ctxt = state.sec_ctxt;
  std::unique_ptr<du_srb_pdcp_tx> srb1_pdcp;
  std::unique_ptr<du_srb_pdcp_tx> srb2_pdcp;
  std::optional<ran_ue_id_t>      ran_ue_id;
  /// RRC transaction ID of the RRCReconfiguration the PDU session setup is waiting on, once it was sent.
  std::optional<uint8_t> reconfig_transaction_id;
  /// Whether the canned SecurityModeComplete and UE capabilities of the bring-up were accepted.
  bool security_activated = false;
  /// Whether the DU requested the release of the UE, which the end of the input then waits for.
  bool du_release_requested = false;
  /// Any AMF UE ID works: the stub AMF holds no state of its own.
  static constexpr amf_ue_id_t amf_ue_id = uint_to_amf_ue_id(0x1234);
};

// ---------------------------------------------------------------------------
// NGAP UE identifier rewriting
// ---------------------------------------------------------------------------

/// Point an initiating NGAP message at the given UE.
///
/// A mutated message almost always names a UE that does not exist, and the CU-CP drops it at the UE
/// lookup before any procedure runs. Rewriting the identifiers is what lets a fuzzed message reach
/// the UE-associated procedures at all.
///
/// Mirrors the case list of asn1_utils::get_ran_ue_id()/get_amf_ue_id() for initiating messages,
/// which is the direction the AMF sends. Returns whether the message carries identifiers to set.
inline bool set_ue_ids(asn1::ngap::init_msg_s& init_msg, ran_ue_id_t ran_ue_id, amf_ue_id_t amf_ue_id)
{
  using namespace asn1::ngap;
  using init_types      = ngap_elem_procs_o::init_msg_c::types_opts;
  const uint64_t ran_id = to_underlying(ran_ue_id);
  const uint64_t amf_id = to_underlying(amf_ue_id);

  switch (init_msg.value.type()) {
    case init_types::init_context_setup_request:
      init_msg.value.init_context_setup_request()->ran_ue_ngap_id = ran_id;
      init_msg.value.init_context_setup_request()->amf_ue_ngap_id = amf_id;
      return true;
    case init_types::pdu_session_res_setup_request:
      init_msg.value.pdu_session_res_setup_request()->ran_ue_ngap_id = ran_id;
      init_msg.value.pdu_session_res_setup_request()->amf_ue_ngap_id = amf_id;
      return true;
    case init_types::pdu_session_res_modify_request:
      init_msg.value.pdu_session_res_modify_request()->ran_ue_ngap_id = ran_id;
      init_msg.value.pdu_session_res_modify_request()->amf_ue_ngap_id = amf_id;
      return true;
    case init_types::pdu_session_res_release_cmd:
      init_msg.value.pdu_session_res_release_cmd()->ran_ue_ngap_id = ran_id;
      init_msg.value.pdu_session_res_release_cmd()->amf_ue_ngap_id = amf_id;
      return true;
    case init_types::ue_context_mod_request:
      init_msg.value.ue_context_mod_request()->ran_ue_ngap_id = ran_id;
      init_msg.value.ue_context_mod_request()->amf_ue_ngap_id = amf_id;
      return true;
    case init_types::ue_context_release_cmd:
      if (init_msg.value.ue_context_release_cmd()->ue_ngap_ids.type().value ==
          ue_ngap_ids_c::types_opts::ue_ngap_id_pair) {
        init_msg.value.ue_context_release_cmd()->ue_ngap_ids.ue_ngap_id_pair().ran_ue_ngap_id = ran_id;
        init_msg.value.ue_context_release_cmd()->ue_ngap_ids.ue_ngap_id_pair().amf_ue_ngap_id = amf_id;
      } else {
        init_msg.value.ue_context_release_cmd()->ue_ngap_ids.amf_ue_ngap_id() = amf_id;
      }
      return true;
    case init_types::ue_context_resume_request:
      init_msg.value.ue_context_resume_request()->ran_ue_ngap_id = ran_id;
      init_msg.value.ue_context_resume_request()->amf_ue_ngap_id = amf_id;
      return true;
    case init_types::ue_context_suspend_request:
      init_msg.value.ue_context_suspend_request()->ran_ue_ngap_id = ran_id;
      init_msg.value.ue_context_suspend_request()->amf_ue_ngap_id = amf_id;
      return true;
    case init_types::dl_nas_transport:
      init_msg.value.dl_nas_transport()->ran_ue_ngap_id = ran_id;
      init_msg.value.dl_nas_transport()->amf_ue_ngap_id = amf_id;
      return true;
    case init_types::dl_ue_associated_nrppa_transport:
      init_msg.value.dl_ue_associated_nrppa_transport()->ran_ue_ngap_id = ran_id;
      init_msg.value.dl_ue_associated_nrppa_transport()->amf_ue_ngap_id = amf_id;
      return true;
    case init_types::ho_request:
      init_msg.value.ho_request()->amf_ue_ngap_id = amf_id;
      return true;
    case init_types::error_ind:
      if (init_msg.value.error_ind()->ran_ue_ngap_id_present) {
        init_msg.value.error_ind()->ran_ue_ngap_id = ran_id;
      }
      if (init_msg.value.error_ind()->amf_ue_ngap_id_present) {
        init_msg.value.error_ind()->amf_ue_ngap_id = amf_id;
      }
      return true;
    default:
      return false;
  }
}

/// Point an NGAP PDU at the given UE. Only initiating messages carry identifiers this rewrites.
inline bool set_ue_ids(asn1::ngap::ngap_pdu_c& pdu, ran_ue_id_t ran_ue_id, amf_ue_id_t amf_ue_id)
{
  if (pdu.type().value != asn1::ngap::ngap_pdu_c::types_opts::init_msg) {
    return false;
  }
  return set_ue_ids(pdu.init_msg(), ran_ue_id, amf_ue_id);
}

// ---------------------------------------------------------------------------
// XnAP UE identifier rewriting
// ---------------------------------------------------------------------------

/// Point an XnAP message of the peer at a handover of the input.
///
/// As for NGAP, a mutated message almost always names a UE XnAP ID that the CU-CP does not know, and is dropped before
/// a procedure runs. A message of the target of a handover, such as the HandoverRequestAcknowledge, is pointed at the
/// handover of the UE to the peer, and one of the source, such as the SNStatusTransfer, at the handover from the peer
/// into the CU-CP. A HandoverRequest starts a handover of its own and keeps its IDs. Returns whether the message
/// carries identifiers to set.
inline bool set_xn_ue_ids(asn1::xnap::xnap_pdu_c& pdu, const xn_handover_ids& ids)
{
  using namespace asn1::xnap;
  using init_types         = xnap_elem_procs_o::init_msg_c::types_opts;
  using success_types      = xnap_elem_procs_o::successful_outcome_c::types_opts;
  using unsuccess_types    = xnap_elem_procs_o::unsuccessful_outcome_c::types_opts;
  const bool     outgoing  = ids.outgoing_local_id.has_value();
  const bool     incoming  = ids.incoming_ids.has_value();
  const uint64_t local_id  = ids.outgoing_local_id.value_or(0);
  const uint64_t source_id = incoming ? ids.incoming_ids->first : 0;
  const uint64_t target_id = incoming ? ids.incoming_ids->second : 0;

  switch (pdu.type().value) {
    case xnap_pdu_c::types_opts::init_msg: {
      auto& value = pdu.init_msg().value;
      switch (value.type().value) {
        case init_types::ue_context_release:
          if (outgoing) {
            value.ue_context_release()->source_ng_ran_node_ue_xnap_id = local_id;
            value.ue_context_release()->target_ng_ran_node_ue_xnap_id = xn_peer_ue_id;
          }
          return outgoing;
        case init_types::ho_success:
          if (outgoing) {
            value.ho_success()->source_ng_ran_node_ue_xnap_id = local_id;
            value.ho_success()->target_ng_ran_node_ue_xnap_id = xn_peer_ue_id;
          }
          return outgoing;
        case init_types::conditional_ho_cancel:
          if (outgoing) {
            value.conditional_ho_cancel()->source_ng_ran_node_ue_xnap_id = local_id;
            value.conditional_ho_cancel()->target_ng_ran_node_ue_xnap_id = xn_peer_ue_id;
          }
          return outgoing;
        case init_types::ho_cancel:
          if (incoming) {
            value.ho_cancel()->source_ng_ran_node_ue_xnap_id = source_id;
            if (value.ho_cancel()->target_ng_ran_node_ue_xnap_id_present) {
              value.ho_cancel()->target_ng_ran_node_ue_xnap_id = target_id;
            }
          }
          return incoming;
        case init_types::sn_status_transfer:
          if (incoming) {
            value.sn_status_transfer()->source_ng_ran_node_ue_xnap_id = source_id;
            value.sn_status_transfer()->target_ng_ran_node_ue_xnap_id = target_id;
          }
          return incoming;
        default:
          return false;
      }
    }
    case xnap_pdu_c::types_opts::successful_outcome:
      if (outgoing and pdu.successful_outcome().value.type().value == success_types::ho_request_ack) {
        pdu.successful_outcome().value.ho_request_ack()->source_ng_ran_node_ue_xnap_id = local_id;
        pdu.successful_outcome().value.ho_request_ack()->target_ng_ran_node_ue_xnap_id = xn_peer_ue_id;
        return true;
      }
      return false;
    case xnap_pdu_c::types_opts::unsuccessful_outcome:
      if (outgoing and pdu.unsuccessful_outcome().value.type().value == unsuccess_types::ho_prep_fail) {
        pdu.unsuccessful_outcome().value.ho_prep_fail()->source_ng_ran_node_ue_xnap_id = local_id;
        return true;
      }
      return false;
    default:
      return false;
  }
}

} // namespace ocudu::ocucp::fuzz

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "tests/ocudu_test_requirements.h"
#include "tests/test_doubles/e1ap/e1ap_cu_cp_test_messages.h"
#include "tests/test_doubles/e1ap/e1ap_test_message_validators.h"
#include "tests/test_doubles/f1ap/f1ap_test_message_validators.h"
#include "tests/test_doubles/f1ap/f1ap_test_messages.h"
#include "tests/test_doubles/ngap/ngap_test_message_validators.h"
#include "tests/test_doubles/rrc/redcap_ue_capability_fixture.h"
#include "tests/test_doubles/rrc/rrc_test_message_validators.h"
#include "tests/test_doubles/rrc/rrc_test_messages.h"
#include "tests/test_doubles/xnap/xnap_test_message_validators.h"
#include "tests/unittests/cu_cp/cu_cp_test_environment.h"
#include "tests/unittests/ngap/ngap_test_messages.h"
#include "tests/unittests/xnap/xnap_test_messages.h"
#include "ocudu/asn1/e1ap/e1ap_pdu_contents.h"
#include "ocudu/asn1/f1ap/f1ap_pdu_contents_ue.h"
#include "ocudu/asn1/ngap/ngap_pdu_contents.h"
#include "ocudu/asn1/rrc_nr/dl_dcch_msg.h"
#include "ocudu/asn1/rrc_nr/nr_ue_variables.h"
#include "ocudu/asn1/rrc_nr/rrc_nr.h"
#include "ocudu/asn1/rrc_nr/ue_cap.h"
#include "ocudu/asn1/xnap/xnap_pdu_contents.h"
#include "ocudu/security/integrity.h"
#include "ocudu/security/security_asn1_utils.h"
#include "ocudu/security/security_engine_factory.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace ocucp;

/// Fixture for the target side of the UE context retrieval procedure (TS 38.423 section 8.2.4), i.e. this node
/// fetching a UE context from the peer that still holds it after the UE reestablished here.
class cu_cp_inter_cu_ue_context_retrieval_test : public cu_cp_test_environment, public ::testing::Test
{
public:
  cu_cp_inter_cu_ue_context_retrieval_test() : cu_cp_inter_cu_ue_context_retrieval_test(false) {}

  explicit cu_cp_inter_cu_ue_context_retrieval_test(bool enable_rrc_inactive) :
    cu_cp_test_environment({/* max nof cu-ups */ 8,
                            /* max nof dus */ 8,
                            /* max nof ues */ 8192,
                            /* max nof drbs per ue */ 8,
                            /* amf config */ {{default_supported_tracking_area}},
                            /* trigger ho from measurements */ true,
                            enable_rrc_inactive,
                            /* enable xnc peer */ true})
  {
    run_ng_setup();

    // Run XN setup to completion.
    run_xn_setup();

    std::optional<unsigned> ret = connect_new_du();
    EXPECT_TRUE(ret.has_value());
    du_idx = ret.value();
    EXPECT_TRUE(this->run_f1_setup(du_idx));

    ret = connect_new_cu_up();
    EXPECT_TRUE(ret.has_value());
    cu_up_idx = ret.value();
    EXPECT_TRUE(this->run_e1_setup(cu_up_idx));
  }

  /// Injects an RRCReestablishmentRequest for a UE this node has no context for.
  void ue_sends_rrc_reest_request(pci_t failure_pci)
  {
    byte_buffer rrc_container = test_helpers::pack_ul_ccch_msg(
        test_helpers::create_rrc_reestablishment_request(old_crnti, failure_pci, "1111010001000010"));

    get_du(du_idx).push_ul_pdu(test_helpers::generate_init_ul_rrc_message_transfer(
        du_ue_id, crnti, plmn_identity::test_value(), {}, std::move(rrc_container)));
  }

  /// Waits for Msg4 and reports whether it was an RRCReestablishment on SRB1, the RRC Setup fallback arriving on
  /// SRB0.
  [[nodiscard]] bool wait_for_msg4_and_check_reestablishment_accepted()
  {
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu), "Msg4 was not sent to the DU");
    report_fatal_error_if_not(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu), "Invalid DL RRC message");

    auto& dl_rrc_msg = *f1ap_pdu.pdu.init_msg().value.dl_rrc_msg_transfer();
    cu_ue_id         = int_to_gnb_cu_ue_f1ap_id(dl_rrc_msg.gnb_cu_ue_f1ap_id);

    // The RRC Setup fallback goes over SRB0.
    if (int_to_srb_id(dl_rrc_msg.srb_id) == srb_id_t::srb0) {
      report_fatal_error_if_not(test_helpers::is_valid_rrc_setup(dl_rrc_msg.rrc_container), "Invalid RRC Setup");
      return false;
    }

    // The RRCReestablishment goes over SRB1, behind a PDCP header.
    byte_buffer dl_dcch = dl_rrc_msg.rrc_container.deep_copy().value();
    dl_dcch.trim_head(2);
    report_fatal_error_if_not(test_helpers::is_valid_rrc_reestablishment(dl_dcch), "Invalid RRC Reestablishment");

    // The old F1AP UE ID identifies a UE context at this DU for the DU to release, which applies to a UE that was
    // already served here.
    report_fatal_error_if_not(not dl_rrc_msg.old_gnb_du_ue_f1ap_id_present,
                              "Unexpected old gNB-DU-UE-F1AP-ID for a context retrieved from a peer");

    return true;
  }

  /// Rebuilds the AS keys the CU-CP derives from the retrieved KgNB*, so the test can integrity protect the UL
  /// messages it injects. The peer transfers only KgNB* and the UE's capabilities; the algorithms are selected locally
  /// from the CU-CP's preference lists, so both sides are reproduced here the same way.
  security::sec_128_as_config make_retrieved_rrc_as_config()
  {
    security::security_context sec_ctxt;
    security::asn1_to_key(sec_ctxt.k,
                          generate_retrieve_ue_context_response(local_xnap_ue_id, peer_xnap_ue_id)
                              .pdu.successful_outcome()
                              .value.retrieve_ue_context_resp()
                              ->ue_context_info_retr_ue_ctxt_resp.security_info.key_ng_ran_star);

    // Capabilities as the generated response advertises them.
    sec_ctxt.supported_int_algos = {true, true, false};
    sec_ctxt.supported_enc_algos = {true, true, false};

    const cu_cp_configuration& cfg = get_cu_cp_cfg();
    report_error_if_not(sec_ctxt.select_algorithms(cfg.security.int_algo_pref_list, cfg.security.enc_algo_pref_list),
                        "Could not select security algorithms");
    sec_ctxt.generate_as_keys();

    return sec_ctxt.get_128_as_config(security::sec_domain::rrc);
  }

  /// Sends an UL DCCH message on SRB1, integrity protected with the keys derived from the retrieved KgNB*. Without a
  /// matching MAC-I the PDCP discards it and releases the UE.
  [[nodiscard]] bool ue_sends_ul_dcch(byte_buffer pdu, uint32_t count)
  {
    if (!pdu.prepend(std::array<uint8_t, 2>{0x00U, static_cast<uint8_t>(count)})) {
      return false;
    }

    const security::sec_128_as_config as_cfg = make_retrieved_rrc_as_config();
    report_error_if_not(as_cfg.k_128_int.has_value(), "No integrity key was derived");

    security::sec_mac mac  = {};
    byte_buffer_view  view = {pdu};
    security::security_nia2(mac,
                            as_cfg.k_128_int.value(),
                            count,
                            srb_id_to_uint(srb_id_t::srb1) - 1,
                            security::security_direction::uplink,
                            view);

    if (!pdu.append(mac)) {
      return false;
    }

    get_du(du_idx).push_ul_pdu(
        test_helpers::generate_ul_rrc_message_transfer(du_ue_id, cu_ue_id, srb_id_t::srb1, std::move(pdu)));
    return true;
  }

  [[nodiscard]] bool ue_sends_rrc_reest_complete()
  {
    return ue_sends_ul_dcch(test_helpers::pack_ul_dcch_msg(test_helpers::create_rrc_reestablishment_complete()), 0);
  }

  [[nodiscard]] bool ue_sends_rrc_reconfiguration_complete()
  {
    return ue_sends_ul_dcch(test_helpers::pack_ul_dcch_msg(test_helpers::create_rrc_reconfiguration_complete(1)), 1);
  }

  /// Retrieves the UE context from the peer and answers the UE with an RRCReestablishment.
  [[nodiscard]] bool retrieve_ue_context()
  {
    ue_sends_rrc_reest_request(xnc_peer_served_pci);
    report_fatal_error_if_not(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu),
                              "No Retrieve UE Context Request was sent");
    get_xnc_cu_cp(xnc_peer_idx).push_tx_pdu(make_retrieval_response());
    report_fatal_error_if_not(wait_for_msg4_and_check_reestablishment_accepted(), "Reestablishment was not accepted");
    return true;
  }

  /// Retrieves the UE context from the peer, completes the reestablishment and sets up the retrieved bearers, up to the
  /// RRC Reconfiguration sent to the UE.
  [[nodiscard]] bool retrieve_ue_context_and_send_rrc_reconfiguration()
  {
    if (not retrieve_ue_context() or not ue_sends_rrc_reest_complete()) {
      return false;
    }
    if (not this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu)) {
      return false;
    }
    cu_cp_e1ap_id =
        int_to_gnb_cu_cp_ue_e1ap_id(e1ap_pdu.pdu.init_msg().value.bearer_context_setup_request()->gnb_cu_cp_ue_e1ap_id);
    get_cu_up(cu_up_idx).push_tx_pdu(ocucp::generate_bearer_context_setup_response(cu_cp_e1ap_id, cu_up_e1ap_id));
    if (not this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) {
      return false;
    }
    get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_modification_response(du_ue_id, cu_ue_id, crnti));
    if (not this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu)) {
      return false;
    }
    get_cu_up(cu_up_idx).push_tx_pdu(
        ocucp::generate_bearer_context_modification_response(cu_cp_e1ap_id, cu_up_e1ap_id));
    return this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu) and test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu);
  }

  size_t nof_ues() { return get_cu_cp().get_metrics_handler().request_metrics_report().ues.size(); }

  std::optional<byte_buffer> forwarded_capability_context;

  xnap_message make_retrieval_response()
  {
    auto response = generate_retrieve_ue_context_response(local_xnap_ue_id, peer_xnap_ue_id);
    if (forwarded_capability_context.has_value()) {
      response.pdu.successful_outcome()
          .value.retrieve_ue_context_resp()
          ->ue_context_info_retr_ue_ctxt_resp.rrc_context = forwarded_capability_context->copy();
    }
    return response;
  }

  unsigned du_idx       = 0;
  unsigned cu_up_idx    = 0;
  unsigned xnc_peer_idx = 0;

  gnb_du_ue_f1ap_id_t du_ue_id = gnb_du_ue_f1ap_id_t::min;
  gnb_cu_ue_f1ap_id_t cu_ue_id = gnb_cu_ue_f1ap_id_t::invalid;
  rnti_t              crnti    = to_rnti(0x4601);
  /// C-RNTI the UE had at the peer. No local UE holds it, which is what forces the retrieval.
  rnti_t old_crnti = to_rnti(0x4602);

  local_xnap_ue_id_t local_xnap_ue_id = local_xnap_ue_id_t::min;
  peer_xnap_ue_id_t  peer_xnap_ue_id  = peer_xnap_ue_id_t::min;

  gnb_cu_cp_ue_e1ap_id_t cu_cp_e1ap_id = gnb_cu_cp_ue_e1ap_id_t::invalid;
  gnb_cu_up_ue_e1ap_id_t cu_up_e1ap_id = gnb_cu_up_ue_e1ap_id_t::min;
  amf_ue_id_t            amf_ue_id     = amf_ue_id_t::min;
  /// AMF UE ID the generated Retrieve UE Context Response reports for the UE.
  static constexpr uint64_t peer_reported_amf_ue_id = 1;
  /// DL UE AMBR the generated Retrieve UE Context Response reports for the UE.
  static constexpr uint64_t peer_reported_ue_ambr = 1000000000;
  ran_ue_id_t               ran_ue_id             = ran_ue_id_t::min;

  xnap_message xnap_pdu;
  e1ap_message e1ap_pdu;
  f1ap_message f1ap_pdu;
  ngap_message ngap_pdu;
};

TEST_F(cu_cp_inter_cu_ue_context_retrieval_test, when_peer_serves_failure_cell_then_ue_context_is_retrieved_over_xn)
{
  OCUDU_TEST_REQUIREMENTS("CU-GEN-3");

  ue_sends_rrc_reest_request(xnc_peer_served_pci);

  // No local context matches, so the peer serving that PCI must be asked for it.
  ASSERT_TRUE(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu)) << "No Retrieve UE Context Request was sent";
  ASSERT_TRUE(test_helpers::is_pdu_type(xnap_pdu,
                                        asn1::xnap::xnap_elem_procs_o::init_msg_c::types::retrieve_ue_context_request))
      << "Unexpected XNAP message sent to the peer";

  get_xnc_cu_cp(xnc_peer_idx).push_tx_pdu(make_retrieval_response());

  // With the context in hand, the UE is answered with an RRCReestablishment.
  ASSERT_TRUE(wait_for_msg4_and_check_reestablishment_accepted())
      << "Fell back to RRC Setup despite a successful retrieval";
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_test, when_context_is_retrieved_then_bearers_are_setup_and_path_is_switched)
{
  OCUDU_TEST_REQUIREMENTS("CU-GEN-3");

  ASSERT_TRUE(retrieve_ue_context());
  ASSERT_TRUE(ue_sends_rrc_reest_complete());

  // The retrieved PDU sessions are established at the CU-UP, which holds nothing for this UE.
  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu)) << "No Bearer Context Setup Request was sent";
  ASSERT_EQ(e1ap_pdu.pdu.init_msg().value.type().value,
            asn1::e1ap::e1ap_elem_procs_o::init_msg_c::types_opts::bearer_context_setup_request)
      << "Expected a Bearer Context Setup Request for a retrieved context";
  const auto& bearer_setup = *e1ap_pdu.pdu.init_msg().value.bearer_context_setup_request();
  cu_cp_e1ap_id            = int_to_gnb_cu_cp_ue_e1ap_id(bearer_setup.gnb_cu_cp_ue_e1ap_id);

  // The AMBR is learned from the AMF at Initial Context Setup, which this UE went through at the peer, so the value
  // the peer reported is the one to use.
  ASSERT_EQ(bearer_setup.ue_dl_aggr_max_bit_rate, peer_reported_ue_ambr)
      << "The CU-UP was not given the AMBR the peer reported";

  // The DU holds a UE context from Msg3, which is modified to carry the retrieved bearers.
  get_cu_up(cu_up_idx).push_tx_pdu(ocucp::generate_bearer_context_setup_response(cu_cp_e1ap_id, cu_up_e1ap_id));
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "No UE Context Modification Request was sent";
  ASSERT_EQ(f1ap_pdu.pdu.init_msg().value.type().value,
            asn1::f1ap::f1ap_elem_procs_o::init_msg_c::types_opts::ue_context_mod_request)
      << "Expected a UE Context Modification Request for a UE the DU already knows";

  // SRB1 survived the reestablishment, so only SRB2 and the DRBs are added.
  const auto& ue_ctxt_mod = *f1ap_pdu.pdu.init_msg().value.ue_context_mod_request();
  ASSERT_TRUE(ue_ctxt_mod.srbs_to_be_setup_mod_list_present);
  ASSERT_EQ(ue_ctxt_mod.srbs_to_be_setup_mod_list.size(), 1);
  ASSERT_TRUE(ue_ctxt_mod.drbs_to_be_setup_mod_list_present);

  // The UE holds the configuration of the peer, which this node cannot signal a delta on top of, so the DU is asked
  // for a full configuration (TS 38.401 section 8.4.1.1).
  ASSERT_TRUE(ue_ctxt_mod.full_cfg_present) << "The DU was asked for a delta on the configuration of the peer";

  get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_modification_response(du_ue_id, cu_ue_id, crnti));

  // The CU-UP is told about the DL F1-U tunnels the DU allocated.
  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu)) << "No Bearer Context Modification Request was sent";
  ASSERT_EQ(e1ap_pdu.pdu.init_msg().value.type().value,
            asn1::e1ap::e1ap_elem_procs_o::init_msg_c::types_opts::bearer_context_mod_request);
  get_cu_up(cu_up_idx).push_tx_pdu(ocucp::generate_bearer_context_modification_response(cu_cp_e1ap_id, cu_up_e1ap_id));

  // The UE is reconfigured with SRB2 and its DRBs.
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "No RRC Reconfiguration was sent";
  ASSERT_TRUE(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu));

  const byte_buffer packed_dl_dcch = test_helpers::extract_dl_dcch_msg(test_helpers::get_rrc_container(f1ap_pdu));
  asn1::cbit_ref    bref{packed_dl_dcch};
  asn1::rrc_nr::dl_dcch_msg_s dl_dcch_msg;
  ASSERT_EQ(asn1::unpack(dl_dcch_msg, bref), asn1::OCUDUASN_SUCCESS);

  // The UE releases the configuration it holds from the peer before applying this one (TS 38.331 section 5.3.5.11),
  // so the bearers carry the configuration to set them up anew.
  const auto& recfg_ies = dl_dcch_msg.msg.c1().rrc_recfg().crit_exts.rrc_recfg();
  ASSERT_TRUE(recfg_ies.non_crit_ext_present);
  ASSERT_TRUE(recfg_ies.non_crit_ext.full_cfg_present)
      << "The UE was told to apply the configuration of the peer as a delta";
  ASSERT_TRUE(recfg_ies.radio_bearer_cfg_present);
  ASSERT_EQ(recfg_ies.radio_bearer_cfg.drb_to_add_mod_list.size(), 1);
  const auto& asn1_drb = recfg_ies.radio_bearer_cfg.drb_to_add_mod_list[0];
  ASSERT_FALSE(asn1_drb.reestablish_pdcp_present) << "A released DRB cannot re-establish its PDCP entity";
  ASSERT_TRUE(asn1_drb.pdcp_cfg_present) << "The DRB was set up without a PDCP configuration";

  ASSERT_TRUE(ue_sends_rrc_reconfiguration_complete());

  // Only once the UE is served here is the AMF asked to move the DL path over (TS 38.413 section 8.4.4).
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "No Path Switch Request was sent";
  ASSERT_TRUE(test_helpers::is_valid_path_switch_request(ngap_pdu)) << "Invalid Path Switch Request";

  // The AMF identifies the UE by the ID it has there, which is why the retrieval reports it.
  const auto& path_switch = *ngap_pdu.pdu.init_msg().value.path_switch_request();
  ASSERT_EQ(path_switch.source_amf_ue_ngap_id, peer_reported_amf_ue_id)
      << "Path Switch did not carry the AMF UE ID the peer reported";

  // The ack has to echo the RAN UE ID the CU-CP allocated for this UE, which it learns only from the request.
  get_amf().push_tx_pdu(generate_path_switch_request_ack(uint_to_amf_ue_id(peer_reported_amf_ue_id),
                                                         uint_to_ran_ue_id(path_switch.ran_ue_ngap_id)));

  // Finally the peer is told to drop its context, which signals the takeover.
  ASSERT_TRUE(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu)) << "No UE Context Release was sent to the peer";
  ASSERT_TRUE(test_helpers::is_pdu_type(xnap_pdu, asn1::xnap::xnap_elem_procs_o::init_msg_c::types::ue_context_release))
      << "Expected a UE Context Release towards the peer";
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_test,
       when_retrieved_ue_does_not_answer_rrc_reconfiguration_then_ue_is_released)
{
  ASSERT_TRUE(retrieve_ue_context_and_send_rrc_reconfiguration());

  // The RRC Reconfiguration times out, and the reestablishment releases the UE, which has no NGAP context yet.
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu, std::chrono::milliseconds{20000}))
      << "The UE was not released";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_command(f1ap_pdu));
  get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_release_complete(f1ap_pdu));

  ASSERT_TRUE(this->tick_until(std::chrono::milliseconds{100}, [this]() { return nof_ues() == 0; }));
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_test, when_du_is_lost_while_retrieved_ue_is_reconfigured_then_ue_is_removed)
{
  ASSERT_TRUE(retrieve_ue_context_and_send_rrc_reconfiguration());

  ASSERT_TRUE(this->drop_du_connection(du_idx));

  ASSERT_TRUE(this->tick_until(std::chrono::milliseconds{100}, [this]() { return nof_ues() == 0; }));
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_test, when_context_is_retrieved_then_ue_is_given_a_serving_cell_mo)
{
  ASSERT_TRUE(retrieve_ue_context());
  ASSERT_TRUE(ue_sends_rrc_reest_complete());

  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu)) << "No Bearer Context Setup Request was sent";
  cu_cp_e1ap_id =
      int_to_gnb_cu_cp_ue_e1ap_id(e1ap_pdu.pdu.init_msg().value.bearer_context_setup_request()->gnb_cu_cp_ue_e1ap_id);
  get_cu_up(cu_up_idx).push_tx_pdu(ocucp::generate_bearer_context_setup_response(cu_cp_e1ap_id, cu_up_e1ap_id));

  // The full configuration releases the measurement configuration of the UE, so the DU is given the new one and its
  // serving measurement object.
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "No UE Context Modification Request was sent";
  ASSERT_EQ(f1ap_pdu.pdu.init_msg().value.type().value,
            asn1::f1ap::f1ap_elem_procs_o::init_msg_c::types_opts::ue_context_mod_request);
  const auto& ue_ctxt_mod = *f1ap_pdu.pdu.init_msg().value.ue_context_mod_request();
  ASSERT_TRUE(ue_ctxt_mod.full_cfg_present);
  ASSERT_TRUE(ue_ctxt_mod.cu_to_du_rrc_info_present) << "The DU was not given the measurement configuration";
  ASSERT_NE(ue_ctxt_mod.cu_to_du_rrc_info.meas_cfg.size(), 0) << "The DU was not given the measurement configuration";
  ASSERT_TRUE(ue_ctxt_mod.serving_cell_mo_present)
      << "Without a servingCellMO the UE does not act on its measurement configuration";
  const uint16_t serving_cell_mo = ue_ctxt_mod.serving_cell_mo;

  get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_modification_response(du_ue_id, cu_ue_id, crnti));
  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu)) << "No Bearer Context Modification Request was sent";
  get_cu_up(cu_up_idx).push_tx_pdu(ocucp::generate_bearer_context_modification_response(cu_cp_e1ap_id, cu_up_e1ap_id));

  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "No RRC Reconfiguration was sent";
  ASSERT_TRUE(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu));
  const byte_buffer packed_dl_dcch = test_helpers::extract_dl_dcch_msg(test_helpers::get_rrc_container(f1ap_pdu));
  asn1::cbit_ref    bref{packed_dl_dcch};
  asn1::rrc_nr::dl_dcch_msg_s dl_dcch_msg;
  ASSERT_EQ(asn1::unpack(dl_dcch_msg, bref), asn1::OCUDUASN_SUCCESS);

  // The UE gets the measurement configuration the DU was given, and the serving measurement object is part of it.
  const auto& recfg_ies = dl_dcch_msg.msg.c1().rrc_recfg().crit_exts.rrc_recfg();
  ASSERT_TRUE(recfg_ies.meas_cfg_present) << "The UE was left without a measurement configuration";
  const auto& meas_cfg = recfg_ies.meas_cfg;
  ASSERT_NE(meas_cfg.meas_id_to_add_mod_list.size(), 0);
  ASSERT_TRUE(std::any_of(meas_cfg.meas_obj_to_add_mod_list.begin(),
                          meas_cfg.meas_obj_to_add_mod_list.end(),
                          [serving_cell_mo](const auto& meas_obj) { return meas_obj.meas_obj_id == serving_cell_mo; }))
      << "The servingCellMO is not a measurement object of the UE";

  // The UE released its measurement configuration, so there is nothing to remove.
  ASSERT_EQ(meas_cfg.meas_obj_to_rem_list.size(), 0);
  ASSERT_EQ(meas_cfg.report_cfg_to_rem_list.size(), 0);
  ASSERT_EQ(meas_cfg.meas_id_to_rem_list.size(), 0);

  ASSERT_TRUE(ue_sends_rrc_reconfiguration_complete());
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "No Path Switch Request was sent";
  ASSERT_TRUE(test_helpers::is_valid_path_switch_request(ngap_pdu));
  const auto& path_switch = *ngap_pdu.pdu.init_msg().value.path_switch_request();
  get_amf().push_tx_pdu(generate_path_switch_request_ack(uint_to_amf_ue_id(peer_reported_amf_ue_id),
                                                         uint_to_ran_ue_id(path_switch.ran_ue_ngap_id)));
  ASSERT_TRUE(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu)) << "No UE Context Release was sent to the peer";
  ASSERT_TRUE(
      test_helpers::is_pdu_type(xnap_pdu, asn1::xnap::xnap_elem_procs_o::init_msg_c::types::ue_context_release));
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_test, when_path_is_switched_then_ul_nas_is_sent_to_the_amf)
{
  ASSERT_TRUE(retrieve_ue_context());
  ASSERT_TRUE(ue_sends_rrc_reest_complete());

  // Set up the retrieved bearers.
  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  cu_cp_e1ap_id =
      int_to_gnb_cu_cp_ue_e1ap_id(e1ap_pdu.pdu.init_msg().value.bearer_context_setup_request()->gnb_cu_cp_ue_e1ap_id);
  get_cu_up(cu_up_idx).push_tx_pdu(ocucp::generate_bearer_context_setup_response(cu_cp_e1ap_id, cu_up_e1ap_id));
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_modification_response(du_ue_id, cu_ue_id, crnti));
  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  get_cu_up(cu_up_idx).push_tx_pdu(ocucp::generate_bearer_context_modification_response(cu_cp_e1ap_id, cu_up_e1ap_id));
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(ue_sends_rrc_reconfiguration_complete());

  // Switch the path.
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "No Path Switch Request was sent";
  const auto& path_switch = *ngap_pdu.pdu.init_msg().value.path_switch_request();
  get_amf().push_tx_pdu(generate_path_switch_request_ack(uint_to_amf_ue_id(peer_reported_amf_ue_id),
                                                         uint_to_ran_ue_id(path_switch.ran_ue_ngap_id)));
  ASSERT_TRUE(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu)) << "No UE Context Release was sent to the peer";

  // The UE sends a NAS message.
  asn1::rrc_nr::ul_dcch_msg_s ul_dcch_msg;
  ul_dcch_msg.msg.set_c1().set_ul_info_transfer().crit_exts.set_ul_info_transfer().ded_nas_msg.from_string("7e004c");
  ASSERT_TRUE(ue_sends_ul_dcch(test_helpers::pack_ul_dcch_msg(ul_dcch_msg), 2));

  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "The NAS message was not sent to the AMF";
  ASSERT_TRUE(test_helpers::is_valid_ul_nas_transport_message(ngap_pdu));
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_test, when_peer_rejects_retrieval_then_fallback_to_rrc_setup)
{
  OCUDU_TEST_REQUIREMENTS("CU-GEN-3");

  ue_sends_rrc_reest_request(xnc_peer_served_pci);
  ASSERT_TRUE(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu));

  // The peer refuses, e.g. because the ShortMAC-I did not verify against the UE's source keys.
  get_xnc_cu_cp(xnc_peer_idx).push_tx_pdu(generate_retrieve_ue_context_failure(local_xnap_ue_id));

  ASSERT_FALSE(wait_for_msg4_and_check_reestablishment_accepted())
      << "Reestablishment was accepted although the peer rejected the retrieval";
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_test,
       when_no_amf_of_the_retrieved_guami_is_connected_then_fallback_to_rrc_setup)
{
  ue_sends_rrc_reest_request(xnc_peer_served_pci);
  ASSERT_TRUE(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu));

  // The CU-CP is connected to no AMF of the AMF Set 2.
  get_xnc_cu_cp(xnc_peer_idx)
      .push_tx_pdu(generate_retrieve_ue_context_response(
          local_xnap_ue_id,
          peer_xnap_ue_id,
          guami_t{.plmn = plmn_identity::test_value(), .amf_set_id = 2, .amf_pointer = 0, .amf_region_id = 2}));

  ASSERT_FALSE(wait_for_msg4_and_check_reestablishment_accepted())
      << "Reestablishment was accepted although no AMF of the retrieved GUAMI is connected";
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_test, when_context_is_retrieved_twice_then_second_ue_falls_back_to_rrc_setup)
{
  ASSERT_TRUE(retrieve_ue_context());

  // The UE sends the same request from another C-RNTI before the first retrieval is confirmed.
  du_ue_id = int_to_gnb_du_ue_f1ap_id(1);
  crnti    = to_rnti(0x4603);
  ue_sends_rrc_reest_request(xnc_peer_served_pci);
  ASSERT_TRUE(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu));

  // The peer still holds the context, so it gives the same answer under a new Old NG-RAN node UE XnAP ID.
  get_xnc_cu_cp(xnc_peer_idx)
      .push_tx_pdu(generate_retrieve_ue_context_response(
          uint_to_local_xnap_ue_id(
              xnap_pdu.pdu.init_msg().value.retrieve_ue_context_request()->new_ng_ran_node_ue_xnap_id),
          uint_to_peer_xnap_ue_id(1)));

  ASSERT_FALSE(wait_for_msg4_and_check_reestablishment_accepted())
      << "Reestablishment was accepted although another UE holds the retrieved AMF UE ID";
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_test, when_no_peer_serves_failure_cell_then_no_retrieval_is_attempted)
{
  OCUDU_TEST_REQUIREMENTS("CU-GEN-3");

  // The UE reports a cell outside the peer's served cell list, which leaves the peer unresolved.

  ue_sends_rrc_reest_request(xnc_peer_served_pci + 1);

  // Fall back to RRC Setup as before, without bothering the peer.
  ASSERT_FALSE(wait_for_msg4_and_check_reestablishment_accepted()) << "Unexpected reestablishment";
  ASSERT_FALSE(this->get_xnc_cu_cp(xnc_peer_idx).try_pop_rx_pdu(xnap_pdu))
      << "A retrieval was attempted for a cell no peer serves";
}

/// Fixture for a UE resuming at this node while the peer that suspended it still holds its context
/// (TS 38.300 section 9.2.2.4.1). The peer is resolved from the gNB ID inside the I-RNTI, and the bearers are up
/// before the RRCResume, because the UE resumes its DRBs on receiving it.
class cu_cp_inter_cu_ue_context_retrieval_resume_test : public cu_cp_inter_cu_ue_context_retrieval_test
{
public:
  cu_cp_inter_cu_ue_context_retrieval_resume_test() : cu_cp_inter_cu_ue_context_retrieval_test(true)
  {
    OCUDU_TEST_REQUIREMENTS("MVP-FUNC-MOB-10");
  }

  /// Builds a Short-I-RNTI the way the peer would have allocated it, from the node identifier its gNB ID carries.
  uint64_t make_peer_i_rnti(uint32_t ue_ref = 0) const
  {
    const short_i_rnti_profile profile = get_cu_cp_cfg().ue.short_i_rnti_prof;
    return short_i_rnti_t{profile, short_i_rnti_t::to_local_node_id(profile, get_xnc_peer_gnb_id().id), ue_ref}.value();
  }

  /// Builds a Short-I-RNTI carrying a node identifier no connected peer has.
  uint64_t make_unknown_i_rnti() const
  {
    const short_i_rnti_profile profile = get_cu_cp_cfg().ue.short_i_rnti_prof;
    const uint32_t             node_id = short_i_rnti_t::to_local_node_id(profile, get_xnc_peer_gnb_id().id + 1);
    return short_i_rnti_t{profile, node_id, 0}.value();
  }

  /// Injects an RRCResumeRequest for a UE this node has no context for. The ResumeMAC-I is only verifiable by the peer
  /// holding the UE's source keys, so any value gets as far as the retrieval.
  void ue_sends_rrc_resume_request(uint64_t                     i_rnti,
                                   asn1::rrc_nr::resume_cause_e resume_cause = asn1::rrc_nr::resume_cause_opts::mo_data)
  {
    byte_buffer rrc_container = test_helpers::pack_ul_ccch_msg(
        test_helpers::create_rrc_resume_request(i_rnti, "1111010001000010", resume_cause));

    get_du(du_idx).push_ul_pdu(test_helpers::generate_init_ul_rrc_message_transfer(
        du_ue_id, crnti, plmn_identity::test_value(), {}, std::move(rrc_container)));
  }

  /// Retrieves the UE context from the peer the I-RNTI points at.
  [[nodiscard]] bool retrieve_ue_context_for_resume()
  {
    ue_sends_rrc_resume_request(make_peer_i_rnti());
    report_fatal_error_if_not(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu),
                              "No Retrieve UE Context Request was sent");
    report_fatal_error_if_not(
        test_helpers::is_pdu_type(xnap_pdu,
                                  asn1::xnap::xnap_elem_procs_o::init_msg_c::types::retrieve_ue_context_request),
        "Unexpected XNAP message sent to the peer");

    // The UE is identified towards the peer by the I-RNTI it allocated, not by a failure cell.
    const auto& request = *xnap_pdu.pdu.init_msg().value.retrieve_ue_context_request();
    report_fatal_error_if_not(request.ue_context_id.type() == asn1::xnap::ue_context_id_c::types_opts::rrc_resume,
                              "The retrieval did not carry the RRC Resume UE Context ID");
    report_fatal_error_if_not(request.ue_context_id.rrc_resume().i_rnti.i_rnti_short().to_number() ==
                                  make_peer_i_rnti(),
                              "The retrieval did not carry the I-RNTI the UE presented");

    get_xnc_cu_cp(xnc_peer_idx).push_tx_pdu(make_retrieval_response());
    return true;
  }

  /// Establishes the bearers the RRCResume needs and returns once Msg4 was sent to the UE.
  [[nodiscard]] bool setup_bearers_and_await_rrc_resume(bool setup_request_received = false)
  {
    // The retrieved PDU sessions are established at the CU-UP, which holds nothing for this UE.
    if (not setup_request_received) {
      report_fatal_error_if_not(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu), "No Bearer Context Setup Request");
    }
    report_fatal_error_if_not(e1ap_pdu.pdu.init_msg().value.type().value ==
                                  asn1::e1ap::e1ap_elem_procs_o::init_msg_c::types_opts::bearer_context_setup_request,
                              "Expected a Bearer Context Setup Request for a retrieved context");
    cu_cp_e1ap_id =
        int_to_gnb_cu_cp_ue_e1ap_id(e1ap_pdu.pdu.init_msg().value.bearer_context_setup_request()->gnb_cu_cp_ue_e1ap_id);
    get_cu_up(cu_up_idx).push_tx_pdu(ocucp::generate_bearer_context_setup_response(cu_cp_e1ap_id, cu_up_e1ap_id));

    // The UE performed a fresh random access, so the DU holds no SRBs or DRBs for it and the context is set up.
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu), "No UE Context Setup Request");
    report_fatal_error_if_not(f1ap_pdu.pdu.init_msg().value.type().value ==
                                  asn1::f1ap::f1ap_elem_procs_o::init_msg_c::types_opts::ue_context_setup_request,
                              "Expected a UE Context Setup Request for a resuming UE");

    const auto& ue_ctxt_setup = *f1ap_pdu.pdu.init_msg().value.ue_context_setup_request();
    cu_ue_id                  = int_to_gnb_cu_ue_f1ap_id(ue_ctxt_setup.gnb_cu_ue_f1ap_id);
    report_fatal_error_if_not(ue_ctxt_setup.srbs_to_be_setup_list_present, "No SRBs were set up at the DU");
    report_fatal_error_if_not(ue_ctxt_setup.srbs_to_be_setup_list.size() == 2,
                              "Expected SRB1 and SRB2 to be set up at the DU");
    report_fatal_error_if_not(ue_ctxt_setup.drbs_to_be_setup_list_present, "No DRBs were set up at the DU");

    get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_setup_response(
        cu_ue_id, du_ue_id, crnti, test_helpers::create_cell_group_config(), {drb_id_t::drb1}));

    // The CU-UP is told about the DL F1-U tunnels the DU allocated.
    report_fatal_error_if_not(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu),
                              "No Bearer Context Modification Request");
    report_fatal_error_if_not(e1ap_pdu.pdu.init_msg().value.type().value ==
                                  asn1::e1ap::e1ap_elem_procs_o::init_msg_c::types_opts::bearer_context_mod_request,
                              "Expected a Bearer Context Modification Request");
    get_cu_up(cu_up_idx).push_tx_pdu(
        ocucp::generate_bearer_context_modification_response(cu_cp_e1ap_id, cu_up_e1ap_id));

    // Only now can Msg4 be sent, as the UE resumes its DRBs upon receiving it.
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu), "Msg4 was not sent to the DU");
    report_fatal_error_if_not(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu), "Invalid DL RRC message");

    const auto& dl_rrc_msg = *f1ap_pdu.pdu.init_msg().value.dl_rrc_msg_transfer();
    report_fatal_error_if_not(int_to_srb_id(dl_rrc_msg.srb_id) == srb_id_t::srb1,
                              "Msg4 was not an RRCResume on SRB1 but an RRC Setup fallback on SRB0");

    return true;
  }

  [[nodiscard]] bool ue_sends_rrc_resume_complete()
  {
    return ue_sends_ul_dcch(test_helpers::pack_ul_dcch_msg(test_helpers::create_rrc_resume_complete()), 0);
  }
};

TEST_F(cu_cp_inter_cu_ue_context_retrieval_resume_test, when_i_rnti_points_at_peer_then_ue_context_is_retrieved_over_xn)
{
  ASSERT_TRUE(retrieve_ue_context_for_resume());
  ASSERT_TRUE(setup_bearers_and_await_rrc_resume()) << "The UE was not resumed with the retrieved context";
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_resume_test, when_context_is_retrieved_then_rrc_resume_carries_a_full_config)
{
  ASSERT_TRUE(retrieve_ue_context_for_resume());
  ASSERT_TRUE(setup_bearers_and_await_rrc_resume());

  const byte_buffer packed_dl_dcch = test_helpers::extract_dl_dcch_msg(test_helpers::get_rrc_container(f1ap_pdu));
  asn1::cbit_ref    bref{packed_dl_dcch};
  asn1::rrc_nr::dl_dcch_msg_s dl_dcch_msg;
  ASSERT_EQ(asn1::unpack(dl_dcch_msg, bref), asn1::OCUDUASN_SUCCESS);
  ASSERT_TRUE(test_helpers::is_valid_rrc_resume(dl_dcch_msg));

  // The configuration the UE stored while suspended is the one of the peer, which this node cannot signal a delta on
  // top of (TS 38.331 section 5.3.13.4).
  const auto& resume_ies = dl_dcch_msg.msg.c1().rrc_resume().crit_exts.rrc_resume();
  ASSERT_TRUE(resume_ies.full_cfg_present) << "The UE was told to apply the configuration of the peer as a delta";

  // The UE releases the bearers it stored, so they carry the configuration to set them up anew.
  ASSERT_TRUE(resume_ies.radio_bearer_cfg_present);
  ASSERT_EQ(resume_ies.radio_bearer_cfg.drb_to_add_mod_list.size(), 1);
  const auto& asn1_drb = resume_ies.radio_bearer_cfg.drb_to_add_mod_list[0];
  ASSERT_FALSE(asn1_drb.reestablish_pdcp_present) << "A released DRB cannot re-establish its PDCP entity";
  ASSERT_TRUE(asn1_drb.pdcp_cfg_present) << "The DRB was set up without a PDCP configuration";
  ASSERT_TRUE(asn1_drb.cn_assoc_present) << "The DRB was set up without an SDAP configuration";
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_resume_test, when_context_is_retrieved_on_resume_then_path_is_switched)
{
  ASSERT_TRUE(retrieve_ue_context_for_resume());
  ASSERT_TRUE(setup_bearers_and_await_rrc_resume());

  // The path is only switched once the UE confirms the RRCResume (TS 38.300 section 9.2.2.4.1, steps 7 and 8).
  ASSERT_FALSE(this->wait_for_ngap_tx_pdu(ngap_pdu, std::chrono::milliseconds{5}))
      << "The path was switched before the UE confirmed the RRCResume";

  ASSERT_TRUE(ue_sends_rrc_resume_complete());

  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "No Path Switch Request was sent";
  ASSERT_TRUE(test_helpers::is_valid_path_switch_request(ngap_pdu)) << "Invalid Path Switch Request";

  const auto& path_switch = *ngap_pdu.pdu.init_msg().value.path_switch_request();
  ASSERT_EQ(path_switch.source_amf_ue_ngap_id, peer_reported_amf_ue_id)
      << "Path Switch did not carry the AMF UE ID the peer reported";

  get_amf().push_tx_pdu(generate_path_switch_request_ack(uint_to_amf_ue_id(peer_reported_amf_ue_id),
                                                         uint_to_ran_ue_id(path_switch.ran_ue_ngap_id)));

  // The peer is told to drop its context, which is what signals the takeover.
  ASSERT_TRUE(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu)) << "No UE Context Release was sent to the peer";
  ASSERT_TRUE(test_helpers::is_pdu_type(xnap_pdu, asn1::xnap::xnap_elem_procs_o::init_msg_c::types::ue_context_release))
      << "Expected a UE Context Release towards the peer";
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_resume_test,
       when_path_switch_for_a_resumed_ue_fails_then_the_ue_is_released_and_counted_as_resume_followed_by_release)
{
  ASSERT_TRUE(retrieve_ue_context_for_resume());
  ASSERT_TRUE(setup_bearers_and_await_rrc_resume());
  ASSERT_TRUE(ue_sends_rrc_resume_complete());

  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "No Path Switch Request was sent";
  ASSERT_TRUE(test_helpers::is_valid_path_switch_request(ngap_pdu)) << "Invalid Path Switch Request";
  const auto& path_switch = *ngap_pdu.pdu.init_msg().value.path_switch_request();

  // The AMF rejects the path switch, so the UE has to be released.
  get_amf().push_tx_pdu(generate_path_switch_request_failure(uint_to_amf_ue_id(peer_reported_amf_ue_id),
                                                             uint_to_ran_ue_id(path_switch.ran_ue_ngap_id),
                                                             ngap_cause_t{ngap_cause_radio_network_t::unspecified}));

  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "No NGAP UE Context Release Request was sent";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_request(ngap_pdu))
      << "Expected an NGAP UE Context Release Request after the failed path switch";

  // RRC.ResumeFollowedbyNetworkRelease (TS 28.552 section 5.1.1.18.4) is counted for the release triggered by a path
  // switch failure rather than a failure of the resume exchange with the UE itself.
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(
      report.dus[0].rrc_metrics.rrc_connection_resumes_followed_by_network_release.get_count(resume_cause_t::mo_data),
      1);
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_resume_test, when_context_is_retrieved_on_resume_then_nas_is_carried_on_srb2)
{
  ASSERT_TRUE(retrieve_ue_context_for_resume());
  ASSERT_TRUE(setup_bearers_and_await_rrc_resume());
  ASSERT_TRUE(ue_sends_rrc_resume_complete());

  // The path switch is what gives the AMF the RAN UE ID it addresses the UE with.
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "No Path Switch Request was sent";
  const auto& path_switch = *ngap_pdu.pdu.init_msg().value.path_switch_request();
  get_amf().push_tx_pdu(generate_path_switch_request_ack(uint_to_amf_ue_id(peer_reported_amf_ue_id),
                                                         uint_to_ran_ue_id(path_switch.ran_ue_ngap_id)));
  ASSERT_TRUE(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu)) << "No UE Context Release was sent to the peer";

  // A UE that resumed with a retrieved context reaches an RRC UE this node created, which carries NAS on the SRB2 it
  // set up for it.
  get_amf().push_tx_pdu(ocucp::generate_downlink_nas_transport_message(uint_to_amf_ue_id(peer_reported_amf_ue_id),
                                                                       uint_to_ran_ue_id(path_switch.ran_ue_ngap_id)));

  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "The NAS message was not forwarded to the UE";
  ASSERT_TRUE(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu));
  ASSERT_EQ(int_to_srb_id(f1ap_pdu.pdu.init_msg().value.dl_rrc_msg_transfer()->srb_id), srb_id_t::srb2)
      << "The NAS message was not carried on SRB2";
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_resume_test,
       when_rrc_resume_complete_carries_nas_then_nas_is_sent_to_the_amf_after_path_switch)
{
  ASSERT_TRUE(retrieve_ue_context_for_resume());
  ASSERT_TRUE(setup_bearers_and_await_rrc_resume());

  // The UE includes a Deregistration Request in the RRCResumeComplete.
  const byte_buffer           nas_pdu     = make_byte_buffer("7e0045010bf2").value();
  asn1::rrc_nr::ul_dcch_msg_s ul_dcch_msg = test_helpers::create_rrc_resume_complete();
  ul_dcch_msg.msg.c1().rrc_resume_complete().crit_exts.rrc_resume_complete().ded_nas_msg = nas_pdu.copy();
  ASSERT_TRUE(ue_sends_ul_dcch(test_helpers::pack_ul_dcch_msg(ul_dcch_msg), 0));

  // The AMF knows the UE at this node only after the path switch.
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "No Path Switch Request was sent";
  ASSERT_TRUE(test_helpers::is_valid_path_switch_request(ngap_pdu)) << "Invalid Path Switch Request";
  const auto& path_switch = *ngap_pdu.pdu.init_msg().value.path_switch_request();
  get_amf().push_tx_pdu(generate_path_switch_request_ack(uint_to_amf_ue_id(peer_reported_amf_ue_id),
                                                         uint_to_ran_ue_id(path_switch.ran_ue_ngap_id)));

  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "The NAS message was not sent to the AMF";
  ASSERT_TRUE(test_helpers::is_valid_ul_nas_transport_message(ngap_pdu));
  ASSERT_EQ(ngap_pdu.pdu.init_msg().value.ul_nas_transport()->nas_pdu, nas_pdu)
      << "The AMF did not get the NAS message of the RRCResumeComplete";
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_resume_test,
       when_ue_answers_rrc_resume_with_another_message_then_ue_is_released)
{
  ASSERT_TRUE(retrieve_ue_context_for_resume());
  ASSERT_TRUE(setup_bearers_and_await_rrc_resume());

  // The UE answers the RRCResume with an RRCReconfigurationComplete that has the same transaction ID.
  ASSERT_TRUE(
      ue_sends_ul_dcch(test_helpers::pack_ul_dcch_msg(test_helpers::create_rrc_reconfiguration_complete(0)), 0));

  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu)) << "The UE was not released";
  ASSERT_TRUE(test_helpers::is_valid_bearer_context_release_command(e1ap_pdu))
      << "Expected a Bearer Context Release Command";
  get_cu_up(cu_up_idx).push_tx_pdu(ocucp::generate_bearer_context_release_complete(cu_cp_e1ap_id, cu_up_e1ap_id));

  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "No UE Context Release Command was sent to the DU";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_command(f1ap_pdu));
  get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_release_complete(f1ap_pdu));

  ASSERT_FALSE(this->wait_for_ngap_tx_pdu(ngap_pdu, std::chrono::milliseconds{5}))
      << "The path was switched for a UE that did not resume";
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_resume_test, when_i_rnti_points_at_no_peer_then_no_retrieval_is_attempted)
{
  // An I-RNTI allocated by a node this one has no Xn-C link to cannot be resolved, so the UE gets a new connection
  // instead (TS 38.300 section 9.2.2.6 step 2).
  ue_sends_rrc_resume_request(make_unknown_i_rnti());

  ASSERT_FALSE(this->get_xnc_cu_cp(xnc_peer_idx).try_pop_rx_pdu(xnap_pdu))
      << "A retrieval was attempted for an I-RNTI no peer allocated";

  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "Msg4 was not sent to the DU";
  ASSERT_TRUE(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu));
  ASSERT_EQ(int_to_srb_id(f1ap_pdu.pdu.init_msg().value.dl_rrc_msg_transfer()->srb_id), srb_id_t::srb0)
      << "Expected an RRC Setup fallback on SRB0";
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_resume_test,
       when_peer_rejects_retrieval_on_resume_then_fallback_to_rrc_setup)
{
  ue_sends_rrc_resume_request(make_peer_i_rnti());
  ASSERT_TRUE(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu));

  // The peer refuses, e.g. because the ResumeMAC-I did not verify against the UE's source keys.
  get_xnc_cu_cp(xnc_peer_idx).push_tx_pdu(generate_retrieve_ue_context_failure(local_xnap_ue_id));

  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "Msg4 was not sent to the DU";
  ASSERT_TRUE(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu));
  ASSERT_EQ(int_to_srb_id(f1ap_pdu.pdu.init_msg().value.dl_rrc_msg_transfer()->srb_id), srb_id_t::srb0)
      << "Expected an RRC Setup fallback on SRB0 after the peer rejected the retrieval";
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_resume_test, when_resume_cause_is_rna_update_then_no_retrieval_is_attempted)
{
  // An RNA update does not move the UE to RRC_CONNECTED, so it would need an anchor relocation rather than a resume
  // (TS 38.300 section 9.2.2.5). Until that exists the UE gets a new connection instead of a retrieval, so no bearers
  // are set up for a UE that is never answered with an RRCResume.
  ue_sends_rrc_resume_request(make_peer_i_rnti(), asn1::rrc_nr::resume_cause_opts::rna_upd);

  ASSERT_FALSE(this->get_xnc_cu_cp(xnc_peer_idx).try_pop_rx_pdu(xnap_pdu))
      << "A retrieval was attempted for an RNA update";

  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "Msg4 was not sent to the DU";
  ASSERT_TRUE(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu));
  ASSERT_EQ(int_to_srb_id(f1ap_pdu.pdu.init_msg().value.dl_rrc_msg_transfer()->srb_id), srb_id_t::srb0)
      << "Expected an RRC Setup fallback on SRB0 for an RNA update from a peer's I-RNTI";
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_test, redcap_retrieved_bearers_use_forwarded_pdcp_capabilities)
{
  forwarded_capability_context = test_helpers::make_redcap_handover_preparation(false);
  ASSERT_TRUE(retrieve_ue_context());
  ASSERT_TRUE(ue_sends_rrc_reest_complete());
  ASSERT_TRUE(wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  const auto& sessions = e1ap_pdu.pdu.init_msg()
                             .value.bearer_context_setup_request()
                             ->sys_bearer_context_setup_request.ng_ran_bearer_context_setup_request()
                             .pdu_session_res_to_setup_list;
  ASSERT_EQ(sessions.size(), 1U);
  const auto& drb = sessions[0].drb_to_setup_list_ng_ran[0];
  EXPECT_EQ(drb.pdcp_cfg.pdcp_sn_size_dl, asn1::e1ap::pdcp_sn_size_opts::s_neg12);
  EXPECT_EQ(drb.pdcp_cfg.pdcp_sn_size_ul, asn1::e1ap::pdcp_sn_size_opts::s_neg12);
  cu_cp_e1ap_id =
      int_to_gnb_cu_cp_ue_e1ap_id(e1ap_pdu.pdu.init_msg().value.bearer_context_setup_request()->gnb_cu_cp_ue_e1ap_id);
  get_cu_up(cu_up_idx).push_tx_pdu(generate_bearer_context_setup_response(cu_cp_e1ap_id, cu_up_e1ap_id));
  ASSERT_TRUE(wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_modification_response(du_ue_id, cu_ue_id, crnti));
  ASSERT_TRUE(wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  get_cu_up(cu_up_idx).push_tx_pdu(generate_bearer_context_modification_response(cu_cp_e1ap_id, cu_up_e1ap_id));
  ASSERT_TRUE(wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu));
  ASSERT_TRUE(ue_sends_rrc_reconfiguration_complete());
  ASSERT_TRUE(wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_path_switch_request(ngap_pdu));
  const auto& path_switch = *ngap_pdu.pdu.init_msg().value.path_switch_request();
  get_amf().push_tx_pdu(generate_path_switch_request_ack(uint_to_amf_ue_id(peer_reported_amf_ue_id),
                                                         uint_to_ran_ue_id(path_switch.ran_ue_ngap_id)));
  ASSERT_TRUE(wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu));
  ASSERT_TRUE(
      test_helpers::is_pdu_type(xnap_pdu, asn1::xnap::xnap_elem_procs_o::init_msg_c::types::ue_context_release));
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_resume_test, redcap_retrieved_bearers_use_forwarded_pdcp_capabilities)
{
  forwarded_capability_context = test_helpers::make_redcap_handover_preparation(false);
  ASSERT_TRUE(retrieve_ue_context_for_resume());
  ASSERT_TRUE(wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  const auto& sessions = e1ap_pdu.pdu.init_msg()
                             .value.bearer_context_setup_request()
                             ->sys_bearer_context_setup_request.ng_ran_bearer_context_setup_request()
                             .pdu_session_res_to_setup_list;
  ASSERT_EQ(sessions.size(), 1U);
  const auto& drb = sessions[0].drb_to_setup_list_ng_ran[0];
  EXPECT_EQ(drb.pdcp_cfg.pdcp_sn_size_dl, asn1::e1ap::pdcp_sn_size_opts::s_neg12);
  EXPECT_EQ(drb.pdcp_cfg.pdcp_sn_size_ul, asn1::e1ap::pdcp_sn_size_opts::s_neg12);
  ASSERT_TRUE(setup_bearers_and_await_rrc_resume(true));
  ASSERT_TRUE(ue_sends_rrc_resume_complete());
  ASSERT_TRUE(wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_path_switch_request(ngap_pdu));
  const auto& path_switch = *ngap_pdu.pdu.init_msg().value.path_switch_request();
  get_amf().push_tx_pdu(generate_path_switch_request_ack(uint_to_amf_ue_id(peer_reported_amf_ue_id),
                                                         uint_to_ran_ue_id(path_switch.ran_ue_ngap_id)));
  ASSERT_TRUE(wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu));
  ASSERT_TRUE(
      test_helpers::is_pdu_type(xnap_pdu, asn1::xnap::xnap_elem_procs_o::init_msg_c::types::ue_context_release));
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_resume_test, when_retrieved_qos_flow_has_unknown_5qi_then_resume_fails)
{
  ue_sends_rrc_resume_request(make_peer_i_rnti());
  ASSERT_TRUE(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu));

  // The peer reports a 5QI this node has no configuration for.
  xnap_message response = make_retrieval_response();
  response.pdu.successful_outcome()
      .value.retrieve_ue_context_resp()
      ->ue_context_info_retr_ue_ctxt_resp.pdu_session_res_to_be_setup_list[0]
      .qos_flows_to_be_setup_list[0]
      .qos_flow_level_qos_params.qos_characteristics.non_dyn()
      .five_qi = 200;
  get_xnc_cu_cp(xnc_peer_idx).push_tx_pdu(response);

  // The resume fails before any bearer is set up, and the UE is released.
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "The UE was not released";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_command(f1ap_pdu));
  ASSERT_FALSE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu, std::chrono::milliseconds{10}))
      << "Bearers were set up for a QoS flow without configuration";
}

/// A UE that resumed here with a context retrieved from the peer, and that this node later suspends and resumes like
/// any UE it serves.
class cu_cp_retrieved_ue_local_resume_test : public cu_cp_inter_cu_ue_context_retrieval_resume_test
{
public:
  template <typename Asn1Type>
  static byte_buffer pack(const Asn1Type& msg)
  {
    byte_buffer   pdu;
    asn1::bit_ref bref(pdu);
    report_fatal_error_if_not(asn1::pack(bref, msg) == asn1::OCUDUASN_SUCCESS, "Failed to pack the ASN.1 message");
    return pdu;
  }

  /// The generated Retrieve UE Context Response, with inactiveState in the UE-NR-Capability. Without it, this node
  /// releases the UE instead of suspending it.
  xnap_message generate_retrieve_ue_context_response_for_inactive_capable_ue()
  {
    xnap_message msg = generate_retrieve_ue_context_response(local_xnap_ue_id, peer_xnap_ue_id);
    byte_buffer& rrc_context =
        msg.pdu.successful_outcome().value.retrieve_ue_context_resp()->ue_context_info_retr_ue_ctxt_resp.rrc_context;

    asn1::rrc_nr::ho_prep_info_s ho_prep_info;
    asn1::cbit_ref               ho_prep_bref(rrc_context);
    report_fatal_error_if_not(asn1::unpack(ho_prep_info, ho_prep_bref) == asn1::OCUDUASN_SUCCESS,
                              "Failed to unpack the HandoverPreparationInformation");

    for (auto& ue_cap_rat : ho_prep_info.crit_exts.c1().ho_prep_info().ue_cap_rat_list) {
      if (ue_cap_rat.rat_type != asn1::rrc_nr::rat_type_opts::nr) {
        continue;
      }
      asn1::rrc_nr::ue_nr_cap_s ue_nr_cap;
      asn1::cbit_ref            ue_nr_cap_bref(ue_cap_rat.ue_cap_rat_container);
      report_fatal_error_if_not(asn1::unpack(ue_nr_cap, ue_nr_cap_bref) == asn1::OCUDUASN_SUCCESS,
                                "Failed to unpack the UE-NR-Capability");
      ue_nr_cap.non_crit_ext_present                = true;
      ue_nr_cap.non_crit_ext.inactive_state_present = true;
      ue_cap_rat.ue_cap_rat_container               = pack(ue_nr_cap);
    }

    rrc_context = pack(ho_prep_info);
    return msg;
  }

  /// Path Switch Request Acknowledge with the Core Network Assistance Information for RRC INACTIVE. Without it, this
  /// node releases the UE instead of suspending it.
  ngap_message generate_path_switch_request_ack_with_cn_assist_info(ran_ue_id_t ran_ue_id_)
  {
    ngap_message msg = generate_path_switch_request_ack(uint_to_amf_ue_id(peer_reported_amf_ue_id), ran_ue_id_);
    auto&        ack = msg.pdu.successful_outcome().value.path_switch_request_ack();

    ack->core_network_assist_info_for_inactive_present = true;
    ack->core_network_assist_info_for_inactive.ue_id_idx_value.set_idx_len10().from_number(0x2a5);
    ack->core_network_assist_info_for_inactive.periodic_regist_upd_timer.from_number(190);
    asn1::ngap::tai_list_for_inactive_item_s tai_item;
    tai_item.tai.plmn_id = plmn_identity::test_value().to_bytes();
    tai_item.tai.tac.from_number(7);
    ack->core_network_assist_info_for_inactive.tai_list_for_inactive.push_back(tai_item);
    return msg;
  }

  /// The UE resumes with an I-RNTI of the peer. Its context is retrieved over Xn, the path is switched and the peer
  /// releases its context.
  [[nodiscard]] bool resume_with_context_retrieved_from_peer()
  {
    ue_sends_rrc_resume_request(make_peer_i_rnti());
    if (not this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu)) {
      return false;
    }
    get_xnc_cu_cp(xnc_peer_idx).push_tx_pdu(generate_retrieve_ue_context_response_for_inactive_capable_ue());
    if (not setup_bearers_and_await_rrc_resume() or not ue_sends_rrc_resume_complete()) {
      return false;
    }

    if (not this->wait_for_ngap_tx_pdu(ngap_pdu) or not test_helpers::is_valid_path_switch_request(ngap_pdu)) {
      return false;
    }
    get_amf().push_tx_pdu(generate_path_switch_request_ack_with_cn_assist_info(
        uint_to_ran_ue_id(ngap_pdu.pdu.init_msg().value.path_switch_request()->ran_ue_ngap_id)));

    return this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu) and
           test_helpers::is_pdu_type(xnap_pdu, asn1::xnap::xnap_elem_procs_o::init_msg_c::types::ue_context_release);
  }

  /// The CU-UP reports the UE inactive and this node suspends it. Returns the Short-I-RNTI of the RRCRelease.
  std::optional<uint64_t> suspend_ue()
  {
    get_cu_up(cu_up_idx).push_tx_pdu(
        generate_bearer_context_inactivity_notification_with_ue_level(cu_cp_e1ap_id, cu_up_e1ap_id));
    if (not this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu) or
        not test_helpers::is_valid_bearer_context_modification_request(e1ap_pdu)) {
      return std::nullopt;
    }
    get_cu_up(cu_up_idx).push_tx_pdu(
        generate_bearer_context_modification_response(cu_cp_e1ap_id, cu_up_e1ap_id, {}, {}));

    if (not this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu) or
        not test_helpers::is_valid_ue_context_release_command(f1ap_pdu)) {
      return std::nullopt;
    }
    const byte_buffer packed_rrc_release = test_helpers::extract_dl_dcch_msg(test_helpers::get_rrc_container(f1ap_pdu));
    if (not test_helpers::is_valid_rrc_release_with_suspend(packed_rrc_release)) {
      return std::nullopt;
    }
    get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_release_complete(cu_ue_id, du_ue_id));

    asn1::cbit_ref              bref{packed_rrc_release};
    asn1::rrc_nr::dl_dcch_msg_s rrc_release;
    if (asn1::unpack(rrc_release, bref) != asn1::OCUDUASN_SUCCESS) {
      return std::nullopt;
    }
    return rrc_release.msg.c1().rrc_release().crit_exts.rrc_release().suspend_cfg.short_i_rnti.to_number();
  }

  /// ResumeMAC-I as the UE computes it with the K_RRCint derived from the retrieved KgNB* (TS 38.331 section 5.3.13.3).
  std::string make_resume_mac_i(pci_t source_pci, rnti_t source_c_rnti, nr_cell_identity target_nci)
  {
    asn1::rrc_nr::var_resume_mac_input_s var_resume_mac_input = {};
    var_resume_mac_input.source_pci                           = source_pci;
    var_resume_mac_input.source_c_rnti                        = to_underlying(source_c_rnti);
    var_resume_mac_input.target_cell_id.from_number(target_nci.value());
    const byte_buffer packed_input = pack(var_resume_mac_input);
    byte_buffer_view  input_view   = {packed_input};

    security::sec_mac mac = {};
    security::security_nia2(mac,
                            make_retrieved_rrc_as_config().k_128_int.value(),
                            0xffffffff,
                            0x1f,
                            security::security_direction::downlink,
                            input_view);
    return fmt::format("{:08b}{:08b}", mac[2], mac[3]);
  }
};

TEST_F(cu_cp_retrieved_ue_local_resume_test, when_retrieved_ue_is_suspended_here_then_it_resumes_here)
{
  ASSERT_TRUE(resume_with_context_retrieved_from_peer());
  const std::optional<uint64_t> local_i_rnti = suspend_ue();
  ASSERT_TRUE(local_i_rnti.has_value()) << "The UE was not suspended";
  ASSERT_NE(*local_i_rnti, make_peer_i_rnti()) << "The UE was not suspended with an I-RNTI of this node";

  // The UE resumes in the cell it was suspended in.
  const test_helpers::served_cell_item_info cell;
  get_du(du_idx).push_ul_pdu(test_helpers::generate_init_ul_rrc_message_transfer(
      int_to_gnb_du_ue_f1ap_id(1),
      to_rnti(0x4603),
      plmn_identity::test_value(),
      {},
      test_helpers::pack_ul_ccch_msg(
          test_helpers::create_rrc_resume_request(*local_i_rnti, make_resume_mac_i(cell.pci, crnti, cell.nci)))));

  // The context is local, so the UE is resumed like any UE this node suspended, without a new retrieval.
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "The UE was not resumed";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_setup_request(f1ap_pdu, true));
}

/// The peer configured the UE with NIA2/NEA2 and says so in the AS-Config of the HandoverPreparationInformation it
/// returns with the context, which is where the CU-CP takes the UE's algorithms from. The UE side of SRB1 runs the
/// library's own PDCP security engines with the keys derived from the KgNB* of that response.
class cu_cp_inter_cu_ue_context_retrieval_nea2_test : public cu_cp_inter_cu_ue_context_retrieval_resume_test
{
public:
  xnap_message generate_retrieve_ue_context_response_with_nea2()
  {
    xnap_message response    = generate_retrieve_ue_context_response(local_xnap_ue_id, peer_xnap_ue_id);
    byte_buffer& rrc_context = response.pdu.successful_outcome()
                                   .value.retrieve_ue_context_resp()
                                   ->ue_context_info_retr_ue_ctxt_resp.rrc_context;

    asn1::rrc_nr::ho_prep_info_s ho_prep_info;
    asn1::cbit_ref               ho_prep_info_in{rrc_context};
    report_fatal_error_if_not(asn1::unpack(ho_prep_info, ho_prep_info_in) == asn1::OCUDUASN_SUCCESS,
                              "Bad HO prep info");

    // The stock HandoverPreparationInformation has no AS-Config, so one is added that holds only the algorithms.
    asn1::rrc_nr::rrc_recfg_s      as_cfg_recfg;
    asn1::rrc_nr::rrc_recfg_ies_s& recfg_ies = as_cfg_recfg.crit_exts.set_rrc_recfg();

    recfg_ies.radio_bearer_cfg_present                                     = true;
    recfg_ies.radio_bearer_cfg.security_cfg_present                        = true;
    recfg_ies.radio_bearer_cfg.security_cfg.security_algorithm_cfg_present = true;
    auto& algos                            = recfg_ies.radio_bearer_cfg.security_cfg.security_algorithm_cfg;
    algos.ciphering_algorithm              = asn1::rrc_nr::ciphering_algorithm_opts::nea2;
    algos.integrity_prot_algorithm_present = true;
    algos.integrity_prot_algorithm         = asn1::rrc_nr::integrity_prot_algorithm_opts::nia2;

    auto& ho_prep_info_ies              = ho_prep_info.crit_exts.c1().ho_prep_info();
    ho_prep_info_ies.source_cfg_present = true;
    asn1::bit_ref as_cfg_recfg_out{ho_prep_info_ies.source_cfg.rrc_recfg};
    report_fatal_error_if_not(asn1::pack(as_cfg_recfg_out, as_cfg_recfg) == asn1::OCUDUASN_SUCCESS, "Bad AS-Config");

    rrc_context.clear();
    asn1::bit_ref ho_prep_info_out{rrc_context};
    report_fatal_error_if_not(asn1::pack(ho_prep_info_out, ho_prep_info) == asn1::OCUDUASN_SUCCESS, "Bad HO prep info");
    return response;
  }

  security::sec_128_as_config ue_rrc_keys()
  {
    security::security_context sec_ctxt;
    security::asn1_to_key(sec_ctxt.k,
                          generate_retrieve_ue_context_response(local_xnap_ue_id, peer_xnap_ue_id)
                              .pdu.successful_outcome()
                              .value.retrieve_ue_context_resp()
                              ->ue_context_info_retr_ue_ctxt_resp.security_info.key_ng_ran_star);
    sec_ctxt.sel_algos = {true, security::integrity_algorithm::nia2, security::ciphering_algorithm::nea2};
    sec_ctxt.generate_as_keys();
    return sec_ctxt.get_128_as_config(security::sec_domain::rrc);
  }

  void ue_sends_ciphered_ul_dcch(byte_buffer pdu, uint32_t count)
  {
    report_fatal_error_if_not(pdu.prepend(std::array<uint8_t, 2>{0x00U, static_cast<uint8_t>(count)}), "OOM");
    auto ue_pdcp_tx = create_security_engine_tx({ue_rrc_keys(),
                                                 srb1_bearer_id,
                                                 security::security_direction::uplink,
                                                 security::integrity_enabled::on,
                                                 security::ciphering_enabled::on});
    report_fatal_error_if_not(is_success(ue_pdcp_tx->encrypt_and_protect_integrity(pdu, 2, count)), "UE PDCP TX");
    get_du(du_idx).push_ul_pdu(
        test_helpers::generate_ul_rrc_message_transfer(du_ue_id, cu_ue_id, srb_id_t::srb1, std::move(pdu)));
  }

  /// Whether the UE gets the message out of an SRB1 PDU by deciphering it and verifying its MAC-I.
  bool readable_by_ue(const byte_buffer& pdcp_pdu, uint32_t count, const std::string& msg_name)
  {
    byte_buffer pdu        = pdcp_pdu.deep_copy().value();
    auto        ue_pdcp_rx = create_security_engine_rx({ue_rrc_keys(),
                                                        srb1_bearer_id,
                                                        security::security_direction::downlink,
                                                        security::integrity_enabled::on,
                                                        security::ciphering_enabled::on});
    if (not is_success(ue_pdcp_rx->decrypt_and_verify_integrity(pdu, 2, count))) {
      return false;
    }
    pdu.trim_head(2);
    return dl_dcch_msg_name(pdu) == msg_name;
  }

  /// Whether anyone in the cell gets the message out of an SRB1 PDU with no key, by stripping PDCP header and MAC-I.
  static bool readable_without_key(const byte_buffer& pdcp_pdu, const std::string& msg_name)
  {
    return dl_dcch_msg_name(test_helpers::extract_dl_dcch_msg(pdcp_pdu)) == msg_name;
  }

  static std::string dl_dcch_msg_name(const byte_buffer& packed)
  {
    asn1::rrc_nr::dl_dcch_msg_s msg;
    asn1::cbit_ref              bref{packed};
    if (asn1::unpack(msg, bref) != asn1::OCUDUASN_SUCCESS or
        msg.msg.type().value != asn1::rrc_nr::dl_dcch_msg_type_c::types_opts::c1) {
      return {};
    }
    return msg.msg.c1().type().to_string();
  }

  static constexpr uint8_t srb1_bearer_id = srb_id_to_uint(srb_id_t::srb1) - 1;
};

TEST_F(cu_cp_inter_cu_ue_context_retrieval_nea2_test, when_ue_reestablishes_with_nea2_then_srb1_is_ciphered)
{
  ue_sends_rrc_reest_request(xnc_peer_served_pci);
  ASSERT_TRUE(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu));
  get_xnc_cu_cp(xnc_peer_idx).push_tx_pdu(generate_retrieve_ue_context_response_with_nea2());
  ASSERT_TRUE(wait_for_msg4_and_check_reestablishment_accepted());

  // RRCReestablishment is integrity protected only (TS 38.331 section 5.3.7.5); SRB1 is ciphered from here on.
  ue_sends_ciphered_ul_dcch(test_helpers::pack_ul_dcch_msg(test_helpers::create_rrc_reestablishment_complete()), 0);

  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  cu_cp_e1ap_id =
      int_to_gnb_cu_cp_ue_e1ap_id(e1ap_pdu.pdu.init_msg().value.bearer_context_setup_request()->gnb_cu_cp_ue_e1ap_id);
  get_cu_up(cu_up_idx).push_tx_pdu(ocucp::generate_bearer_context_setup_response(cu_cp_e1ap_id, cu_up_e1ap_id));
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_modification_response(du_ue_id, cu_ue_id, crnti));
  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  get_cu_up(cu_up_idx).push_tx_pdu(ocucp::generate_bearer_context_modification_response(cu_cp_e1ap_id, cu_up_e1ap_id));

  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "No RRC Reconfiguration was sent";
  const byte_buffer& rrc_reconfiguration = test_helpers::get_rrc_container(f1ap_pdu);
  const bool         sent_in_clear       = readable_without_key(rrc_reconfiguration, "rrcReconfiguration");
  const bool         ue_can_read_it      = readable_by_ue(rrc_reconfiguration, 1, "rrcReconfiguration");
  EXPECT_FALSE(sent_in_clear);
  EXPECT_TRUE(ue_can_read_it);

  // The procedure is run to its end, which also shows the CU-CP deciphering what the UE sends.
  ue_sends_ciphered_ul_dcch(test_helpers::pack_ul_dcch_msg(test_helpers::create_rrc_reconfiguration_complete(1)), 1);
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "No Path Switch Request was sent";
  const auto& path_switch = *ngap_pdu.pdu.init_msg().value.path_switch_request();
  get_amf().push_tx_pdu(generate_path_switch_request_ack(uint_to_amf_ue_id(peer_reported_amf_ue_id),
                                                         uint_to_ran_ue_id(path_switch.ran_ue_ngap_id)));
  ASSERT_TRUE(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu)) << "No UE Context Release was sent to the peer";
  ASSERT_TRUE(test_helpers::is_pdu_type(xnap_pdu, asn1::xnap::xnap_elem_procs_o::init_msg_c::types::ue_context_release))
      << "Expected a UE Context Release towards the peer";
}

TEST_F(cu_cp_inter_cu_ue_context_retrieval_nea2_test, when_ue_resumes_with_nea2_then_srb1_is_ciphered)
{
  ue_sends_rrc_resume_request(make_peer_i_rnti());
  ASSERT_TRUE(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu));
  get_xnc_cu_cp(xnc_peer_idx).push_tx_pdu(generate_retrieve_ue_context_response_with_nea2());
  ASSERT_TRUE(setup_bearers_and_await_rrc_resume());

  // The UE ciphers SRB1 from its RRCResumeRequest on (TS 38.331 section 5.3.13.3), so the RRCResume is ciphered.
  const byte_buffer& rrc_resume     = test_helpers::get_rrc_container(f1ap_pdu);
  const bool         sent_in_clear  = readable_without_key(rrc_resume, "rrcResume");
  const bool         ue_can_read_it = readable_by_ue(rrc_resume, 0, "rrcResume");
  EXPECT_FALSE(sent_in_clear);
  EXPECT_TRUE(ue_can_read_it);

  // The UE ciphers its RRCResumeComplete too, so the Path Switch Request shows the CU-CP deciphering SRB1 in the UL.
  ue_sends_ciphered_ul_dcch(test_helpers::pack_ul_dcch_msg(test_helpers::create_rrc_resume_complete()), 0);
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "No Path Switch Request was sent";
  ASSERT_TRUE(test_helpers::is_valid_path_switch_request(ngap_pdu)) << "Invalid Path Switch Request";
  const auto& path_switch = *ngap_pdu.pdu.init_msg().value.path_switch_request();
  get_amf().push_tx_pdu(generate_path_switch_request_ack(uint_to_amf_ue_id(peer_reported_amf_ue_id),
                                                         uint_to_ran_ue_id(path_switch.ran_ue_ngap_id)));
  ASSERT_TRUE(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu)) << "No UE Context Release was sent to the peer";
  ASSERT_TRUE(test_helpers::is_pdu_type(xnap_pdu, asn1::xnap::xnap_elem_procs_o::init_msg_c::types::ue_context_release))
      << "Expected a UE Context Release towards the peer";
}

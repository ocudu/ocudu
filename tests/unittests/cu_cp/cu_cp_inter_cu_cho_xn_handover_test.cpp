// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "cu_cp_inter_cu_xn_handover_test.h"

using namespace ocudu;
using namespace ocucp;

///////////////////////////////////////////////////////////////////////////////
//                     Source CU-CP of a conditional handover
///////////////////////////////////////////////////////////////////////////////

/// Fixture where the UE supports CHO and the cell of the Xn-C peer (PCI 4) is a CHO candidate.
class cu_cp_inter_cu_xn_cho_test : public cu_cp_inter_cu_xn_handover_test
{
public:
  cu_cp_inter_cu_xn_cho_test() : cu_cp_inter_cu_xn_handover_test(make_cho_params()) {}

  static cu_cp_test_env_params make_cho_params()
  {
    cu_cp_test_env_params env_params = make_params();
    env_params.add_cho_cond_trigger  = true;
    return env_params;
  }

  /// Returns the NR capabilities of the test UE, with conditional handover support (condHandover-r16).
  static byte_buffer make_cho_nr_capability()
  {
    const asn1::rrc_nr::ul_dcch_msg_s      capability_info = test_helpers::create_ue_capability_info(2, true, {});
    const asn1::rrc_nr::ue_cap_info_ies_s& ies       = capability_info.msg.c1().ue_cap_info().crit_exts.ue_cap_info();
    const byte_buffer&                     container = ies.ue_cap_rat_container_list[0].ue_cap_rat_container;
    asn1::rrc_nr::ue_nr_cap_s              nr_cap;
    asn1::cbit_ref                         reader{container};
    report_fatal_error_if_not(asn1::unpack(nr_cap, reader) == asn1::OCUDUASN_SUCCESS, "Invalid NR capabilities");
    for (asn1::rrc_nr::band_nr_s& band : nr_cap.rf_params.supported_band_list_nr) {
      band.cond_ho_r16_present = true;
    }
    byte_buffer   packed;
    asn1::bit_ref writer{packed};
    report_fatal_error_if_not(asn1::pack(writer, nr_cap) == asn1::OCUDUASN_SUCCESS, "Invalid NR capabilities");
    return packed;
  }

  [[nodiscard]] bool attach_cho_ue()
  {
    if (!connect_new_ue(du_idx, du_ue_id, crnti) || !authenticate_ue(du_idx, du_ue_id, amf_ue_id) ||
        !setup_ue_security_and_ue_capabilities(
            du_idx, du_ue_id, std::nullopt, true, std::nullopt, make_cho_nr_capability()) ||
        !finish_ue_registration(du_idx, cu_up_idx, du_ue_id) ||
        !request_pdu_session_resource_setup(du_idx, cu_up_idx, du_ue_id) ||
        !setup_pdu_session(du_idx, cu_up_idx, du_ue_id, crnti, cu_up_e1ap_id, psi, drb_id_t::drb1, qfi)) {
      return false;
    }
    ue_ctx = this->find_ue_context(du_idx, du_ue_id);
    return ue_ctx != nullptr;
  }

  /// Prepares a CHO towards the cell of the Xn-C peer and delivers the conditional reconfiguration to the UE.
  [[nodiscard]] bool prepare_cho(bool with_data_forwarding_info = false)
  {
    const std::vector<pci_t> candidate_pcis = {pci_t{4}};
    report_fatal_error_if_not(
        get_cu_cp().get_command_handler().get_mobility_command_handler().trigger_conditional_handover(
            pci_t{0}, crnti, candidate_pcis, std::chrono::seconds{60}, std::nullopt),
        "Failed to trigger the CHO");

    // The source DU reports the cell group configuration of the UE, and the CU-CP prepares the candidate.
    report_fatal_error_if_not(await_gnb_du_cfg_query_and_send_ue_context_modification_response(du_idx),
                              "Failed to answer the gNB-DU Configuration Query");
    report_fatal_error_if_not(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu), "Failed to receive Handover Request");
    const auto& ho_request = xnap_pdu.pdu.init_msg().value.ho_request();
    report_fatal_error_if_not(ho_request->ch_oinfo_req_present, "Handover Request is not for a CHO");
    cho_local_xnap_ue_id = uint_to_local_xnap_ue_id(ho_request->source_ng_ran_node_ue_xnap_id);

    get_xnc_cu_cp(xnc_peer_idx)
        .push_tx_pdu(generate_cho_handover_request_ack(
            cho_local_xnap_ue_id, cho_peer_xnap_ue_id, cho_target_cgi, with_data_forwarding_info));

    // The source DU is asked for a measurement gap, then carries the conditional reconfiguration to the UE.
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu), "Failed to receive the gap request");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_modification_request(f1ap_pdu), "Invalid gap request");
    get_du(du_idx).push_ul_pdu(
        test_helpers::generate_ue_context_modification_response(du_ue_id, ue_ctx->cu_ue_id.value(), crnti));
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu),
                              "Failed to receive the conditional reconfiguration");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_modification_request(f1ap_pdu),
                              "Invalid UE Context Modification Request");
    const byte_buffer           dl_dcch = test_helpers::extract_dl_dcch_msg(test_helpers::get_rrc_container(f1ap_pdu));
    asn1::cbit_ref              bref{dl_dcch};
    asn1::rrc_nr::dl_dcch_msg_s dl_dcch_msg;
    report_fatal_error_if_not(asn1::unpack(dl_dcch_msg, bref) == asn1::OCUDUASN_SUCCESS, "Invalid DL-DCCH message");
    const unsigned transaction_id = dl_dcch_msg.msg.c1().rrc_recfg().rrc_transaction_id;
    get_du(du_idx).push_ul_pdu(
        test_helpers::generate_ue_context_modification_response(du_ue_id, ue_ctx->cu_ue_id.value(), crnti));

    // The UE acknowledges the conditional reconfiguration.
    get_du(du_idx).push_ul_pdu(
        test_helpers::generate_ul_rrc_message_transfer(du_ue_id,
                                                       ue_ctx->cu_ue_id.value(),
                                                       srb_id_t::srb1,
                                                       generate_rrc_reconfiguration_complete_pdu(transaction_id, 8)));
    return true;
  }

  /// The UE accesses the candidate, and the target reports it. The source stops the data transmission at the source DU,
  /// then queries the PDCP SN status of its CU-UP.
  [[nodiscard]] bool send_handover_success_and_await_bearer_context_modification_request()
  {
    get_xnc_cu_cp(xnc_peer_idx)
        .push_tx_pdu(generate_handover_success(cho_local_xnap_ue_id, cho_peer_xnap_ue_id, cho_target_cgi));
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu),
                              "Failed to receive UE Context Modification Request");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_modification_request(f1ap_pdu),
                              "Invalid UE Context Modification Request");
    source_du_stop_request = f1ap_pdu.pdu.init_msg().value.ue_context_mod_request();
    get_du(du_idx).push_ul_pdu(
        test_helpers::generate_ue_context_modification_response(du_ue_id, ue_ctx->cu_ue_id.value(), crnti));
    report_fatal_error_if_not(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu),
                              "Failed to receive Bearer Context Modification Request");
    report_fatal_error_if_not(test_helpers::is_valid_bearer_context_modification_request(e1ap_pdu),
                              "Invalid Bearer Context Modification Request");
    return true;
  }

  /// The UE accesses the candidate, and the source sends the SN Status Transfer to the target.
  [[nodiscard]] bool send_handover_success_and_await_sn_status_transfer()
  {
    return send_handover_success_and_await_bearer_context_modification_request() &&
           send_bearer_context_modification_response_and_await_sn_status_transfer(ue_ctx->cu_cp_e1ap_id.value(),
                                                                                  ue_ctx->cu_up_e1ap_id.value());
  }

  /// Whether the source started releasing the UE: any of E1AP, F1AP or NGAP carries a message.
  bool source_ue_release_started()
  {
    return this->get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu) || this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu) ||
           this->get_amf().try_pop_rx_pdu(ngap_pdu);
  }

  /// UE Context Modification Request that the source DU received after the Handover Success.
  asn1::f1ap::ue_context_mod_request_s source_du_stop_request;

  /// The CHO source release timer.
  const std::chrono::milliseconds source_release_timeout{10000};

  local_xnap_ue_id_t cho_local_xnap_ue_id = local_xnap_ue_id_t::invalid;
  peer_xnap_ue_id_t  cho_peer_xnap_ue_id  = uint_to_peer_xnap_ue_id(7);
  /// Cell of the Xn-C peer with PCI 4.
  const nr_cell_global_id_t cho_target_cgi{plmn_identity::test_value(),
                                           nr_cell_identity::create(get_xnc_peer_gnb_id(), 0).value()};
};

TEST_F(cu_cp_inter_cu_xn_cho_test, when_handover_success_is_received_then_source_du_stops_the_data_transmission)
{
  ASSERT_TRUE(attach_cho_ue());
  ASSERT_TRUE(prepare_cho());
  ASSERT_TRUE(send_handover_success_and_await_bearer_context_modification_request());

  // TS 38.401 section 8.9.4, step 12b.
  ASSERT_TRUE(source_du_stop_request->tx_action_ind_present);
  ASSERT_EQ(source_du_stop_request->tx_action_ind.value, asn1::f1ap::tx_action_ind_opts::stop);
  ASSERT_FALSE(source_du_stop_request->rrc_container_present);
}

TEST_F(cu_cp_inter_cu_xn_cho_test, when_handover_success_is_received_then_source_ue_is_kept_until_target_releases_it)
{
  ASSERT_TRUE(attach_cho_ue());
  ASSERT_TRUE(prepare_cho());
  ASSERT_TRUE(send_handover_success_and_await_sn_status_transfer());

  // The source keeps the UE, so that forwarding runs until the target switched the path.
  ASSERT_FALSE(tick_until(
      source_release_timeout - std::chrono::milliseconds{1000}, [&]() { return source_ue_release_started(); }, false))
      << "The source UE must not be released before the target releases it";

  // The target releases the source UE context after its path switch.
  ASSERT_TRUE(send_xnap_ue_context_release_and_await_bearer_context_release_command(
      uint_to_local_xnap_ue_id(to_underlying(cho_peer_xnap_ue_id)),
      uint_to_peer_xnap_ue_id(to_underlying(cho_local_xnap_ue_id))));
  ASSERT_TRUE(send_bearer_context_release_complete_and_await_f1ap_ue_context_release_command(
      ue_ctx->cu_cp_e1ap_id.value(), ue_ctx->cu_up_e1ap_id.value()));
  ASSERT_TRUE(send_f1ap_ue_context_release_complete(ue_ctx->cu_ue_id.value(), du_ue_id));

  // The AMF is not involved, even after the source release timer would have expired.
  ASSERT_FALSE(
      tick_until(std::chrono::milliseconds{2000}, [&]() { return this->get_amf().try_pop_rx_pdu(ngap_pdu); }, false));
  ASSERT_EQ(this->get_cu_cp().get_metrics_handler().request_metrics_report().ues.size(), 0) << "UE should be removed";
}

/// Late data forwarding uses the tunnels of the candidate the UE accessed (TS 38.423 section 8.2.8.2).
TEST_F(cu_cp_inter_cu_xn_cho_test, when_handover_success_is_received_then_source_forwards_to_the_winners_tunnels)
{
  ASSERT_TRUE(attach_cho_ue());
  ASSERT_TRUE(prepare_cho(true));
  ASSERT_TRUE(send_handover_success_and_await_bearer_context_modification_request());

  // The Bearer Context Modification Request points the source CU-UP at the forwarding tunnels of the winner.
  const auto& bearer_ctxt_mod_req = e1ap_pdu.pdu.init_msg().value.bearer_context_mod_request();
  ASSERT_TRUE(bearer_ctxt_mod_req->sys_bearer_context_mod_request_present);
  const auto& ng_ran_mod_req = bearer_ctxt_mod_req->sys_bearer_context_mod_request.ng_ran_bearer_context_mod_request();
  ASSERT_TRUE(ng_ran_mod_req.pdu_session_res_to_modify_list_present);
  ASSERT_EQ(ng_ran_mod_req.pdu_session_res_to_modify_list.size(), 1U);
  const asn1::e1ap::pdu_session_res_to_modify_item_s& pdu_session = ng_ran_mod_req.pdu_session_res_to_modify_list[0];

  ASSERT_TRUE(pdu_session.pdu_session_data_forwarding_info_present);
  ASSERT_TRUE(pdu_session.pdu_session_data_forwarding_info.dl_data_forwarding_present);
  EXPECT_EQ(pdu_session.pdu_session_data_forwarding_info.dl_data_forwarding.gtp_tunnel().gtp_teid.to_number(),
            0x20000283U);

  ASSERT_EQ(pdu_session.drb_to_modify_list_ng_ran.size(), 1U);
  const auto& drb_to_modify = pdu_session.drb_to_modify_list_ng_ran[0];
  ASSERT_TRUE(drb_to_modify.drb_data_forwarding_info_present);
  ASSERT_TRUE(drb_to_modify.drb_data_forwarding_info.dl_data_forwarding_present);
  ASSERT_FALSE(drb_to_modify.drb_data_forwarding_info.ul_data_forwarding_present);
  EXPECT_EQ(drb_to_modify.drb_data_forwarding_info.dl_data_forwarding.gtp_tunnel().gtp_teid.to_number(), 0x40000283U);

  // The PDCP SN status is still queried alongside the forwarding tunnels.
  ASSERT_TRUE(drb_to_modify.pdcp_sn_status_request_present);

  ASSERT_TRUE(send_bearer_context_modification_response_and_await_sn_status_transfer(ue_ctx->cu_cp_e1ap_id.value(),
                                                                                     ue_ctx->cu_up_e1ap_id.value()));
}

TEST_F(cu_cp_inter_cu_xn_cho_test, when_winner_reported_no_fwd_tunnels_then_source_only_queries_pdcp_sn_status)
{
  ASSERT_TRUE(attach_cho_ue());
  ASSERT_TRUE(prepare_cho());
  ASSERT_TRUE(send_handover_success_and_await_bearer_context_modification_request());

  // Without forwarding tunnels from the winner, the source CU-UP is only asked for the PDCP SN status.
  const auto& ng_ran_mod_req = e1ap_pdu.pdu.init_msg()
                                   .value.bearer_context_mod_request()
                                   ->sys_bearer_context_mod_request.ng_ran_bearer_context_mod_request();
  ASSERT_EQ(ng_ran_mod_req.pdu_session_res_to_modify_list.size(), 1U);
  const asn1::e1ap::pdu_session_res_to_modify_item_s& pdu_session = ng_ran_mod_req.pdu_session_res_to_modify_list[0];
  ASSERT_FALSE(pdu_session.pdu_session_data_forwarding_info_present);
  ASSERT_EQ(pdu_session.drb_to_modify_list_ng_ran.size(), 1U);
  ASSERT_FALSE(pdu_session.drb_to_modify_list_ng_ran[0].drb_data_forwarding_info_present);
  ASSERT_TRUE(pdu_session.drb_to_modify_list_ng_ran[0].pdcp_sn_status_request_present);

  ASSERT_TRUE(send_bearer_context_modification_response_and_await_sn_status_transfer(ue_ctx->cu_cp_e1ap_id.value(),
                                                                                     ue_ctx->cu_up_e1ap_id.value()));
}

TEST_F(cu_cp_inter_cu_xn_cho_test, when_target_never_releases_source_ue_then_source_requests_ue_context_release)
{
  ASSERT_TRUE(attach_cho_ue());
  ASSERT_TRUE(prepare_cho());
  ASSERT_TRUE(send_handover_success_and_await_sn_status_transfer());

  // TXnRELOCoverall does not run for a CHO (TS 38.423 section 8.2.1.2), so the source release timer bounds the wait.
  ASSERT_FALSE(tick_until(
      source_release_timeout - std::chrono::milliseconds{100}, [&]() { return source_ue_release_started(); }, false))
      << "The source UE must not be released before the source release timer expires";
  ASSERT_FALSE(tick_until(std::chrono::milliseconds{200}, [&]() { return false; }, false));

  ASSERT_TRUE(await_ngap_ue_context_release_request());
  const auto& release_request = ngap_pdu.pdu.init_msg().value.ue_context_release_request();
  ASSERT_EQ(release_request->cause.type(), asn1::ngap::cause_c::types_opts::radio_network);
  ASSERT_EQ(release_request->cause.radio_network(), asn1::ngap::cause_radio_network_opts::txnrelocoverall_expiry);
}

TEST_F(cu_cp_inter_cu_xn_cho_test,
       when_source_du_reported_rlf_before_handover_success_then_source_release_timer_replaces_the_rlf_hold)
{
  ASSERT_TRUE(attach_cho_ue());
  ASSERT_TRUE(prepare_cho());

  // The UE executes the CHO and the source DU reports a radio link failure, so the CU-CP holds the release.
  get_du(du_idx).push_ul_pdu(
      test_helpers::generate_ue_context_release_request(ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value()));
  ASSERT_FALSE(tick_until(std::chrono::milliseconds{100}, [&]() { return source_ue_release_started(); }, false));

  // The UE reaches the candidate.
  ASSERT_TRUE(send_handover_success_and_await_sn_status_transfer());

  // The source release timer replaces the longer radio link failure hold.
  ASSERT_FALSE(tick_until(
      source_release_timeout - std::chrono::milliseconds{100}, [&]() { return source_ue_release_started(); }, false))
      << "The source UE must not be released before the source release timer expires";
  ASSERT_FALSE(tick_until(std::chrono::milliseconds{200}, [&]() { return false; }, false));

  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu, std::chrono::milliseconds{1000}));
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_request(ngap_pdu));
  const auto& release_request = ngap_pdu.pdu.init_msg().value.ue_context_release_request();
  ASSERT_EQ(release_request->cause.type(), asn1::ngap::cause_c::types_opts::radio_network);
  ASSERT_EQ(release_request->cause.radio_network(), asn1::ngap::cause_radio_network_opts::txnrelocoverall_expiry);
}

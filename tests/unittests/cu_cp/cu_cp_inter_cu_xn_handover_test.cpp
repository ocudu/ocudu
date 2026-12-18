// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "cu_cp_inter_cu_xn_handover_test.h"

using namespace ocudu;
using namespace ocucp;

///////////////////////////////////////////////////////////////////////////////
//                             Source CU-CP
///////////////////////////////////////////////////////////////////////////////
TEST_F(cu_cp_inter_cu_xn_handover_test, when_handover_preparation_failure_is_received_then_handover_fails)
{
  // Attach UE.
  ASSERT_TRUE(attach_ue());

  // Inject RRC Measurement Report and await Handover Request.
  ASSERT_TRUE(send_rrc_measurement_report_and_await_handover_request(
      ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value(), source_local_xnap_ue_id, target_peer_xnap_ue_id));

  // Inject Handover Preparation Failure.
  ASSERT_TRUE(send_handover_preparation_failure(target_peer_xnap_ue_id));

  // Check that the metrics report contains the requested handover preparation only.
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.mobility.nof_handover_preparations_requested, 1U);
  ASSERT_EQ(report.mobility.nof_successful_handover_preparations, 0U);

  // STATUS: Handover Preparation failed and no further messages are sent to the AMF.
  report_fatal_error_if_not(not this->get_amf().try_pop_rx_pdu(ngap_pdu),
                            "there are still NGAP messages to pop from AMF");
}

TEST_F(cu_cp_inter_cu_xn_handover_test, when_handover_request_is_sent_then_as_config_contains_master_cell_group)
{
  // Attach UE.
  ASSERT_TRUE(attach_ue());

  // Inject RRC Measurement Report. The source DU answers the gNB-DU Configuration Query, and the CU-CP sends the
  // Handover Request.
  ASSERT_TRUE(send_rrc_measurement_report_and_await_handover_request(
      ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value(), source_local_xnap_ue_id, target_peer_xnap_ue_id));

  // The AS-Config of the HandoverPreparationInformation carries the cell group configuration of the source DU.
  ASSERT_EQ(get_master_cell_group_from_as_config(test_helpers::get_rrc_container(xnap_pdu),
                                                 ocudulog::fetch_basic_logger("TEST")),
            test_helpers::create_cell_group_config());

  // Inject Handover Preparation Failure to end the handover.
  ASSERT_TRUE(send_handover_preparation_failure(target_peer_xnap_ue_id));
}

TEST_F(cu_cp_inter_cu_xn_handover_test,
       when_pdu_session_setup_completes_before_handover_task_then_handover_request_carries_the_new_session)
{
  // Attach UE.
  ASSERT_TRUE(attach_ue());

  // Start the setup of a second PDU session. The CU-CP waits for the Bearer Context Modification Response.
  const pdu_session_id_t psi2 = uint_to_pdu_session_id(2);
  const qos_flow_id_t    qfi2 = uint_to_qos_flow_id(2);
  ASSERT_TRUE(
      cu_cp_test_environment::send_pdu_session_resource_setup_request_and_await_bearer_context_modification_request(
          generate_valid_pdu_session_resource_setup_request_message(
              ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi2, {pdu_session_type_t::ipv4, {{qfi2, 9}}}}}),
          cu_up_idx));

  // Trigger the Xn handover while the PDU session setup is in progress. The handover task waits for the setup.
  ASSERT_TRUE(get_cu_cp().get_command_handler().get_mobility_command_handler().trigger_handover(
      pci_t{0}, crnti, pci_t{4}, plmn_identity::test_value(), 7));

  // Complete the PDU session setup.
  ASSERT_TRUE(
      cu_cp_test_environment::send_bearer_context_modification_response_and_await_ue_context_modification_request(
          du_idx, cu_up_idx, du_ue_id, psi2, drb_id_t::drb2, qfi2));
  ASSERT_TRUE(
      cu_cp_test_environment::send_ue_context_modification_response_and_await_bearer_context_modification_request(
          du_idx, cu_up_idx, du_ue_id, crnti));
  ASSERT_TRUE(cu_cp_test_environment::send_bearer_context_modification_response_and_await_rrc_reconfiguration(
      du_idx, cu_up_idx, du_ue_id, {}, {{psi2, drb_id_t::drb2}}));
  ASSERT_TRUE(cu_cp_test_environment::send_rrc_reconfiguration_complete_and_await_pdu_session_setup_response(
      du_idx, du_ue_id, generate_rrc_reconfiguration_complete_pdu(0, 8), {psi2}, {}));

  // The source DU answers the gNB-DU Configuration Query, and the CU-CP sends the Handover Request.
  ASSERT_TRUE(await_gnb_du_cfg_query_and_send_ue_context_modification_response(du_idx));
  ASSERT_TRUE(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu));
  ASSERT_EQ(xnap_pdu.pdu.type().value, asn1::xnap::xnap_pdu_c::types_opts::init_msg);
  ASSERT_EQ(xnap_pdu.pdu.init_msg().value.type().value,
            asn1::xnap::xnap_elem_procs_o::init_msg_c::types_opts::ho_request);

  // The Handover Request carries both PDU sessions.
  ASSERT_EQ(
      xnap_pdu.pdu.init_msg().value.ho_request()->ue_context_info_ho_request.pdu_session_res_to_be_setup_list.size(),
      2U);
}

TEST_F(cu_cp_inter_cu_xn_handover_test, when_handover_request_is_sent_then_it_carries_the_guami_of_the_serving_amf)
{
  // Attach UE. The Initial Context Setup Request assigns the GUAMI with AMF Region ID 4, while the first GUAMI of the
  // NG Setup Response has AMF Region ID 2.
  ASSERT_TRUE(attach_ue());

  // Inject RRC Measurement Report and await Handover Request.
  ASSERT_TRUE(send_rrc_measurement_report_and_await_handover_request(
      ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value(), source_local_xnap_ue_id, target_peer_xnap_ue_id));

  // The Handover Request carries the GUAMI that the AMF assigned to the UE.
  const auto& guami = xnap_pdu.pdu.init_msg().value.ho_request()->guami;
  ASSERT_EQ(guami.amf_region_id.to_number(), 4);
  ASSERT_EQ(guami.amf_set_id.to_number(), 1);
  ASSERT_EQ(guami.amf_pointer.to_number(), 0);
}

TEST_F(cu_cp_inter_cu_xn_handover_test, when_handover_command_times_out_then_handover_cancel_is_sent)
{
  // Attach UE.
  ASSERT_TRUE(attach_ue());

  // Inject RRC Measurement Report and await Handover Request.
  ASSERT_TRUE(send_rrc_measurement_report_and_await_handover_request(
      ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value(), source_local_xnap_ue_id, target_peer_xnap_ue_id));

  // Timeout Handover Command and await Handover Cancel.
  ASSERT_TRUE(timeout_handover_command_and_await_handover_cancel());
}

TEST_F(cu_cp_inter_cu_xn_handover_test, when_source_du_does_not_answer_handover_command_then_du_release_is_held)
{
  // Attach UE.
  ASSERT_TRUE(attach_ue());

  // Inject RRC Measurement Report and await Handover Request.
  ASSERT_TRUE(send_rrc_measurement_report_and_await_handover_request(
      ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value(), source_local_xnap_ue_id, target_peer_xnap_ue_id));

  // Inject Handover Request Ack and await UE Context Modification Request (with RRC Reconfiguration).
  ASSERT_TRUE(send_handover_request_ack_and_await_ue_context_modification_request(target_local_xnap_ue_id,
                                                                                  target_peer_xnap_ue_id));

  // The source DU does not answer within the F1AP procedure timeout.
  ASSERT_FALSE(tick_until(std::chrono::milliseconds{10100}, [&]() { return false; }, false));

  // The UE may have got the RRC Reconfiguration, so the source DU reporting its loss does not reach the AMF.
  get_du(du_idx).push_ul_pdu(
      test_helpers::generate_ue_context_release_request(ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value()));
  ASSERT_FALSE(
      tick_until(std::chrono::milliseconds{1000}, [&]() { return this->get_amf().try_pop_rx_pdu(ngap_pdu); }, false));
}

TEST_F(cu_cp_inter_cu_xn_handover_test, when_handover_succeeds_then_amf_releases_ue)
{
  // Attach UE.
  ASSERT_TRUE(attach_ue());

  // Inject RRC Measurement Report and await Handover Request.
  ASSERT_TRUE(send_rrc_measurement_report_and_await_handover_request(
      ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value(), source_local_xnap_ue_id, target_peer_xnap_ue_id));

  // Check that the metrics report contains the requested handover preparation.
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.mobility.nof_handover_preparations_requested, 1U);
  ASSERT_EQ(report.mobility.nof_successful_handover_preparations, 0U);

  // Inject Handover Request Ack and await UE Context Modification Request (with RRC Reconfiguration).
  ASSERT_TRUE(send_handover_request_ack_and_await_ue_context_modification_request(target_local_xnap_ue_id,
                                                                                  target_peer_xnap_ue_id));

  // Check that the metrics report contains the successful handover preparation.
  report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.mobility.nof_handover_preparations_requested, 1U);
  ASSERT_EQ(report.mobility.nof_successful_handover_preparations, 1U);

  // Inject Handover UE Context Modification Response and await for Bearer Context Modification Request (to query PDCP
  // state).
  ASSERT_TRUE(send_ue_context_modification_response_and_await_bearer_context_modification_request(
      ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value()));

  // Check that the metrics report contains the requested handover execution.
  report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.mobility.nof_inter_gnb_handover_executions_requested, 1U);
  ASSERT_EQ(report.mobility.nof_successful_inter_gnb_handover_executions, 0U);

  ASSERT_TRUE(send_bearer_context_modification_response_and_await_sn_status_transfer(ue_ctx->cu_cp_e1ap_id.value(),
                                                                                     ue_ctx->cu_up_e1ap_id.value()));

  // Inject XNAP UE Context Release and await Bearer Context Release Command.
  ASSERT_TRUE(send_xnap_ue_context_release_and_await_bearer_context_release_command(target_local_xnap_ue_id,
                                                                                    target_peer_xnap_ue_id));

  // Check that the metrics report contains the successful handover execution.
  report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.mobility.nof_successful_inter_gnb_handover_executions, 1U);

  // Inject Bearer Context Release Complete and await F1AP UE Context Release Command.
  ASSERT_TRUE(send_bearer_context_release_complete_and_await_f1ap_ue_context_release_command(
      ue_ctx->cu_cp_e1ap_id.value(), ue_ctx->cu_up_e1ap_id.value()));

  // Inject F1AP UE Context Release Complete.
  ASSERT_TRUE(send_f1ap_ue_context_release_complete(ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value()));

  // STATUS: UE should be removed at this stage
  report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.ues.size(), 0) << "UE should be removed";
}

TEST_F(cu_cp_inter_cu_xn_handover_test,
       when_txn_reloc_overall_expires_after_handover_command_then_source_requests_ue_context_release)
{
  // Attach UE.
  ASSERT_TRUE(attach_ue());

  // Run the source side of the handover until the SN Status Transfer.
  ASSERT_TRUE(send_rrc_measurement_report_and_await_handover_request(
      ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value(), source_local_xnap_ue_id, target_peer_xnap_ue_id));
  ASSERT_TRUE(send_handover_request_ack_and_await_ue_context_modification_request(target_local_xnap_ue_id,
                                                                                  target_peer_xnap_ue_id));
  ASSERT_TRUE(send_ue_context_modification_response_and_await_bearer_context_modification_request(
      ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value()));
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_sn_status_transfer(ue_ctx->cu_cp_e1ap_id.value(),
                                                                                     ue_ctx->cu_up_e1ap_id.value()));

  // TXnRELOCoverall is T301 + T304 + T311 + 1s. The test Handover Command carries T304 = 2000ms.
  const std::chrono::milliseconds txn_reloc_overall = rrc_test_timer_values.t301 + std::chrono::milliseconds{2000} +
                                                      rrc_test_timer_values.t311 + std::chrono::milliseconds{1000};

  // The source keeps the UE while the UE may still access the target or reestablish.
  ASSERT_FALSE(tick_until(
      txn_reloc_overall - std::chrono::milliseconds{100},
      [&]() { return this->get_amf().try_pop_rx_pdu(ngap_pdu); },
      false));
  ASSERT_FALSE(tick_until(std::chrono::milliseconds{200}, [&]() { return false; }, false));

  // Without an XNAP UE Context Release from the target, the source requests the release from the AMF.
  ASSERT_TRUE(await_ngap_ue_context_release_request());
  const auto& release_request = ngap_pdu.pdu.init_msg().value.ue_context_release_request();
  ASSERT_EQ(release_request->cause.type(), asn1::ngap::cause_c::types_opts::radio_network);
  ASSERT_EQ(release_request->cause.radio_network(), asn1::ngap::cause_radio_network_opts::txnrelocoverall_expiry);
}

///////////////////////////////////////////////////////////////////////////////
//                             Target CU-CP
///////////////////////////////////////////////////////////////////////////////
TEST_F(cu_cp_inter_cu_xn_handover_test, when_handover_request_carries_guami_of_unknown_amf_then_handover_fails)
{
  // The CU-CP is connected to no AMF of the AMF Set 2.
  xn_handover_request_params ho_params;
  ho_params.guami.amf_set_id = 2;
  get_xnc_cu_cp(xnc_peer_idx).push_tx_pdu(generate_handover_request(source_local_xnap_ue_id, ho_params));

  // The CU-CP cannot send the Path Switch Request to the AMF of the UE, so it rejects the handover.
  ASSERT_TRUE(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu));
  ASSERT_EQ(xnap_pdu.pdu.type().value, asn1::xnap::xnap_pdu_c::types_opts::unsuccessful_outcome);
  ASSERT_EQ(xnap_pdu.pdu.unsuccessful_outcome().value.type().value,
            asn1::xnap::xnap_elem_procs_o::unsuccessful_outcome_c::types_opts::ho_prep_fail);
  const auto& cause = xnap_pdu.pdu.unsuccessful_outcome().value.ho_prep_fail()->cause;
  ASSERT_EQ(cause.type().value, asn1::xnap::cause_c::types_opts::radio_network);
  ASSERT_EQ(cause.radio_network().value, asn1::xnap::cause_radio_network_layer_opts::unknown_guami_id);
  ASSERT_FALSE(this->get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu));
}

TEST_F(cu_cp_inter_cu_xn_handover_test, when_handover_request_received_then_path_switch_request_is_sent)
{
  // Inject Handover Request and await Bearer Context Setup Request.
  ASSERT_TRUE(send_handover_request_and_await_bearer_context_setup_request(source_local_xnap_ue_id));

  // Check that the metrics report contains the requested handover resource allocation.
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.mobility.nof_inter_gnb_handover_resource_allocations_requested, 1U);
  ASSERT_EQ(report.mobility.nof_successful_inter_gnb_handover_resource_allocations, 0U);

  // Inject Bearer Context Setup Response and await UE Context Setup Request.
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_setup_request());

  // Inject UE Context Setup Response and await Bearer Context Modification Request.
  ASSERT_TRUE(send_ue_context_setup_response_and_await_bearer_context_modification_request());

  // Inject Bearer Context Modification Response and await Handover Request Ack.
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_handover_request_ack());

  // Check that the metrics report contains the successful handover resource allocation.
  report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.mobility.nof_inter_gnb_handover_resource_allocations_requested, 1U);
  ASSERT_EQ(report.mobility.nof_successful_inter_gnb_handover_resource_allocations, 1U);

  // Inject XNAP SN RAN Status Transfer and Bearer Context Modification Response.
  ASSERT_TRUE(send_sn_status_transfer_and_await_bearer_context_modification_request(source_local_xnap_ue_id,
                                                                                    source_peer_xnap_ue_id));

  // Inject Bearer Context Modification Response and ACK the PDCP state modification.
  ASSERT_TRUE(send_bearer_context_modification_response());

  // Inject RRC Reconfiguration Complete and await Path Switch Request.
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_path_switch_request());

  // Inject Path Switch Request Ack and await UE Context Modification Request.
  ASSERT_TRUE(send_path_switch_request_ack_and_await_ue_context_modification_request());

  // Inject UE Context Modification Response to ACK the RRC reconfiguration complete indicator.
  ASSERT_TRUE(send_ue_context_modification_response_empty(cu_ue_id, du_ue_id));
}

// Per TS 38.423 Section 8.2.2.1, the DRBs Subject to Status Transfer List IE reflects the source's DRB
// configuration and is not guaranteed to be a subset of the DRBs admitted at this target (e.g. if a DRB's
// QoS flows were not admitted). The target must ignore such DRBs.
TEST_F(cu_cp_inter_cu_xn_handover_test, when_sn_status_transfer_contains_drb_not_admitted_at_target_then_it_is_ignored)
{
  // Inject Handover Request and await Bearer Context Setup Request.
  ASSERT_TRUE(send_handover_request_and_await_bearer_context_setup_request(source_local_xnap_ue_id));

  // Inject Bearer Context Setup Response and await UE Context Setup Request.
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_setup_request());

  // Inject UE Context Setup Response and await Bearer Context Modification Request.
  ASSERT_TRUE(send_ue_context_setup_response_and_await_bearer_context_modification_request());

  // Inject Bearer Context Modification Response and await Handover Request Ack.
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_handover_request_ack());

  // Inject XNAP SN Status Transfer that additionally reports DRB2, which was never admitted at this target
  // (the UE was only set up with DRB1).
  ASSERT_TRUE(send_sn_status_transfer_and_await_bearer_context_modification_request(
      source_local_xnap_ue_id, source_peer_xnap_ue_id, {drb_id_t::drb2}));

  // The Bearer Context Modification Request must only cover the admitted DRB1; DRB2 must be skipped.
  const auto& bearer_ctxt_mod_req = e1ap_pdu.pdu.init_msg().value.bearer_context_mod_request();
  ASSERT_TRUE(bearer_ctxt_mod_req->sys_bearer_context_mod_request_present);
  const auto& pdu_sessions = bearer_ctxt_mod_req->sys_bearer_context_mod_request.ng_ran_bearer_context_mod_request()
                                 .pdu_session_res_to_modify_list;
  ASSERT_EQ(pdu_sessions.size(), 1U);
  const auto& drbs_to_modify = pdu_sessions[0].drb_to_modify_list_ng_ran;
  ASSERT_EQ(drbs_to_modify.size(), 1U);
  EXPECT_EQ(drbs_to_modify[0].drb_id, 1);

  // The handover must still complete normally afterwards.
  ASSERT_TRUE(send_bearer_context_modification_response());
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_path_switch_request());
  ASSERT_TRUE(send_path_switch_request_ack_and_await_ue_context_modification_request());
  ASSERT_TRUE(send_ue_context_modification_response_empty(cu_ue_id, du_ue_id));
}

// The source's DRB-to-QoS-flow mapping may instead be reported through AS-Config in the RRC
// HandoverPreparationInformation (TS 38.331 Section 11.2.3), which is how this node signals it. The target must
// derive the source's DRB numbering from there too, so a matching DRB ID is confirmed and can be trusted with the
// source's PDCP state.
TEST_F(cu_cp_inter_cu_xn_handover_test, when_drb_to_qos_flow_mapping_is_signalled_via_as_config_then_it_is_confirmed)
{
  // Inject Handover Request reporting the mapping only via AS-Config, not via the XnAP-native IE.
  xn_handover_request_params ho_params;
  ho_params.include_drb_to_qos_flow_mapping = false;
  ho_params.include_as_config_drb_mapping   = true;
  ASSERT_TRUE(send_handover_request_and_await_bearer_context_setup_request(source_local_xnap_ue_id, ho_params));

  // Inject Bearer Context Setup Response and await UE Context Setup Request.
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_setup_request());

  // Inject UE Context Setup Response and await Bearer Context Modification Request.
  ASSERT_TRUE(send_ue_context_setup_response_and_await_bearer_context_modification_request());

  // Inject Bearer Context Modification Response and await Handover Request Ack.
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_handover_request_ack());

  // Inject XNAP SN Status Transfer reporting DRB1.
  ASSERT_TRUE(send_sn_status_transfer_and_await_bearer_context_modification_request(source_local_xnap_ue_id,
                                                                                    source_peer_xnap_ue_id));

  // DRB1's numbering was confirmed from AS-Config, so the source's PDCP state must be applied to it.
  const auto& bearer_ctxt_mod_req = e1ap_pdu.pdu.init_msg().value.bearer_context_mod_request();
  ASSERT_TRUE(bearer_ctxt_mod_req->sys_bearer_context_mod_request_present);
  const auto& pdu_sessions = bearer_ctxt_mod_req->sys_bearer_context_mod_request.ng_ran_bearer_context_mod_request()
                                 .pdu_session_res_to_modify_list;
  ASSERT_EQ(pdu_sessions.size(), 1U);
  const auto& drbs_to_modify = pdu_sessions[0].drb_to_modify_list_ng_ran;
  ASSERT_EQ(drbs_to_modify.size(), 1U);
  EXPECT_EQ(drbs_to_modify[0].drb_id, 1);

  // The handover must still complete normally afterwards.
  ASSERT_TRUE(send_bearer_context_modification_response());
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_path_switch_request());
  ASSERT_TRUE(send_path_switch_request_ack_and_await_ue_context_modification_request());
  ASSERT_TRUE(send_ue_context_modification_response_empty(cu_ue_id, du_ue_id));
}

// DRB IDs are allocated independently by each RAN node (TS 38.300 Section 9.2.3.2.3). A numeric ID match is
// therefore only trustworthy when the source's DRB-to-QoS-flow mapping was actually signalled and confirmed during
// admission (TS 38.423 Section 9.2.1.17); an unconfirmed match, even for a DRB that legitimately exists at the
// target, must not be trusted with the source's PDCP state.
TEST_F(cu_cp_inter_cu_xn_handover_test, when_sn_status_transfer_reports_an_unconfirmed_drb_id_then_it_is_ignored)
{
  // Inject Handover Request (without the source's DRB-to-QoS-flow mapping) and await Bearer Context Setup Request.
  xn_handover_request_params ho_params;
  ho_params.include_drb_to_qos_flow_mapping = false;
  ASSERT_TRUE(send_handover_request_and_await_bearer_context_setup_request(source_local_xnap_ue_id, ho_params));

  // Inject Bearer Context Setup Response and await UE Context Setup Request.
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_setup_request());

  // Inject UE Context Setup Response and await Bearer Context Modification Request.
  ASSERT_TRUE(send_ue_context_setup_response_and_await_bearer_context_modification_request());

  // Inject Bearer Context Modification Response and await Handover Request Ack.
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_handover_request_ack());

  // Inject XNAP SN Status Transfer reporting DRB1, which was admitted at this target (matching by pure numeric
  // coincidence), but the source never confirmed that mapping during admission.
  ASSERT_TRUE(send_sn_status_transfer_and_await_bearer_context_modification_request(source_local_xnap_ue_id,
                                                                                    source_peer_xnap_ue_id));

  // DRB1 must still be skipped: existing here is not enough, it must be confirmed. Nothing is left to modify.
  const auto& bearer_ctxt_mod_req = e1ap_pdu.pdu.init_msg().value.bearer_context_mod_request();
  ASSERT_TRUE(bearer_ctxt_mod_req->sys_bearer_context_mod_request_present);
  const auto& pdu_sessions = bearer_ctxt_mod_req->sys_bearer_context_mod_request.ng_ran_bearer_context_mod_request()
                                 .pdu_session_res_to_modify_list;
  ASSERT_EQ(pdu_sessions.size(), 0U);

  // The handover must still complete normally afterwards.
  ASSERT_TRUE(send_bearer_context_modification_response());
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_path_switch_request());
  ASSERT_TRUE(send_path_switch_request_ack_and_await_ue_context_modification_request());
  ASSERT_TRUE(send_ue_context_modification_response_empty(cu_ue_id, du_ue_id));
}

TEST_F(cu_cp_inter_cu_xn_handover_test,
       when_rrc_reconfiguration_complete_arrives_before_sn_status_transfer_then_path_switch_request_is_sent)
{
  // Bring handover up to the point where either event can arrive first.
  ASSERT_TRUE(send_handover_request_and_await_bearer_context_setup_request(source_local_xnap_ue_id));
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_setup_request());
  ASSERT_TRUE(send_ue_context_setup_response_and_await_bearer_context_modification_request());
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_handover_request_ack());

  // Inject RRC Reconfiguration Complete first.
  ASSERT_TRUE(send_rrc_reconfiguration_complete());

  // Inject SN Status Transfer and continue normal execution.
  ASSERT_TRUE(send_sn_status_transfer_and_await_bearer_context_modification_request(source_local_xnap_ue_id,
                                                                                    source_peer_xnap_ue_id));
  ASSERT_TRUE(send_bearer_context_modification_response());
  ASSERT_TRUE(await_path_switch_request());
  ASSERT_TRUE(send_path_switch_request_ack_and_await_ue_context_modification_request());
  ASSERT_TRUE(send_ue_context_modification_response_empty(cu_ue_id, du_ue_id));
}

TEST_F(cu_cp_inter_cu_xn_handover_test,
       when_path_switch_ack_contains_new_ul_tunnel_then_bearer_context_modification_is_sent)
{
  // Bring handover up to the point where the Path Switch Request has been sent.
  ASSERT_TRUE(send_handover_request_and_await_bearer_context_setup_request(source_local_xnap_ue_id));
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_setup_request());
  ASSERT_TRUE(send_ue_context_setup_response_and_await_bearer_context_modification_request());
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_handover_request_ack());
  ASSERT_TRUE(send_sn_status_transfer_and_await_bearer_context_modification_request(source_local_xnap_ue_id,
                                                                                    source_peer_xnap_ue_id));
  ASSERT_TRUE(send_bearer_context_modification_response());
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_path_switch_request());

  // Inject Path Switch Request Ack with a new UL tunnel and await E1AP Bearer Context Modification carrying it.
  ASSERT_TRUE(send_path_switch_request_ack_with_ul_tunnel_and_await_bearer_context_modification_request());

  // Inject Bearer Context Modification Response; expect UE Context Modification Request (RRC release indicator).
  ASSERT_TRUE(send_bearer_context_modification_response());
  report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu),
                            "Failed to receive F1AP UE Context Modification Request after tunnel update");
  report_fatal_error_if_not(test_helpers::is_valid_ue_context_modification_request(f1ap_pdu),
                            "Invalid UE Context Modification Request");
  ASSERT_TRUE(send_ue_context_modification_response_empty(cu_ue_id, du_ue_id));
}

TEST_F(cu_cp_inter_cu_xn_handover_test, when_path_switch_request_is_rejected_by_amf_then_ue_is_released)
{
  // Bring handover up to the point where the Path Switch Request has been sent.
  ASSERT_TRUE(send_handover_request_and_await_bearer_context_setup_request(source_local_xnap_ue_id));
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_setup_request());
  ASSERT_TRUE(send_ue_context_setup_response_and_await_bearer_context_modification_request());
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_handover_request_ack());
  ASSERT_TRUE(send_sn_status_transfer_and_await_bearer_context_modification_request(source_local_xnap_ue_id,
                                                                                    source_peer_xnap_ue_id));
  ASSERT_TRUE(send_bearer_context_modification_response());
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_path_switch_request());

  // Inject Path Switch Request Failure; the routine should trigger UE release.
  get_amf().push_tx_pdu(generate_path_switch_request_failure(
      uint_to_amf_ue_id(1), ran_ue_id_t::min, ngap_cause_t{ngap_cause_radio_network_t::ho_target_not_allowed}));

  // Verify UE release is requested to AMF.
  ASSERT_TRUE(await_ngap_ue_context_release_request());

  // Verify that no RRC reconfiguration complete indicator is sent on path switch failure.
  // Instead, UE release should be triggered.
  report_fatal_error_if_not(
      not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu),
      "Unexpected F1AP message after path switch failure (RRC reconf complete should not be sent)");
  report_fatal_error_if_not(not this->get_xnc_cu_cp(xnc_peer_idx).try_pop_rx_pdu(xnap_pdu),
                            "Unexpected XNAP message after path switch failure");
  report_fatal_error_if_not(not this->get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu),
                            "Unexpected E1AP message after path switch failure");
}

TEST_F(cu_cp_inter_cu_xn_handover_test, when_path_switch_succeeds_then_rrc_reconfiguration_complete_indicator_is_sent)
{
  // Bring handover up to the point where the Path Switch Request has been sent.
  ASSERT_TRUE(send_handover_request_and_await_bearer_context_setup_request(source_local_xnap_ue_id));
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_setup_request());
  ASSERT_TRUE(send_ue_context_setup_response_and_await_bearer_context_modification_request());
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_handover_request_ack());
  ASSERT_TRUE(send_sn_status_transfer_and_await_bearer_context_modification_request(source_local_xnap_ue_id,
                                                                                    source_peer_xnap_ue_id));
  ASSERT_TRUE(send_bearer_context_modification_response());
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_path_switch_request());

  // Inject Path Switch Request Ack; routine should send RRC reconfiguration complete indicator to DU.
  ASSERT_TRUE(send_path_switch_request_ack_and_await_ue_context_modification_request());

  // Verify the F1AP UE Context Modification Request contains the RRC reconfiguration complete indicator.
  report_fatal_error_if_not(test_helpers::is_valid_ue_context_modification_request(f1ap_pdu),
                            "Invalid F1AP UE Context Modification Request");

  // Inject UE Context Modification Response to ACK the RRC reconfiguration complete indicator.
  ASSERT_TRUE(send_ue_context_modification_response_empty(cu_ue_id, du_ue_id));

  // Verify XNAP UE Context Release was sent to source CU-CP.
  report_fatal_error_if_not(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu),
                            "Failed to receive XNAP UE Context Release after path switch success");
  report_fatal_error_if_not(test_helpers::is_valid_ue_context_release(xnap_pdu),
                            "Invalid XNAP UE Context Release after path switch success");

  // Verify no unexpected messages remain.
  report_fatal_error_if_not(not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu),
                            "Unexpected F1AP message after path switch success");
  report_fatal_error_if_not(not this->get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu),
                            "Unexpected E1AP message after path switch success");
}

///////////////////////////////////////////////////////////////////////////////
//                             ZigZag Handover
///////////////////////////////////////////////////////////////////////////////
TEST_F(cu_cp_inter_cu_xn_handover_test, when_zigzag_handover_is_performed_then_handovers_are_successful)
{
  // This CU-CP is the target...

  // Inject Handover Request and await Bearer Context Setup Request
  ASSERT_TRUE(send_handover_request_and_await_bearer_context_setup_request(source_local_xnap_ue_id));

  // Inject Bearer Context Setup Response and await UE Context Setup Request
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_setup_request());

  // Inject UE Context Setup Response and await Bearer Context Modification Request
  ASSERT_TRUE(send_ue_context_setup_response_and_await_bearer_context_modification_request());

  // Inject Bearer Context Modification Response and await Handover Request Ack
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_handover_request_ack());

  // Inject XNAP SN Status Transfer and Bearer Context Modification Response.
  ASSERT_TRUE(send_sn_status_transfer_and_await_bearer_context_modification_request(source_local_xnap_ue_id,
                                                                                    source_peer_xnap_ue_id));

  // Inject Bearer Context Modification Response and ACK the PDCP state modification.
  ASSERT_TRUE(send_bearer_context_modification_response());

  // Inject RRC Reconfiguration Complete and await Path Switch Request.
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_path_switch_request());

  // Inject Path Switch Request Ack and await UE Context Modification Request.
  ASSERT_TRUE(send_path_switch_request_ack_and_await_ue_context_modification_request());

  // Inject UE Context Modification Response to ACK the RRC reconfiguration complete indicator.
  ASSERT_TRUE(send_ue_context_modification_response_empty(cu_ue_id, du_ue_id));

  // ... and now this CU-CP is the source.

  // Pop messages from Xn-C peer CU-CP before injecting the RRC Measurement Report.
  this->get_xnc_cu_cp(xnc_peer_idx).try_pop_rx_pdu(xnap_pdu);

  // Inject RRC Measurement Report and await Handover Request.
  ASSERT_TRUE(send_rrc_measurement_report_and_await_handover_request(
      cu_ue_id,
      du_ue_id,
      source_local_xnap_ue_id,
      target_peer_xnap_ue_id,
      make_byte_buffer("000100420004015f741fe0808bf183fcf868e7c5").value()));

  // Inject Handover Request Ack and await UE Context Modification Request (with RRC Reconfiguration).
  ASSERT_TRUE(send_handover_request_ack_and_await_ue_context_modification_request(target_local_xnap_ue_id,
                                                                                  target_peer_xnap_ue_id));

  // Inject Handover UE Context Modification Response and await for Bearer Context Modification Request (to query PDCP
  // state).
  ASSERT_TRUE(send_ue_context_modification_response_and_await_bearer_context_modification_request(cu_ue_id, du_ue_id));

  // Inject Bearer Context Modification Response and await SN Status Transfer.
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_sn_status_transfer(cu_cp_e1ap_id, cu_up_e1ap_id));

  // Inject XNAP UE Context Release and await Bearer Context Release Command.
  ASSERT_TRUE(send_xnap_ue_context_release_and_await_bearer_context_release_command(target_local_xnap_ue_id,
                                                                                    target_peer_xnap_ue_id));

  // Inject Bearer Context Release Complete and await F1AP UE Context Release Command.
  ASSERT_TRUE(
      send_bearer_context_release_complete_and_await_f1ap_ue_context_release_command(cu_cp_e1ap_id, cu_up_e1ap_id));

  // Inject F1AP UE Context Release Complete.
  ASSERT_TRUE(send_f1ap_ue_context_release_complete(cu_ue_id, du_ue_id));

  // STATUS: UE should be removed at this stage
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.ues.size(), 0) << "UE should be removed";
}

TEST_F(cu_cp_inter_cu_xn_handover_test, when_ue_arrived_by_xn_handover_then_next_handover_request_carries_its_guami)
{
  // This CU-CP is the target. The Handover Request carries a GUAMI with AMF Pointer 1 of the AMF Set that the AMF
  // serves, while the first GUAMI of the NG Setup Response has AMF Pointer 0.
  xn_handover_request_params ho_params;
  ho_params.guami.amf_pointer = 1;
  ASSERT_TRUE(send_handover_request_and_await_bearer_context_setup_request(source_local_xnap_ue_id, ho_params));
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_setup_request());
  ASSERT_TRUE(send_ue_context_setup_response_and_await_bearer_context_modification_request());
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_handover_request_ack());
  ASSERT_TRUE(send_sn_status_transfer_and_await_bearer_context_modification_request(source_local_xnap_ue_id,
                                                                                    source_peer_xnap_ue_id));
  ASSERT_TRUE(send_bearer_context_modification_response());
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_path_switch_request());
  ASSERT_TRUE(send_path_switch_request_ack_and_await_ue_context_modification_request());
  ASSERT_TRUE(send_ue_context_modification_response_empty(cu_ue_id, du_ue_id));

  // Now this CU-CP is the source.
  this->get_xnc_cu_cp(xnc_peer_idx).try_pop_rx_pdu(xnap_pdu);
  ASSERT_TRUE(send_rrc_measurement_report_and_await_handover_request(
      cu_ue_id,
      du_ue_id,
      source_local_xnap_ue_id,
      target_peer_xnap_ue_id,
      make_byte_buffer("000100420004015f741fe0808bf183fcf868e7c5").value()));

  // The Handover Request carries the GUAMI that the previous source reported.
  const auto& guami = xnap_pdu.pdu.init_msg().value.ho_request()->guami;
  ASSERT_EQ(guami.amf_region_id.to_number(), 2);
  ASSERT_EQ(guami.amf_set_id.to_number(), 1);
  ASSERT_EQ(guami.amf_pointer.to_number(), 1);
}

TEST_F(cu_cp_inter_cu_xn_handover_test, when_bearer_setup_fails_at_target_then_handover_preparation_failure_is_sent)
{
  ASSERT_TRUE(send_handover_request_and_await_bearer_context_setup_request(source_local_xnap_ue_id));

  // The CU-UP rejects the bearer context.
  get_cu_up(cu_up_idx).push_tx_pdu(generate_bearer_context_setup_failure(cu_cp_e1ap_id, cu_up_e1ap_id));

  ASSERT_TRUE(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu));
  ASSERT_EQ(xnap_pdu.pdu.type().value, asn1::xnap::xnap_pdu_c::types_opts::unsuccessful_outcome);
  ASSERT_EQ(xnap_pdu.pdu.unsuccessful_outcome().value.type().value,
            asn1::xnap::xnap_elem_procs_o::unsuccessful_outcome_c::types_opts::ho_prep_fail);
  const auto& cause = xnap_pdu.pdu.unsuccessful_outcome().value.ho_prep_fail()->cause;
  ASSERT_EQ(cause.type().value, asn1::xnap::cause_c::types_opts::misc);
  ASSERT_EQ(cause.misc().value, asn1::xnap::cause_misc_opts::unspecified);
}

// The NG handover target keeps the UE-AMBR of the NGAP Handover Request (TS 38.413 Section 9.2.3.4), so a later Xn
// handover forwards it to the next target (TS 38.423 Section 9.2.1.1).
TEST_F(cu_cp_inter_cu_xn_handover_test,
       when_ue_arrived_by_ng_handover_then_next_xn_handover_request_carries_its_ue_ambr)
{
  // This CU-CP is the target of an NG handover.
  ngap_message ng_ho_request         = generate_valid_handover_request(amf_ue_id);
  auto&        ng_ue_ambr            = ng_ho_request.pdu.init_msg().value.ho_request()->ue_aggr_max_bit_rate;
  ng_ue_ambr.ue_aggr_max_bit_rate_dl = 2000000000;
  ng_ue_ambr.ue_aggr_max_bit_rate_ul = 1000000000;
  get_amf().push_tx_pdu(ng_ho_request);
  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_bearer_context_setup_request(e1ap_pdu));
  cu_cp_e1ap_id =
      int_to_gnb_cu_cp_ue_e1ap_id(e1ap_pdu.pdu.init_msg().value.bearer_context_setup_request()->gnb_cu_cp_ue_e1ap_id);
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_setup_request());
  ASSERT_TRUE(send_ue_context_setup_response_and_await_bearer_context_modification_request());
  get_cu_up(cu_up_idx).push_tx_pdu(generate_bearer_context_modification_response(cu_cp_e1ap_id, cu_up_e1ap_id));
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_handover_request_ack(ngap_pdu));
  get_amf().push_tx_pdu(generate_valid_dl_ran_status_transfer(amf_ue_id, {}));
  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_bearer_context_modification_request(e1ap_pdu));
  ASSERT_TRUE(send_bearer_context_modification_response());
  get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
      du_ue_id, cu_ue_id, srb_id_t::srb1, make_byte_buffer("800008005b7d9d03").value()));
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_handover_notify(ngap_pdu));
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_ue_context_modification_request(f1ap_pdu));
  ASSERT_TRUE(send_ue_context_modification_response_empty(cu_ue_id, du_ue_id));

  // Now this CU-CP is the source of an Xn handover, towards the cell of the Xn-C peer (PCI 4). It is triggered by
  // command, as a Measurement Report would need an integrity MAC from the keys of the NG handover.
  this->get_xnc_cu_cp(xnc_peer_idx).try_pop_rx_pdu(xnap_pdu);
  ASSERT_TRUE(get_cu_cp().get_command_handler().get_mobility_command_handler().trigger_handover(
      pci_t{0}, crnti, pci_t{4}, plmn_identity::test_value(), 7));
  ASSERT_TRUE(await_gnb_du_cfg_query_and_send_ue_context_modification_response(du_idx));
  ASSERT_TRUE(this->wait_for_xnap_tx_pdu(xnc_peer_idx, xnap_pdu));
  ASSERT_EQ(xnap_pdu.pdu.type().value, asn1::xnap::xnap_pdu_c::types_opts::init_msg);
  ASSERT_EQ(xnap_pdu.pdu.init_msg().value.type().value,
            asn1::xnap::xnap_elem_procs_o::init_msg_c::types_opts::ho_request);

  // The Handover Request carries the UE-AMBR of the NGAP Handover Request.
  const auto& xn_ue_ambr = xnap_pdu.pdu.init_msg().value.ho_request()->ue_context_info_ho_request.ue_ambr;
  ASSERT_EQ(xn_ue_ambr.dl_ue_ambr, ng_ue_ambr.ue_aggr_max_bit_rate_dl)
      << "The Xn Handover Request does not carry the UE-AMBR of the NGAP Handover Request";
  ASSERT_EQ(xn_ue_ambr.ul_ue_ambr, ng_ue_ambr.ue_aggr_max_bit_rate_ul)
      << "The Xn Handover Request does not carry the UE-AMBR of the NGAP Handover Request";
}

// When the source proposes DL data forwarding for its QoS flows in the Data Forwarding and Offloading Info from
// source NG-RAN node IE (TS 38.423 section 9.2.1.17), the target asks its CU-UP for a forwarding tunnel carrying
// those flows (TS 37.483 section 9.3.2.5).
TEST_F(cu_cp_inter_cu_xn_handover_test, when_source_proposes_dl_data_forwarding_then_target_requests_fwd_tunnels)
{
  xn_handover_request_params ho_params;
  ho_params.propose_dl_data_forwarding = true;
  ASSERT_TRUE(send_handover_request_and_await_bearer_context_setup_request(source_local_xnap_ue_id, ho_params));

  const auto& ng_ran_bearer_ctxt = e1ap_pdu.pdu.init_msg()
                                       .value.bearer_context_setup_request()
                                       ->sys_bearer_context_setup_request.ng_ran_bearer_context_setup_request();
  const asn1::e1ap::pdu_session_res_to_setup_item_s& e1ap_pdu_session =
      ng_ran_bearer_ctxt.pdu_session_res_to_setup_list[0];

  // The source forwards straight to this target over Xn, and it reused the source's DRB ID for every proposed QoS
  // flow of the DRB, so the DRB gets its own tunnel and keeps the PDCP sequence numbers.
  ASSERT_EQ(e1ap_pdu_session.drb_to_setup_list_ng_ran.size(), 1U);
  ASSERT_TRUE(e1ap_pdu_session.drb_to_setup_list_ng_ran[0].drb_data_forwarding_info_request_present);
  ASSERT_EQ(e1ap_pdu_session.drb_to_setup_list_ng_ran[0].drb_data_forwarding_info_request.data_forwarding_request.value,
            asn1::e1ap::data_forwarding_request_opts::dl);

  // No PDU session level tunnel is needed, since no proposed flow is left uncovered.
  ASSERT_FALSE(e1ap_pdu_session.pdu_session_data_forwarding_info_request_present);

  // The handover must still complete normally afterwards.
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_setup_request());
  ASSERT_TRUE(send_ue_context_setup_response_and_await_bearer_context_modification_request());
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_handover_request_ack());
  ASSERT_TRUE(send_sn_status_transfer_and_await_bearer_context_modification_request(source_local_xnap_ue_id,
                                                                                    source_peer_xnap_ue_id));
  ASSERT_TRUE(send_bearer_context_modification_response());
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_path_switch_request());
  ASSERT_TRUE(send_path_switch_request_ack_and_await_ue_context_modification_request());
  ASSERT_TRUE(send_ue_context_modification_response_empty(cu_ue_id, du_ue_id));
}

// The forwarding tunnel endpoints the CU-UP allocated must reach the source node, so the target reports them in the
// Data Forwarding Info from target NG-RAN node IE of the Handover Request Acknowledge, together with the QoS flows it
// accepts for forwarding (TS 38.423 section 9.2.1.19).
TEST_F(cu_cp_inter_cu_xn_handover_test, when_target_allocated_fwd_tunnels_then_they_are_advertised_to_the_source)
{
  xn_handover_request_params ho_params;
  ho_params.propose_dl_data_forwarding = true;
  ASSERT_TRUE(send_handover_request_and_await_bearer_context_setup_request(source_local_xnap_ue_id, ho_params));
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_setup_request(true));
  ASSERT_TRUE(send_ue_context_setup_response_and_await_bearer_context_modification_request());
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_handover_request_ack());

  const auto& ho_request_ack = xnap_pdu.pdu.successful_outcome().value.ho_request_ack();
  ASSERT_EQ(ho_request_ack->pdu_session_res_admitted_list.size(), 1U);
  const auto& admitted_info = ho_request_ack->pdu_session_res_admitted_list[0].pdu_session_res_admitted_info;

  ASSERT_TRUE(admitted_info.data_forwarding_info_from_target_present);
  const auto& forwarding_info = admitted_info.data_forwarding_info_from_target;
  ASSERT_EQ(forwarding_info.qos_flows_accepted_for_data_forwarding_list.size(), 1U);
  EXPECT_EQ(forwarding_info.qos_flows_accepted_for_data_forwarding_list[0].qos_flow_id, 1U);

  // The DRB level tunnel the CU-UP allocated is reported per DRB. The DRB covers every proposed QoS flow, so the PDU
  // session level tunnel the CU-UP offered on top is left unadvertised.
  ASSERT_EQ(forwarding_info.data_forwarding_resp_drb_item_list.size(), 1U);
  EXPECT_EQ(forwarding_info.data_forwarding_resp_drb_item_list[0].drb_id, 1U);
  EXPECT_TRUE(forwarding_info.data_forwarding_resp_drb_item_list[0].dl_forwarding_up_tnl_present);
  ASSERT_FALSE(forwarding_info.pdu_session_level_dl_data_forwarding_info_present);

  // The handover must still complete normally afterwards.
  ASSERT_TRUE(send_sn_status_transfer_and_await_bearer_context_modification_request(source_local_xnap_ue_id,
                                                                                    source_peer_xnap_ue_id));
  ASSERT_TRUE(send_bearer_context_modification_response());
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_path_switch_request());
  ASSERT_TRUE(send_path_switch_request_ack_and_await_ue_context_modification_request());
  ASSERT_TRUE(send_ue_context_modification_response_empty(cu_ue_id, du_ue_id));
}

// TS 38.423 section 8.2.3: a CHO candidate cancelled by the source releases its bearer context and UE context.
TEST_F(cu_cp_inter_cu_xn_handover_test, when_cho_candidate_is_cancelled_then_its_bearer_context_is_released)
{
  ASSERT_TRUE(send_handover_request_and_await_bearer_context_setup_request(source_local_xnap_ue_id,
                                                                           {.conditional_handover = true}));
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_setup_request());
  ASSERT_TRUE(send_ue_context_setup_response_and_await_bearer_context_modification_request());
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_handover_request_ack());

  // The source cancels the candidate, e.g. because the UE accessed another one.
  get_xnc_cu_cp(xnc_peer_idx)
      .push_tx_pdu(generate_handover_cancel(
          source_local_xnap_ue_id,
          source_peer_xnap_ue_id,
          nr_cell_global_id_t{plmn_identity::test_value(), nr_cell_identity::create({411, 22}, 0).value()}));

  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_bearer_context_release_command(e1ap_pdu));
  get_cu_up(cu_up_idx).push_tx_pdu(generate_bearer_context_release_complete(cu_cp_e1ap_id, cu_up_e1ap_id));
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_command(f1ap_pdu));
}

// A UE without NGAP context is removed in-line by the E1 Release procedure, which shall not use its context after that.
TEST_F(cu_cp_inter_cu_xn_handover_test,
       when_e1_release_request_is_received_during_handover_preparation_then_ue_is_released_and_release_response_is_sent)
{
  // The target UE has no NGAP context until the Path Switch.
  ASSERT_TRUE(send_handover_request_and_await_bearer_context_setup_request(source_local_xnap_ue_id));

  // CU-UP sends E1 Release Request.
  get_cu_up(cu_up_idx).push_tx_pdu(generate_valid_e1_release_request());

  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu, std::chrono::milliseconds{1000}))
      << "E1 Release Response was not received by the CU-UP";
  ASSERT_EQ(e1ap_pdu.pdu.type().value, asn1::e1ap::e1ap_pdu_c::types_opts::successful_outcome);
  ASSERT_EQ(e1ap_pdu.pdu.successful_outcome().value.type().value,
            asn1::e1ap::e1ap_elem_procs_o::successful_outcome_c::types_opts::e1_release_resp);
  ASSERT_TRUE(get_cu_cp().get_metrics_handler().request_metrics_report().ues.empty());
}

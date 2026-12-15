// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "cu_cp_test_environment.h"
#include "tests/ocudu_test_requirements.h"
#include "tests/test_doubles/e1ap/e1ap_cu_cp_test_messages.h"
#include "tests/test_doubles/f1ap/f1ap_test_message_validators.h"
#include "tests/test_doubles/f1ap/f1ap_test_messages.h"
#include "tests/test_doubles/ngap/ngap_test_message_validators.h"
#include "tests/test_doubles/rrc/rrc_test_message_validators.h"
#include "tests/unittests/cu_cp/test_helpers.h"
#include "tests/unittests/ngap/ngap_test_messages.h"
#include "ocudu/adt/format.h"
#include "ocudu/asn1/ngap/ngap_pdu_contents.h"
#include "ocudu/e1ap/common/e1ap_types.h"
#include "ocudu/f1ap/f1ap_message.h"
#include "ocudu/ngap/ngap_message.h"
#include <gtest/gtest.h>
#include <set>

using namespace ocudu;
using namespace ocucp;

class cu_cp_initial_context_setup_test : public cu_cp_test_environment, public ::testing::Test
{
public:
  cu_cp_initial_context_setup_test() : cu_cp_initial_context_setup_test(cu_cp_test_env_params{}) {}

  explicit cu_cp_initial_context_setup_test(cu_cp_test_env_params env_params) :
    cu_cp_test_environment(std::move(env_params))
  {
    // Run NG setup to completion.
    run_ng_setup();

    // Setup DU.
    std::optional<unsigned> ret = connect_new_du();
    EXPECT_TRUE(ret.has_value());
    du_idx = ret.value();
    EXPECT_TRUE(this->run_f1_setup(du_idx));

    // Setup CU-UP.
    ret = connect_new_cu_up();
    EXPECT_TRUE(ret.has_value());
    cu_up_idx = ret.value();
    EXPECT_TRUE(this->run_e1_setup(cu_up_idx));

    // Connect UE 0x4601.
    EXPECT_TRUE(connect_new_ue(du_idx, du_ue_id, crnti));
    EXPECT_TRUE(authenticate_ue(du_idx, du_ue_id, amf_ue_id_t::min));

    ue_ctx = this->find_ue_context(du_idx, du_ue_id);

    EXPECT_NE(ue_ctx, nullptr);
  }

  [[nodiscard]] bool send_initial_context_setup_request(bool with_pdu_sessions    = false,
                                                        bool with_ue_capabilities = false)
  {
    report_fatal_error_if_not(not this->get_amf().try_pop_rx_pdu(ngap_pdu),
                              "there are still NGAP messages to pop from AMF");
    report_fatal_error_if_not(not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu),
                              "there are still F1AP DL messages to pop from DU");

    // Inject NGAP Initial Context Setup Request
    ngap_message init_ctxt_setup_req;
    if (with_pdu_sessions) {
      init_ctxt_setup_req = generate_valid_initial_context_setup_request_message_with_pdu_session(
          ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value());
    } else {
      init_ctxt_setup_req =
          generate_valid_initial_context_setup_request_message(ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value());
    }

    if (with_ue_capabilities) {
      init_ctxt_setup_req.pdu.init_msg().value.init_context_setup_request()->ue_radio_cap_present = true;
      init_ctxt_setup_req.pdu.init_msg().value.init_context_setup_request()->ue_radio_cap.from_string(
          "02c0856c18033a047465a025f800082a00241260e000307838031bff001300098a00d00000001c058d006007a071e439f0000240400e"
          "03000000001001be00000000000002074000000000005038a12007000f00000004008010");
    }

    get_amf().push_tx_pdu(init_ctxt_setup_req);
    return true;
  }

  [[nodiscard]] bool send_ue_context_setup_request_and_await_response()
  {
    // Wait for F1AP UE Context Setup Request (containing Security Mode Command).
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu), "Failed to receive Security Mode Command");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_setup_request(f1ap_pdu),
                              "Invalid UE Context Setup Request");
    const byte_buffer& rrc_container = test_helpers::get_rrc_container(f1ap_pdu);
    report_fatal_error_if_not(
        test_helpers::is_valid_rrc_security_mode_command(test_helpers::extract_dl_dcch_msg(rrc_container)),
        "Invalid Security Mode Command");

    // Inject UE Context Setup Response
    f1ap_message ue_ctxt_setup_response =
        test_helpers::generate_ue_context_setup_response(ue_ctx->cu_ue_id.value(), du_ue_id);
    get_du(du_idx).push_ul_pdu(ue_ctxt_setup_response);
    return true;
  }

  [[nodiscard]] bool send_security_mode_complete_and_await_ue_capability_enquiry()
  {
    // Inject Security Mode Complete
    f1ap_message ul_rrc_msg_transfer = test_helpers::generate_ul_rrc_message_transfer(
        du_ue_id, ue_ctx->cu_ue_id.value(), srb_id_t::srb1, generate_rrc_security_mode_complete_pdu());
    get_du(du_idx).push_ul_pdu(ul_rrc_msg_transfer);

    // Wait for UE Capability Enquiry
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu), "Failed to receive UE Capability Enquiry");
    report_fatal_error_if_not(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu),
                              "Invalid DL RRC Message Transfer");
    const byte_buffer& rrc_container = test_helpers::get_rrc_container(f1ap_pdu);
    report_fatal_error_if_not(
        test_helpers::is_valid_rrc_ue_capability_enquiry(test_helpers::extract_dl_dcch_msg(rrc_container)),
        "Invalid UE Capability Enquiry");
    return true;
  }

  [[nodiscard]] bool send_security_mode_complete_zero_mac_i()
  {
    // Inject corrupted Security Mode Complete with zero MAC-I
    f1ap_message ul_rrc_msg_transfer = test_helpers::generate_ul_rrc_message_transfer(
        du_ue_id, ue_ctx->cu_ue_id.value(), srb_id_t::srb1, make_byte_buffer("00032a0000000000").value());
    get_du(du_idx).push_ul_pdu(ul_rrc_msg_transfer);
    return true;
  }

  [[nodiscard]] bool send_rrc_reconfiguration_complete_zero_mac_i()
  {
    // Inject RRC Reconfiguration Complete with the Security Mode Command transaction ID and zero MAC-I
    f1ap_message ul_rrc_msg_transfer = test_helpers::generate_ul_rrc_message_transfer(
        du_ue_id, ue_ctx->cu_ue_id.value(), srb_id_t::srb1, make_byte_buffer("00030a0000000000").value());
    get_du(du_idx).push_ul_pdu(ul_rrc_msg_transfer);
    return true;
  }

  [[nodiscard]] bool send_security_mode_complete_bad_mac_i()
  {
    // Inject corrupted Security Mode Complete with bad MAC-I
    f1ap_message ul_rrc_msg_transfer = test_helpers::generate_ul_rrc_message_transfer(
        du_ue_id, ue_ctx->cu_ue_id.value(), srb_id_t::srb1, make_byte_buffer("00032a0012345678").value());
    get_du(du_idx).push_ul_pdu(ul_rrc_msg_transfer);
    return true;
  }

  [[nodiscard]] bool send_ue_capability_info_and_await_registration_accept_and_initial_context_setup_response()
  {
    // Inject UL RRC Message Transfer (containing UE Capability Info)
    get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
        du_ue_id,
        ue_ctx->cu_ue_id.value(),
        srb_id_t::srb1,
        make_byte_buffer(
            "00044c821930680ce811d1968097e360e1480005824c5c00060fc2c00637fe002e00131401a0000000880058d006007"
            "a071e439f0000240400e0300000000100186c0000700809df000000000000030368000800004b2ca000a07143c001c0"
            "03c000000100200409028098a8660c")
            .value()));

    // Wait for DL RRC Message Transfer (containing NAS Registration Accept)
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu),
                              "Failed to receive DL RRC Message, containing NAS Registration Accept");
    report_fatal_error_if_not(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu),
                              "Invalid DL RRC Message Transfer");

    // Wait for Initial Context Setup Response
    report_fatal_error_if_not(this->wait_for_ngap_tx_pdu(ngap_pdu), "Failed to receive Initial Context Setup Response");
    report_fatal_error_if_not(test_helpers::is_valid_initial_context_setup_response(ngap_pdu),
                              "Invalid init ctxt setup");
    return true;
  }

  [[nodiscard]] bool send_security_mode_complete_and_await_registration_accept_and_initial_context_setup_response()
  {
    // Inject Security Mode Complete
    f1ap_message ul_rrc_msg_transfer = test_helpers::generate_ul_rrc_message_transfer(
        du_ue_id, ue_ctx->cu_ue_id.value(), srb_id_t::srb1, generate_rrc_security_mode_complete_pdu());
    get_du(du_idx).push_ul_pdu(ul_rrc_msg_transfer);

    // Wait for DL RRC Message Transfer (containing NAS Registration Accept)
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu),
                              "Failed to receive DL RRC Message, containing NAS Registration Accept");
    report_fatal_error_if_not(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu),
                              "Invalid DL RRC Message Transfer");

    // Wait for Initial Context Setup Response
    report_fatal_error_if_not(this->wait_for_ngap_tx_pdu(ngap_pdu), "Failed to receive Initial Context Setup Response");
    report_fatal_error_if_not(test_helpers::is_valid_initial_context_setup_response(ngap_pdu),
                              "Invalid init ctxt setup");
    return true;
  }

  [[nodiscard]] bool send_ue_capability_info_and_handle_pdu_session_resource_setup_request()
  {
    // Inject UL RRC Message Transfer (containing UE Capability Info)
    get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
        du_ue_id,
        ue_ctx->cu_ue_id.value(),
        srb_id_t::srb1,
        make_byte_buffer(
            "00044c821930680ce811d1968097e360e1480005824c5c00060fc2c00637fe002e00131401a0000000880058d006007"
            "a071e439f0000240400e0300000000100186c0000700809df000000000000030368000800004b2ca000a07143c001c0"
            "03c000000100200409028098a8660c")
            .value()));

    // Wait for E1AP Bearer Context Setup Request
    report_fatal_error_if_not(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu),
                              "Failed to receive E1AP Bearer Context Setup Request");

    cu_cp_e1ap_id =
        int_to_gnb_cu_cp_ue_e1ap_id(e1ap_pdu.pdu.init_msg().value.bearer_context_setup_request()->gnb_cu_cp_ue_e1ap_id);
    cu_up_e1ap_id = int_to_gnb_cu_up_ue_e1ap_id(0);

    // Inject Bearer Context Setup Response and wait for F1AP UE Context Modification Request.
    get_cu_up(0).push_tx_pdu(generate_bearer_context_setup_response(cu_cp_e1ap_id, cu_up_e1ap_id));
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu),
                              "Failed to receive F1AP UE Context Modification Request");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_modification_request(f1ap_pdu),
                              "Invalid UE Context Modification");

    // Inject UE Context Modification Response and wait for Bearer Context Modification to be sent to CU-UP.
    get_du(du_idx).push_ul_pdu(
        test_helpers::generate_ue_context_modification_response(du_ue_id, ue_ctx->cu_ue_id.value(), crnti));
    report_fatal_error_if_not(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu),
                              "Failed to receive E1AP Bearer Context Modification");

    // Inject E1AP Bearer Context Modification Response and wait for DL RRC Message (containing RRC Reconfiguration)
    get_cu_up(0).push_tx_pdu(generate_bearer_context_modification_response(
        cu_cp_e1ap_id, cu_up_e1ap_id, {}, {{uint_to_pdu_session_id(1), drb_id_t::drb1}}));
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu),
                              "Failed to receive F1AP DL RRC Message (containing RRC Reconfiguration)");
    report_fatal_error_if_not(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu),
                              "Invalid DL RRC Message Transfer");

    // Make sure RRC Reconfiguration contains NAS PDU
    const byte_buffer& rrc_container = test_helpers::get_rrc_container(f1ap_pdu);
    report_fatal_error_if_not(
        test_helpers::is_valid_rrc_reconfiguration(test_helpers::extract_dl_dcch_msg(rrc_container),
                                                   true,
                                                   std::vector<srb_id_t>{srb_id_t::srb2},
                                                   std::vector<drb_id_t>{drb_id_t::drb1}),
        "Invalid RRC Reconfiguration");
    return true;
  }

  [[nodiscard]] bool send_rrc_reconfiguration_complete_and_await_initial_context_setup_response()
  {
    // Inject UL RRC Message Transfer (containing RRC Reconfiguration Complete)
    f1ap_message ul_rrc_msg_transfer = test_helpers::generate_ul_rrc_message_transfer(
        du_ue_id, ue_ctx->cu_ue_id.value(), srb_id_t::srb1, generate_rrc_reconfiguration_complete_pdu(3, 5));
    get_du(du_idx).push_ul_pdu(ul_rrc_msg_transfer);

    // Wait for Initial Context Setup Response
    report_fatal_error_if_not(this->wait_for_ngap_tx_pdu(ngap_pdu), "Failed to receive Initial Context Setup Response");
    report_fatal_error_if_not(test_helpers::is_valid_initial_context_setup_response(ngap_pdu),
                              "Invalid init ctxt setup");
    return true;
  }

  [[nodiscard]] bool await_initial_context_setup_failure()
  {
    // Wait for NGAP Initial Context Setup Failure
    report_fatal_error_if_not(this->wait_for_ngap_tx_pdu(ngap_pdu), "Failed to receive Initial Context Setup Failure");
    report_fatal_error_if_not(test_helpers::is_valid_initial_context_setup_failure(ngap_pdu),
                              "Invalid Initial Context Setup Failure");
    return true;
  }

  [[nodiscard]] bool await_ue_capability_info_indication()
  {
    // Wait for UE Capability Info Indication
    report_fatal_error_if_not(this->wait_for_ngap_tx_pdu(ngap_pdu),
                              "Failed to receive UE Radio Capability Info Indication");
    report_fatal_error_if_not(test_helpers::is_valid_ue_radio_capability_info_indication(ngap_pdu),
                              "Invalid UE Radio Capability Info Indication");
    return true;
  }

  [[nodiscard]] bool await_ue_context_release_request()
  {
    // Wait for UE Context Release Request
    report_fatal_error_if_not(this->wait_for_ngap_tx_pdu(ngap_pdu), "Failed to receive UE Context Release Request");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_release_request(ngap_pdu),
                              "Invalid UE Context Release Request");
    return true;
  }

  unsigned du_idx    = 0;
  unsigned cu_up_idx = 0;

  gnb_du_ue_f1ap_id_t    du_ue_id = int_to_gnb_du_ue_f1ap_id(0);
  rnti_t                 crnti    = to_rnti(0x4601);
  gnb_cu_cp_ue_e1ap_id_t cu_cp_e1ap_id;
  gnb_cu_up_ue_e1ap_id_t cu_up_e1ap_id;

  const ue_context* ue_ctx = nullptr;

  ngap_message ngap_pdu;
  f1ap_message f1ap_pdu;
  e1ap_message e1ap_pdu;
};

TEST_F(cu_cp_initial_context_setup_test, when_ue_context_setup_fails_then_initial_context_setup_fails)
{
  // Inject Initial Context Setup Request
  ASSERT_TRUE(send_initial_context_setup_request());

  // Inject UE Context Setup Failure
  f1ap_message ue_ctxt_setup_failure =
      test_helpers::generate_ue_context_setup_failure(find_ue_context(du_idx, du_ue_id)->cu_ue_id.value(), du_ue_id);
  get_du(du_idx).push_ul_pdu(ue_ctxt_setup_failure);

  // Wait for NGAP Initial Context Setup Failure
  ASSERT_TRUE(await_initial_context_setup_failure());
}

TEST_F(cu_cp_initial_context_setup_test, when_security_mode_command_fails_then_initial_context_setup_fails)
{
  // Inject Initial Context Setup Request
  ASSERT_TRUE(send_initial_context_setup_request());

  // Wait for F1AP UE Context Setup Request (containing Security Mode Command) and inject UE Context Setup Response
  ASSERT_TRUE(send_ue_context_setup_request_and_await_response());

  // Inject Security Mode Failure
  f1ap_message ul_rrc_msg_transfer = test_helpers::generate_ul_rrc_message_transfer(
      du_ue_id, ue_ctx->cu_ue_id.value(), srb_id_t::srb1, make_byte_buffer("0003320000000000").value());
  get_du(du_idx).push_ul_pdu(ul_rrc_msg_transfer);

  // Wait for NGAP Initial Context Setup Failure
  ASSERT_TRUE(await_initial_context_setup_failure());
}

TEST_F(cu_cp_initial_context_setup_test, when_ue_capability_enquiry_fails_then_initial_context_setup_fails)
{
  // Inject Initial Context Setup Request
  ASSERT_TRUE(send_initial_context_setup_request());

  // Wait for F1AP UE Context Setup Request (containing Security Mode Command) and inject UE Context Setup Response
  ASSERT_TRUE(send_ue_context_setup_request_and_await_response());

  // Inject Security Mode Complete and await UE Capability Enquiry
  ASSERT_TRUE(send_security_mode_complete_and_await_ue_capability_enquiry());

  // Fail UE Capability Enquiry (UE doesn't respond)
  ASSERT_FALSE(tick_until(this->get_cu_cp_cfg().rrc.rrc_procedure_guard_time_ms, [&]() { return false; }, false));

  // Wait for NGAP Initial Context Setup Failure
  ASSERT_TRUE(await_initial_context_setup_failure());
}

TEST_F(cu_cp_initial_context_setup_test, when_security_mode_complete_with_zero_mac_i_then_failure_expected)
{
  // Inject Initial Context Setup Request
  ASSERT_TRUE(send_initial_context_setup_request());

  // Wait for F1AP UE Context Setup Request (containing Security Mode Command) and inject UE Context Setup Response
  ASSERT_TRUE(send_ue_context_setup_request_and_await_response());

  // Inject corrupted Security Mode Complete with zero MAC-I
  ASSERT_TRUE(send_security_mode_complete_zero_mac_i());

  // The zero MAC-I PDU is rejected by RRC and cancels the transaction immediately. No need to wait for a timeout.

  // Wait for NGAP Initial Context Setup Failure
  ASSERT_TRUE(await_initial_context_setup_failure());
}

TEST_F(cu_cp_initial_context_setup_test,
       when_security_mode_command_is_answered_with_another_message_then_initial_context_setup_fails)
{
  // Inject Initial Context Setup Request
  ASSERT_TRUE(send_initial_context_setup_request());

  // Wait for F1AP UE Context Setup Request (containing Security Mode Command) and inject UE Context Setup Response
  ASSERT_TRUE(send_ue_context_setup_request_and_await_response());

  // Inject an unprotected RRC Reconfiguration Complete in place of the Security Mode Complete
  ASSERT_TRUE(send_rrc_reconfiguration_complete_zero_mac_i());

  // Wait for NGAP Initial Context Setup Failure
  ASSERT_TRUE(await_initial_context_setup_failure());
}

TEST_F(cu_cp_initial_context_setup_test,
       when_pdu_without_integrity_protection_is_held_across_security_activation_then_ue_is_released)
{
  // Before the Security Mode Command, SRB1 accepts PDUs with a zero MAC-I. Inject an unprotected UE Capability
  // Information with a PDCP SN ahead of the next expected one, so that PDCP holds it until the gap is filled.
  get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
      du_ue_id,
      ue_ctx->cu_ue_id.value(),
      srb_id_t::srb1,
      4,
      test_helpers::pack_ul_dcch_msg(test_helpers::create_ue_capability_info(2))));

  // Inject Initial Context Setup Request
  ASSERT_TRUE(send_initial_context_setup_request());

  // Wait for F1AP UE Context Setup Request (containing Security Mode Command) and inject UE Context Setup Response
  ASSERT_TRUE(send_ue_context_setup_request_and_await_response());

  // Inject Security Mode Complete. PDCP delivers it together with the held PDU.
  get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
      du_ue_id, ue_ctx->cu_ue_id.value(), srb_id_t::srb1, generate_rrc_security_mode_complete_pdu()));

  // The held PDU is not accepted as the answer to the UE Capability Enquiry, and the UE release is requested. The
  // UE Capability Enquiry is not answered, so the Initial Context Setup fails.
  ASSERT_FALSE(tick_until(this->get_cu_cp_cfg().rrc.rrc_procedure_guard_time_ms, [&]() { return false; }, false));
  ASSERT_TRUE(await_initial_context_setup_failure());

  // The release of the UE is requested from the AMF because of the held PDU. A failed UE Capability Enquiry alone
  // requests it with a radio network cause instead.
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "UE Context Release Request expected";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_request(ngap_pdu));
  const asn1::ngap::cause_c& cause = ngap_pdu.pdu.init_msg().value.ue_context_release_request()->cause;
  ASSERT_EQ(cause.type().value, asn1::ngap::cause_c::types_opts::protocol);
}

TEST_F(cu_cp_initial_context_setup_test, when_security_mode_complete_with_bad_mac_i_then_failure_expected)
{
  // Inject Initial Context Setup Request
  ASSERT_TRUE(send_initial_context_setup_request());

  // Wait for F1AP UE Context Setup Request (containing Security Mode Command) and inject UE Context Setup Response
  ASSERT_TRUE(send_ue_context_setup_request_and_await_response());

  // Inject corrupted Security Mode Complete with bad MAC-I
  ASSERT_TRUE(send_security_mode_complete_bad_mac_i());

  // The bad MAC-I PDU is dropped by PDCP. Wait for procedure timeout.

  // Fail the procedure
  ASSERT_FALSE(tick_until(this->get_cu_cp_cfg().rrc.rrc_procedure_guard_time_ms, [&]() { return false; }, false));

  // Wait for NGAP Initial Context Setup Failure
  ASSERT_TRUE(await_initial_context_setup_failure());
}

TEST_F(cu_cp_initial_context_setup_test, when_ue_capability_enquiry_successful_then_initial_context_setup_succeeds)
{
  // Inject Initial Context Setup Request
  ASSERT_TRUE(send_initial_context_setup_request());

  // Wait for F1AP UE Context Setup Request (containing Security Mode Command) and inject UE Context Setup Response
  ASSERT_TRUE(send_ue_context_setup_request_and_await_response());

  // Inject Security Mode Complete and await UE Capability Enquiry
  ASSERT_TRUE(send_security_mode_complete_and_await_ue_capability_enquiry());

  // Inject UE Capability Info and await DL RRC Message (Registration Accept) and Initial Context Setup Response
  ASSERT_TRUE(send_ue_capability_info_and_await_registration_accept_and_initial_context_setup_response());

  // Wait for UE Capability Info Indication
  ASSERT_TRUE(await_ue_capability_info_indication());
}

TEST_F(cu_cp_initial_context_setup_test,
       when_initial_context_setup_contains_valid_pdu_sessions_to_setup_then_initial_context_setup_succeeds)
{
  // Inject Initial Context Setup Request
  ASSERT_TRUE(send_initial_context_setup_request(true));

  // Wait for F1AP UE Context Setup Request (containing Security Mode Command) and inject UE Context Setup Response
  ASSERT_TRUE(send_ue_context_setup_request_and_await_response());

  // Inject Security Mode Complete and await UE Capability Enquiry
  ASSERT_TRUE(send_security_mode_complete_and_await_ue_capability_enquiry());

  // Inject UE Capability Info and handle PDU Session Resource Setup List Context Request
  ASSERT_TRUE(send_ue_capability_info_and_handle_pdu_session_resource_setup_request());

  // Inject RRC Reconfiguration Complete and await Initial Context Setup Response
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_initial_context_setup_response());

  // Wait for UE Capability Info Indication
  ASSERT_TRUE(await_ue_capability_info_indication());
}

TEST_F(cu_cp_initial_context_setup_test,
       when_initial_context_setup_contains_ue_capabilities_then_initial_context_setup_succeeds)
{
  // Inject Initial Context Setup Request with UE capabilities
  ASSERT_TRUE(send_initial_context_setup_request(false, true));

  // Wait for F1AP UE Context Setup Request (containing Security Mode Command) and inject UE Context Setup Response
  ASSERT_TRUE(send_ue_context_setup_request_and_await_response());

  // Inject Security Mode Complete and await DL RRC Message (Registration Accept) and Initial Context Setup Response
  ASSERT_TRUE(send_security_mode_complete_and_await_registration_accept_and_initial_context_setup_response());
}

/// Fixture where a neighbour cell of the serving cell carries a CHO conditional trigger report config
/// alongside the regular event-triggered one.
class cu_cp_initial_context_setup_with_cho_trigger_test : public cu_cp_initial_context_setup_test
{
public:
  cu_cp_initial_context_setup_with_cho_trigger_test() : cu_cp_initial_context_setup_test(make_params())
  {
    OCUDU_TEST_REQUIREMENTS("MVP-FUNC-MOB-15");
  }

private:
  static cu_cp_test_env_params make_params()
  {
    cu_cp_test_env_params env_params;
    env_params.add_cho_cond_trigger = true;
    return env_params;
  }
};

TEST_F(cu_cp_initial_context_setup_with_cho_trigger_test,
       when_initial_context_setup_completes_then_rrc_reconfiguration_meas_config_is_self_consistent)
{
  // Drive the initial context setup up to the first RRC Reconfiguration sent to the UE.
  ASSERT_TRUE(send_initial_context_setup_request(true));
  ASSERT_TRUE(send_ue_context_setup_request_and_await_response());
  ASSERT_TRUE(send_security_mode_complete_and_await_ue_capability_enquiry());
  ASSERT_TRUE(send_ue_capability_info_and_handle_pdu_session_resource_setup_request());

  // f1ap_pdu now holds the DL RRC Message Transfer carrying that RRC Reconfiguration.
  const byte_buffer rrc_container = test_helpers::extract_dl_dcch_msg(test_helpers::get_rrc_container(f1ap_pdu));
  asn1::cbit_ref    bref{rrc_container};
  asn1::rrc_nr::dl_dcch_msg_s dl_dcch_msg;
  ASSERT_EQ(asn1::unpack(dl_dcch_msg, bref), asn1::OCUDUASN_SUCCESS);

  const auto& recfg = dl_dcch_msg.msg.c1().rrc_recfg().crit_exts.rrc_recfg();
  ASSERT_TRUE(recfg.meas_cfg_present) << "RRC Reconfiguration is expected to carry a measConfig";
  ASSERT_NE(recfg.meas_cfg.report_cfg_to_add_mod_list.size(), 0);

  // A conditional trigger is only evaluated through a conditionalReconfiguration, which this message does not
  // set up, so none of its report configs may be one.
  std::set<uint8_t> configured_report_cfg_ids;
  for (const auto& report_cfg : recfg.meas_cfg.report_cfg_to_add_mod_list) {
    ASSERT_EQ(report_cfg.report_cfg.type().value,
              asn1::rrc_nr::report_cfg_to_add_mod_s::report_cfg_c_::types_opts::report_cfg_nr);
    EXPECT_NE(report_cfg.report_cfg.report_cfg_nr().report_type.type().value,
              asn1::rrc_nr::report_cfg_nr_s::report_type_c_::types_opts::cond_trigger_cfg_r16)
        << "reportConfigId=" << static_cast<unsigned>(report_cfg.report_cfg_id) << " is a condTriggerConfig";
    configured_report_cfg_ids.insert(report_cfg.report_cfg_id);
  }

  // Dropping a report config must not leave the measId that points at it behind (TS 38.331 Sec. 5.5.2.1).
  for (const auto& meas_id : recfg.meas_cfg.meas_id_to_add_mod_list) {
    EXPECT_NE(configured_report_cfg_ids.find(meas_id.report_cfg_id), configured_report_cfg_ids.end())
        << "measId=" << static_cast<unsigned>(meas_id.meas_id)
        << " refers to reportConfigId=" << static_cast<unsigned>(meas_id.report_cfg_id)
        << ", which is not in reportConfigToAddModList";
  }
}

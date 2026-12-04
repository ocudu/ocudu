// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "cu_cp_test_environment.h"
#include "tests/test_doubles/e1ap/e1ap_cu_cp_test_messages.h"
#include "tests/test_doubles/e1ap/e1ap_test_message_validators.h"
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
#include "ocudu/ran/cu_types.h"
#include <gtest/gtest.h>
#include <optional>

using namespace ocudu;
using namespace ocucp;

class cu_cp_pdu_session_resource_release_test : public cu_cp_test_environment, public ::testing::Test
{
public:
  cu_cp_pdu_session_resource_release_test() : cu_cp_test_environment(cu_cp_test_env_params{})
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
    EXPECT_TRUE(attach_ue(du_idx, cu_up_idx, du_ue_id, crnti, amf_ue_id, cu_up_e1ap_id, psi, drb_id_t::drb1, qfi));
    ue_ctx = this->find_ue_context(du_idx, du_ue_id);

    EXPECT_NE(ue_ctx, nullptr);
  }

  unsigned du_idx    = 0;
  unsigned cu_up_idx = 0;

  gnb_du_ue_f1ap_id_t    du_ue_id      = gnb_du_ue_f1ap_id_t::min;
  rnti_t                 crnti         = to_rnti(0x4601);
  amf_ue_id_t            amf_ue_id     = amf_ue_id_t::min;
  gnb_cu_up_ue_e1ap_id_t cu_up_e1ap_id = gnb_cu_up_ue_e1ap_id_t::min;

  const ue_context* ue_ctx = nullptr;

  pdu_session_id_t psi  = uint_to_pdu_session_id(1);
  pdu_session_id_t psi2 = uint_to_pdu_session_id(2);
  pdu_session_id_t psi3 = uint_to_pdu_session_id(3);
  qos_flow_id_t    qfi  = uint_to_qos_flow_id(1);

  ngap_message ngap_pdu;
  f1ap_message f1ap_pdu;
  e1ap_message e1ap_pdu;

  [[nodiscard]] bool setup_second_pdu_session()
  {
    return setup_additional_pdu_session(psi2, uint_to_qos_flow_id(2), drb_id_t::drb2, 0, 8);
  }

  [[nodiscard]] bool setup_additional_pdu_session(pdu_session_id_t pdu_session_id,
                                                  qos_flow_id_t    qos_flow_id,
                                                  drb_id_t         drb_id,
                                                  unsigned         rrc_recfg_transaction_id,
                                                  uint8_t          rrc_recfg_count)
  {
    report_fatal_error_if_not(not this->get_amf().try_pop_rx_pdu(ngap_pdu),
                              "there are still NGAP messages to pop from AMF");
    report_fatal_error_if_not(not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu),
                              "there are still F1AP DL messages to pop from DU");
    report_fatal_error_if_not(not this->get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu),
                              "there are still E1AP messages to pop from CU-UP");

    // Inject NGAP PDU Session Resource Setup Request and await Bearer Context Modification Request
    get_amf().push_tx_pdu(generate_valid_pdu_session_resource_setup_request_message(
        ue_ctx->amf_ue_id.value(),
        ue_ctx->ran_ue_id.value(),
        {{pdu_session_id, {pdu_session_type_t::ipv4, {{qos_flow_id, 7}}}}}));
    report_fatal_error_if_not(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu),
                              "Failed to receive Bearer Context Modification Request");
    report_fatal_error_if_not(test_helpers::is_valid_bearer_context_modification_request(e1ap_pdu),
                              "Invalid Bearer Context Modification Request");

    // Inject Bearer Context Modification Response and await UE Context Modification Request
    get_cu_up(cu_up_idx).push_tx_pdu(generate_bearer_context_modification_response(
        ue_ctx->cu_cp_e1ap_id.value(), cu_up_e1ap_id, {{pdu_session_id, drb_test_params{drb_id, qos_flow_id}}}, {}));
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu),
                              "Failed to receive UE Context Modification Request");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_modification_request(f1ap_pdu),
                              "Invalid UE Context Modification Request");

    // Inject UE Context Modification Response and await Bearer Context Modification Request
    if (!cu_cp_test_environment::send_ue_context_modification_response_and_await_bearer_context_modification_request(
            du_idx, cu_up_idx, du_ue_id, crnti)) {
      return false;
    }

    // Inject Bearer Context Modification Response and await DL RRC Message Transfer containing RRC Reconfiguration
    get_cu_up(cu_up_idx).push_tx_pdu(generate_bearer_context_modification_response(
        ue_ctx->cu_cp_e1ap_id.value(), ue_ctx->cu_up_e1ap_id.value(), {}, {{pdu_session_id, drb_id}}));
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu),
                              "Failed to receive F1AP DL RRC Message (containing RRC Reconfiguration)");
    report_fatal_error_if_not(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu),
                              "Invalid DL RRC Message Transfer");
    {
      const byte_buffer& rrc_container = test_helpers::get_rrc_container(f1ap_pdu);
      report_fatal_error_if_not(
          test_helpers::is_valid_rrc_reconfiguration(test_helpers::extract_dl_dcch_msg(rrc_container),
                                                     true,
                                                     std::vector<srb_id_t>{},
                                                     std::vector<drb_id_t>{drb_id}),
          "Invalid RRC Reconfiguration");
    }

    // Inject RRC Reconfiguration Complete and await successful PDU Session Resource Setup Response
    get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
        du_ue_id,
        ue_ctx->cu_ue_id.value(),
        srb_id_t::srb1,
        generate_rrc_reconfiguration_complete_pdu(rrc_recfg_transaction_id, rrc_recfg_count)));
    report_fatal_error_if_not(this->wait_for_ngap_tx_pdu(ngap_pdu),
                              "Failed to receive PDU Session Resource Setup Response");
    report_fatal_error_if_not(test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu),
                              "Invalid PDU Session Resource Setup Response");
    report_fatal_error_if_not(
        test_helpers::is_expected_pdu_session_resource_setup_response(ngap_pdu, {pdu_session_id}, {}),
        "Unsuccessful PDU Session Resource Setup Response");
    return true;
  }

  [[nodiscard]] bool send_pdu_session_release_command_and_await_bearer_context_modification_request()
  {
    report_fatal_error_if_not(not this->get_amf().try_pop_rx_pdu(ngap_pdu),
                              "there are still NGAP messages to pop from AMF");
    report_fatal_error_if_not(not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu),
                              "there are still F1AP DL messages to pop from DU");
    report_fatal_error_if_not(not this->get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu),
                              "there are still E1AP messages to pop from CU-UP");

    // Inject Bearer Context Setup Response and wait for UE Context Modification Request
    get_amf().push_tx_pdu(
        generate_valid_pdu_session_resource_release_command(amf_ue_id, ue_ctx->ran_ue_id.value(), psi));
    report_fatal_error_if_not(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu),
                              "Failed to receive Bearer Context Modification Request");
    report_fatal_error_if_not(test_helpers::is_valid_bearer_context_modification_request(e1ap_pdu),
                              "Invalid Bearer Context Modification Request");
    return true;
  }

  [[nodiscard]] bool send_pdu_session_release_command_and_await_bearer_context_release_command()
  {
    report_fatal_error_if_not(not this->get_amf().try_pop_rx_pdu(ngap_pdu),
                              "there are still NGAP messages to pop from AMF");
    report_fatal_error_if_not(not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu),
                              "there are still F1AP DL messages to pop from DU");
    report_fatal_error_if_not(not this->get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu),
                              "there are still E1AP messages to pop from CU-UP");

    // Inject Bearer Context Setup Response and wait for UE Context Release Command
    get_amf().push_tx_pdu(
        generate_valid_pdu_session_resource_release_command(amf_ue_id, ue_ctx->ran_ue_id.value(), psi));
    report_fatal_error_if_not(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu),
                              "Failed to receive Bearer Context Release Command");
    report_fatal_error_if_not(test_helpers::is_valid_bearer_context_release_command(e1ap_pdu),
                              "Invalid Bearer Context Release Command");
    return true;
  }

  [[nodiscard]] bool send_pdu_session_release_command_and_await_bearer_context_modification_request(
      const std::vector<pdu_session_id_t>& pdu_session_ids)
  {
    report_fatal_error_if_not(not this->get_amf().try_pop_rx_pdu(ngap_pdu),
                              "there are still NGAP messages to pop from AMF");
    report_fatal_error_if_not(not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu),
                              "there are still F1AP DL messages to pop from DU");
    report_fatal_error_if_not(not this->get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu),
                              "there are still E1AP messages to pop from CU-UP");

    // Inject PDU Session Resource Release Command and wait for Bearer Context Modification Request
    get_amf().push_tx_pdu(
        generate_valid_pdu_session_resource_release_command(amf_ue_id, ue_ctx->ran_ue_id.value(), pdu_session_ids));
    report_fatal_error_if_not(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu),
                              "Failed to receive Bearer Context Modification Request");
    report_fatal_error_if_not(test_helpers::is_valid_bearer_context_modification_request(e1ap_pdu),
                              "Invalid Bearer Context Modification Request");
    return true;
  }

  [[nodiscard]] bool
  send_pdu_session_release_command_with_duplicate_pdu_session_id_and_await_bearer_context_release_command()
  {
    report_fatal_error_if_not(not this->get_amf().try_pop_rx_pdu(ngap_pdu),
                              "there are still NGAP messages to pop from AMF");
    report_fatal_error_if_not(not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu),
                              "there are still F1AP DL messages to pop from DU");
    report_fatal_error_if_not(not this->get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu),
                              "there are still E1AP messages to pop from CU-UP");

    // Inject PDU Session Resource Release Command listing the same PDU Session ID twice and wait for Bearer Context
    // Release Command
    get_amf().push_tx_pdu(generate_pdu_session_resource_release_command_with_duplicate_pdu_session_id(
        amf_ue_id, ue_ctx->ran_ue_id.value(), psi));
    report_fatal_error_if_not(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu),
                              "Failed to receive Bearer Context Release Command");
    report_fatal_error_if_not(test_helpers::is_valid_bearer_context_release_command(e1ap_pdu),
                              "Invalid Bearer Context Release Command");
    return true;
  }

  [[nodiscard]] bool send_bearer_context_modification_failure_and_await_ue_context_modification_request()
  {
    // Inject Bearer Context Modification Failure and wait for UE Context Modification Request
    get_cu_up(cu_up_idx).push_tx_pdu(
        generate_bearer_context_modification_failure(ue_ctx->cu_cp_e1ap_id.value(), ue_ctx->cu_up_e1ap_id.value()));
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu),
                              "Failed to receive UE Context Modification Request");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_modification_request(f1ap_pdu),
                              "Invalid UE Context Modification Request");
    return true;
  }

  [[nodiscard]] bool send_bearer_context_modification_response_and_await_ue_context_modification_request()
  {
    // Inject Bearer Context Modification Response and wait for UE Context Modification Request
    get_cu_up(cu_up_idx).push_tx_pdu(
        generate_bearer_context_modification_response(ue_ctx->cu_cp_e1ap_id.value(), ue_ctx->cu_up_e1ap_id.value()));
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu),
                              "Failed to receive UE Context Modification Request");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_modification_request(f1ap_pdu),
                              "Invalid UE Context Modification Request");
    return true;
  }

  [[nodiscard]] bool send_bearer_context_release_complete_and_await_ue_context_modification_request()
  {
    // Inject Bearer Context Release Complete and wait for UE Context Modification Request
    get_cu_up(cu_up_idx).push_tx_pdu(
        generate_bearer_context_release_complete(ue_ctx->cu_cp_e1ap_id.value(), ue_ctx->cu_up_e1ap_id.value()));
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu),
                              "Failed to receive UE Context Modification Request");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_modification_request(f1ap_pdu),
                              "Invalid UE Context Modification Request");
    return true;
  }

  [[nodiscard]] bool send_ue_context_modification_response_and_await_rrc_reconfiguration()
  {
    // Inject UE Context Modification Response and wait for DL RRC Message (containing RRC Reconfiguration)
    get_du(du_idx).push_ul_pdu(
        test_helpers::generate_ue_context_modification_response(du_ue_id, ue_ctx->cu_ue_id.value(), crnti));
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu),
                              "Failed to receive F1AP DL RRC Message (containing RRC Reconfiguration)");
    report_fatal_error_if_not(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu),
                              "Invalid DL RRC Message Transfer");
    {
      const byte_buffer& rrc_container = test_helpers::get_rrc_container(f1ap_pdu);
      report_fatal_error_if_not(
          test_helpers::is_valid_rrc_reconfiguration(test_helpers::extract_dl_dcch_msg(rrc_container), {}, {}),
          "Invalid RRC Reconfiguration");
    }
    return true;
  }

  [[nodiscard]] bool send_ue_context_modification_failure_and_await_rrc_reconfiguration()
  {
    // Inject UE Context Modification Failure and wait for DL RRC Message (containing RRC Reconfiguration)
    get_du(du_idx).push_ul_pdu(
        test_helpers::generate_ue_context_modification_failure(ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value()));
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu),
                              "Failed to receive F1AP DL RRC Message (containing RRC Reconfiguration)");
    report_fatal_error_if_not(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu),
                              "Invalid DL RRC Message Transfer");
    {
      const byte_buffer& rrc_container = test_helpers::get_rrc_container(f1ap_pdu);
      report_fatal_error_if_not(
          test_helpers::is_valid_rrc_reconfiguration(test_helpers::extract_dl_dcch_msg(rrc_container), {}, {}),
          "Invalid RRC Reconfiguration");
    }
    return true;
  }

  [[nodiscard]] bool
  send_rrc_reconfiguration_complete_and_await_pdu_session_release_response(unsigned rrc_recfg_transaction_id = 1,
                                                                           uint8_t  rrc_recfg_count          = 9)
  {
    // Inject UL RRC Message (containing RRC Reconfiguration Complete) and wait for PDU Session Resource Release
    // Response
    get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
        du_ue_id,
        ue_ctx->cu_ue_id.value(),
        srb_id_t::srb1,
        generate_rrc_reconfiguration_complete_pdu(rrc_recfg_transaction_id, rrc_recfg_count)));
    report_fatal_error_if_not(this->wait_for_ngap_tx_pdu(ngap_pdu, std::chrono::milliseconds(10000)),
                              "Failed to receive PDU Session Resource Release Response");
    report_fatal_error_if_not(test_helpers::is_valid_pdu_session_resource_release_response(ngap_pdu),
                              "Invalid PDU Session Resource Release Response");
    return true;
  }
};

TEST_F(cu_cp_pdu_session_resource_release_test, when_bearer_context_modification_failure_received_then_release_succeeds)
{
  // Add second PDU session
  ASSERT_TRUE(setup_second_pdu_session());

  // Inject NGAP PDU Session Resource Release Command and await Bearer Context Modification Request
  ASSERT_TRUE(send_pdu_session_release_command_and_await_bearer_context_modification_request());

  // Inject Bearer Context Modification Failure and await UE Context Modification Request
  ASSERT_TRUE(send_bearer_context_modification_failure_and_await_ue_context_modification_request());

  // Inject UE Context Modification Response and await RRC Reconfiguration
  ASSERT_TRUE(send_ue_context_modification_response_and_await_rrc_reconfiguration());

  // Inject RRC Reconfiguration Complete and await PDU Session Resource Release Response
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_pdu_session_release_response());
}

TEST_F(cu_cp_pdu_session_resource_release_test, when_ue_context_modification_failure_received_then_release_succeeds)
{
  // Add second PDU session
  ASSERT_TRUE(setup_second_pdu_session());

  // Inject NGAP PDU Session Resource Release Command and await Bearer Context Modification Request
  ASSERT_TRUE(send_pdu_session_release_command_and_await_bearer_context_modification_request());

  // Inject Bearer Context Modification Response and await UE Context Modification Request
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_ue_context_modification_request());

  // Inject UE Context Modification Failure and await RRC Reconfiguration
  ASSERT_TRUE(send_ue_context_modification_failure_and_await_rrc_reconfiguration());

  // Inject RRC Reconfiguration Complete and await PDU Session Resource Release Response
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_pdu_session_release_response());
}

TEST_F(cu_cp_pdu_session_resource_release_test, when_all_sub_actions_succeed_then_release_succeeds)
{
  // Add second PDU session
  ASSERT_TRUE(setup_second_pdu_session());

  // Inject NGAP PDU Session Resource Release Command and await Bearer Context Modification Request
  ASSERT_TRUE(send_pdu_session_release_command_and_await_bearer_context_modification_request());

  // Inject Bearer Context Modification Response and await UE Context Modification Request
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_ue_context_modification_request());

  // Inject UE Context Modification Response and await RRC Reconfiguration
  ASSERT_TRUE(send_ue_context_modification_response_and_await_rrc_reconfiguration());

  // Inject RRC Reconfiguration Complete and await PDU Session Resource Release Response
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_pdu_session_release_response());
}

TEST_F(cu_cp_pdu_session_resource_release_test, when_only_pdu_session_released_then_bearer_context_release_command_sent)
{
  // Inject NGAP PDU Session Resource Release Command and await Bearer Context Release Command
  ASSERT_TRUE(send_pdu_session_release_command_and_await_bearer_context_release_command());

  // Inject Bearer Context Release Complete and await UE Context Modification Request
  ASSERT_TRUE(send_bearer_context_release_complete_and_await_ue_context_modification_request());

  // Inject UE Context Modification Response and await RRC Reconfiguration
  ASSERT_TRUE(send_ue_context_modification_response_and_await_rrc_reconfiguration());

  // Inject RRC Reconfiguration Complete and await PDU Session Resource Release Response
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_pdu_session_release_response(0, 8));
}

TEST_F(cu_cp_pdu_session_resource_release_test, when_cu_up_is_removed_before_du_then_ue_without_bearers_is_removed)
{
  // Releasing the only PDU session removes the bearer context, but the UE stays assigned to the CU-UP.
  ASSERT_TRUE(send_pdu_session_release_command_and_await_bearer_context_release_command());
  ASSERT_TRUE(send_bearer_context_release_complete_and_await_ue_context_modification_request());
  ASSERT_TRUE(send_ue_context_modification_response_and_await_rrc_reconfiguration());
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_pdu_session_release_response(0, 8));

  // The CU-UP goes away first, so the UE outlives its CU-UP.
  ASSERT_TRUE(drop_cu_up_connection(cu_up_idx));
  ASSERT_TRUE(drop_du_connection(du_idx));

  // The loss of the DU removes the UE.
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu, std::chrono::milliseconds{1000}));
  ASSERT_TRUE(test_helpers::is_valid_ng_reset(ngap_pdu));
  ASSERT_TRUE(tick_until(std::chrono::milliseconds{1000},
                         [&]() { return get_cu_cp().get_metrics_handler().request_metrics_report().ues.empty(); }));
}

TEST_F(cu_cp_pdu_session_resource_release_test,
       when_cu_up_of_ue_without_bearers_is_removed_then_pdu_session_setup_fails_without_cu_up)
{
  // Releasing the only PDU session removes the bearer context, but the UE stays assigned to the CU-UP.
  ASSERT_TRUE(send_pdu_session_release_command_and_await_bearer_context_release_command());
  ASSERT_TRUE(send_bearer_context_release_complete_and_await_ue_context_modification_request());
  ASSERT_TRUE(send_ue_context_modification_response_and_await_rrc_reconfiguration());
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_pdu_session_release_response(0, 8));

  // The CU-UP goes away. The UE stays connected.
  ASSERT_TRUE(drop_cu_up_connection(cu_up_idx));

  // A new PDU session finds no CU-UP to serve it, and fails.
  get_amf().push_tx_pdu(generate_valid_pdu_session_resource_setup_request_message(
      ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi, {pdu_session_type_t::ipv4, {{qfi, 9}}}}}));
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_expected_pdu_session_resource_setup_response(ngap_pdu, {}, {psi}));
}

TEST_F(cu_cp_pdu_session_resource_release_test,
       when_cu_up_of_ue_without_bearers_is_removed_then_ue_context_release_command_releases_ue_at_du)
{
  // Releasing the only PDU session removes the bearer context, but the UE stays assigned to the CU-UP.
  ASSERT_TRUE(send_pdu_session_release_command_and_await_bearer_context_release_command());
  ASSERT_TRUE(send_bearer_context_release_complete_and_await_ue_context_modification_request());
  ASSERT_TRUE(send_ue_context_modification_response_and_await_rrc_reconfiguration());
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_pdu_session_release_response(0, 8));

  // The CU-UP goes away. The UE stays connected.
  ASSERT_TRUE(drop_cu_up_connection(cu_up_idx));

  // The AMF releases the UE, which has no bearer context left to release.
  get_amf().push_tx_pdu(generate_valid_ue_context_release_command_with_amf_ue_ngap_id(ue_ctx->amf_ue_id.value()));
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "Failed to receive F1AP UE Context Release Command";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_command(f1ap_pdu));
}

TEST_F(cu_cp_pdu_session_resource_release_test,
       when_release_command_contains_duplicate_pdu_session_id_then_single_pdu_session_is_released)
{
  // Inject NGAP PDU Session Resource Release Command listing the same PDU Session ID twice and await Bearer Context
  // Release Command
  ASSERT_TRUE(
      send_pdu_session_release_command_with_duplicate_pdu_session_id_and_await_bearer_context_release_command());

  // Inject Bearer Context Release Complete and await UE Context Modification Request
  ASSERT_TRUE(send_bearer_context_release_complete_and_await_ue_context_modification_request());

  // Inject UE Context Modification Response and await RRC Reconfiguration
  ASSERT_TRUE(send_ue_context_modification_response_and_await_rrc_reconfiguration());

  // Inject RRC Reconfiguration Complete and await PDU Session Resource Release Response
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_pdu_session_release_response(0, 8));

  // Check that the duplicated instance is ignored and the PDU session is reported as released once, as required by
  // TS 38.413 section 8.2.2.4.
  const auto& released_list =
      ngap_pdu.pdu.successful_outcome().value.pdu_session_res_release_resp()->pdu_session_res_released_list_rel_res;
  ASSERT_EQ(released_list.size(), 1);
  ASSERT_EQ(released_list[0].pdu_session_id, to_underlying(psi));
}

TEST_F(cu_cp_pdu_session_resource_release_test,
       when_subset_of_pdu_sessions_is_released_then_all_of_them_are_removed_at_cu_up)
{
  // Add second and third PDU session
  ASSERT_TRUE(setup_second_pdu_session());
  ASSERT_TRUE(setup_additional_pdu_session(psi3, uint_to_qos_flow_id(3), drb_id_t::drb3, 1, 9));

  // Inject NGAP PDU Session Resource Release Command for two of the three PDU sessions and await Bearer Context
  // Modification Request
  ASSERT_TRUE(send_pdu_session_release_command_and_await_bearer_context_modification_request({psi, psi2}));

  // Check that both PDU sessions are requested to be removed at the CU-UP
  const auto& bearer_context_mod_request = e1ap_pdu.pdu.init_msg().value.bearer_context_mod_request();
  ASSERT_TRUE(bearer_context_mod_request->sys_bearer_context_mod_request_present);
  const auto& pdu_session_res_to_rem_list =
      bearer_context_mod_request->sys_bearer_context_mod_request.ng_ran_bearer_context_mod_request()
          .pdu_session_res_to_rem_list;
  ASSERT_EQ(pdu_session_res_to_rem_list.size(), 2);
  ASSERT_EQ(pdu_session_res_to_rem_list[0].pdu_session_id, to_underlying(psi));
  ASSERT_EQ(pdu_session_res_to_rem_list[1].pdu_session_id, to_underlying(psi2));

  // Inject Bearer Context Modification Response and await UE Context Modification Request
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_ue_context_modification_request());

  // Inject UE Context Modification Response and await RRC Reconfiguration
  ASSERT_TRUE(send_ue_context_modification_response_and_await_rrc_reconfiguration());

  // Inject RRC Reconfiguration Complete and await PDU Session Resource Release Response
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_pdu_session_release_response(2, 10));

  // Check that both PDU sessions are reported as released
  const auto& released_list =
      ngap_pdu.pdu.successful_outcome().value.pdu_session_res_release_resp()->pdu_session_res_released_list_rel_res;
  ASSERT_EQ(released_list.size(), 2);
  ASSERT_EQ(released_list[0].pdu_session_id, to_underlying(psi));
  ASSERT_EQ(released_list[1].pdu_session_id, to_underlying(psi2));
}

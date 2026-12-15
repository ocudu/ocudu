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
#include "tests/test_doubles/rrc/redcap_ue_capability_fixture.h"
#include "tests/test_doubles/rrc/rrc_test_message_validators.h"
#include "tests/unittests/cu_cp/test_helpers.h"
#include "tests/unittests/ngap/ngap_test_messages.h"
#include "ocudu/adt/format.h"
#include "ocudu/asn1/f1ap/f1ap_pdu_contents_ue.h"
#include "ocudu/e1ap/common/e1ap_types.h"
#include "ocudu/f1ap/f1ap_message.h"
#include "ocudu/ngap/ngap_message.h"
#include "ocudu/ran/cu_types.h"
#include "ocudu/ran/rb_id.h"
#include <gtest/gtest.h>
#include <optional>

using namespace ocudu;
using namespace ocucp;

class cu_cp_pdu_session_resource_setup_test : public cu_cp_test_environment, public ::testing::Test
{
public:
  explicit cu_cp_pdu_session_resource_setup_test(std::optional<byte_buffer> nr_capabilities = std::nullopt) :
    cu_cp_test_environment(cu_cp_test_env_params{})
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
    EXPECT_TRUE(authenticate_ue(du_idx, du_ue_id, amf_ue_id));
    EXPECT_TRUE(setup_ue_security_and_ue_capabilities(
        du_idx, du_ue_id, std::nullopt, true, std::nullopt, std::move(nr_capabilities)));
    ue_ctx = this->find_ue_context(du_idx, du_ue_id);

    EXPECT_TRUE(finish_ue_registration(du_idx, cu_up_idx, du_ue_id));
    EXPECT_TRUE(request_pdu_session_resource_setup(du_idx, cu_up_idx, du_ue_id));

    EXPECT_NE(ue_ctx, nullptr);
  }

  [[nodiscard]] bool
  setup_pdu_session(pdu_session_id_t psi_,
                    drb_id_t         drb_id_,
                    qos_flow_id_t    qfi_,
                    byte_buffer      rrc_reconfiguration_complete = make_byte_buffer("00070e00cc6fcda5").value(),
                    bool             is_initial_session_          = true)
  {
    return cu_cp_test_environment::setup_pdu_session(du_idx,
                                                     cu_up_idx,
                                                     du_ue_id,
                                                     crnti,
                                                     cu_up_e1ap_id,
                                                     psi_,
                                                     drb_id_,
                                                     qfi_,
                                                     std::move(rrc_reconfiguration_complete),
                                                     is_initial_session_);
  }

  ngap_message generate_pdu_session_resource_setup_request_with_unconfigured_fiveqi() const
  {
    ngap_message request = generate_valid_pdu_session_resource_setup_request_message(
        ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi, {pdu_session_type_t::ipv4, {{qfi, 99}}}}});

    return request;
  }

  [[nodiscard]] bool send_pdu_session_resource_setup_request_and_await_pdu_session_setup_response(
      const ngap_message&                  pdu_session_resource_setup_request,
      const std::vector<pdu_session_id_t>& expected_pdu_sessions_to_setup        = {},
      const std::vector<pdu_session_id_t>& expected_pdu_sessions_failed_to_setup = {})
  {
    report_fatal_error_if_not(not this->get_amf().try_pop_rx_pdu(ngap_pdu),
                              "there are still NGAP messages to pop from AMF");
    report_fatal_error_if_not(not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu),
                              "there are still F1AP DL messages to pop from DU");
    report_fatal_error_if_not(not this->get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu),
                              "there are still E1AP messages to pop from CU-UP");

    // Inject PDU Session Resource Setup Request and wait for PDU Session Resource Setup Response.
    get_amf().push_tx_pdu(pdu_session_resource_setup_request);
    report_fatal_error_if_not(this->wait_for_ngap_tx_pdu(ngap_pdu),
                              "Failed to receive PDU Session Resource Setup Response");
    report_fatal_error_if_not(test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu),
                              "Invalid PDU Session Resource Setup Response");
    report_fatal_error_if_not(test_helpers::is_expected_pdu_session_resource_setup_response(
                                  ngap_pdu, expected_pdu_sessions_to_setup, expected_pdu_sessions_failed_to_setup),
                              "Unsuccessful PDU Session Resource Setup Response");
    return true;
  }

  [[nodiscard]] expected<e1ap_message> send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(
      const ngap_message& pdu_session_resource_setup_request)
  {
    return cu_cp_test_environment::send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(
        pdu_session_resource_setup_request, du_idx, cu_up_idx, du_ue_id);
  }

  [[nodiscard]] bool send_pdu_session_resource_setup_request_and_await_bearer_context_modification_request(
      const ngap_message& pdu_session_resource_setup_request)
  {
    return cu_cp_test_environment::
        send_pdu_session_resource_setup_request_and_await_bearer_context_modification_request(
            pdu_session_resource_setup_request, du_idx);
  }

  [[nodiscard]] bool send_bearer_context_setup_failure_and_await_pdu_session_setup_response()
  {
    // Inject Bearer Context Setup Failure and wait for PDU Session Resource Setup Response.
    get_cu_up(cu_up_idx).push_tx_pdu(
        generate_bearer_context_setup_failure(ue_ctx->cu_cp_e1ap_id.value(), cu_up_e1ap_id));
    report_fatal_error_if_not(this->wait_for_ngap_tx_pdu(ngap_pdu),
                              "Failed to receive PDU Session Resource Setup Response");
    report_fatal_error_if_not(test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu),
                              "Invalid PDU Session Resource Setup Response");
    report_fatal_error_if_not(test_helpers::is_expected_pdu_session_resource_setup_response(ngap_pdu, {}, {psi}),
                              "Unsuccessful PDU Session Resource Setup Response");
    return true;
  }

  [[nodiscard]] bool send_bearer_context_setup_response_and_await_ue_context_modification_request(
      const std::map<pdu_session_id_t, std::vector<drb_test_params>>& pdu_sessions_to_add =
          {{uint_to_pdu_session_id(1), {{drb_id_t::drb1, uint_to_qos_flow_id(1)}}}},
      const std::vector<pdu_session_id_t>& pdu_sessions_to_fail = {})
  {
    return cu_cp_test_environment::send_bearer_context_setup_response_and_await_ue_context_modification_request(
        du_idx, cu_up_idx, du_ue_id, cu_up_e1ap_id, pdu_sessions_to_add, pdu_sessions_to_fail);
  }

  [[nodiscard]] bool send_bearer_context_modification_response_and_await_ue_context_modification_request()
  {
    return cu_cp_test_environment::send_bearer_context_modification_response_and_await_ue_context_modification_request(
        du_idx, cu_up_idx, du_ue_id, psi2, drb_id_t::drb2, qfi2);
  }

  [[nodiscard]] bool send_ue_context_modification_failure_and_await_pdu_session_setup_response()
  {
    // Inject UE Context Modification Failure and wait for PDU Session Resource Setup Response.
    get_du(du_idx).push_ul_pdu(
        test_helpers::generate_ue_context_modification_failure(ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value()));
    report_fatal_error_if_not(this->wait_for_ngap_tx_pdu(ngap_pdu),
                              "Failed to receive PDU Session Resource Setup Response");
    report_fatal_error_if_not(test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu),
                              "Invalid PDU Session Resource Setup Response");
    report_fatal_error_if_not(test_helpers::is_expected_pdu_session_resource_setup_response(ngap_pdu, {}, {psi}),
                              "Unsuccessful PDU Session Resource Setup Response");
    return true;
  }

  [[nodiscard]] bool await_pdu_session_setup_response_and_ue_context_release_request(
      const std::vector<pdu_session_id_t>& expected_pdu_sessions_to_setup        = {},
      const std::vector<pdu_session_id_t>& expected_pdu_sessions_failed_to_setup = {})
  {
    bool got_setup_response     = false;
    bool got_ue_context_release = false;

    for (unsigned i = 0; i != 2; ++i) {
      report_fatal_error_if_not(this->wait_for_ngap_tx_pdu(ngap_pdu), "Failed to receive expected NGAP message");

      if (test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu)) {
        report_fatal_error_if_not(test_helpers::is_expected_pdu_session_resource_setup_response(
                                      ngap_pdu, expected_pdu_sessions_to_setup, expected_pdu_sessions_failed_to_setup),
                                  "Unsuccessful PDU Session Resource Setup Response");
        got_setup_response = true;
        continue;
      }

      if (test_helpers::is_valid_ue_context_release_request(ngap_pdu)) {
        got_ue_context_release = true;
        continue;
      }

      report_fatal_error_if_not(false, "Unexpected NGAP message type");
    }

    report_fatal_error_if_not(got_setup_response, "Did not receive PDU Session Resource Setup Response");
    report_fatal_error_if_not(got_ue_context_release, "Did not receive UE Context Release Request");
    return true;
  }

  [[nodiscard]] bool send_ue_context_modification_response_and_await_bearer_context_modification_request()
  {
    return cu_cp_test_environment::send_ue_context_modification_response_and_await_bearer_context_modification_request(
        du_idx, cu_up_idx, du_ue_id, crnti);
  }

  [[nodiscard]] bool send_bearer_context_modification_failure_and_await_pdu_session_setup_response()
  {
    // Inject Bearer Context Modification Failure and wait for PDU Session Resource Setup Response.
    get_cu_up(cu_up_idx).push_tx_pdu(
        generate_bearer_context_modification_failure(ue_ctx->cu_cp_e1ap_id.value(), ue_ctx->cu_up_e1ap_id.value()));
    report_fatal_error_if_not(this->wait_for_ngap_tx_pdu(ngap_pdu),
                              "Failed to receive PDU Session Resource Setup Response");
    report_fatal_error_if_not(test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu),
                              "Invalid PDU Session Resource Setup Response");
    report_fatal_error_if_not(test_helpers::is_expected_pdu_session_resource_setup_response(ngap_pdu, {}, {psi}),
                              "Unsuccessful PDU Session Resource Setup Response");
    return true;
  }

  [[nodiscard]] bool send_bearer_context_modification_response_and_await_rrc_reconfiguration(
      const std::map<pdu_session_id_t, drb_test_params>& pdu_sessions_to_add = {},
      const std::map<pdu_session_id_t, drb_id_t>& pdu_sessions_to_modify   = {{pdu_session_id_t::min, drb_id_t::drb1}},
      const std::optional<std::vector<srb_id_t>>& expected_srbs_to_add_mod = std::nullopt,
      const std::optional<std::vector<drb_id_t>>& expected_drbs_to_add_mod = std::nullopt,
      const std::vector<pdu_session_id_t>&        pdu_sessions_failed_to_modify = {})
  {
    return cu_cp_test_environment::send_bearer_context_modification_response_and_await_rrc_reconfiguration(
        du_idx,
        cu_up_idx,
        du_ue_id,
        pdu_sessions_to_add,
        pdu_sessions_to_modify,
        expected_srbs_to_add_mod,
        expected_drbs_to_add_mod,
        pdu_sessions_failed_to_modify);
  }

  [[nodiscard]] bool timeout_rrc_reconfiguration_and_await_pdu_session_setup_response()
  {
    // Fail RRC Reconfiguration (UE doesn't respond) and wait for PDU Session Resource Setup Response.
    if (tick_until(
            rrc_test_timer_values.t310 + rrc_test_timer_values.t311 +
                this->get_cu_cp_cfg().rrc.rrc_procedure_guard_time_ms,
            [&]() { return false; },
            false)) {
      return false;
    }
    report_fatal_error_if_not(this->wait_for_ngap_tx_pdu(ngap_pdu),
                              "Failed to receive PDU Session Resource Setup Response");
    report_fatal_error_if_not(test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu),
                              "Invalid PDU Session Resource Setup Response");
    report_fatal_error_if_not(test_helpers::is_expected_pdu_session_resource_setup_response(ngap_pdu, {}, {psi}),
                              "Unsuccessful PDU Session Resource Setup Response");
    return true;
  }

  [[nodiscard]] bool send_rrc_reconfiguration_complete_and_await_pdu_session_setup_response(
      byte_buffer                          rrc_container,
      const std::vector<pdu_session_id_t>& expected_pdu_sessions_to_setup,
      const std::vector<pdu_session_id_t>& expected_pdu_sessions_failed_to_setup)
  {
    return cu_cp_test_environment::send_rrc_reconfiguration_complete_and_await_pdu_session_setup_response(
        du_idx,
        du_ue_id,
        std::move(rrc_container),
        expected_pdu_sessions_to_setup,
        expected_pdu_sessions_failed_to_setup);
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
  qos_flow_id_t    qfi  = uint_to_qos_flow_id(1);
  qos_flow_id_t    qfi2 = uint_to_qos_flow_id(2);

  ngap_message ngap_pdu;
  f1ap_message f1ap_pdu;
  e1ap_message e1ap_pdu;
};

TEST_F(cu_cp_pdu_session_resource_setup_test,
       when_pdu_session_setup_request_with_unconfigured_fiveqi_received_setup_fails)
{
  // Inject NGAP PDU Session Resource Setup Request and await PDU Session Setup Response.
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_pdu_session_setup_response(
      generate_pdu_session_resource_setup_request_with_unconfigured_fiveqi(), {}, {psi}));
}

TEST_F(cu_cp_pdu_session_resource_setup_test, when_bearer_context_setup_failure_received_then_setup_fails)
{
  // Inject NGAP PDU Session Resource Setup Request and await Bearer Context Setup Request.
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(
      generate_valid_pdu_session_resource_setup_request_message(
          ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi, {pdu_session_type_t::ipv4, {{qfi, 9}}}}})));

  // Inject Bearer Context Setup Failure and await PDU Session Resource Setup Response.
  ASSERT_TRUE(send_bearer_context_setup_failure_and_await_pdu_session_setup_response());
}

TEST_F(cu_cp_pdu_session_resource_setup_test,
       when_bearer_context_setup_response_contains_unexpected_session_then_setup_fails_early)
{
  // Request setup for PSI=1 and await Bearer Context Setup Request.
  ngap_message setup_request = generate_valid_pdu_session_resource_setup_request_message(
      ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi, {pdu_session_type_t::ipv4, {{qfi, 9}}}}});
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(setup_request));

  // Respond with an unexpected PSI to trigger early failure while handling setup response.
  get_cu_up(cu_up_idx).push_tx_pdu(generate_bearer_context_setup_response(
      ue_ctx->cu_cp_e1ap_id.value(), cu_up_e1ap_id, {{psi2, {drb_test_params{drb_id_t::drb2, qfi2}}}}));

  // The CU-UP has set up the bearer context, so the CU-CP releases it.
  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_bearer_context_release_command(e1ap_pdu));
  get_cu_up(cu_up_idx).push_tx_pdu(
      generate_bearer_context_release_complete(ue_ctx->cu_cp_e1ap_id.value(), cu_up_e1ap_id));

  // Expect a failed setup response.
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_expected_pdu_session_resource_setup_response(ngap_pdu, {}, {psi}));
}

TEST_F(cu_cp_pdu_session_resource_setup_test,
       when_bearer_context_setup_response_fails_unrequested_session_then_setup_fails_early)
{
  // Request setup for PSI=1 and await Bearer Context Setup Request.
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(
      generate_valid_pdu_session_resource_setup_request_message(
          ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi, {pdu_session_type_t::ipv4, {{qfi, 9}}}}})));

  // The CU-UP sets up PSI=1, and lists PSI=255, which the AMF never requested, as failed.
  get_cu_up(cu_up_idx).push_tx_pdu(
      generate_bearer_context_setup_response(ue_ctx->cu_cp_e1ap_id.value(),
                                             cu_up_e1ap_id,
                                             {{psi, {drb_test_params{drb_id_t::drb1, qfi}}}},
                                             {uint_to_pdu_session_id(255)}));

  // The CU-UP has set up the bearer context, so the CU-CP releases it.
  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_bearer_context_release_command(e1ap_pdu));
  get_cu_up(cu_up_idx).push_tx_pdu(
      generate_bearer_context_release_complete(ue_ctx->cu_cp_e1ap_id.value(), cu_up_e1ap_id));

  // Expect a failed setup response, which only lists the requested session.
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_expected_pdu_session_resource_setup_response(ngap_pdu, {}, {psi}));
}

TEST_F(cu_cp_pdu_session_resource_setup_test,
       when_bearer_context_modification_response_fails_to_modify_unrequested_session_then_setup_fails)
{
  // Setup first PDU session.
  ASSERT_TRUE(setup_pdu_session(psi, drb_id_t::drb1, qfi));

  // Request setup for PSI=2 and await Bearer Context Modification Request.
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_modification_request(
      generate_valid_pdu_session_resource_setup_request_message(
          ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi2, {pdu_session_type_t::ipv4, {{qfi2, 9}}}}})));

  // The CU-UP sets up PSI=2, and lists PSI=255, which the AMF never requested, as failed to modify.
  get_cu_up(cu_up_idx).push_tx_pdu(
      generate_bearer_context_modification_response(ue_ctx->cu_cp_e1ap_id.value(),
                                                    ue_ctx->cu_up_e1ap_id.value(),
                                                    {{psi2, drb_test_params{drb_id_t::drb2, qfi2}}},
                                                    {},
                                                    {uint_to_pdu_session_id(255)}));

  // Expect a failed setup response, which only lists the requested session.
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_expected_pdu_session_resource_setup_response(ngap_pdu, {}, {psi2}));
}

TEST_F(cu_cp_pdu_session_resource_setup_test,
       when_bearer_context_modification_response_fails_to_modify_session_to_set_up_then_setup_fails)
{
  // Setup first PDU session.
  ASSERT_TRUE(setup_pdu_session(psi, drb_id_t::drb1, qfi));

  // Request setup for PSI=2 and await Bearer Context Modification Request.
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_modification_request(
      generate_valid_pdu_session_resource_setup_request_message(
          ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi2, {pdu_session_type_t::ipv4, {{qfi2, 9}}}}})));

  // The CU-UP lists PSI=2 as failed to modify, although the CU-CP asked it to set up the session.
  get_cu_up(cu_up_idx).push_tx_pdu(generate_bearer_context_modification_response(
      ue_ctx->cu_cp_e1ap_id.value(), ue_ctx->cu_up_e1ap_id.value(), {}, {}, {psi2}));

  // The setup fails with a protocol cause, instead of reporting the cause of the CU-UP.
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_expected_pdu_session_resource_setup_response(ngap_pdu, {}, {psi2}));
  const auto& failed_item = ngap_pdu.pdu.successful_outcome()
                                .value.pdu_session_res_setup_resp()
                                ->pdu_session_res_failed_to_setup_list_su_res[0];
  asn1::ngap::pdu_session_res_setup_unsuccessful_transfer_s unsuccessful_transfer;
  asn1::cbit_ref bref(failed_item.pdu_session_res_setup_unsuccessful_transfer);
  ASSERT_EQ(asn1::unpack(unsuccessful_transfer, bref), asn1::OCUDUASN_SUCCESS);
  ASSERT_EQ(unsuccessful_transfer.cause.type().value, asn1::ngap::cause_c::types_opts::protocol);
}

TEST_F(cu_cp_pdu_session_resource_setup_test, when_ue_context_modification_failure_received_then_setup_fails)
{
  ngap_message pdu_session_resource_setup_request = generate_valid_pdu_session_resource_setup_request_message(
      ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi, {pdu_session_type_t::ipv4, {{qfi, 9}}}}});

  // Inject NGAP PDU Session Resource Setup Request and await Bearer Context Setup Request.
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(
      pdu_session_resource_setup_request));

  // Inject Bearer Context Setup Response and await UE Context Modification Request.
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_modification_request());

  // Inject UE Context Modification Failure and validate E1AP cleanup for failed setup.
  get_du(du_idx).push_ul_pdu(
      test_helpers::generate_ue_context_modification_failure(ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value()));
  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_bearer_context_release_command(e1ap_pdu));

  // Complete bearer context release and await failed PDU Session Resource Setup Response.
  get_cu_up(cu_up_idx).push_tx_pdu(
      generate_bearer_context_release_complete(ue_ctx->cu_cp_e1ap_id.value(), ue_ctx->cu_up_e1ap_id.value()));
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_expected_pdu_session_resource_setup_response(ngap_pdu, {}, {psi}));
}

TEST_F(cu_cp_pdu_session_resource_setup_test,
       when_setup_fails_at_ue_context_modification_then_retry_uses_fresh_e1_bearer_context_and_succeeds)
{
  ngap_message pdu_session_resource_setup_request = generate_valid_pdu_session_resource_setup_request_message(
      ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi, {pdu_session_type_t::ipv4, {{qfi, 9}}}}});

  // First setup attempt fails at DU UE Context Modification.
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(
      pdu_session_resource_setup_request));
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_modification_request());

  // Inject UE Context Modification Failure and validate E1AP cleanup for failed setup.
  get_du(du_idx).push_ul_pdu(
      test_helpers::generate_ue_context_modification_failure(ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value()));
  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_bearer_context_release_command(e1ap_pdu));

  // Complete bearer context release and await failed PDU Session Resource Setup Response.
  get_cu_up(cu_up_idx).push_tx_pdu(
      generate_bearer_context_release_complete(ue_ctx->cu_cp_e1ap_id.value(), ue_ctx->cu_up_e1ap_id.value()));
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_expected_pdu_session_resource_setup_response(ngap_pdu, {}, {psi}));

  // Retry setup for the same session and verify it succeeds.
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(
      pdu_session_resource_setup_request));
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_modification_request());
  ASSERT_TRUE(send_ue_context_modification_response_and_await_bearer_context_modification_request());
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_rrc_reconfiguration(
      {}, {{psi, drb_id_t::drb1}}, std::vector<srb_id_t>{srb_id_t::srb2}, std::vector<drb_id_t>{drb_id_t::drb1}));
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_pdu_session_setup_response(
      generate_rrc_reconfiguration_complete_pdu(3, 7), {psi}, {}));
}

TEST_F(cu_cp_pdu_session_resource_setup_test, when_bearer_context_modification_failure_received_then_setup_fails)
{
  // Inject NGAP PDU Session Resource Setup Request and await Bearer Context Setup Request.
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(
      generate_valid_pdu_session_resource_setup_request_message(
          ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi, {pdu_session_type_t::ipv4, {{qfi, 9}}}}})));

  // Inject Bearer Context Setup Response and await UE Context Modification Request.
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_modification_request());

  // Inject UE Context Modification Response and await Bearer Context Modification Request.
  ASSERT_TRUE(send_ue_context_modification_response_and_await_bearer_context_modification_request());

  // Inject Bearer Context Modification Failure and await both expected NGAP messages.
  get_cu_up(cu_up_idx).push_tx_pdu(
      generate_bearer_context_modification_failure(ue_ctx->cu_cp_e1ap_id.value(), ue_ctx->cu_up_e1ap_id.value()));
  ASSERT_TRUE(await_pdu_session_setup_response_and_ue_context_release_request({}, {psi}));
}

TEST_F(cu_cp_pdu_session_resource_setup_test,
       when_bearer_context_modification_response_contains_failed_to_modify_list_then_no_pdu_session_is_setup)
{
  // Inject NGAP PDU Session Resource Setup Request and await Bearer Context Setup Request.
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(
      generate_valid_pdu_session_resource_setup_request_message(
          ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi, {pdu_session_type_t::ipv4, {{qfi, 9}}}}})));

  // Inject Bearer Context Setup Response and await UE Context Modification Request.
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_modification_request());

  // Inject UE Context Modification Response and await Bearer Context Modification Request.
  ASSERT_TRUE(send_ue_context_modification_response_and_await_bearer_context_modification_request());

  // Inject Bearer Context Modification Response and await DL RRC Message Transfer containing RRC Reconfiguration.
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_rrc_reconfiguration(
      {}, {}, std::vector<srb_id_t>{srb_id_t::srb2}, {}, {psi}));

  // Inject RRC Reconfiguration Complete and await successful PDU Session Resource Setup Response.
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_pdu_session_setup_response(
      generate_rrc_reconfiguration_complete_pdu(3, 7), {}, {psi}));
}

TEST_F(cu_cp_pdu_session_resource_setup_test, when_rrc_reconfiguration_fails_then_setup_fails)
{
  // Inject NGAP PDU Session Resource Setup Request and await Bearer Context Setup Request.
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(
      generate_valid_pdu_session_resource_setup_request_message(
          ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi, {pdu_session_type_t::ipv4, {{qfi, 9}}}}})));

  // Inject Bearer Context Setup Response and await UE Context Modification Request.
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_modification_request());

  // Inject UE Context Modification Response and await Bearer Context Modification Request.
  ASSERT_TRUE(send_ue_context_modification_response_and_await_bearer_context_modification_request());

  // Inject Bearer Context Modification Response and await DL RRC Message Transfer containing RRC Reconfiguration.
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_rrc_reconfiguration(
      {}, {{psi, drb_id_t::drb1}}, std::vector<srb_id_t>{srb_id_t::srb2}, std::vector<drb_id_t>{drb_id_t::drb1}));

  // Let the RRC Reconfiguration timeout and await both expected NGAP messages.
  ASSERT_FALSE(tick_until(
      rrc_test_timer_values.t310 + rrc_test_timer_values.t311 + this->get_cu_cp_cfg().rrc.rrc_procedure_guard_time_ms,
      [&]() { return false; },
      false));
  ASSERT_TRUE(await_pdu_session_setup_response_and_ue_context_release_request({}, {psi}));
}

TEST_F(cu_cp_pdu_session_resource_setup_test,
       when_f1_removal_interrupts_rrc_reconfiguration_then_bearers_are_not_removed_with_bearer_context_modification)
{
  // Run the PDU session setup until the CU-CP sends the RRC Reconfiguration. The UE never acknowledges it.
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(
      generate_valid_pdu_session_resource_setup_request_message(
          ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi, {pdu_session_type_t::ipv4, {{qfi, 9}}}}})));
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_modification_request());
  ASSERT_TRUE(send_ue_context_modification_response_and_await_bearer_context_modification_request());
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_rrc_reconfiguration(
      {}, {{psi, drb_id_t::drb1}}, std::vector<srb_id_t>{srb_id_t::srb2}, std::vector<drb_id_t>{drb_id_t::drb1}));

  // The DU removes the F1 interface.
  get_du(du_idx).push_ul_pdu(test_helpers::generate_f1_removal_request(0));
  ASSERT_TRUE(wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));

  // The CU-CP resets the bearer context, and sends no Bearer Context Modification for the interrupted setup.
  ASSERT_TRUE(wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  do {
    ASSERT_FALSE(test_helpers::is_valid_bearer_context_modification_request(e1ap_pdu))
        << "Bearer Context Modification sent during the F1 removal";
  } while (get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu));
}

TEST_F(cu_cp_pdu_session_resource_setup_test,
       when_second_session_setup_fails_at_ue_context_modification_then_ue_context_release_is_requested)
{
  // Setup first PDU session so next setup uses bearer context modification path.
  ASSERT_TRUE(setup_pdu_session(psi, drb_id_t::drb1, qfi));

  ngap_message second_setup_request = generate_valid_pdu_session_resource_setup_request_message(
      ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi2, {pdu_session_type_t::ipv4, {{qfi2, 9}}}}});

  // Inject NGAP PDU Session Resource Setup Request and await Bearer Context Modification Request.
  ASSERT_TRUE(
      send_pdu_session_resource_setup_request_and_await_bearer_context_modification_request(second_setup_request));

  // Inject first Bearer Context Modification Response and await UE Context Modification Request.
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_ue_context_modification_request());

  // Inject UE Context Modification Failure and await both expected NGAP messages.
  get_du(du_idx).push_ul_pdu(
      test_helpers::generate_ue_context_modification_failure(ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value()));
  ASSERT_TRUE(await_pdu_session_setup_response_and_ue_context_release_request({}, {psi2}));
}

TEST_F(cu_cp_pdu_session_resource_setup_test,
       when_second_session_setup_first_bearer_modification_response_is_invalid_then_setup_fails_without_release)
{
  // Setup first PDU session so second setup uses first E1AP bearer context modification phase.
  ASSERT_TRUE(setup_pdu_session(psi, drb_id_t::drb1, qfi));

  ngap_message second_setup_request = generate_valid_pdu_session_resource_setup_request_message(
      ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi2, {pdu_session_type_t::ipv4, {{qfi2, 9}}}}});

  // Inject NGAP PDU Session Resource Setup Request and await Bearer Context Modification Request.
  ASSERT_TRUE(
      send_pdu_session_resource_setup_request_and_await_bearer_context_modification_request(second_setup_request));

  // Return an unexpected PSI in first bearer modification response to trigger early failure.
  get_cu_up(cu_up_idx).push_tx_pdu(generate_bearer_context_modification_response(
      ue_ctx->cu_cp_e1ap_id.value(), ue_ctx->cu_up_e1ap_id.value(), {{psi, {drb_test_params{drb_id_t::drb1, qfi}}}}));

  // Expect failed setup response for requested PSI=2.
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_expected_pdu_session_resource_setup_response(ngap_pdu, {}, {psi2}));

  // No UE Context Release Request should be triggered in this early-return path.
  ASSERT_FALSE(get_amf().try_pop_rx_pdu(ngap_pdu));
}

TEST_F(cu_cp_pdu_session_resource_setup_test, when_rrc_reconfiguration_succeeds_then_setup_succeeds)
{
  // Inject NGAP PDU Session Resource Setup Request and await Bearer Context Setup Request.
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(
      generate_valid_pdu_session_resource_setup_request_message(
          ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi, {pdu_session_type_t::ipv4, {{qfi, 9}}}}})));

  // Inject Bearer Context Setup Response and await UE Context Modification Request.
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_modification_request());

  // Inject UE Context Modification Response and await Bearer Context Modification Request.
  ASSERT_TRUE(send_ue_context_modification_response_and_await_bearer_context_modification_request());

  // Inject Bearer Context Modification Response and await DL RRC Message Transfer containing RRC Reconfiguration.
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_rrc_reconfiguration(
      {}, {{psi, drb_id_t::drb1}}, std::vector<srb_id_t>{srb_id_t::srb2}, std::vector<drb_id_t>{drb_id_t::drb1}));

  // Inject RRC Reconfiguration Complete and await successful PDU Session Resource Setup Response.
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_pdu_session_setup_response(
      generate_rrc_reconfiguration_complete_pdu(3, 7), {psi}, {}));
}

TEST_F(cu_cp_pdu_session_resource_setup_test, when_pdu_session_setup_for_existing_session_arrives_then_setup_fails)
{
  // Setup first PDU session.
  ASSERT_TRUE(setup_pdu_session(psi, drb_id_t::drb1, qfi));

  // Inject NGAP PDU Session Resource Setup Request and await PDU Session Setup Response.
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_pdu_session_setup_response(
      generate_valid_pdu_session_resource_setup_request_message(
          ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi, {pdu_session_type_t::ipv4, {{qfi, 9}}}}}),
      {},
      {psi}));
}

TEST_F(cu_cp_pdu_session_resource_setup_test, when_setup_for_pdu_sessions_with_two_qos_flows_received_setup_succeeds)
{
  // Inject NGAP PDU Session Resource Setup Request and await Bearer Context Setup Request.
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(
      generate_valid_pdu_session_resource_setup_request_message(
          ue_ctx->amf_ue_id.value(),
          ue_ctx->ran_ue_id.value(),
          {{psi, {pdu_session_type_t::ipv4, {{qfi, 9}, {qfi2, 9}}}}})));

  // Inject Bearer Context Setup Response and await UE Context Modification Request.
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_modification_request(
      {{psi, {{drb_id_t::drb1, qfi}, {drb_id_t::drb2, qfi2}}}}));

  // Inject UE Context Modification Response and await Bearer Context Modification Request.
  ASSERT_TRUE(send_ue_context_modification_response_and_await_bearer_context_modification_request());

  // Inject Bearer Context Modification Response and await DL RRC Message Transfer containing RRC Reconfiguration.
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_rrc_reconfiguration(
      {},
      {{psi, drb_id_t::drb1}},
      std::vector<srb_id_t>{srb_id_t::srb2},
      std::vector<drb_id_t>{drb_id_t::drb1, drb_id_t::drb2}));

  // Inject RRC Reconfiguration Complete and await successful PDU Session Resource Setup Response.
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_pdu_session_setup_response(
      generate_rrc_reconfiguration_complete_pdu(3, 7), {psi}, {}));
}

TEST_F(
    cu_cp_pdu_session_resource_setup_test,
    when_setup_for_two_pdu_sessions_is_requested_but_only_first_could_be_setup_at_cu_up_setup_succeeds_with_fail_list)
{
  // Inject NGAP PDU Session Resource Setup Request and await Bearer Context Setup Request.
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(
      generate_valid_pdu_session_resource_setup_request_message(
          ue_ctx->amf_ue_id.value(),
          ue_ctx->ran_ue_id.value(),
          {{psi, {pdu_session_type_t::ipv4, {qos_flow_test_params{qfi, 9}}}},
           {psi2, {pdu_session_type_t::ipv4, {qos_flow_test_params{qfi2, 7}}}}})));

  // Inject Bearer Context Setup Response and await UE Context Modification Request.
  get_cu_up(cu_up_idx).push_tx_pdu(generate_bearer_context_setup_response(
      ue_ctx->cu_cp_e1ap_id.value(), cu_up_e1ap_id, {{psi, {drb_test_params{drb_id_t::drb1, qfi}}}}, {psi2}));
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_ue_context_modification_request(f1ap_pdu));

  // Inject UE Context Modification Response and await Bearer Context Modification Request.
  ASSERT_TRUE(send_ue_context_modification_response_and_await_bearer_context_modification_request());

  // Inject Bearer Context Modification Response and await DL RRC Message Transfer containing RRC Reconfiguration.
  get_cu_up(cu_up_idx).push_tx_pdu(generate_bearer_context_modification_response(
      ue_ctx->cu_cp_e1ap_id.value(), cu_up_e1ap_id, {}, {{uint_to_pdu_session_id(1), drb_id_t::drb1}}));
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu));
  {
    const byte_buffer& rrc_container = test_helpers::get_rrc_container(f1ap_pdu);
    ASSERT_TRUE(test_helpers::is_valid_rrc_reconfiguration(test_helpers::extract_dl_dcch_msg(rrc_container),
                                                           true,
                                                           std::vector<srb_id_t>{srb_id_t::srb2},
                                                           std::vector<drb_id_t>{drb_id_t::drb1}));
  }

  // Inject RRC Reconfiguration Complete and await successful PDU Session Resource Setup Response.
  get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
      du_ue_id, ue_ctx->cu_ue_id.value(), srb_id_t::srb1, make_byte_buffer("00070e00cc6fcda5").value()));
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_expected_pdu_session_resource_setup_response(ngap_pdu, {psi}, {psi2}));
}

TEST_F(cu_cp_pdu_session_resource_setup_test,
       when_setup_for_two_pdu_sessions_is_requested_and_both_succeed_setup_succeeds)
{
  // Inject NGAP PDU Session Resource Setup Request and await Bearer Context Setup Request.
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(
      generate_valid_pdu_session_resource_setup_request_message(
          ue_ctx->amf_ue_id.value(),
          ue_ctx->ran_ue_id.value(),
          {{psi, {pdu_session_type_t::ipv4, {{{qfi, 9}}}}}, {psi2, {pdu_session_type_t::ipv4, {{qfi2, 9}}}}})));

  // Inject Bearer Context Setup Response and await UE Context Modification Request.
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_modification_request(
      {{psi, {{drb_id_t::drb1, qfi}}}, {psi2, {{drb_id_t::drb2, qfi2}}}}));

  // Inject UE Context Modification Response and await Bearer Context Modification Request.
  ASSERT_TRUE(send_ue_context_modification_response_and_await_bearer_context_modification_request());

  // Inject Bearer Context Modification Response and await DL RRC Message Transfer containing RRC Reconfiguration.
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_rrc_reconfiguration(
      {},
      {{psi, drb_id_t::drb1}, {psi2, drb_id_t::drb2}},
      std::vector<srb_id_t>{srb_id_t::srb2},
      std::vector<drb_id_t>{drb_id_t::drb1, drb_id_t::drb2}));

  // Inject RRC Reconfiguration Complete and await successful PDU Session Resource Setup Response.
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_pdu_session_setup_response(
      generate_rrc_reconfiguration_complete_pdu(3, 7), {psi, psi2}, {}));
}

TEST_F(cu_cp_pdu_session_resource_setup_test, when_two_consecutive_setups_arrive_bearer_setup_and_modification_succeed)
{
  // Setup first PDU session.
  ASSERT_TRUE(setup_pdu_session(psi, drb_id_t::drb1, qfi));

  // Setup second PDU session.
  ASSERT_TRUE(setup_pdu_session(psi2, drb_id_t::drb2, qfi2, generate_rrc_reconfiguration_complete_pdu(0, 8), false));
}

TEST_F(cu_cp_pdu_session_resource_setup_test, when_maximum_nof_drbs_per_ue_is_exeeded_pdu_session_setup_fails)
{
  // Setup eight PDU sessions.
  unsigned transaction_id = 3;
  for (uint8_t i = 1; i <= 8; i++) {
    ASSERT_TRUE(setup_pdu_session(uint_to_pdu_session_id(i),
                                  uint_to_drb_id(i),
                                  uint_to_qos_flow_id(i),
                                  generate_rrc_reconfiguration_complete_pdu(transaction_id, 6 + i),
                                  i == 1));
    if (transaction_id < 3) {
      ++transaction_id;
    } else {
      transaction_id = 0;
    }
  }

  // Setup ninth PDU sessions.
  pdu_session_id_t psi9                               = uint_to_pdu_session_id(9);
  qos_flow_id_t    qfi9                               = uint_to_qos_flow_id(9);
  ngap_message     pdu_session_resource_setup_request = generate_valid_pdu_session_resource_setup_request_message(
      ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi9, {pdu_session_type_t::ipv4, {{qfi9, 9}}}}});

  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_pdu_session_setup_response(
      pdu_session_resource_setup_request, {}, {psi9}));
}

TEST_F(cu_cp_pdu_session_resource_setup_test, when_security_indication_present_then_e1_and_pdcp_security_also_present)
{
  security_indication_t sec_ind = {integrity_protection_indication_t::required,
                                   confidentiality_protection_indication_t::required};

  // Inject NGAP PDU Session Resource Setup Request and await Bearer Context Setup Request.
  expected<e1ap_message> bearer_setup_req =
      send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(
          generate_valid_pdu_session_resource_setup_request_message(ue_ctx->amf_ue_id.value(),
                                                                    ue_ctx->ran_ue_id.value(),
                                                                    {{psi, {pdu_session_type_t::ipv4, {{qfi, 9}}}}},
                                                                    sec_ind));
  ASSERT_TRUE(bearer_setup_req);

  // Validate security indication was sent on bearer contet modification.
  ASSERT_TRUE(
      test_helpers::is_valid_security_indication_with_bearer_context_setup_request(*bearer_setup_req, psi, sec_ind));

  // Inject Bearer Context Setup Response and await UE Context Modification Request.
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_modification_request());

  // Inject UE Context Modification Response and await Bearer Context Modification Request.
  ASSERT_TRUE(send_ue_context_modification_response_and_await_bearer_context_modification_request());

  // Inject Bearer Context Modification Response and await DL RRC Message Transfer containing RRC Reconfiguration.
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_rrc_reconfiguration(
      {}, {{psi, drb_id_t::drb1}}, std::vector<srb_id_t>{srb_id_t::srb2}, std::vector<drb_id_t>{drb_id_t::drb1}));

  // Inject RRC Reconfiguration Complete and await successful PDU Session Resource Setup Response.
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_pdu_session_setup_response(
      generate_rrc_reconfiguration_complete_pdu(3, 7), {psi}, {}));
}

TEST_F(cu_cp_pdu_session_resource_setup_test,
       when_srb2_already_setup_for_ue_then_it_is_not_setup_again_on_new_bearer_context_creation)
{
  // Setup and fully complete first PDU session; this establishes SRB2 (and DRB1) for the UE.
  ASSERT_TRUE(setup_pdu_session(psi, drb_id_t::drb1, qfi));

  // Release the only PDU session. As no PDU session remains afterward, this triggers a full E1AP Bearer Context
  // Release rather than a modification.
  get_amf().push_tx_pdu(generate_valid_pdu_session_resource_release_command(amf_ue_id, ue_ctx->ran_ue_id.value(), psi));
  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_bearer_context_release_command(e1ap_pdu));

  get_cu_up(cu_up_idx).push_tx_pdu(
      generate_bearer_context_release_complete(ue_ctx->cu_cp_e1ap_id.value(), ue_ctx->cu_up_e1ap_id.value()));
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_ue_context_modification_request(f1ap_pdu));

  get_du(du_idx).push_ul_pdu(
      test_helpers::generate_ue_context_modification_response(du_ue_id, ue_ctx->cu_ue_id.value(), crnti));
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu));

  get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
      du_ue_id, ue_ctx->cu_ue_id.value(), srb_id_t::srb1, generate_rrc_reconfiguration_complete_pdu(0, 8)));
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_pdu_session_resource_release_response(ngap_pdu));

  // Request a new PDU session. As all PDU sessions were just released, this creates a brand-new E1AP bearer context
  // (nof_drbs()==0), even though SRB2 is still configured for the UE from the first PDU session.
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(
      generate_valid_pdu_session_resource_setup_request_message(
          ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi2, {pdu_session_type_t::ipv4, {{qfi2, 9}}}}})));

  get_cu_up(cu_up_idx).push_tx_pdu(generate_bearer_context_setup_response(
      ue_ctx->cu_cp_e1ap_id.value(), cu_up_e1ap_id, {{psi2, {drb_test_params{drb_id_t::drb2, qfi2}}}}));
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_ue_context_modification_request(f1ap_pdu));

  // Verify the F1AP UE Context Modification Request does not attempt to set up SRB2 again.
  {
    const asn1::f1ap::ue_context_mod_request_s& mod_req = f1ap_pdu.pdu.init_msg().value.ue_context_mod_request();
    for (const auto& srb : mod_req->srbs_to_be_setup_mod_list) {
      ASSERT_NE(int_to_srb_id(srb.value().srbs_to_be_setup_mod_item().srb_id), srb_id_t::srb2);
    }
  }

  // Drive the rest of the procedure to completion.
  ASSERT_TRUE(send_ue_context_modification_response_and_await_bearer_context_modification_request());
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_rrc_reconfiguration(
      {}, {{psi2, drb_id_t::drb2}}, std::vector<srb_id_t>{}, std::vector<drb_id_t>{drb_id_t::drb2}));
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_pdu_session_setup_response(
      generate_rrc_reconfiguration_complete_pdu(1, 9), {psi2}, {}));
}

class cu_cp_redcap_pdu_session_setup_test : public cu_cp_pdu_session_resource_setup_test
{
public:
  cu_cp_redcap_pdu_session_setup_test() :
    cu_cp_pdu_session_resource_setup_test(test_helpers::make_redcap_nr_capability(false))
  {
  }
};

TEST_F(cu_cp_redcap_pdu_session_setup_test,
       when_redcap_ue_reports_no_long_sn_support_then_e1ap_bearers_use_12_bit_pdcp_sn)
{
  const auto& default_pdcp = get_cu_cp_cfg().bearers.drb_config.at(uint_to_five_qi(9)).pdcp;
  ASSERT_EQ(default_pdcp.tx.sn_size, pdcp_sn_size::size18bits);
  ASSERT_EQ(default_pdcp.rx.sn_size, pdcp_sn_size::size18bits);

  auto result = send_pdu_session_resource_setup_request_and_await_bearer_context_setup_request(
      generate_valid_pdu_session_resource_setup_request_message(
          ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), {{psi, {pdu_session_type_t::ipv4, {{qfi, 9}}}}}));
  ASSERT_TRUE(result.has_value());
  const auto& sessions = result.value()
                             .pdu.init_msg()
                             .value.bearer_context_setup_request()
                             ->sys_bearer_context_setup_request.ng_ran_bearer_context_setup_request()
                             .pdu_session_res_to_setup_list;
  ASSERT_EQ(sessions.size(), 1U);
  ASSERT_EQ(sessions[0].drb_to_setup_list_ng_ran.size(), 1U);
  const auto& drb = sessions[0].drb_to_setup_list_ng_ran[0];
  EXPECT_EQ(drb.pdcp_cfg.pdcp_sn_size_dl, asn1::e1ap::pdcp_sn_size_opts::s_neg12);
  EXPECT_EQ(drb.pdcp_cfg.pdcp_sn_size_ul, asn1::e1ap::pdcp_sn_size_opts::s_neg12);
  ASSERT_TRUE(send_bearer_context_setup_response_and_await_ue_context_modification_request());
  ASSERT_TRUE(send_ue_context_modification_response_and_await_bearer_context_modification_request());
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_rrc_reconfiguration({}, {{psi, drb_id_t::drb1}}));
  ASSERT_TRUE(send_rrc_reconfiguration_complete_and_await_pdu_session_setup_response(
      generate_rrc_reconfiguration_complete_pdu(3, 7), {psi}, {}));
}

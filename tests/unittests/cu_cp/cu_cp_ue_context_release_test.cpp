// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "cu_cp_test_environment.h"
#include "tests/test_doubles/e1ap/e1ap_cu_cp_test_messages.h"
#include "tests/test_doubles/e1ap/e1ap_test_message_validators.h"
#include "tests/test_doubles/f1ap/f1ap_test_message_validators.h"
#include "tests/test_doubles/ngap/ngap_test_message_validators.h"
#include "tests/unittests/cu_cp/test_helpers.h"
#include "tests/unittests/ngap/ngap_test_messages.h"
#include "ocudu/adt/format.h"
#include "ocudu/asn1/f1ap/f1ap_pdu_contents_ue.h"
#include "ocudu/e1ap/common/e1ap_types.h"
#include "ocudu/f1ap/f1ap_message.h"
#include "ocudu/f1ap/f1ap_ue_id_types.h"
#include "ocudu/ngap/ngap_message.h"
#include "ocudu/ran/plmn_identity.h"
#include <chrono>
#include <gtest/gtest.h>

using namespace ocudu;
using namespace ocucp;

static std::vector<std::vector<supported_tracking_area>> make_amf_test_config()
{
  slice_service_type      sst     = slice_service_type{1};
  s_nssai_t               s_nssai = s_nssai_t{sst, slice_differentiator{}};
  plmn_item               plmn    = plmn_item{plmn_identity::parse("99999").value(), std::vector<s_nssai_t>{s_nssai}};
  tac_t                   tac     = 7;
  supported_tracking_area supported_ta = supported_tracking_area{tac, {plmn}};

  return {{supported_ta}};
}

class cu_cp_ue_context_release_test : public cu_cp_test_environment, public ::testing::Test
{
public:
  cu_cp_ue_context_release_test() :
    cu_cp_test_environment(cu_cp_test_env_params{/* max_nof_cu_ups */ 8,
                                                 /* max_nof_dus */ 8,
                                                 /* max_nof_ues */ 8192,
                                                 /* max_nof_drbs_per_ue */ 8,
                                                 /* amf_config */ make_amf_test_config(),
                                                 /* trigger_ho_from_measurements */ false})
  {
    // Run NG setup to completion.
    run_ng_setup();

    // Setup DU.
    std::optional<unsigned> ret = connect_new_du();
    EXPECT_TRUE(ret.has_value());
    du_idx = ret.value();
    EXPECT_TRUE(
        this->run_f1_setup(du_idx,
                           int_to_gnb_du_id(0x11),
                           {test_helpers::served_cell_item_info{
                               .plmn_id = plmn, .sib1_str = ocudu::test_helpers::create_sib1_hex_string(plmn)}}));

    // Setup CU-UP.
    ret = connect_new_cu_up();
    EXPECT_TRUE(ret.has_value());
    cu_up_idx = ret.value();
    EXPECT_TRUE(this->run_e1_setup(cu_up_idx));
  }

  [[nodiscard]] bool attach_ue()
  {
    // Connect UE 0x4601.
    if (!connect_new_ue(du_idx, du_ue_id, crnti, plmn)) {
      return false;
    }
    if (!authenticate_ue(du_idx, du_ue_id, amf_ue_id)) {
      return false;
    }
    if (!setup_ue_security_and_ue_capabilities(du_idx, du_ue_id)) {
      return false;
    }
    ue_ctx = this->find_ue_context(du_idx, du_ue_id);
    if (!finish_ue_registration(du_idx, cu_up_idx, du_ue_id)) {
      return false;
    }
    return ue_ctx != nullptr;
  }

  [[nodiscard]] bool setup_ue_pdu_session()
  {
    if (!attach_ue()) {
      return false;
    }
    if (!request_pdu_session_resource_setup(du_idx, cu_up_idx, du_ue_id)) {
      return false;
    }
    if (!setup_pdu_session(du_idx, cu_up_idx, du_ue_id, crnti, cu_up_e1ap_id)) {
      return false;
    }
    return true;
  }

  /// Triggers a release with redirection, completes it and decodes the RRCRelease that the CU-CP sends.
  [[nodiscard]] bool release_with_redirection_and_get_rrc_release(const cu_cp_release_redirect_info& redirect_info,
                                                                  asn1::rrc_nr::rrc_release_ies_s&   rrc_release)
  {
    if (!attach_ue()) {
      return false;
    }
    get_cu_cp().get_command_handler().get_ue_release_command_handler().trigger_release(pci_t{0}, crnti, redirect_info);

    // CU-CP sends NGAP UE Context Release Request to the AMF with cause=Redirection.
    if (!this->wait_for_ngap_tx_pdu(ngap_pdu) || !test_helpers::is_valid_ue_context_release_request(ngap_pdu)) {
      return false;
    }

    // AMF responds with NGAP UE Context Release Command; CU-CP sends F1AP UE Context Release Command with RRCRelease.
    get_amf().push_tx_pdu(generate_valid_ue_context_release_command_with_amf_ue_ngap_id(ue_ctx->amf_ue_id.value()));
    if (!this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu) || !test_helpers::is_valid_ue_context_release_command(f1ap_pdu)) {
      return false;
    }

    std::optional<asn1::rrc_nr::rrc_release_ies_s> decoded_rrc_release = decode_rrc_release(f1ap_pdu);
    if (!decoded_rrc_release.has_value()) {
      return false;
    }
    rrc_release = *decoded_rrc_release;

    // DU confirms release; CU-CP sends NGAP UE Context Release Complete to the AMF and removes the UE.
    if (!send_f1ap_ue_context_release_complete_and_await_ngap_ue_context_release_complete()) {
      return false;
    }
    return get_cu_cp().get_metrics_handler().request_metrics_report().ues.empty();
  }

  [[nodiscard]] bool send_ngap_ue_context_release_command_and_await_f1ap_ue_context_release_command()
  {
    report_fatal_error_if_not(not this->get_amf().try_pop_rx_pdu(ngap_pdu),
                              "there are still NGAP messages to pop from AMF");
    report_fatal_error_if_not(not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu),
                              "there are still F1AP DL messages to pop from DU");
    report_fatal_error_if_not(not this->get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu),
                              "there are still E1AP messages to pop from CU-UP");

    // Inject NGAP UE Context Release Command and wait for F1AP UE Context Release Command.
    get_amf().push_tx_pdu(generate_valid_ue_context_release_command_with_amf_ue_ngap_id(ue_ctx->amf_ue_id.value()));
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu),
                              "Failed to receive UE Context Release Command");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_release_command(f1ap_pdu),
                              "Invalid UE Context Release Command");
    return true;
  }

  [[nodiscard]] bool send_ngap_ue_context_release_command_and_await_bearer_context_release_command()
  {
    report_fatal_error_if_not(not this->get_amf().try_pop_rx_pdu(ngap_pdu),
                              "there are still NGAP messages to pop from AMF");
    report_fatal_error_if_not(not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu),
                              "there are still F1AP DL messages to pop from DU");
    report_fatal_error_if_not(not this->get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu),
                              "there are still E1AP messages to pop from CU-UP");

    // Inject NGAP UE Context Release Command and wait for Bearer Context Release Command.
    get_amf().push_tx_pdu(generate_valid_ue_context_release_command_with_amf_ue_ngap_id(ue_ctx->amf_ue_id.value()));
    report_fatal_error_if_not(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu),
                              "Failed to receive Bearer Context Release Command");
    report_fatal_error_if_not(test_helpers::is_valid_bearer_context_release_command(e1ap_pdu),
                              "Invalid Bearer Context Release Command");
    return true;
  }

  [[nodiscard]] bool send_bearer_context_release_complete_and_await_f1ap_ue_context_release_command()
  {
    // Inject Bearer Context Release Complete and wait for F1AP UE Context Release Command.
    get_cu_up(cu_up_idx).push_tx_pdu(
        generate_bearer_context_release_complete(ue_ctx->cu_cp_e1ap_id.value(), ue_ctx->cu_up_e1ap_id.value()));
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu),
                              "Failed to receive UE Context Release Command");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_release_command(f1ap_pdu),
                              "Invalid UE Context Release Command");
    return true;
  }

  [[nodiscard]] bool send_f1ap_ue_context_release_complete(gnb_cu_ue_f1ap_id_t cu_ue_id_, gnb_du_ue_f1ap_id_t du_ue_id_)
  {
    // Inject F1AP UE Context Release Complete
    get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_release_complete(cu_ue_id_, du_ue_id_));
    return true;
  }

  [[nodiscard]] bool send_f1ap_ue_context_release_complete_and_await_ngap_ue_context_release_complete()
  {
    // Inject F1AP UE Context Release Complete and wait for N1AP UE Context Release Command.
    if (!send_f1ap_ue_context_release_complete(ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value())) {
      return false;
    }
    report_fatal_error_if_not(this->wait_for_ngap_tx_pdu(ngap_pdu), "Failed to receive UE Context Release Complete");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_release_complete(ngap_pdu),
                              "Invalid UE Context Release Complete");
    return true;
  }

  [[nodiscard]] bool send_pdu_session_resource_setup_request()
  {
    // Inject PDU Session Resource Setup Request.
    get_amf().push_tx_pdu(generate_valid_pdu_session_resource_setup_request_message(
        ue_ctx->amf_ue_id.value(),
        ue_ctx->ran_ue_id.value(),
        {{uint_to_pdu_session_id(1), {pdu_session_type_t::ipv4, {{uint_to_qos_flow_id(1), 9}}}}}));
    return true;
  }

  [[nodiscard]] bool await_error_indication()
  {
    report_fatal_error_if_not(this->wait_for_ngap_tx_pdu(ngap_pdu), "Failed to receive Error Indication");
    report_fatal_error_if_not(test_helpers::is_valid_error_indication(ngap_pdu), "Invalid Error Indication");
    return true;
  }

  [[nodiscard]] bool send_f1ap_ue_context_release_request(gnb_cu_ue_f1ap_id_t cu_ue_id_, gnb_du_ue_f1ap_id_t du_ue_id_)
  {
    // Inject F1AP UE Context Release Request.
    get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_release_request(cu_ue_id_, du_ue_id_));
    return true;
  }

  [[nodiscard]] bool send_f1ap_ue_context_release_request_and_await_ngap_ue_context_release_request()
  {
    report_fatal_error_if_not(not this->get_amf().try_pop_rx_pdu(ngap_pdu),
                              "there are still NGAP messages to pop from AMF");
    report_fatal_error_if_not(not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu),
                              "there are still F1AP DL messages to pop from DU");
    report_fatal_error_if_not(not this->get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu),
                              "there are still E1AP messages to pop from CU-UP");

    // Inject F1AP UE Context Release Request and wait for NGAP UE Context Release Request.
    if (!send_f1ap_ue_context_release_request(ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value())) {
      return false;
    }
    report_fatal_error_if_not(this->wait_for_ngap_tx_pdu(ngap_pdu),
                              "Failed to receive NGAP UE Context Release Request");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_release_request(ngap_pdu),
                              "Invalid NGAP UE Context Release Request");
    return true;
  }

  [[nodiscard]] bool send_f1ap_ue_context_release_request_and_await_ngap_pdu_session_resource_setup_response(
      const std::vector<pdu_session_id_t>& expected_pdu_sessions_to_setup,
      const std::vector<pdu_session_id_t>& expected_pdu_sessions_failed_to_setup)
  {
    report_fatal_error_if_not(not this->get_amf().try_pop_rx_pdu(ngap_pdu),
                              "there are still NGAP messages to pop from AMF");
    report_fatal_error_if_not(not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu),
                              "there are still F1AP DL messages to pop from DU");
    report_fatal_error_if_not(not this->get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu),
                              "there are still E1AP messages to pop from CU-UP");

    // Inject F1AP UE Context Release Request and wait for NGAP PDU Session Resource Setup Response.
    if (!send_f1ap_ue_context_release_request(ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value())) {
      return false;
    }
    bool result = this->wait_for_ngap_tx_pdu(ngap_pdu);
    report_fatal_error_if_not(result, "Failed to receive PDU Session Resource Setup Response");
    report_fatal_error_if_not(test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu),
                              "Invalid PDU Session Resource Setup Response");
    report_fatal_error_if_not(test_helpers::is_expected_pdu_session_resource_setup_response(
                                  ngap_pdu, expected_pdu_sessions_to_setup, expected_pdu_sessions_failed_to_setup),
                              "Unsuccessful PDU Session Resource Setup Response");
    return true;
  }

  [[nodiscard]] bool await_ngap_ue_context_release_request()
  {
    report_fatal_error_if_not(this->wait_for_ngap_tx_pdu(ngap_pdu),
                              "Failed to receive NGAP UE Context Release Request");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_release_request(ngap_pdu),
                              "Invalid NGAP UE Context Release Request");
    return true;
  }

  [[nodiscard]] bool send_e1ap_bearer_context_release_request(gnb_cu_cp_ue_e1ap_id_t cu_cp_ue_id_,
                                                              gnb_cu_up_ue_e1ap_id_t cu_up_ue_id_)
  {
    // Inject E1AP Bearer Context Release Request.
    get_cu_up(cu_up_idx).push_tx_pdu(generate_bearer_context_release_request(cu_cp_ue_id_, cu_up_ue_id_));
    return true;
  }

  [[nodiscard]] bool send_e1ap_bearer_context_release_request_and_await_ngap_ue_context_release_request()
  {
    report_fatal_error_if_not(not this->get_amf().try_pop_rx_pdu(ngap_pdu),
                              "there are still NGAP messages to pop from AMF");
    report_fatal_error_if_not(not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu),
                              "there are still F1AP DL messages to pop from DU");
    report_fatal_error_if_not(not this->get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu),
                              "there are still E1AP messages to pop from CU-UP");

    // Inject E1AP Bearer Context Release Request and wait for NGAP UE Context Release Request.
    if (!send_e1ap_bearer_context_release_request(ue_ctx->cu_cp_e1ap_id.value(), ue_ctx->cu_up_e1ap_id.value())) {
      return false;
    }
    report_fatal_error_if_not(this->wait_for_ngap_tx_pdu(ngap_pdu),
                              "Failed to receive NGAP UE Context Release Request");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_release_request(ngap_pdu),
                              "Invalid NGAP UE Context Release Request");
    return true;
  }

  [[nodiscard]] bool send_error_indication_and_await_f1ap_ue_context_release_command(ngap_cause_t cause)
  {
    report_fatal_error_if_not(not this->get_amf().try_pop_rx_pdu(ngap_pdu),
                              "there are still NGAP messages to pop from AMF");
    report_fatal_error_if_not(not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu),
                              "there are still F1AP DL messages to pop from DU");
    report_fatal_error_if_not(not this->get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu),
                              "there are still E1AP messages to pop from CU-UP");

    // Inject Error Indication and wait for Bearer Context Release Command..
    get_amf().push_tx_pdu(
        generate_error_indication_message(ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), cause));
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu),
                              "Failed to receive UE Context Release Command");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_release_command(f1ap_pdu),
                              "Invalid UE Context Release Command");
    return true;
  }

  [[nodiscard]] bool send_error_indication_and_await_bearer_context_release_command(ngap_cause_t cause)
  {
    report_fatal_error_if_not(not this->get_amf().try_pop_rx_pdu(ngap_pdu),
                              "there are still NGAP messages to pop from AMF");
    report_fatal_error_if_not(not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu),
                              "there are still F1AP DL messages to pop from DU");
    report_fatal_error_if_not(not this->get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu),
                              "there are still E1AP messages to pop from CU-UP");

    // Inject Error Indication and wait for Bearer Context Release Command..
    get_amf().push_tx_pdu(
        generate_error_indication_message(ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), cause));
    report_fatal_error_if_not(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu),
                              "Failed to receive Bearer Context Release Command");
    report_fatal_error_if_not(test_helpers::is_valid_bearer_context_release_command(e1ap_pdu),
                              "Invalid Bearer Context Release Command");
    return true;
  }

  [[nodiscard]] bool timeout_rrc_setup_and_await_f1ap_ue_context_release_command()
  {
    // Fail RRC Setup (UE doesn't respond) and wait for F1AP UE Context Release Command.
    if (tick_until(
            rrc_test_timer_values.t300 + this->get_cu_cp_cfg().rrc.rrc_procedure_guard_time_ms,
            [&]() { return false; },
            false)) {
      return false;
    }
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu),
                              "Failed to receive UE Context Release Command");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_release_command(f1ap_pdu),
                              "Invalid UE Context Release Command");
    return true;
  }

  unsigned du_idx    = 0;
  unsigned cu_up_idx = 0;

  gnb_du_ue_f1ap_id_t    du_ue_id      = gnb_du_ue_f1ap_id_t::min;
  rnti_t                 crnti         = to_rnti(0x4601);
  plmn_identity          plmn          = plmn_identity::parse("99999").value();
  amf_ue_id_t            amf_ue_id     = amf_ue_id_t::min;
  gnb_cu_up_ue_e1ap_id_t cu_up_e1ap_id = gnb_cu_up_ue_e1ap_id_t::min;

  pdu_session_id_t psi = uint_to_pdu_session_id(1);
  qos_flow_id_t    qfi = uint_to_qos_flow_id(1);

  const ue_context* ue_ctx = nullptr;

  ngap_message ngap_pdu;
  f1ap_message f1ap_pdu;
  e1ap_message e1ap_pdu;
};

//----------------------------------------------------------------------------------//
// CU-CP initiated release                                                          //
//----------------------------------------------------------------------------------//

TEST_F(cu_cp_ue_context_release_test, when_ue_rrc_setup_fails_then_ue_is_released)
{
  // Inject Initial UL RRC Message Transfer containing RRC Setup Request.
  ocudu_assert(not this->get_amf().try_pop_rx_pdu(ngap_pdu), "there are still NGAP messages to pop from AMF");
  ocudu_assert(not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu), "there are still F1AP DL messages to pop from DU");

  // Inject Initial UL RRC message
  f1ap_message init_ul_rrc_msg = test_helpers::generate_init_ul_rrc_message_transfer(du_ue_id, crnti, plmn);
  test_logger.info("c-rnti={} du_ue={}: Injecting Initial UL RRC message", crnti, fmt::underlying(du_ue_id));
  get_du(du_idx).push_ul_pdu(init_ul_rrc_msg);

  // Wait for DL RRC message transfer (containing RRC Setup)
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu, std::chrono::milliseconds{1000}));
  ASSERT_TRUE(test_helpers::is_valid_dl_rrc_message_transfer_with_msg4(f1ap_pdu));

  gnb_cu_ue_f1ap_id_t cu_ue_id =
      int_to_gnb_cu_ue_f1ap_id(f1ap_pdu.pdu.init_msg().value.dl_rrc_msg_transfer()->gnb_cu_ue_f1ap_id);

  // Fail RRC Setup (UE doesn't respond) and await F1AP UE Context Release Command.
  ASSERT_TRUE(timeout_rrc_setup_and_await_f1ap_ue_context_release_command());

  // Inject F1AP UE Context Release Complete.
  ASSERT_TRUE(send_f1ap_ue_context_release_complete(cu_ue_id, du_ue_id));

  // STATUS: UE should be removed at this stage.
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.ues.size(), 0) << "UE should be removed";

  // The UE never completed RRC Setup, so it must not have decremented the RRC connection count metrics.
  ASSERT_EQ(report.dus.size(), 1);
  ASSERT_EQ(report.dus[0].rrc_metrics.mean_nof_rrc_connections, 0);
  ASSERT_EQ(report.dus[0].rrc_metrics.max_nof_rrc_connections, 0);

  // Wait for DL RRC message transfer. This should fail.
  ASSERT_FALSE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu, std::chrono::milliseconds{1000}));
}
TEST_F(cu_cp_ue_context_release_test,
       when_ue_release_was_requested_and_error_indication_is_received_then_ue_is_released)
{
  // Attach UE.
  ASSERT_TRUE(attach_ue());

  // Expire request_pdu_session_timer.
  ASSERT_FALSE(tick_until(this->get_cu_cp_cfg().ue.request_pdu_session_timeout, [&]() { return false; }, false));

  // UE release is requested from AMF.
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "Failed to receive NGAP UE Context Release Request";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_request(ngap_pdu)) << "Invalid NGAP UE Context Release Request";

  // Inject NGAP Error Indication and await F1AP UE Context Release Command.
  ASSERT_TRUE(send_error_indication_and_await_f1ap_ue_context_release_command(ngap_cause_radio_network_t::unspecified));

  // Inject F1AP UE Context Release Complete.
  ASSERT_TRUE(send_f1ap_ue_context_release_complete(ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value()));

  // STATUS: UE should be removed at this stage.
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.ues.size(), 0) << "UE should be removed";
}

TEST_F(cu_cp_ue_context_release_test,
       when_error_indication_with_cause_unknown_local_ue_ngap_id_is_received_then_ue_is_released_locally)
{
  // Attach UE and setup PDU Session.
  ASSERT_TRUE(setup_ue_pdu_session());

  // Receive Error Indication from AMF.

  // Inject NGAP Error Indication and await E1AP Bearer Context Release Command.
  ASSERT_TRUE(send_error_indication_and_await_bearer_context_release_command(
      ngap_cause_radio_network_t::unknown_local_ue_ngap_id));

  // Inject Bearer Context Release Complete and await F1AP UE Context Release Command.
  ASSERT_TRUE(send_bearer_context_release_complete_and_await_f1ap_ue_context_release_command());

  // Inject F1AP UE Context Release Complete.
  ASSERT_TRUE(send_f1ap_ue_context_release_complete(ue_ctx->cu_ue_id.value(), ue_ctx->du_ue_id.value()));

  // STATUS: UE should be removed at this stage.
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.ues.size(), 0) << "UE should be removed";
}

//----------------------------------------------------------------------------------//
// AMF initiated release                                                            //
//----------------------------------------------------------------------------------//

TEST_F(cu_cp_ue_context_release_test,
       when_ue_context_release_command_but_no_pdu_session_setup_received_then_release_succeeds)
{
  // Attach UE.
  ASSERT_TRUE(attach_ue());

  // Inject NGAP UE Context Release Command and await F1AP UE Context Release Command.
  ASSERT_TRUE(send_ngap_ue_context_release_command_and_await_f1ap_ue_context_release_command());

  // Inject F1AP UE Context Release Complete and await NGAP UE Context Release Complete.
  ASSERT_TRUE(send_f1ap_ue_context_release_complete_and_await_ngap_ue_context_release_complete());

  // STATUS: UE should be removed at this stage.
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.ues.size(), 0) << "UE should be removed";
}

TEST_F(cu_cp_ue_context_release_test,
       when_pdu_session_resource_setup_request_is_received_during_release_then_error_indication_is_sent)
{
  // Attach UE and setup PDU Session.
  ASSERT_TRUE(setup_ue_pdu_session());

  // Inject NGAP UE Context Release Command and await Bearer Context Release Command.
  ASSERT_TRUE(send_ngap_ue_context_release_command_and_await_bearer_context_release_command());

  // Inject Bearer Context Release Complete and await F1AP UE Context Release Command.
  ASSERT_TRUE(send_bearer_context_release_complete_and_await_f1ap_ue_context_release_command());

  // Inject PDU Session Resource Setup Request.
  ASSERT_TRUE(send_pdu_session_resource_setup_request());

  // Inject F1AP UE Context Release Complete and await NGAP UE Context Release Complete.
  ASSERT_TRUE(send_f1ap_ue_context_release_complete_and_await_ngap_ue_context_release_complete());

  // STATUS: UE should be removed at this stage.
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.ues.size(), 0) << "UE should be removed";

  // STATUS: An error indication should be sent to the AMF.
  ASSERT_TRUE(await_error_indication());
}

TEST_F(cu_cp_ue_context_release_test, when_ue_context_release_command_received_then_release_succeeds)
{
  // Attach UE and setup PDU Session.
  ASSERT_TRUE(setup_ue_pdu_session());

  // Inject NGAP UE Context Release Command and await Bearer Context Release Command.
  ASSERT_TRUE(send_ngap_ue_context_release_command_and_await_bearer_context_release_command());

  // Inject Bearer Context Release Complete and await F1AP UE Context Release Command.
  ASSERT_TRUE(send_bearer_context_release_complete_and_await_f1ap_ue_context_release_command());

  // Inject F1AP UE Context Release Complete and await NGAP UE Context Release Complete.
  ASSERT_TRUE(send_f1ap_ue_context_release_complete_and_await_ngap_ue_context_release_complete());

  // STATUS: UE should be removed at this stage.
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.ues.size(), 0) << "UE should be removed";
}

//----------------------------------------------------------------------------------//
// DU initiated release                                                             //
//----------------------------------------------------------------------------------//

TEST_F(cu_cp_ue_context_release_test,
       when_du_initiated_ue_context_release_received_then_ue_context_release_request_is_sent)
{
  // Attach UE and setup PDU Session.
  ASSERT_TRUE(setup_ue_pdu_session());

  // Inject F1AP UE Context Release Request and await NGAP UE Context Release Request.
  ASSERT_TRUE(send_f1ap_ue_context_release_request_and_await_ngap_ue_context_release_request());
}

TEST_F(
    cu_cp_ue_context_release_test,
    when_du_initiated_ue_context_release_received_and_ue_unknown_to_amf_then_ue_is_released_without_release_request_to_amf)
{
  // RRC connect UE without sending message to AMF.
  gnb_cu_ue_f1ap_id_t cu_ue_id = gnb_cu_ue_f1ap_id_t::min;
  {
    ocudu_assert(not this->get_amf().try_pop_rx_pdu(ngap_pdu), "there are still NGAP messages to pop from AMF");
    ocudu_assert(not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu), "there are still F1AP DL messages to pop from DU");

    // Inject Initial UL RRC message.
    f1ap_message init_ul_rrc_msg = test_helpers::generate_init_ul_rrc_message_transfer(du_ue_id, crnti, plmn);
    test_logger.info("c-rnti={} du_ue={}: Injecting Initial UL RRC message", crnti, fmt::underlying(du_ue_id));
    get_du(du_idx).push_ul_pdu(init_ul_rrc_msg);

    // Wait for DL RRC message transfer (containing RRC Setup).
    report_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu, std::chrono::milliseconds{1000}),
                        "Failed to receive DL RRC message");

    // Check if the DL RRC Message with Msg4 is valid.
    report_error_if_not(test_helpers::is_valid_dl_rrc_message_transfer_with_msg4(f1ap_pdu), "invalid DL RRC message");

    // Check if the UE Id matches.
    auto& dl_rrc_msg = *f1ap_pdu.pdu.init_msg().value.dl_rrc_msg_transfer();
    report_error_if_not(int_to_gnb_du_ue_f1ap_id(dl_rrc_msg.gnb_du_ue_f1ap_id) == du_ue_id,
                        "invalid gNB-DU-UE-F1AP-ID");
    report_error_if_not(int_to_srb_id(dl_rrc_msg.srb_id) == srb_id_t::srb0, "invalid SRB-Id");

    // Send RRC Setup Complete.
    // > Generate UL DCCH message (containing RRC Setup Complete).
    f1ap_message ul_dcch_msg = test_helpers::generate_ul_rrc_message_transfer(
        du_ue_id, cu_ue_id, srb_id_t::srb1, generate_rrc_setup_complete());
    // > Generate UL RRC Message (containing RRC Setup Complete) with PDCP SN=0.
    get_du(du_idx).push_ul_pdu(ul_dcch_msg);
  }

  // Inject F1AP UE Context Release Request.
  ASSERT_TRUE(send_f1ap_ue_context_release_request(cu_ue_id, du_ue_id));

  // No NGAP UE Context Release Request should be sent to the AMF.
  ASSERT_NE(ngap_pdu.pdu.type().value, asn1::ngap::ngap_pdu_c::types_opts::init_msg);

  // Inject F1AP UE Context Release Complete.
  ASSERT_TRUE(send_f1ap_ue_context_release_complete(cu_ue_id, du_ue_id));

  // STATUS: UE should be removed at this stage.
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.ues.size(), 0) << "UE should be removed";
}

TEST_F(cu_cp_ue_context_release_test,
       when_du_initiated_ue_context_release_received_then_ongoing_rrc_procedures_are_aborted_and_ue_is_released)
{
  // Attach UE and setup PDU Session.
  ASSERT_TRUE(setup_ue_pdu_session());

  // Setup second PDU Session but don't send RRC Reconfiguration Complete.
  {
    ngap_message pdu_session_resource_setup_request = generate_valid_pdu_session_resource_setup_request_message(
        amf_ue_id, ue_ctx->ran_ue_id.value(), {{psi, {pdu_session_type_t::ipv4, {{qfi, 9}}}}});

    // Inject PDU Session Resource Setup Request and wait for Bearer Context Modification Request.
    ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_modification_request(
        pdu_session_resource_setup_request, du_idx));

    // Inject Bearer Context Modification Response and wait for F1AP UE Context Modification Request.
    ASSERT_TRUE(send_bearer_context_modification_response_and_await_ue_context_modification_request(
        du_idx, cu_up_idx, du_ue_id, psi, drb_id_t::drb2, qfi));

    // Inject UE Context Modification Response and wait for Bearer Context Modification to be sent to CU-UP.
    ASSERT_TRUE(send_ue_context_modification_response_and_await_bearer_context_modification_request(
        du_idx, cu_up_idx, du_ue_id, crnti));

    // Inject Bearer Context Modification Response and wait for DL RRC Message (containing RRC Reconfiguration).
    ASSERT_TRUE(send_bearer_context_modification_response_and_await_rrc_reconfiguration(
        du_idx, cu_up_idx, du_ue_id, {}, {{psi, drb_id_t::drb2}}));
  }

  // Inject F1AP UE Context Release Request. This should cancel all the ongoing RRC Reconfiguration procedure and the
  // PDU Session Resource Setup Response with failed PDU sessions should be sent immediately.
  ASSERT_TRUE(send_f1ap_ue_context_release_request_and_await_ngap_pdu_session_resource_setup_response({}, {psi}));

  // Await the NGAP UE Context Release Request that was triggered by the F1AP UE Context Release Request.
  ASSERT_TRUE(await_ngap_ue_context_release_request());
}

//----------------------------------------------------------------------------------//
// CU-UP initiated release                                                          //
//----------------------------------------------------------------------------------//

TEST_F(cu_cp_ue_context_release_test,
       when_cu_up_initiated_bearer_context_release_received_then_ue_context_release_request_is_sent)
{
  // Attach UE and setup PDU Session.
  ASSERT_TRUE(setup_ue_pdu_session());

  // Inject E1AP Bearer Context Release Request and await NGAP UE Context Release Request.
  ASSERT_TRUE(send_e1ap_bearer_context_release_request_and_await_ngap_ue_context_release_request());
}

TEST_F(cu_cp_ue_context_release_test, when_pdu_session_setup_is_not_requested_then_ue_is_released)
{
  // Attach UE.
  ASSERT_TRUE(attach_ue());

  // Expire request_pdu_session_timer.
  ASSERT_FALSE(tick_until(this->get_cu_cp_cfg().ue.request_pdu_session_timeout, [&]() { return false; }, false));

  // UE release is requested from AMF.
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "Failed to receive NGAP UE Context Release Request";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_request(ngap_pdu)) << "Invalid NGAP UE Context Release Request";
}

//----------------------------------------------------------------------------------//
// CU-CP initiated release with redirection                                         //
//----------------------------------------------------------------------------------//

TEST_F(cu_cp_ue_context_release_test,
       when_release_with_nr_redirection_triggered_then_rrc_release_has_redirected_carrier_info)
{
  // Trigger RRC Release with NR redirection (arfcn=520000, SSB SCS 15kHz).
  asn1::rrc_nr::rrc_release_ies_s rrc_release;
  ASSERT_TRUE(release_with_redirection_and_get_rrc_release(
      cu_cp_release_redirect_info{cu_cp_release_redirect_nr_info{520000, subcarrier_spacing::kHz15}}, rrc_release));

  ASSERT_TRUE(rrc_release.redirected_carrier_info_present);
  ASSERT_EQ(rrc_release.redirected_carrier_info.type(), asn1::rrc_nr::redirected_carrier_info_c::types::nr);
  ASSERT_EQ(rrc_release.redirected_carrier_info.nr().carrier_freq, 520000U);
  // The release carries no suspendConfig either, so it is an idle-state release.
  ASSERT_FALSE(rrc_release.suspend_cfg_present);
  ASSERT_EQ(
      get_cu_cp().get_metrics_handler().request_metrics_report().dus[0].rrc_metrics.idle_state_rrc_release_messages, 1);
}

TEST_F(cu_cp_ue_context_release_test,
       when_release_with_eutra_redirection_triggered_then_rrc_release_has_redirected_carrier_info)
{
  // Trigger RRC Release with E-UTRA redirection to an EPC carrier (earfcn=3350).
  asn1::rrc_nr::rrc_release_ies_s rrc_release;
  ASSERT_TRUE(release_with_redirection_and_get_rrc_release(
      cu_cp_release_redirect_info{cu_cp_release_redirect_eutra_info{3350, cu_cp_eutra_cn_type::epc}}, rrc_release));

  ASSERT_TRUE(rrc_release.redirected_carrier_info_present);
  ASSERT_EQ(rrc_release.redirected_carrier_info.type(), asn1::rrc_nr::redirected_carrier_info_c::types::eutra);
  const auto& eutra_info = rrc_release.redirected_carrier_info.eutra();
  ASSERT_EQ(eutra_info.eutra_freq, 3350U);
  ASSERT_TRUE(eutra_info.cn_type_present);
  ASSERT_EQ(eutra_info.cn_type, asn1::rrc_nr::redirected_carrier_info_eutra_s::cn_type_opts::epc);
  ASSERT_FALSE(rrc_release.suspend_cfg_present);
  ASSERT_EQ(
      get_cu_cp().get_metrics_handler().request_metrics_report().dus[0].rrc_metrics.idle_state_rrc_release_messages, 1);
}

TEST_F(cu_cp_ue_context_release_test,
       when_f1_removal_request_is_received_during_bearer_context_release_then_f1_removal_response_is_sent_at_once)
{
  // Attach UE and setup PDU session.
  ASSERT_TRUE(setup_ue_pdu_session());

  // Start the UE release. The CU-UP does not answer the Bearer Context Release Command.
  ASSERT_TRUE(send_ngap_ue_context_release_command_and_await_bearer_context_release_command());

  // Inject F1 Removal Request.
  get_du(du_idx).push_ul_pdu(test_helpers::generate_f1_removal_request(0));

  // The F1 Removal Response is sent before the E1AP procedure timeout.
  const std::chrono::milliseconds max_response_time{100};
  ASSERT_LT(max_response_time, get_cu_cp_cfg().e1ap.proc_timeout);
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu, max_response_time)) << "F1 Removal Response not received";
  ASSERT_EQ(f1ap_pdu.pdu.type().value, asn1::f1ap::f1ap_pdu_c::types_opts::successful_outcome);
  ASSERT_EQ(f1ap_pdu.pdu.successful_outcome().value.type().value,
            asn1::f1ap::f1ap_elem_procs_o::successful_outcome_c::types_opts::f1_removal_resp);

  // The CU-UP answers late, and the UE is removed.
  get_cu_up(cu_up_idx).push_tx_pdu(
      generate_bearer_context_release_complete(ue_ctx->cu_cp_e1ap_id.value(), ue_ctx->cu_up_e1ap_id.value()));
  ASSERT_TRUE(tick_until(std::chrono::milliseconds{100}, [this]() {
    return this->get_cu_cp().get_metrics_handler().request_metrics_report().ues.empty();
  })) << "UE was not removed";
}

TEST_F(cu_cp_ue_context_release_test,
       when_f1_removal_request_is_received_during_bearer_context_release_then_ue_is_removed_without_cu_up_response)
{
  // Attach UE and setup PDU session.
  ASSERT_TRUE(setup_ue_pdu_session());

  // Start the UE release. The CU-UP does not answer the Bearer Context Release Command.
  ASSERT_TRUE(send_ngap_ue_context_release_command_and_await_bearer_context_release_command());

  // Inject F1 Removal Request.
  get_du(du_idx).push_ul_pdu(test_helpers::generate_f1_removal_request(0));

  // The UE is removed before the E1AP procedure timeout.
  const std::chrono::milliseconds max_removal_time{100};
  ASSERT_LT(max_removal_time, get_cu_cp_cfg().e1ap.proc_timeout);
  ASSERT_TRUE(tick_until(max_removal_time, [this]() {
    return this->get_cu_cp().get_metrics_handler().request_metrics_report().ues.empty();
  })) << "UE was not removed";
}

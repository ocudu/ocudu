// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "../common/test_helpers.h"
#include "e1ap_cu_up_test_helpers.h"
#include "lib/e1ap/common/e1ap_asn1_utils.h"
#include "tests/test_doubles/e1ap/e1ap_cu_up_test_messages.h"
#include "ocudu/adt/format.h"
#include "ocudu/asn1/e1ap/e1ap_pdu_contents.h"
#include "ocudu/ran/bcd_helper.h"
#include "ocudu/support/async/async_test_utils.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace ocuup;
using namespace asn1::e1ap;

//////////////////////////////////////////////////////////////////////////////////////
/* Handling of unsupported messages                                                 */
//////////////////////////////////////////////////////////////////////////////////////

TEST_F(e1ap_cu_up_test, when_unsupported_init_msg_received_then_message_ignored)
{
  // Set last message of PDU notifier to successful outcome.
  e1ap_gw.last_tx_e1ap_pdu.pdu.set_init_msg();

  // Generate unupported E1AP PDU.
  e1ap_message unsupported_msg = {};
  unsupported_msg.pdu.set_init_msg();

  e1ap->handle_message(unsupported_msg);

  // Check that PDU has not been forwarded.
  EXPECT_EQ(e1ap_gw.last_tx_e1ap_pdu.pdu.type(), asn1::e1ap::e1ap_pdu_c::types_opts::options::init_msg);
}

TEST_F(e1ap_cu_up_test, when_unsupported_successful_outcome_received_then_message_ignored)
{
  // Set last message of PDU notifier to init_msg.
  e1ap_gw.last_tx_e1ap_pdu.pdu.set_init_msg();

  // Generate unupported E1AP PDU.
  e1ap_message unsupported_msg = {};
  unsupported_msg.pdu.set_successful_outcome();

  e1ap->handle_message(unsupported_msg);

  // Check that PDU has not been forwarded.
  EXPECT_EQ(e1ap_gw.last_tx_e1ap_pdu.pdu.type(), asn1::e1ap::e1ap_pdu_c::types_opts::options::init_msg);
}

TEST_F(e1ap_cu_up_test, when_unsupported_unsuccessful_outcome_received_then_message_ignored)
{
  // Set last message of PDU notifier to init_msg.
  e1ap_gw.last_tx_e1ap_pdu.pdu.set_init_msg();

  // Generate unupported E1AP PDU.
  e1ap_message unsupported_msg = {};
  unsupported_msg.pdu.set_unsuccessful_outcome();

  e1ap->handle_message(unsupported_msg);

  // Check that PDU has not been forwarded.
  EXPECT_EQ(e1ap_gw.last_tx_e1ap_pdu.pdu.type(), asn1::e1ap::e1ap_pdu_c::types_opts::options::init_msg);
}

//////////////////////////////////////////////////////////////////////////////////////
/* Handling of E1 Setup                                                             */
//////////////////////////////////////////////////////////////////////////////////////

/// Test the successful CU-UP initiated E1 setup
TEST_F(e1ap_cu_up_test, when_cu_up_started_then_e1_setup_request_sent)
{
  run_e1_setup_procedure();

  // Check the generated PDU is indeed the E1 Setup Request.
  ASSERT_EQ(e1ap_gw.last_tx_e1ap_pdu.pdu.type(), asn1::e1ap::e1ap_pdu_c::types_opts::options::init_msg);
  ASSERT_EQ(e1ap_gw.last_tx_e1ap_pdu.pdu.init_msg().value.type(),
            asn1::e1ap::e1ap_elem_procs_o::init_msg_c::types_opts::options::gnb_cu_up_e1_setup_request);
}

/// Test that a single PLMN in the setup request is present in the transmitted E1 Setup Request PDU
TEST_F(e1ap_cu_up_test, when_single_plmn_configured_then_present_in_e1_setup_request)
{
  const std::string      plmn = "00202";
  cu_up_e1_setup_request req  = generate_cu_up_e1_setup_request();
  req.supported_plmns.push_back({plmn, {}, {}, {}});

  bool ret = e1ap->connect_to_cu_cp();
  ocudu_assert(ret, "Failed to connect to CU-CP");
  async_task<cu_up_e1_setup_response>         t = e1ap->handle_cu_up_e1_setup_request(req);
  lazy_task_launcher<cu_up_e1_setup_response> t_launcher(t);
  unsigned                                    transaction_id = get_transaction_id(e1ap_gw.last_tx_e1ap_pdu.pdu).value();
  e1ap_message                                e1_setup_response = generate_cu_up_e1_setup_response(transaction_id);
  e1ap->handle_message(e1_setup_response);

  auto& setup_req = e1ap_gw.last_tx_e1ap_pdu.pdu.init_msg().value.gnb_cu_up_e1_setup_request();
  ASSERT_EQ(setup_req->supported_plmns.size(), 1U);
  EXPECT_EQ(setup_req->supported_plmns[0].plmn_id.to_number(), bcd_helper::plmn_string_to_bcd(plmn));
}

/// Test that a received E1 Setup Failure reports its cause and Time to Wait to the E1 Setup caller.
TEST_F(e1ap_cu_up_test, when_e1_setup_fails_then_response_carries_cause_and_time_to_wait)
{
  cu_up_e1_setup_request req = generate_cu_up_e1_setup_request();

  bool ret = e1ap->connect_to_cu_cp();
  ocudu_assert(ret, "Failed to connect to CU-CP");
  async_task<cu_up_e1_setup_response>         t = e1ap->handle_cu_up_e1_setup_request(req);
  lazy_task_launcher<cu_up_e1_setup_response> t_launcher(t);

  e1ap_message fail;
  fail.pdu.set_unsuccessful_outcome().load_info_obj(ASN1_E1AP_ID_GNB_CU_UP_E1_SETUP);
  auto& setup_fail                   = fail.pdu.unsuccessful_outcome().value.gnb_cu_up_e1_setup_fail();
  setup_fail->transaction_id         = get_transaction_id(e1ap_gw.last_tx_e1ap_pdu.pdu).value();
  setup_fail->cause.set_misc().value = asn1::e1ap::cause_misc_opts::om_intervention;
  setup_fail->time_to_wait_present   = true;
  setup_fail->time_to_wait.value     = asn1::e1ap::time_to_wait_opts::v10s;
  e1ap->handle_message(fail);

  ASSERT_TRUE(t.ready());
  ASSERT_FALSE(t.get().success);
  EXPECT_EQ(t.get().cause, e1ap_cause_t{cause_misc_t::om_intervention});
  EXPECT_EQ(t.get().time_to_wait, std::chrono::seconds{10});
}

/// Test that multiple PLMNs in the setup request are all present in the transmitted E1 Setup Request PDU
TEST_F(e1ap_cu_up_test, when_multiple_plmns_configured_then_all_present_in_e1_setup_request)
{
  // Build a setup request with two PLMNs.
  cu_up_e1_setup_request request_msg = generate_cu_up_e1_setup_request();
  const std::string      plmn1       = "00101";
  const std::string      plmn2       = "00202";
  request_msg.supported_plmns.push_back({plmn1, {}, {}, {}});
  request_msg.supported_plmns.push_back({plmn2, {}, {}, {}});

  // Connect and send the setup request.
  bool ret = e1ap->connect_to_cu_cp();
  ocudu_assert(ret, "Failed to connect to CU-CP");
  async_task<cu_up_e1_setup_response>         t = e1ap->handle_cu_up_e1_setup_request(request_msg);
  lazy_task_launcher<cu_up_e1_setup_response> t_launcher(t);
  unsigned                                    transaction_id = get_transaction_id(e1ap_gw.last_tx_e1ap_pdu.pdu).value();
  e1ap_message                                e1_setup_response = generate_cu_up_e1_setup_response(transaction_id);
  e1ap->handle_message(e1_setup_response);

  // Inspect the transmitted ASN.1 PDU.
  auto& setup_req = e1ap_gw.last_tx_e1ap_pdu.pdu.init_msg().value.gnb_cu_up_e1_setup_request();
  ASSERT_EQ(setup_req->supported_plmns.size(), 2U);
  EXPECT_EQ(setup_req->supported_plmns[0].plmn_id.to_number(), bcd_helper::plmn_string_to_bcd(plmn1));
  EXPECT_EQ(setup_req->supported_plmns[1].plmn_id.to_number(), bcd_helper::plmn_string_to_bcd(plmn2));
}

//////////////////////////////////////////////////////////////////////////////////////
/* Handling of Bearer Context Messages                                              */
//////////////////////////////////////////////////////////////////////////////////////

TEST_F(e1ap_cu_up_test, when_valid_bearer_context_setup_received_then_bearer_context_setup_response_is_sent)
{
  run_e1_setup_procedure();

  test_logger.info("TEST: Receive BearerContextSetupRequest message...");

  // Receive BearerContextSetupRequest message.
  e1ap_message bearer_context_setup = generate_bearer_context_setup_request(9);
  e1ap->handle_message(bearer_context_setup);

  // Check if BearerContextSetupRequest was forwarded to UE manager.
  ASSERT_EQ(cu_up_notifier.last_bearer_context_setup_request.serving_plmn, "20899"); // this is the human readable PLMN.

  // Check the generated PDU is indeed the Bearer Context Setup response.
  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::successful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::successful_outcome_c::types_opts::options::bearer_context_setup_resp,
            e1ap_gw.last_tx_e1ap_pdu.pdu.successful_outcome().value.type());

  ASSERT_EQ(e1ap_gw.last_tx_e1ap_pdu.pdu.successful_outcome()
                .value.bearer_context_setup_resp()
                ->sys_bearer_context_setup_resp.ng_ran_bearer_context_setup_resp()
                .pdu_session_res_setup_list[0]
                .drb_setup_list_ng_ran.size(),
            1);
}

TEST_F(e1ap_cu_up_test, when_invalid_bearer_context_setup_received_then_bearer_context_setup_failure_is_sent)
{
  run_e1_setup_procedure();

  test_logger.info("TEST: Receive BearerContextSetupRequest message...");

  // Receive BearerContextSetupRequest message.
  e1ap_message bearer_context_setup = generate_invalid_bearer_context_setup_request(9);
  e1ap->handle_message(bearer_context_setup);

  // Check the generated PDU is indeed the Bearer Context Setup Failure.
  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::unsuccessful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::unsuccessful_outcome_c::types_opts::options::bearer_context_setup_fail,
            e1ap_gw.last_tx_e1ap_pdu.pdu.unsuccessful_outcome().value.type());
}

TEST_F(e1ap_cu_up_test,
       when_invalid_bearer_context_setup_inactivity_timer_received_then_bearer_context_setup_failure_is_sent)
{
  run_e1_setup_procedure();

  test_logger.info("TEST: Receive BearerContextSetupRequest message...");

  // Receive BearerContextSetupRequest message.
  e1ap_message bearer_context_setup = generate_invalid_bearer_context_setup_request_inactivity_timer(9);
  e1ap->handle_message(bearer_context_setup);

  // Check the generated PDU is indeed the Bearer Context Setup Failure.
  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::unsuccessful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::unsuccessful_outcome_c::types_opts::options::bearer_context_setup_fail,
            e1ap_gw.last_tx_e1ap_pdu.pdu.unsuccessful_outcome().value.type());
}

/// Returns the PDCP configuration of the first DRB of a Bearer Context Setup Request.
static asn1::e1ap::pdcp_cfg_s& first_drb_pdcp_cfg(e1ap_message& bearer_context_setup)
{
  return bearer_context_setup.pdu.init_msg()
      .value.bearer_context_setup_request()
      ->sys_bearer_context_setup_request.ng_ran_bearer_context_setup_request()
      .pdu_session_res_to_setup_list[0]
      .drb_to_setup_list_ng_ran[0]
      .pdcp_cfg;
}

TEST_F(e1ap_cu_up_test, when_bearer_context_setup_with_rlc_tm_received_then_bearer_context_setup_failure_is_sent)
{
  run_e1_setup_procedure();

  // RLC TM is a valid ASN.1 value, but not supported for a DRB.
  e1ap_message bearer_context_setup                 = generate_bearer_context_setup_request(9);
  first_drb_pdcp_cfg(bearer_context_setup).rlc_mode = asn1::e1ap::rlc_mode_opts::rlc_tm;
  e1ap->handle_message(bearer_context_setup);

  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::unsuccessful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::unsuccessful_outcome_c::types_opts::options::bearer_context_setup_fail,
            e1ap_gw.last_tx_e1ap_pdu.pdu.unsuccessful_outcome().value.type());
}

TEST_F(e1ap_cu_up_test,
       when_bearer_context_setup_with_unsupported_pdcp_sn_size_received_then_bearer_context_setup_failure_is_sent)
{
  run_e1_setup_procedure();

  // A PDCP SN size of the ASN.1 extension, which the CU-UP does not support.
  e1ap_message bearer_context_setup                        = generate_bearer_context_setup_request(9);
  first_drb_pdcp_cfg(bearer_context_setup).pdcp_sn_size_ul = asn1::e1ap::pdcp_sn_size_opts::s_neg7;
  e1ap->handle_message(bearer_context_setup);

  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::unsuccessful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::unsuccessful_outcome_c::types_opts::options::bearer_context_setup_fail,
            e1ap_gw.last_tx_e1ap_pdu.pdu.unsuccessful_outcome().value.type());
}

/// Returns the NG UL UP TNL Information of the first PDU session of a Bearer Context Setup Request.
static asn1::e1ap::up_tnl_info_c& first_pdu_session_ng_ul_up_tnl_info(e1ap_message& bearer_context_setup)
{
  return bearer_context_setup.pdu.init_msg()
      .value.bearer_context_setup_request()
      ->sys_bearer_context_setup_request.ng_ran_bearer_context_setup_request()
      .pdu_session_res_to_setup_list[0]
      .ng_ul_up_tnl_info;
}

TEST_F(
    e1ap_cu_up_test,
    when_bearer_context_setup_with_too_long_transport_layer_address_received_then_bearer_context_setup_failure_is_sent)
{
  run_e1_setup_procedure();

  // The TransportLayerAddress is extensible, so a peer may send more than 160 bits.
  e1ap_message bearer_context_setup = generate_bearer_context_setup_request(9);
  first_pdu_session_ng_ul_up_tnl_info(bearer_context_setup).gtp_tunnel().transport_layer_address.resize(168);
  e1ap->handle_message(bearer_context_setup);

  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::unsuccessful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::unsuccessful_outcome_c::types_opts::options::bearer_context_setup_fail,
            e1ap_gw.last_tx_e1ap_pdu.pdu.unsuccessful_outcome().value.type());
}

TEST_F(e1ap_cu_up_test,
       when_bearer_context_setup_with_up_tnl_info_choice_extension_received_then_bearer_context_setup_failure_is_sent)
{
  run_e1_setup_procedure();

  e1ap_message bearer_context_setup = generate_bearer_context_setup_request(9);
  first_pdu_session_ng_ul_up_tnl_info(bearer_context_setup).set_choice_ext();
  e1ap->handle_message(bearer_context_setup);

  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::unsuccessful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::unsuccessful_outcome_c::types_opts::options::bearer_context_setup_fail,
            e1ap_gw.last_tx_e1ap_pdu.pdu.unsuccessful_outcome().value.type());
}

TEST_F(e1ap_cu_up_test, when_bearer_context_modification_without_integrity_algorithm_received_then_response_is_sent)
{
  run_e1_setup_procedure();
  this->setup_bearer(9);

  // The integrity protection algorithm of the security information is optional.
  e1ap_message bearer_context_modification = generate_bearer_context_modification_request(9, 0);
  auto&        mod_request           = bearer_context_modification.pdu.init_msg().value.bearer_context_mod_request();
  mod_request->security_info_present = true;
  mod_request->security_info.security_algorithm.ciphering_algorithm = asn1::e1ap::ciphering_algorithm_e::nea0;
  mod_request->security_info.security_algorithm.integrity_protection_algorithm_present = false;
  mod_request->security_info.up_securitykey.encryption_key.from_string("a6ae39efbe0d424cd85f4a9c3aee0414");
  e1ap->handle_message(bearer_context_modification);

  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::successful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::successful_outcome_c::types_opts::options::bearer_context_mod_resp,
            e1ap_gw.last_tx_e1ap_pdu.pdu.successful_outcome().value.type());
}

TEST_F(e1ap_cu_up_test,
       when_valid_bearer_context_modification_received_then_bearer_context_modification_response_is_sent)
{
  run_e1_setup_procedure();

  // Setup Bearer Context.
  this->setup_bearer(9);

  test_logger.info("TEST: Receive BearerContextModificationRequest message...");

  // Receive BearerContextModificationRequest.
  e1ap_message bearer_context_modification = generate_bearer_context_modification_request(9, 0);
  e1ap->handle_message(bearer_context_modification);

  // Check the generated PDU is indeed the Bearer Context Modification Response.
  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::successful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::successful_outcome_c::types_opts::options::bearer_context_mod_resp,
            e1ap_gw.last_tx_e1ap_pdu.pdu.successful_outcome().value.type());
}

TEST_F(e1ap_cu_up_test,
       when_invalid_bearer_context_modification_received_then_bearer_context_modification_failure_is_sent)
{
  run_e1_setup_procedure();

  // Setup Bearer Context.
  this->setup_bearer(9);

  test_logger.info("TEST: Receive BearerContextModificationRequest message...");

  // Receive BearerContextModificationRequest message
  e1ap_message bearer_context_modification = generate_invalid_bearer_context_modification_request(9, 0);
  e1ap->handle_message(bearer_context_modification);

  // Check the generated PDU is indeed the Bearer Context Modification Failure
  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::unsuccessful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::unsuccessful_outcome_c::types_opts::options::bearer_context_mod_fail,
            e1ap_gw.last_tx_e1ap_pdu.pdu.unsuccessful_outcome().value.type());
}

/// Verify that ng_ul_up_tnl_info in a pdu_session_res_to_modify_item is correctly decoded and forwarded to the
/// CU-UP notifier. This covers the E1AP ASN1 deserialization path added for the Xn path switch NG-U (N3) tunnel update.
TEST_F(e1ap_cu_up_test,
       when_bearer_context_modification_with_ng_ul_up_tnl_info_received_then_info_is_decoded_and_forwarded)
{
  run_e1_setup_procedure();
  this->setup_bearer(9);

  constexpr uint32_t    upf_teid = 0xdeadbeef;
  constexpr const char* upf_addr = "192.168.1.100";

  e1ap_message bearer_context_modification =
      generate_bearer_context_modification_request_with_ng_ul_tnl(9, upf_teid, upf_addr);
  e1ap->handle_message(bearer_context_modification);

  // The modification response must indicate success.
  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::successful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::successful_outcome_c::types_opts::options::bearer_context_mod_resp,
            e1ap_gw.last_tx_e1ap_pdu.pdu.successful_outcome().value.type());

  // Verify the decoded ng_ul_up_tnl_info was forwarded to the CU-UP notifier.
  const auto& mod_req = cu_up_notifier.last_bearer_context_modification_request;
  ASSERT_TRUE(mod_req.ng_ran_bearer_context_mod_request.has_value());
  const auto& pdu_session_res_to_mod_list =
      mod_req.ng_ran_bearer_context_mod_request.value().pdu_session_res_to_modify_list;
  ASSERT_EQ(pdu_session_res_to_mod_list.size(), 1U);

  const auto& session_item = *pdu_session_res_to_mod_list.begin();
  ASSERT_TRUE(session_item.ng_ul_up_tnl_info.has_value());
  EXPECT_EQ(session_item.ng_ul_up_tnl_info.value().gtp_teid.value(), upf_teid);
  EXPECT_EQ(session_item.ng_ul_up_tnl_info.value().tp_address.to_string(), upf_addr);
}

TEST_F(e1ap_cu_up_test, when_bearer_context_modification_with_pdcp_count_reset_received_then_reset_is_forwarded)
{
  run_e1_setup_procedure();
  this->setup_bearer(9);

  e1ap_message bearer_context_modification = generate_bearer_context_modification_request(9, 0);
  auto&        asn1_drb_to_mod             = bearer_context_modification.pdu.init_msg()
                              .value.bearer_context_mod_request()
                              ->sys_bearer_context_mod_request.ng_ran_bearer_context_mod_request()
                              .pdu_session_res_to_modify_list[0]
                              .drb_to_modify_list_ng_ran[0];
  asn1_drb_to_mod.ie_exts_present                  = true;
  asn1_drb_to_mod.ie_exts.pdcp_count_reset_present = true;
  asn1_drb_to_mod.ie_exts.pdcp_count_reset.value   = asn1::e1ap::pdcp_count_reset_opts::true_value;
  e1ap->handle_message(bearer_context_modification);

  // The modification response must indicate success.
  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::successful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());

  // Verify the decoded PDCP COUNT reset was forwarded to the CU-UP notifier.
  const auto& mod_req = cu_up_notifier.last_bearer_context_modification_request;
  ASSERT_TRUE(mod_req.ng_ran_bearer_context_mod_request.has_value());
  const auto& session_item = *mod_req.ng_ran_bearer_context_mod_request->pdu_session_res_to_modify_list.begin();
  ASSERT_EQ(session_item.drb_to_modify_list_ng_ran.size(), 1U);
  EXPECT_TRUE(session_item.drb_to_modify_list_ng_ran.begin()->pdcp_count_reset);
}

/// Negative: when ng_ul_up_tnl_info is absent in a pdu_session_res_to_modify_item, the field must not be set in the
/// decoded output (no phantom population of the optional).
TEST_F(e1ap_cu_up_test,
       when_bearer_context_modification_without_ng_ul_up_tnl_info_received_then_field_is_absent_in_decoded_request)
{
  run_e1_setup_procedure();
  this->setup_bearer(9);

  // The standard modification request does NOT set ng_ul_up_tnl_info_present.
  e1ap_message bearer_context_modification = generate_bearer_context_modification_request(9, 0);
  e1ap->handle_message(bearer_context_modification);

  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::successful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());

  const auto& mod_req = cu_up_notifier.last_bearer_context_modification_request;
  ASSERT_TRUE(mod_req.ng_ran_bearer_context_mod_request.has_value());
  const auto& pdu_session_res_to_mod_list =
      mod_req.ng_ran_bearer_context_mod_request.value().pdu_session_res_to_modify_list;
  ASSERT_EQ(pdu_session_res_to_mod_list.size(), 1U);

  const auto& session_item = *pdu_session_res_to_mod_list.begin();
  EXPECT_FALSE(session_item.ng_ul_up_tnl_info.has_value());
}

/// Verify that the PDU session level data forwarding info of a pdu_session_res_to_modify_item is decoded and forwarded
/// to the CU-UP notifier. This is the endpoint the source node sends the data it still holds for the UE to
/// (TS 37.483 section 9.3.2.6).
TEST_F(e1ap_cu_up_test,
       when_bearer_context_modification_with_data_forwarding_info_received_then_info_is_decoded_and_forwarded)
{
  run_e1_setup_procedure();
  this->setup_bearer(9);

  constexpr uint32_t    fwd_teid    = 0x20000283;
  constexpr const char* fwd_addr    = "192.168.1.100";
  const qos_flow_id_t   qos_flow_id = uint_to_qos_flow_id(1);

  e1ap_message bearer_context_modification =
      generate_bearer_context_modification_request_with_data_forwarding_info(9, fwd_teid, fwd_addr, qos_flow_id);
  e1ap->handle_message(bearer_context_modification);

  // The modification response must indicate success.
  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::successful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::successful_outcome_c::types_opts::options::bearer_context_mod_resp,
            e1ap_gw.last_tx_e1ap_pdu.pdu.successful_outcome().value.type());

  // Verify the decoded forwarding info was forwarded to the CU-UP notifier.
  const auto& mod_req = cu_up_notifier.last_bearer_context_modification_request;
  ASSERT_TRUE(mod_req.ng_ran_bearer_context_mod_request.has_value());
  const auto& pdu_session_res_to_mod_list =
      mod_req.ng_ran_bearer_context_mod_request.value().pdu_session_res_to_modify_list;
  ASSERT_EQ(pdu_session_res_to_mod_list.size(), 1U);

  const auto& session_item = *pdu_session_res_to_mod_list.begin();
  ASSERT_TRUE(session_item.pdu_session_data_forwarding_info.has_value());
  ASSERT_TRUE(session_item.pdu_session_data_forwarding_info->dl_data_forwarding.has_value());
  EXPECT_EQ(session_item.pdu_session_data_forwarding_info->dl_data_forwarding->gtp_teid.value(), fwd_teid);
  EXPECT_EQ(session_item.pdu_session_data_forwarding_info->dl_data_forwarding->tp_address.to_string(), fwd_addr);
  EXPECT_FALSE(session_item.pdu_session_data_forwarding_info->ul_data_forwarding.has_value());

  ASSERT_EQ(session_item.pdu_session_data_forwarding_info->data_forwarding_to_ng_ran_qos_flow_info_list.size(), 1U);
  EXPECT_EQ(session_item.pdu_session_data_forwarding_info->data_forwarding_to_ng_ran_qos_flow_info_list[0],
            qos_flow_id);
}

/// Negative: when the data forwarding info is absent, the field must not be set in the decoded output.
TEST_F(e1ap_cu_up_test, when_bearer_context_modification_without_data_forwarding_info_received_then_field_is_absent)
{
  run_e1_setup_procedure();
  this->setup_bearer(9);

  e1ap_message bearer_context_modification = generate_bearer_context_modification_request(9, 0);
  e1ap->handle_message(bearer_context_modification);

  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::successful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());

  const auto& mod_req = cu_up_notifier.last_bearer_context_modification_request;
  ASSERT_TRUE(mod_req.ng_ran_bearer_context_mod_request.has_value());
  const auto& pdu_session_res_to_mod_list =
      mod_req.ng_ran_bearer_context_mod_request.value().pdu_session_res_to_modify_list;
  ASSERT_EQ(pdu_session_res_to_mod_list.size(), 1U);

  EXPECT_FALSE(pdu_session_res_to_mod_list.begin()->pdu_session_data_forwarding_info.has_value());
}

TEST_F(e1ap_cu_up_test, when_valid_bearer_context_release_command_received_then_bearer_context_release_complete_is_sent)
{
  run_e1_setup_procedure();

  // Setup Bearer Context.
  this->setup_bearer(9);

  test_logger.info("TEST: Receive BearerContextReleaseCommand message...");

  // Receive BearerContextReleaseCommand.
  e1ap_message bearer_context_release_cmd = generate_bearer_context_release_command(9, 0);
  e1ap->handle_message(bearer_context_release_cmd);

  // Check the generated PDU is indeed the Bearer Context Release Complete.
  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::successful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::successful_outcome_c::types_opts::options::bearer_context_release_complete,
            e1ap_gw.last_tx_e1ap_pdu.pdu.successful_outcome().value.type());
}

TEST_F(e1ap_cu_up_test,
       when_valid_bearer_context_release_command_received_twice_then_bearer_context_release_complete_is_sent_twice)
{
  run_e1_setup_procedure();

  // Setup Bearer Context.
  this->setup_bearer(9);

  test_logger.info("TEST: Receive BearerContextReleaseCommand message...");

  // Receive first BearerContextReleaseCommand.
  {
    e1ap_message bearer_context_release_cmd = generate_bearer_context_release_command(9, 0);
    e1ap->handle_message(bearer_context_release_cmd);

    // Check the generated PDU is indeed the Bearer Context Release Complete.
    ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::successful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
    ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::successful_outcome_c::types_opts::options::bearer_context_release_complete,
              e1ap_gw.last_tx_e1ap_pdu.pdu.successful_outcome().value.type());
  }

  // Receive second Bearer Context Release Command. The bearer context no longer exists, but it should still reply with
  // Bearer Context Release complete.
  {
    e1ap_message bearer_context_release_cmd = generate_bearer_context_release_command(9, 0);
    e1ap->handle_message(bearer_context_release_cmd);

    // Check the generated PDU is indeed the Bearer Context Release Complete.
    ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::successful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
    ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::successful_outcome_c::types_opts::options::bearer_context_release_complete,
              e1ap_gw.last_tx_e1ap_pdu.pdu.successful_outcome().value.type());
  }
}

TEST_F(e1ap_cu_up_test, when_valid_full_e1_reset_received_then_reset_ack_sent)
{
  run_e1_setup_procedure();

  // Setup Bearer Context.
  this->setup_bearer(9);

  // Receive E1 Reset message.
  e1ap_message e1_reset = generate_e1_reset({});
  e1ap->handle_message(e1_reset);

  // Check the generated PDU is indeed the E1 Reset ACK.
  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::successful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::successful_outcome_c::types_opts::options::reset_ack,
            e1ap_gw.last_tx_e1ap_pdu.pdu.successful_outcome().value.type());
}

TEST_F(e1ap_cu_up_test, when_valid_part_of_e1_reset_received_then_reset_ack_sent)
{
  run_e1_setup_procedure();

  // Setup Bearer Context.
  this->setup_bearer(9);

  // Receive E1 Reset message.
  e1ap_message e1_reset = generate_e1_reset({{gnb_cu_cp_ue_e1ap_id_t{0}, gnb_cu_up_ue_e1ap_id_t{0}}});
  e1ap->handle_message(e1_reset);

  // Check the generated PDU is indeed the E1 Reset ACK.
  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::successful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::successful_outcome_c::types_opts::options::reset_ack,
            e1ap_gw.last_tx_e1ap_pdu.pdu.successful_outcome().value.type());
}

TEST_F(e1ap_cu_up_test, when_part_of_e1_reset_received_then_reset_ack_lists_the_reset_ues)
{
  run_e1_setup_procedure();
  this->setup_bearer(9);

  // Receive E1 Reset message for the UE and for an unknown UE.
  e1ap_message e1_reset = generate_e1_reset({{gnb_cu_cp_ue_e1ap_id_t{9}, gnb_cu_up_ue_e1ap_id_t{0}},
                                             {gnb_cu_cp_ue_e1ap_id_t{100}, gnb_cu_up_ue_e1ap_id_t{100}}});
  e1ap->handle_message(e1_reset);

  // Check the E1 Reset ACK lists both UE associations in the received order.
  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::successful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::successful_outcome_c::types_opts::options::reset_ack,
            e1ap_gw.last_tx_e1ap_pdu.pdu.successful_outcome().value.type());
  const asn1::e1ap::reset_ack_s& reset_ack = e1ap_gw.last_tx_e1ap_pdu.pdu.successful_outcome().value.reset_ack();
  ASSERT_TRUE(reset_ack->ue_associated_lc_e1_conn_list_res_ack_present);
  ASSERT_EQ(reset_ack->ue_associated_lc_e1_conn_list_res_ack.size(), 2U);
  const asn1::e1ap::ue_associated_lc_e1_conn_item_s& first_item =
      reset_ack->ue_associated_lc_e1_conn_list_res_ack[0]->ue_associated_lc_e1_conn_item();
  ASSERT_TRUE(first_item.gnb_cu_cp_ue_e1ap_id_present);
  ASSERT_TRUE(first_item.gnb_cu_up_ue_e1ap_id_present);
  ASSERT_EQ(first_item.gnb_cu_cp_ue_e1ap_id, 9U);
  ASSERT_EQ(first_item.gnb_cu_up_ue_e1ap_id, 0U);
  const asn1::e1ap::ue_associated_lc_e1_conn_item_s& second_item =
      reset_ack->ue_associated_lc_e1_conn_list_res_ack[1]->ue_associated_lc_e1_conn_item();
  ASSERT_EQ(second_item.gnb_cu_cp_ue_e1ap_id, 100U);
  ASSERT_EQ(second_item.gnb_cu_up_ue_e1ap_id, 100U);
}

TEST_F(e1ap_cu_up_test, when_part_of_e1_reset_received_then_no_ue_associated_message_is_sent_for_the_reset_ue)
{
  run_e1_setup_procedure();
  this->setup_bearer(9);

  e1ap_message e1_reset = generate_e1_reset({{gnb_cu_cp_ue_e1ap_id_t{9}, gnb_cu_up_ue_e1ap_id_t{0}}});
  e1ap->handle_message(e1_reset);

  // The DL data notification of the reset UE is dropped, so the last PDU is still the E1 Reset ACK.
  e1ap->handle_dl_data_notification_required(cu_up_ue_index_t{0});
  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::successful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::successful_outcome_c::types_opts::options::reset_ack,
            e1ap_gw.last_tx_e1ap_pdu.pdu.successful_outcome().value.type());
}

TEST_F(e1ap_cu_up_test, when_part_of_e1_reset_identifies_ue_only_by_cu_cp_id_then_no_ue_associated_message_is_sent)
{
  run_e1_setup_procedure();
  this->setup_bearer(9);

  e1ap_message e1_reset = generate_e1_reset({{gnb_cu_cp_ue_e1ap_id_t{9}, gnb_cu_up_ue_e1ap_id_t::invalid}});
  e1ap->handle_message(e1_reset);

  // The DL data notification of the reset UE is dropped, so the last PDU is still the E1 Reset ACK.
  e1ap->handle_dl_data_notification_required(cu_up_ue_index_t{0});
  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::successful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::successful_outcome_c::types_opts::options::reset_ack,
            e1ap_gw.last_tx_e1ap_pdu.pdu.successful_outcome().value.type());
}

TEST_F(e1ap_cu_up_test, when_full_e1_reset_received_then_no_ue_associated_message_is_sent_for_the_reset_ue)
{
  run_e1_setup_procedure();
  this->setup_bearer(9);

  e1ap_message e1_reset = generate_e1_reset({});
  e1ap->handle_message(e1_reset);

  // The DL data notification of the reset UE is dropped, so the last PDU is still the E1 Reset ACK.
  e1ap->handle_dl_data_notification_required(cu_up_ue_index_t{0});
  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::successful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::successful_outcome_c::types_opts::options::reset_ack,
            e1ap_gw.last_tx_e1ap_pdu.pdu.successful_outcome().value.type());
}

TEST_F(e1ap_cu_up_test, when_ue_index_is_reused_after_e1_reset_then_new_bearer_context_ids_are_used)
{
  run_e1_setup_procedure();
  this->setup_bearer(9);

  e1ap_message e1_reset = generate_e1_reset({{gnb_cu_cp_ue_e1ap_id_t{9}, gnb_cu_up_ue_e1ap_id_t{0}}});
  e1ap->handle_message(e1_reset);

  // Set up a new bearer context. The CU-UP reuses the UE index of the reset UE.
  this->setup_bearer(10);

  e1ap->handle_dl_data_notification_required(cu_up_ue_index_t{0});
  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::init_msg, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::init_msg_c::types_opts::options::dl_data_notif,
            e1ap_gw.last_tx_e1ap_pdu.pdu.init_msg().value.type());
  ASSERT_EQ(e1ap_gw.last_tx_e1ap_pdu.pdu.init_msg().value.dl_data_notif()->gnb_cu_cp_ue_e1ap_id, 10U);
}

TEST_F(e1ap_cu_up_test, when_e1_connection_is_lost_then_no_ue_associated_message_is_sent)
{
  run_e1_setup_procedure();
  this->setup_bearer(9);
  e1ap_message last_pdu_before_loss = e1ap_gw.last_tx_e1ap_pdu;

  // Drop the E1 TNL association.
  e1ap_gw.drop_connection();
  cu_up_worker.run_pending_tasks();

  // The DL data notification of the UE is dropped, so the last PDU is unchanged.
  e1ap->handle_dl_data_notification_required(cu_up_ue_index_t{0});
  ASSERT_EQ(e1ap_gw.last_tx_e1ap_pdu.pdu.type(), last_pdu_before_loss.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::successful_outcome_c::types_opts::options::bearer_context_setup_resp,
            e1ap_gw.last_tx_e1ap_pdu.pdu.successful_outcome().value.type());
}

TEST_F(e1ap_cu_up_test, when_e1_tnl_association_is_removed_then_no_message_is_sent)
{
  run_e1_setup_procedure();
  this->setup_bearer(9);
  e1ap_message last_pdu_before_removal = e1ap_gw.last_tx_e1ap_pdu;

  // Tear down the Tx path. The UE context outlives it until the Rx path is down.
  async_task<void>         t = e1ap->disconnect_from_cu_cp();
  lazy_task_launcher<void> t_launcher(t);

  // The DL data notification of the UE is dropped, so the last PDU is unchanged.
  e1ap->handle_dl_data_notification_required(cu_up_ue_index_t{0});
  ASSERT_EQ(e1ap_gw.last_tx_e1ap_pdu.pdu.type(), last_pdu_before_removal.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::successful_outcome_c::types_opts::options::bearer_context_setup_resp,
            e1ap_gw.last_tx_e1ap_pdu.pdu.successful_outcome().value.type());

  // The E1 GW tears down the Rx path, which completes the removal.
  e1ap_gw.drop_connection();
  cu_up_worker.run_pending_tasks();
  ASSERT_TRUE(t_launcher.ready());
}

TEST_F(e1ap_cu_up_test, when_ue_index_is_reused_after_e1_reconnection_then_new_bearer_context_ids_are_used)
{
  run_e1_setup_procedure();
  this->setup_bearer(9);

  // Drop the E1 TNL association and connect again.
  e1ap_gw.drop_connection();
  cu_up_worker.run_pending_tasks();
  run_e1_setup_procedure();

  // Set up a new bearer context. The CU-UP reuses the UE index of the UE of the dropped association.
  this->setup_bearer(10);

  e1ap->handle_dl_data_notification_required(cu_up_ue_index_t{0});
  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::init_msg, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::init_msg_c::types_opts::options::dl_data_notif,
            e1ap_gw.last_tx_e1ap_pdu.pdu.init_msg().value.type());
  ASSERT_EQ(e1ap_gw.last_tx_e1ap_pdu.pdu.init_msg().value.dl_data_notif()->gnb_cu_cp_ue_e1ap_id, 10U);
}

TEST_F(e1ap_cu_up_test,
       when_bearer_context_release_procedure_cannot_be_scheduled_then_bearer_context_release_complete_is_sent)
{
  run_e1_setup_procedure();
  this->setup_bearer(9);

  cu_up_notifier.ue_task_scheduling_fails = true;
  e1ap_message bearer_context_release_cmd = generate_bearer_context_release_command(9, 0);
  e1ap->handle_message(bearer_context_release_cmd);

  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::successful_outcome, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::successful_outcome_c::types_opts::options::bearer_context_release_complete,
            e1ap_gw.last_tx_e1ap_pdu.pdu.successful_outcome().value.type());
}

TEST_F(e1ap_cu_up_test, when_bearer_context_valid_and_resume_requested_dl_status_notification_sent)
{
  run_e1_setup_procedure();

  // Setup Bearer Context.
  this->setup_bearer(9);

  // Receive E1 Reset message.
  cu_up_ue_index_t ue_index{0};
  e1ap->handle_dl_data_notification_required(ue_index);

  // Check the generated PDU is indeed the DL Data Notification.
  ASSERT_EQ(asn1::e1ap::e1ap_pdu_c::types_opts::options::init_msg, e1ap_gw.last_tx_e1ap_pdu.pdu.type());
  ASSERT_EQ(asn1::e1ap::e1ap_elem_procs_o::init_msg_c::types_opts::options::dl_data_notif,
            e1ap_gw.last_tx_e1ap_pdu.pdu.init_msg().value.type());
}

int main(int argc, char** argv)
{
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

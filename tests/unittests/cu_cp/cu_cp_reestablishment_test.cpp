// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "cu_cp_test_environment.h"
#include "lib/cu_cp/routines/reestablishment_context_modification_routine.h"
#include "tests/ocudu_test_requirements.h"
#include "tests/test_doubles/e1ap/e1ap_test_message_validators.h"
#include "tests/test_doubles/f1ap/f1ap_test_message_validators.h"
#include "tests/test_doubles/f1ap/f1ap_test_messages.h"
#include "tests/test_doubles/ngap/ngap_test_message_validators.h"
#include "tests/test_doubles/rrc/rrc_test_message_validators.h"
#include "tests/test_doubles/rrc/rrc_test_messages.h"
#include "tests/unittests/cu_cp/test_helpers.h"
#include "tests/unittests/ngap/ngap_test_messages.h"
#include "ocudu/adt/format.h"
#include "ocudu/asn1/f1ap/f1ap_pdu_contents_ue.h"
#include "ocudu/asn1/ngap/ngap_pdu_contents.h"
#include "ocudu/asn1/rrc_nr/dl_dcch_msg.h"
#include "ocudu/asn1/rrc_nr/nr_ue_variables.h"
#include "ocudu/asn1/rrc_nr/ue_cap.h"
#include "ocudu/f1ap/f1ap_message.h"
#include "ocudu/ngap/ngap_message.h"
#include "ocudu/ran/plmn_identity.h"
#include "ocudu/security/integrity.h"
#include "ocudu/security/security.h"
#include "ocudu/support/async/async_test_utils.h"
#include "ocudu/support/executors/manual_task_worker.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace ocucp;

class cu_cp_reestablishment_test : public cu_cp_test_environment, public ::testing::Test
{
public:
  explicit cu_cp_reestablishment_test(plmn_identity plmn = plmn_identity::test_value(), bool cho_on_ue_setup = false) :
    cu_cp_test_environment(make_params(plmn, cho_on_ue_setup))
  {
    OCUDU_TEST_REQUIREMENTS("CU-GEN-3");

    ue_plmn = plmn;

    // Run NG setup to completion.
    run_ng_setup();

    // Setup DU with one cell of the given PLMN.
    auto ret = connect_new_du();
    EXPECT_TRUE(ret.has_value());
    du_idx = ret.value();
    EXPECT_TRUE(this->run_f1_setup(du_idx,
                                   int_to_gnb_du_id(0x11),
                                   {test_helpers::served_cell_item_info{
                                       .plmn_id = plmn, .sib1_str = test_helpers::create_sib1_hex_string(plmn)}}));

    // Setup CU-UP.
    ret = connect_new_cu_up();
    EXPECT_TRUE(ret.has_value());
    cu_up_idx = ret.value();
    EXPECT_TRUE(this->run_e1_setup(cu_up_idx));
  }

  [[nodiscard]] bool
  finish_ue_attach(gnb_du_ue_f1ap_id_t du_ue_id, gnb_cu_ue_f1ap_id_t cu_ue_id, rnti_t crnti, ran_ue_id_t ran_ue_id)
  {
    ngap_message ngap_pdu;
    ocudu_assert(not this->get_amf().try_pop_rx_pdu(ngap_pdu), "there are still NGAP messages to pop from AMF");
    f1ap_message f1ap_pdu;
    ocudu_assert(not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu), "there are still F1AP DL messages to pop from DU");
    e1ap_message e1ap_pdu;
    ocudu_assert(not this->get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu),
                 "there are still E1AP messages to pop from CU-UP");

    // Inject NGAP DL message (authentication request).
    get_amf().push_tx_pdu(generate_downlink_nas_transport_message(amf_ue_id, ran_ue_id));

    // Wait for DL RRC message transfer (containing NAS message).
    bool result = this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu);
    if (not result) {
      return false;
    }
    report_fatal_error_if_not(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu),
                              "Invalid DL RRC message transfer");

    // Inject UL RRC msg transfer (authentication response).
    get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
        du_ue_id, cu_ue_id, srb_id_t::srb1, generate_authentication_response_pdu()));

    // Wait for UL NAS Message (containing authentication response).
    result = this->wait_for_ngap_tx_pdu(ngap_pdu);
    if (not result) {
      return false;
    }

    // Inject DL NAS Transport message (ue security mode command).
    get_amf().push_tx_pdu(generate_downlink_nas_transport_message(amf_ue_id, ran_ue_id));

    result = this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu);
    if (not result) {
      return false;
    }
    report_fatal_error_if_not(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu),
                              "Invalid DL RRC message transfer");

    // Inject UL RRC msg transfer (ue security mode complete).
    get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
        du_ue_id, cu_ue_id, srb_id_t::srb1, generate_nas_security_mode_complete_pdu()));

    // Wait for UL NAS Message (containing ue security mode complete).
    result = this->wait_for_ngap_tx_pdu(ngap_pdu);
    if (not result) {
      return false;
    }

    // Inject NGAP Initial Context Setup Request.
    get_amf().push_tx_pdu(generate_valid_initial_context_setup_request_message(amf_ue_id, ran_ue_id));

    // Wait for F1AP UE Context Setup Request (containing Security Mode Command).
    result = this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu);
    report_fatal_error_if_not(result, "Failed to receive Security Mode Command");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_setup_request(f1ap_pdu),
                              "Invalid UE Context Setup Request");
    {
      const byte_buffer& rrc_container = test_helpers::get_rrc_container(f1ap_pdu);
      report_fatal_error_if_not(
          test_helpers::is_valid_rrc_security_mode_command(test_helpers::extract_dl_dcch_msg(rrc_container)),
          "Invalid Security Mode command");
    }

    // Inject UE Context Setup Response.
    get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_setup_response(cu_ue_id, du_ue_id));

    // Inject RRC Security Mode Complete.
    get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
        du_ue_id, cu_ue_id, srb_id_t::srb1, generate_rrc_security_mode_complete_pdu()));

    // Wait for UE Capability Enquiry.
    result = this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu);
    report_fatal_error_if_not(result, "Failed to receive DL RRC Message, containing RRC UE Capability Enquiry");
    report_fatal_error_if_not(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu),
                              "Invalid DL RRC Message Transfer");
    {
      const byte_buffer& rrc_container = test_helpers::get_rrc_container(f1ap_pdu);
      report_fatal_error_if_not(
          test_helpers::is_valid_rrc_ue_capability_enquiry(test_helpers::extract_dl_dcch_msg(rrc_container)),
          "Invalid UE Capability Enquiry");
    }

    // Inject UL RRC Message Transfer (containing UE Capability Info).
    get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
        du_ue_id,
        cu_ue_id,
        srb_id_t::srb1,
        make_byte_buffer(
            "00044c821930680ce811d1968097e360e1480005824c5c00060fc2c00637fe002e00131401a0000000880058d006007"
            "a071e439f0000240400e0300000000100186c0000700809df000000000000030368000800004b2ca000a07143c001c0"
            "03c000000100200409028098a8660c")
            .value()));

    // Wait for DL RRC Message Transfer (containing NAS Registration Accept).
    result = this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu);
    report_fatal_error_if_not(result, "Failed to receive DL RRC Message, containing NAS Registration Accept");
    report_fatal_error_if_not(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu),
                              "Invalid DL RRC Message Transfer");

    // Wait for Initial Context Setup Response.
    result = this->wait_for_ngap_tx_pdu(ngap_pdu);
    report_fatal_error_if_not(result, "Failed to receive Initial Context Setup Response");
    report_fatal_error_if_not(test_helpers::is_valid_initial_context_setup_response(ngap_pdu),
                              "Invalid init ctxt setup");

    // Wait for UE Radio Capability Info Indication.
    result = this->wait_for_ngap_tx_pdu(ngap_pdu);
    report_fatal_error_if_not(result, "Failed to receive UE Radio Capability Info Indication");
    report_fatal_error_if_not(test_helpers::is_valid_ue_radio_capability_info_indication(ngap_pdu),
                              "Invalid UE Radio Capability Info Indication");

    // Inject Registration Complete and wait UL NAS message.
    get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
        du_ue_id, cu_ue_id, srb_id_t::srb1, generate_registration_complete_pdu()));
    result = this->wait_for_ngap_tx_pdu(ngap_pdu);
    report_fatal_error_if_not(result, "Failed to receive Registration Complete");

    // Inject PDU Session Establishment Request and wait UL NAS message.
    get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
        du_ue_id, cu_ue_id, srb_id_t::srb1, generate_pdu_session_establishment_request_pdu()));
    result = this->wait_for_ngap_tx_pdu(ngap_pdu);
    report_fatal_error_if_not(result, "Failed to receive Registration Complete");

    // Inject Configuration Update Command.
    get_amf().push_tx_pdu(
        generate_downlink_nas_transport_message(amf_ue_id, ran_ue_id, generate_configuration_update_command_nas_pdu()));
    result = this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu);
    report_fatal_error_if_not(result, "Failed to receive NAS Configuration Update Command");
    report_fatal_error_if_not(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu),
                              "Invalid DL RRC Message Transfer");

    pdu_session_id_t psi    = pdu_session_id_t::min;
    drb_id_t         drb_id = drb_id_t::drb1;
    qos_flow_id_t    qfi    = qos_flow_id_t::min;

    // Inject PDU Session Resource Setup Request and wait for Bearer Context Setup Request.
    get_amf().push_tx_pdu(generate_valid_pdu_session_resource_setup_request_message(
        amf_ue_id, ran_ue_id, {{psi, {pdu_session_type_t::ipv4, {{qfi, 9}}}}}));
    result = this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu);
    report_fatal_error_if_not(result, "Failed to receive Bearer Context Setup Request");
    report_fatal_error_if_not(test_helpers::is_valid_bearer_context_setup_request(e1ap_pdu),
                              "Invalid Bearer Context Setup Request");

    gnb_cu_cp_ue_e1ap_id_t cu_cp_e1ap_id = gnb_cu_cp_ue_e1ap_id_t::min;

    // Inject Bearer Context Setup Response and wait for UE Context Modification Request.
    get_cu_up(cu_up_idx).push_tx_pdu(generate_bearer_context_setup_response(
        cu_cp_e1ap_id, cu_up_e1ap_id, {{psi, {drb_test_params{drb_id_t::drb1, qfi}}}}));
    result = this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu);
    report_fatal_error_if_not(result, "Failed to receive UE Context Modification Request");
    report_fatal_error_if_not(test_helpers::is_valid_ue_context_modification_request(f1ap_pdu),
                              "Invalid UE Context Modification Request");

    // Inject UE Context Modification Response and wait for Bearer Context Modification Request.
    get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_modification_response(du_ue_id, cu_ue_id, crnti));
    result = this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu);
    report_fatal_error_if_not(result, "Failed to receive Bearer Context Modification Request");
    report_fatal_error_if_not(test_helpers::is_valid_bearer_context_modification_request(e1ap_pdu),
                              "Invalid Bearer Context Modification Request");

    // Inject E1AP Bearer Context Modification Response and wait for DL RRC Message (containing RRC Reconfiguration).
    get_cu_up(cu_up_idx).push_tx_pdu(
        generate_bearer_context_modification_response(cu_cp_e1ap_id, cu_up_e1ap_id, {}, {{psi, drb_id}}, {}));
    result = this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu);
    report_fatal_error_if_not(result, "Failed to receive F1AP DL RRC Message (containing RRC Reconfiguration)");
    report_fatal_error_if_not(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu),
                              "Invalid DL RRC Message Transfer");
    {
      const byte_buffer& rrc_container = test_helpers::get_rrc_container(f1ap_pdu);
      report_fatal_error_if_not(test_helpers::is_valid_rrc_reconfiguration(
                                    test_helpers::extract_dl_dcch_msg(rrc_container), true, std::nullopt, std::nullopt),
                                "Invalid RRC Reconfiguration");
    }

    // Inject UL RRC Message (containing RRC Reconfiguration Complete) and wait for PDU Session Resource Setup Response.
    get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
        du_ue_id, cu_ue_id, srb_id_t::srb1, make_byte_buffer("00070e00cc6fcda5").value()));
    result = this->wait_for_ngap_tx_pdu(ngap_pdu);
    report_fatal_error_if_not(result, "Failed to receive PDU Session Resource Setup Response");
    report_fatal_error_if_not(test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu),
                              "Invalid PDU Session Resource Setup Response");
    report_fatal_error_if_not(test_helpers::is_expected_pdu_session_resource_setup_response(ngap_pdu, {psi}, {}),
                              "Unsuccessful PDU Session Resource Setup Response");

    return true;
  }

  /// Run RRC Reestablishment.
  /// \return Returns true if Reestablishment is successful, and false if the gNB fallbacked to RRC Setup.
  [[nodiscard]] bool send_rrc_reest_request_and_wait_response(gnb_du_ue_f1ap_id_t new_du_ue_id,
                                                              rnti_t              new_rnti,
                                                              rnti_t              old_rnti_,
                                                              pci_t               old_pci_,
                                                              const std::string&  short_mac_i = "1111010001000010")
  {
    // Generate RRC Reestablishment Request.
    byte_buffer rrc_container = test_helpers::pack_ul_ccch_msg(
        test_helpers::create_rrc_reestablishment_request(old_rnti_, old_pci_, short_mac_i));

    // Send Initial UL RRC Message to CU-CP.
    f1ap_message f1ap_init_ul_rrc_msg = test_helpers::generate_init_ul_rrc_message_transfer(
        new_du_ue_id, new_rnti, ue_plmn, {}, std::move(rrc_container));
    get_du(du_idx).push_ul_pdu(f1ap_init_ul_rrc_msg);

    // Wait for DL RRC message transfer.
    f1ap_message f1ap_pdu;
    bool         result = this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu);
    report_fatal_error_if_not(result, "F1AP DL RRC Message Transfer with Msg4 not sent to DU");

    // Check that the received message is a DL RRC Message Transfer with RRC Reestablishment.
    report_fatal_error_if_not(test_helpers::is_valid_dl_rrc_message_transfer_with_msg4(f1ap_pdu), "Invalid Msg4");

    auto& dl_rrc_msg = *f1ap_pdu.pdu.init_msg().value.dl_rrc_msg_transfer();
    EXPECT_EQ(int_to_gnb_du_ue_f1ap_id(dl_rrc_msg.gnb_du_ue_f1ap_id), new_du_ue_id);

    // It's either RRC setup or Reestablishment.
    return dl_rrc_msg.srb_id == 1;
  }

  std::optional<f1ap_message> ue_sends_rrc_setup_request_and_waits_rrc_setup(gnb_du_ue_f1ap_id_t du_ue_id, rnti_t crnti)
  {
    ngap_message ngap_pdu;
    ocudu_assert(not this->get_amf().try_pop_rx_pdu(ngap_pdu), "there are still NGAP messages to pop from AMF");
    f1ap_message f1ap_pdu;
    ocudu_assert(not this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu), "there are still F1AP DL messages to pop from DU");

    // Inject Initial UL RRC message.
    f1ap_message init_ul_rrc_msg = test_helpers::generate_init_ul_rrc_message_transfer(du_ue_id, crnti);
    test_logger.info("c-rnti={} du_ue_id={}: Injecting Initial UL RRC message", crnti, fmt::underlying(du_ue_id));
    get_du(du_idx).push_ul_pdu(init_ul_rrc_msg);

    // Wait for DL RRC message transfer (containing RRC Setup).
    bool result = this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu, std::chrono::milliseconds{1000});
    if (not result) {
      return std::nullopt;
    }

    // Check if the DL RRC Message with Msg4 is valid.
    report_error_if_not(test_helpers::is_valid_dl_rrc_message_transfer_with_msg4(f1ap_pdu), "invalid DL RRC message");
    asn1::f1ap::dl_rrc_msg_transfer_s& dl_rrc_msg = f1ap_pdu.pdu.init_msg().value.dl_rrc_msg_transfer();
    report_error_if_not(int_to_gnb_du_ue_f1ap_id(dl_rrc_msg->gnb_du_ue_f1ap_id) == du_ue_id,
                        "invalid gNB-DU-UE-F1AP-ID");
    report_error_if_not(int_to_srb_id(dl_rrc_msg->srb_id) == srb_id_t::srb0, "invalid SRB-Id");

    return f1ap_pdu;
  }

  [[nodiscard]] bool ue_sends_rrc_setup_complete(gnb_du_ue_f1ap_id_t du_ue_id, gnb_cu_ue_f1ap_id_t cu_ue_id)
  {
    // Generate RRC Setup Complete.
    byte_buffer pdu = test_helpers::pack_ul_dcch_msg(test_helpers::create_rrc_setup_complete(1, 0x0040c000011b));

    // Prepend PDCP header and append MAC.
    if (!pdu.prepend(std::array<uint8_t, 2>{0x00U, 0x00U})) {
      return false;
    }
    if (!pdu.append(std::array<uint8_t, 4>{})) {
      return false;
    }

    // Send UL RRC Message to CU-CP.
    f1ap_message f1ap_ul_rrc_msg =
        test_helpers::generate_ul_rrc_message_transfer(du_ue_id, cu_ue_id, srb_id_t::srb1, std::move(pdu));
    get_du(du_idx).push_ul_pdu(f1ap_ul_rrc_msg);
    return true;
  }

  [[nodiscard]] bool ue_sends_rrc_reest_complete(gnb_du_ue_f1ap_id_t du_ue_id, gnb_cu_ue_f1ap_id_t cu_ue_id)
  {
    // Generate RRC Reestablishment Complete.
    byte_buffer pdu = test_helpers::pack_ul_dcch_msg(test_helpers::create_rrc_reestablishment_complete());

    // Prepend PDCP header and append MAC.
    if (!pdu.prepend(std::array<uint8_t, 2>{0x00U, 0x00U})) {
      return false;
    }
    if (!pdu.append(std::array<uint8_t, 4>{0x01, 0x1d, 0x37, 0x38})) {
      return false;
    }

    // Send UL RRC Message to CU-CP.
    f1ap_message f1ap_ul_rrc_msg =
        test_helpers::generate_ul_rrc_message_transfer(du_ue_id, cu_ue_id, srb_id_t::srb1, std::move(pdu));
    get_du(du_idx).push_ul_pdu(f1ap_ul_rrc_msg);
    return true;
  }

  /// Waits for the UE Context Modification Request that releases the given DRB at the DU, and answers it.
  [[nodiscard]] bool await_drb_release_at_du_and_respond(drb_id_t drb_id)
  {
    f1ap_message f1ap_pdu;
    if (not wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu) or
        not test_helpers::is_valid_ue_context_modification_request(f1ap_pdu)) {
      return false;
    }
    const auto& ue_ctxt_mod_req = f1ap_pdu.pdu.init_msg().value.ue_context_mod_request();
    if (not ue_ctxt_mod_req->drbs_to_be_released_list_present or
        ue_ctxt_mod_req->drbs_to_be_released_list.size() != 1 or
        ue_ctxt_mod_req->drbs_to_be_released_list[0]->drbs_to_be_released_item().drb_id != to_underlying(drb_id)) {
      return false;
    }
    get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_modification_response(
        old_du_ue_id, int_to_gnb_cu_ue_f1ap_id(ue_ctxt_mod_req->gnb_cu_ue_f1ap_id), old_crnti));
    return true;
  }

  /// Returns the shortMAC-I of an RRC Reestablishment Request from a UE that reestablished once in the test cell.
  static std::string get_short_mac_i_after_first_reestablishment(rnti_t source_c_rnti)
  {
    // The UE derives the K_gNB* from the K_gNB of the Initial Context Setup Request (TS 33.501 section 6.11).
    const test_helpers::served_cell_item_info cell;
    security::security_context                sec_ctxt;
    const byte_buffer                         k_gnb =
        make_byte_buffer("fe0d9f168ecba3379d8d9a1830b8230a07f827ac3c35c8a2a8b2c80e1118dd66").value();
    std::copy(k_gnb.begin(), k_gnb.end(), sec_ctxt.k.begin());
    sec_ctxt.sel_algos = {true, security::integrity_algorithm::nia2, security::ciphering_algorithm::nea0};
    sec_ctxt.horizontal_key_derivation(cell.pci, cell.meas_timing_cfg.carrier_freq);

    // The shortMAC-I is the 16 least significant bits of the MAC-I over VarShortMAC-Input, with all bits of COUNT,
    // BEARER and DIRECTION set to one (TS 38.331 section 5.3.7.4).
    asn1::rrc_nr::var_short_mac_input_s var_short_mac_input;
    var_short_mac_input.source_pci = cell.pci;
    var_short_mac_input.target_cell_id.from_number(cell.nci.value());
    var_short_mac_input.source_c_rnti = to_underlying(source_c_rnti);
    byte_buffer   packed;
    asn1::bit_ref bref(packed);
    report_fatal_error_if_not(asn1::pack(bref, var_short_mac_input) == asn1::OCUDUASN_SUCCESS,
                              "Failed to pack VarShortMAC-Input");
    security::sec_mac mac         = {};
    byte_buffer_view  packed_view = packed;
    security::security_nia2(mac,
                            sec_ctxt.get_128_as_config(security::sec_domain::rrc).k_128_int.value(),
                            0xffffffff,
                            0x1f,
                            security::security_direction::downlink,
                            packed_view);
    return fmt::format("{:08b}{:08b}", mac[2], mac[3]);
  }

  static cu_cp_test_env_params make_params(plmn_identity plmn, bool cho_on_ue_setup)
  {
    cu_cp_test_env_params params{
        8, 8, 8192, 8, {{supported_tracking_area{7, {plmn_item{plmn, std::vector<s_nssai_t>{default_s_nssai}}}}}}};
    params.add_cho_cond_trigger    = cho_on_ue_setup;
    params.trigger_cho_on_ue_setup = cho_on_ue_setup;
    return params;
  }

  unsigned du_idx    = 0;
  unsigned cu_up_idx = 0;

  gnb_du_ue_f1ap_id_t    old_du_ue_id  = gnb_du_ue_f1ap_id_t::min;
  rnti_t                 old_crnti     = to_rnti(0x4601);
  pci_t                  old_pci       = 0;
  amf_ue_id_t            amf_ue_id     = amf_ue_id_t::min;
  gnb_cu_up_ue_e1ap_id_t cu_up_e1ap_id = gnb_cu_up_ue_e1ap_id_t::min;
};

TEST_F(cu_cp_reestablishment_test, when_old_ue_does_not_exist_then_reestablishment_fails)
{
  // Connect UE 0x4601.
  EXPECT_TRUE(connect_new_ue(du_idx, old_du_ue_id, old_crnti));

  // Check metrics for RRC connection establishment.
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.dus[0].rrc_metrics.attempted_rrc_connection_establishments.get_count(establishment_cause_t::mo_sig),
            1);
  ASSERT_EQ(report.dus[0].rrc_metrics.successful_rrc_connection_establishments.get_count(establishment_cause_t::mo_sig),
            1);

  // Reestablishment Request to RNTI that does not exist.
  ASSERT_FALSE(
      send_rrc_reest_request_and_wait_response(int_to_gnb_du_ue_f1ap_id(1), to_rnti(0x4602), to_rnti(0x4603), old_pci))
      << "RRC setup should have been sent";

  // Check metrics for RRC connection re-establishment attempt followed by RRC Setup.
  report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.dus[0].rrc_metrics.attempted_rrc_connection_reestablishments, 1);
  ASSERT_EQ(report.dus[0].rrc_metrics.attempted_rrc_connection_reestablishments_followed_by_rrc_setup, 1);

  // UE sends RRC Setup Complete.
  ASSERT_TRUE(this->ue_sends_rrc_setup_complete(int_to_gnb_du_ue_f1ap_id(1), int_to_gnb_cu_ue_f1ap_id(1)));

  // Check metrics for successful RRC connection re-establishment without UE context (fallback).
  report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.dus[0].rrc_metrics.successful_rrc_connection_establishments.get_count(establishment_cause_t::mo_sig),
            1);
  ASSERT_EQ(report.dus[0].rrc_metrics.successful_rrc_connection_reestablishments_without_ue_context, 1);

  // Old UE should not be removed.
  report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.ues.size(), 2);
}

TEST_F(cu_cp_reestablishment_test,
       when_old_ue_has_no_security_context_then_reestablishment_falls_back_and_old_ue_is_kept)
{
  // Connect UE 0x4601. It has no NGAP context and no AS security context yet.
  EXPECT_TRUE(connect_new_ue(du_idx, old_du_ue_id, old_crnti));

  ASSERT_FALSE(
      send_rrc_reest_request_and_wait_response(int_to_gnb_du_ue_f1ap_id(1), to_rnti(0x4602), old_crnti, old_pci))
      << "RRC setup should have been sent";

  // Check metrics for RRC connection re-establishment attempt.
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.dus[0].rrc_metrics.attempted_rrc_connection_reestablishments, 1);

  // UE sends RRC Setup Complete.
  ASSERT_TRUE(this->ue_sends_rrc_setup_complete(int_to_gnb_du_ue_f1ap_id(1), int_to_gnb_cu_ue_f1ap_id(1)));

  // Check metrics for successful RRC connection re-establishment without UE context (fallback).
  report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.dus[0].rrc_metrics.successful_rrc_connection_establishments.get_count(establishment_cause_t::mo_sig),
            1);
  ASSERT_EQ(report.dus[0].rrc_metrics.successful_rrc_connection_reestablishments_without_ue_context, 1);

  // Without an AS security context, the request cannot prove that it comes from the old UE (TS 33.501 section 6.11),
  // so the old UE is kept.
  f1ap_message f1ap_pdu;
  ASSERT_FALSE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu, std::chrono::milliseconds{100}))
      << "No F1AP UEContextReleaseCommand expected for the old UE";
  report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.ues.size(), 2);
}

TEST_F(cu_cp_reestablishment_test,
       when_old_ue_has_no_drb_and_short_mac_i_is_invalid_then_reestablishment_falls_back_and_old_ue_is_kept)
{
  // Connect UE 0x4601 and activate AS security, without setting up a DRB.
  EXPECT_TRUE(connect_new_ue(du_idx, old_du_ue_id, old_crnti));
  EXPECT_TRUE(authenticate_ue(du_idx, old_du_ue_id, amf_ue_id));
  EXPECT_TRUE(setup_ue_security_and_ue_capabilities(du_idx, old_du_ue_id));

  // A request for the old UE whose shortMAC-I does not verify falls back to RRC Setup.
  ASSERT_FALSE(send_rrc_reest_request_and_wait_response(
      int_to_gnb_du_ue_f1ap_id(1), to_rnti(0x4602), old_crnti, old_pci, "0000000000000000"))
      << "RRC setup should have been sent";
  ASSERT_TRUE(this->ue_sends_rrc_setup_complete(int_to_gnb_du_ue_f1ap_id(1), int_to_gnb_cu_ue_f1ap_id(1)));

  // The old UE is kept: no UE Context Release Request is sent to the AMF for it.
  ngap_message ngap_pdu;
  while (this->wait_for_ngap_tx_pdu(ngap_pdu, std::chrono::milliseconds{100})) {
    ASSERT_FALSE(test_helpers::is_valid_ue_context_release_request(ngap_pdu))
        << "No NGAP UEContextReleaseRequest expected for the old UE";
  }
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.ues.size(), 2);
}

TEST_F(cu_cp_reestablishment_test,
       when_old_ue_has_no_drb_then_reestablishment_fails_and_release_request_is_sent_for_old_ue)
{
  // Connect UE 0x4601.
  EXPECT_TRUE(connect_new_ue(du_idx, old_du_ue_id, old_crnti));
  EXPECT_TRUE(authenticate_ue(du_idx, old_du_ue_id, amf_ue_id));
  EXPECT_TRUE(setup_ue_security_and_ue_capabilities(du_idx, old_du_ue_id));

  // Run Reestablishment.
  gnb_du_ue_f1ap_id_t new_du_ue_id = int_to_gnb_du_ue_f1ap_id(1);
  rnti_t              new_crnti    = to_rnti(0x4602);
  ASSERT_FALSE(reestablish_ue(du_idx, cu_up_idx, new_du_ue_id, new_crnti, old_crnti, old_pci))
      << "Reestablishment failed";

  // STATUS: Given that the old UE has an AMF-UE-ID, the CU-CP should request its release.
  ngap_message ngap_pdu;
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "NGAP UEContextReleaseRequest should have been sent for old UE";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_request(ngap_pdu));
  ASSERT_EQ(ngap_pdu.pdu.init_msg().value.ue_context_release_request()->amf_ue_ngap_id, 0);

  // STATUS: old UE should not be removed at this stage (Still waiting for AMF UE CONTEXT RELEASE COMMAND).
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.ues.size(), 2) << "Old UE should not be removed yet";
}

TEST_F(
    cu_cp_reestablishment_test,
    du_sends_initial_ul_rrc_message_without_du_to_cu_container_then_release_for_old_ue_is_requested_and_new_ue_is_rejected)
{
  // Attach UE 0x4601.
  EXPECT_TRUE(attach_ue(du_idx, cu_up_idx, old_du_ue_id, old_crnti, amf_ue_id, cu_up_e1ap_id));

  // Generate RRC Reestablishment Request.
  byte_buffer rrc_container = test_helpers::pack_ul_ccch_msg(
      test_helpers::create_rrc_reestablishment_request(old_crnti, old_pci, "1111010001000010"));

  // Send Initial UL RRC Message to CU-CP.
  gnb_du_ue_f1ap_id_t new_du_ue_id         = int_to_gnb_du_ue_f1ap_id(1);
  rnti_t              new_crnti            = to_rnti(0x4602);
  f1ap_message        f1ap_init_ul_rrc_msg = test_helpers::generate_init_ul_rrc_message_transfer(
      new_du_ue_id, new_crnti, plmn_identity::test_value(), {}, std::move(rrc_container));
  f1ap_init_ul_rrc_msg.pdu.init_msg().value.init_ul_rrc_msg_transfer()->du_to_cu_rrc_container_present = false;
  f1ap_init_ul_rrc_msg.pdu.init_msg().value.init_ul_rrc_msg_transfer()->du_to_cu_rrc_container.clear();
  get_du(du_idx).push_ul_pdu(f1ap_init_ul_rrc_msg);

  // Check metrics for RRC connection re-establishment attempt.
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.dus[0].rrc_metrics.attempted_rrc_connection_reestablishments, 1);

  // STATUS: Given that the old UE has an AMF-UE-ID, the CU-CP should request its release.
  ngap_message ngap_pdu;
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "NGAP UEContextReleaseRequest should have been sent for old UE";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_request(ngap_pdu));
  ASSERT_EQ(ngap_pdu.pdu.init_msg().value.ue_context_release_request()->amf_ue_ngap_id, 0);

  // STATUS: old UE should not be removed at this stage (Still waiting for AMF UE CONTEXT RELEASE COMMAND).
  report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.ues.size(), 2) << "Old UE should not be removed yet";

  // TEST: CU-CP sends a UE Context Release command over SRB0.
  f1ap_message f1ap_pdu;
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_EQ(f1ap_pdu.pdu.type(), asn1::f1ap::f1ap_pdu_c::types_opts::options::init_msg);
  ASSERT_EQ(f1ap_pdu.pdu.init_msg().value.type().value,
            asn1::f1ap::f1ap_elem_procs_o::init_msg_c::types_opts::ue_context_release_cmd);
  const auto& ue_rel = f1ap_pdu.pdu.init_msg().value.ue_context_release_cmd();
  ASSERT_TRUE(ue_rel->rrc_container_present);
  // Check that the SRB ID is set if the RRC Container is included.
  ASSERT_TRUE(ue_rel->srb_id_present);
  ASSERT_EQ(ue_rel->srb_id, 0);

  // TEST: UE Context Release command contains an RRC Reject.
  asn1::rrc_nr::dl_ccch_msg_s ccch;
  {
    asn1::cbit_ref bref{f1ap_pdu.pdu.init_msg().value.ue_context_release_cmd()->rrc_container};
    ASSERT_EQ(asn1::unpack(ccch, bref), asn1::OCUDUASN_SUCCESS);
  }
  ASSERT_EQ(ccch.msg.c1().type().value, asn1::rrc_nr::dl_ccch_msg_type_c::c1_c_::types_opts::rrc_reject);

  // TEST: New UE is not destroyed in CU-CP until UE Context Release Complete is received.
  report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.ues.size(), 2);

  // EVENT: DU sends F1AP UE Context Release Complete.
  auto rel_complete = test_helpers::generate_ue_context_release_complete(
      int_to_gnb_cu_ue_f1ap_id(ue_rel->gnb_cu_ue_f1ap_id), int_to_gnb_du_ue_f1ap_id(ue_rel->gnb_du_ue_f1ap_id));
  get_du(du_idx).push_ul_pdu(rel_complete);

  // TEST: New UE context removed from CU-CP.
  report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.ues.size(), 1);
}

TEST_F(cu_cp_reestablishment_test,
       when_unverified_reestablishment_request_has_no_du_to_cu_container_then_old_ue_is_not_released)
{
  // Attach UE 0x4601.
  EXPECT_TRUE(attach_ue(du_idx, cu_up_idx, old_du_ue_id, old_crnti, amf_ue_id, cu_up_e1ap_id));

  // A request for the old UE whose shortMAC-I does not verify, without DU to CU RRC Container.
  byte_buffer rrc_container = test_helpers::pack_ul_ccch_msg(
      test_helpers::create_rrc_reestablishment_request(old_crnti, old_pci, "0000000000000000"));
  gnb_du_ue_f1ap_id_t new_du_ue_id         = int_to_gnb_du_ue_f1ap_id(1);
  f1ap_message        f1ap_init_ul_rrc_msg = test_helpers::generate_init_ul_rrc_message_transfer(
      new_du_ue_id, to_rnti(0x4602), plmn_identity::test_value(), {}, std::move(rrc_container));
  f1ap_init_ul_rrc_msg.pdu.init_msg().value.init_ul_rrc_msg_transfer()->du_to_cu_rrc_container_present = false;
  f1ap_init_ul_rrc_msg.pdu.init_msg().value.init_ul_rrc_msg_transfer()->du_to_cu_rrc_container.clear();
  get_du(du_idx).push_ul_pdu(f1ap_init_ul_rrc_msg);

  // The new UE is rejected.
  f1ap_message f1ap_pdu;
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_command(f1ap_pdu));
  ASSERT_EQ(int_to_gnb_du_ue_f1ap_id(f1ap_pdu.pdu.init_msg().value.ue_context_release_cmd()->gnb_du_ue_f1ap_id),
            new_du_ue_id);

  // The old UE is kept: no UE Context Release Request is sent to the AMF for it.
  ngap_message ngap_pdu;
  ASSERT_FALSE(this->wait_for_ngap_tx_pdu(ngap_pdu, std::chrono::milliseconds{100}))
      << "An unverified RRC Reestablishment Request released the old UE";
}

TEST_F(cu_cp_reestablishment_test,
       when_unverified_reestablishment_request_for_ue_without_drb_has_no_du_to_cu_container_then_old_ue_is_kept)
{
  // Connect UE 0x4601 and activate AS security, without setting up a DRB.
  EXPECT_TRUE(connect_new_ue(du_idx, old_du_ue_id, old_crnti));
  EXPECT_TRUE(authenticate_ue(du_idx, old_du_ue_id, amf_ue_id));
  EXPECT_TRUE(setup_ue_security_and_ue_capabilities(du_idx, old_du_ue_id));

  // A request for the old UE whose shortMAC-I does not verify, without DU to CU RRC Container.
  byte_buffer rrc_container = test_helpers::pack_ul_ccch_msg(
      test_helpers::create_rrc_reestablishment_request(old_crnti, old_pci, "0000000000000000"));
  gnb_du_ue_f1ap_id_t new_du_ue_id         = int_to_gnb_du_ue_f1ap_id(1);
  f1ap_message        f1ap_init_ul_rrc_msg = test_helpers::generate_init_ul_rrc_message_transfer(
      new_du_ue_id, to_rnti(0x4602), plmn_identity::test_value(), {}, std::move(rrc_container));
  f1ap_init_ul_rrc_msg.pdu.init_msg().value.init_ul_rrc_msg_transfer()->du_to_cu_rrc_container_present = false;
  f1ap_init_ul_rrc_msg.pdu.init_msg().value.init_ul_rrc_msg_transfer()->du_to_cu_rrc_container.clear();
  get_du(du_idx).push_ul_pdu(f1ap_init_ul_rrc_msg);

  // The new UE is rejected.
  f1ap_message f1ap_pdu;
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_command(f1ap_pdu));
  ASSERT_EQ(int_to_gnb_du_ue_f1ap_id(f1ap_pdu.pdu.init_msg().value.ue_context_release_cmd()->gnb_du_ue_f1ap_id),
            new_du_ue_id);

  // The old UE is kept: no UE Context Release Request is sent to the AMF for it.
  ngap_message ngap_pdu;
  ASSERT_FALSE(this->wait_for_ngap_tx_pdu(ngap_pdu, std::chrono::milliseconds{100}))
      << "An unverified RRC Reestablishment Request released the old UE";
}

TEST_F(cu_cp_reestablishment_test,
       when_reestablishment_request_fails_verification_then_later_valid_reestablishment_succeeds)
{
  // Attach UE 0x4601.
  EXPECT_TRUE(attach_ue(du_idx, cu_up_idx, old_du_ue_id, old_crnti, amf_ue_id, cu_up_e1ap_id));

  // A request with an invalid shortMAC-I falls back to RRC Setup.
  byte_buffer rrc_container = test_helpers::pack_ul_ccch_msg(
      test_helpers::create_rrc_reestablishment_request(old_crnti, old_pci, "0000000000000000"));
  get_du(du_idx).push_ul_pdu(test_helpers::generate_init_ul_rrc_message_transfer(
      int_to_gnb_du_ue_f1ap_id(1), to_rnti(0x4602), ue_plmn, {}, std::move(rrc_container)));
  f1ap_message f1ap_pdu;
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_dl_rrc_message_transfer_with_msg4(f1ap_pdu));
  ASSERT_EQ(f1ap_pdu.pdu.init_msg().value.dl_rrc_msg_transfer()->srb_id, 0) << "RRC Setup fallback expected";

  // A later request from the real UE must still be able to reestablish the old UE.
  ASSERT_TRUE(
      send_rrc_reest_request_and_wait_response(int_to_gnb_du_ue_f1ap_id(2), to_rnti(0x4603), old_crnti, old_pci))
      << "Unverified request blocked a later valid reestablishment";
}

TEST_F(cu_cp_reestablishment_test,
       when_old_ue_has_drb_then_reestablishment_succeeds_and_no_ngap_release_request_is_sent_for_old_ue)
{
  // Attach UE 0x4601.
  EXPECT_TRUE(attach_ue(du_idx, cu_up_idx, old_du_ue_id, old_crnti, amf_ue_id, cu_up_e1ap_id));

  // Send RRC Reestablishment Request and DU receives RRC Reestablishment.
  gnb_du_ue_f1ap_id_t new_du_ue_id = int_to_gnb_du_ue_f1ap_id(1);
  rnti_t              new_crnti    = to_rnti(0x4602);
  ASSERT_TRUE(reestablish_ue(du_idx, cu_up_idx, new_du_ue_id, new_crnti, old_crnti, old_pci))
      << "Reestablishment failed";

  // Check metrics for successful RRC connection re-establishment.
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.dus[0].rrc_metrics.attempted_rrc_connection_reestablishments, 1);
  ASSERT_EQ(report.dus[0].rrc_metrics.successful_rrc_connection_establishments.get_count(establishment_cause_t::mo_sig),
            1);
  ASSERT_EQ(report.dus[0].rrc_metrics.successful_rrc_connection_reestablishments_with_ue_context, 1);
  // Old UE should not be removed at this stage.
  ASSERT_EQ(report.ues.size(), 1) << "Old UE should not be removed yet";
}

TEST_F(cu_cp_reestablishment_test, when_reestablishment_succeeds_then_measurement_config_is_sent_again)
{
  // Attach UE 0x4601.
  EXPECT_TRUE(attach_ue(du_idx, cu_up_idx, old_du_ue_id, old_crnti, amf_ue_id, cu_up_e1ap_id));

  // The UE sends an RRC Reestablishment Request in the same cell.
  const gnb_du_ue_f1ap_id_t new_du_ue_id = int_to_gnb_du_ue_f1ap_id(1);
  const rnti_t              new_crnti    = to_rnti(0x4602);
  get_du(du_idx).push_ul_pdu(test_helpers::generate_init_ul_rrc_message_transfer(
      new_du_ue_id,
      new_crnti,
      plmn_identity::test_value(),
      {},
      test_helpers::pack_ul_ccch_msg(
          test_helpers::create_rrc_reestablishment_request(old_crnti, old_pci, "1111010001000010"))));
  f1ap_message f1ap_pdu;
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_dl_rrc_message_transfer_with_msg4(f1ap_pdu));
  ASSERT_EQ(f1ap_pdu.pdu.init_msg().value.dl_rrc_msg_transfer()->srb_id, 1) << "CU-CP did not accept reestablishment";
  const gnb_cu_ue_f1ap_id_t new_cu_ue_id =
      int_to_gnb_cu_ue_f1ap_id(f1ap_pdu.pdu.init_msg().value.dl_rrc_msg_transfer()->gnb_cu_ue_f1ap_id);

  // The UE completes the reestablishment. The PDCP header and MAC-I fit the keys of the reestablished UE.
  byte_buffer reest_complete = test_helpers::pack_ul_dcch_msg(test_helpers::create_rrc_reestablishment_complete());
  ASSERT_TRUE(reest_complete.prepend(std::array<uint8_t, 2>{0x00U, 0x00U}));
  ASSERT_TRUE(reest_complete.append(std::array<uint8_t, 4>{0x85, 0xc1, 0x04, 0xf1}));
  get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
      new_du_ue_id, new_cu_ue_id, srb_id_t::srb1, std::move(reest_complete)));

  // The CU-UP gives the new UL tunnels.
  e1ap_message e1ap_pdu;
  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  const auto& bearer_mod_req = e1ap_pdu.pdu.init_msg().value.bearer_context_mod_request();
  const auto  cu_cp_e1ap_id  = int_to_gnb_cu_cp_ue_e1ap_id(bearer_mod_req->gnb_cu_cp_ue_e1ap_id);
  const auto  new_cu_up_id   = int_to_gnb_cu_up_ue_e1ap_id(bearer_mod_req->gnb_cu_up_ue_e1ap_id);
  get_cu_up(cu_up_idx).push_tx_pdu(generate_bearer_context_modification_response(cu_cp_e1ap_id, new_cu_up_id));

  // TEST: The UE Context Modification Request gives the measurement configuration of the UE to the DU.
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_ue_context_modification_request(f1ap_pdu));
  const auto& ue_ctxt_mod_req = f1ap_pdu.pdu.init_msg().value.ue_context_mod_request();
  ASSERT_TRUE(ue_ctxt_mod_req->cu_to_du_rrc_info_present);
  ASSERT_FALSE(ue_ctxt_mod_req->cu_to_du_rrc_info.meas_cfg.empty());
  get_du(du_idx).push_ul_pdu(
      test_helpers::generate_ue_context_modification_response(new_du_ue_id, new_cu_ue_id, new_crnti));
  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  get_cu_up(cu_up_idx).push_tx_pdu(generate_bearer_context_modification_response(cu_cp_e1ap_id, new_cu_up_id));

  // TEST: The RRC Reconfiguration after the reestablishment carries the measurement configuration again.
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu));
  byte_buffer dl_dcch_pdu = test_helpers::extract_dl_dcch_msg(test_helpers::get_rrc_container(f1ap_pdu));
  asn1::rrc_nr::dl_dcch_msg_s dl_dcch_msg;
  asn1::cbit_ref              bref{dl_dcch_pdu};
  ASSERT_EQ(asn1::unpack(dl_dcch_msg, bref), asn1::OCUDUASN_SUCCESS);
  ASSERT_EQ(dl_dcch_msg.msg.c1().type().value, asn1::rrc_nr::dl_dcch_msg_type_c::c1_c_::types_opts::rrc_recfg);
  const asn1::rrc_nr::rrc_recfg_ies_s& recfg = dl_dcch_msg.msg.c1().rrc_recfg().crit_exts.rrc_recfg();
  ASSERT_TRUE(recfg.meas_cfg_present) << "RRC Reconfiguration is expected to carry a measConfig";
  EXPECT_NE(recfg.meas_cfg.meas_obj_to_add_mod_list.size(), 0);
  EXPECT_NE(recfg.meas_cfg.report_cfg_to_add_mod_list.size(), 0);
  EXPECT_NE(recfg.meas_cfg.meas_id_to_add_mod_list.size(), 0);
}

TEST_F(cu_cp_reestablishment_test, when_reestablishment_succeeds_then_amf_is_connected)
{
  // Attach UE 0x4601.
  EXPECT_TRUE(attach_ue(du_idx, cu_up_idx, old_du_ue_id, old_crnti, amf_ue_id, cu_up_e1ap_id));

  // Send RRC Reestablishment Request and DU receives RRC Reestablishment.
  gnb_du_ue_f1ap_id_t new_du_ue_id = int_to_gnb_du_ue_f1ap_id(1);
  rnti_t              new_crnti    = to_rnti(0x4602);
  ASSERT_TRUE(reestablish_ue(du_idx, cu_up_idx, new_du_ue_id, new_crnti, old_crnti, old_pci))
      << "Reestablishment failed";

  // Check metrics for successful RRC connection re-establishment.
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.dus[0].rrc_metrics.attempted_rrc_connection_reestablishments, 1);
  ASSERT_EQ(report.dus[0].rrc_metrics.successful_rrc_connection_establishments.get_count(establishment_cause_t::mo_sig),
            1);
  ASSERT_EQ(report.dus[0].rrc_metrics.successful_rrc_connection_reestablishments_with_ue_context, 1);
  ASSERT_EQ(report.dus[0].rrc_metrics.attempted_rrc_connection_reestablishments_followed_by_rrc_setup, 0);
  // Old UE should not be removed at this stage.
  ASSERT_EQ(report.ues.size(), 1) << "Old UE should not be removed yet";

  // Check that the UE is connected to the AMF by injecting a deregistration request and make sure its forwarded.
  f1ap_message ul_rrc_msg_transfer = test_helpers::generate_ul_rrc_message_transfer(
      new_du_ue_id,
      this->find_ue_context(du_idx, new_du_ue_id)->cu_ue_id.value(),
      srb_id_t::srb1,
      make_byte_buffer("00023a0c3f016f19764701bf0022808005f9007888010020600003068014367cc5").value());
  get_du(du_idx).push_ul_pdu(ul_rrc_msg_transfer);
  ngap_message ngap_pdu;
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_ul_nas_transport_message(ngap_pdu));
}

TEST_F(cu_cp_reestablishment_test, when_old_ue_is_busy_with_a_procedure_then_reestablishment_fallback_still_completes)
{
  // UE 0x4601 sends RRC Setup Request, the gNB responds with RRC Setup and waits for RRC Setup Complete.
  auto msg = this->ue_sends_rrc_setup_request_and_waits_rrc_setup(old_du_ue_id, old_crnti);
  ASSERT_TRUE(msg.has_value());

  // Send RRC Reestablishment Request and DU receives RRC Setup (Fallback).
  gnb_du_ue_f1ap_id_t new_du_ue_id = int_to_gnb_du_ue_f1ap_id(1);
  rnti_t              new_crnti    = to_rnti(0x4602);
  ASSERT_FALSE(send_rrc_reest_request_and_wait_response(new_du_ue_id, new_crnti, old_crnti, old_pci));

  // EVENT: new UE sends RRC Setup Complete and completes fallback procedure.
  gnb_cu_ue_f1ap_id_t cu_ue_id = int_to_gnb_cu_ue_f1ap_id(1);
  ASSERT_TRUE(this->ue_sends_rrc_setup_complete(new_du_ue_id, cu_ue_id));

  // STATUS: NGAP Initial UE Message should be sent for the new UE.
  ngap_message ngap_pdu;
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_init_ue_message(ngap_pdu));

  // STATUS: UE Context Released Command for old UE not yet sent because the old UE is busy with an RRC Setup procedure.
  f1ap_message f1ap_pdu;
  ASSERT_FALSE(this->get_du(du_idx).try_pop_dl_pdu(f1ap_pdu)) << "UE Context Release Command sent to soon";

  // Finish UE Attach for new UE to stop PDU session creation timer.
  ASSERT_TRUE(finish_ue_attach(new_du_ue_id, cu_ue_id, new_crnti, ran_ue_id_t::min));

  // RRC Setup timeout for old UE.
  std::chrono::milliseconds timeout =
      rrc_test_timer_values.t300 + this->get_cu_cp_cfg().rrc.rrc_procedure_guard_time_ms;
  for (unsigned i = 0; i != timeout.count(); ++i) {
    this->tick();
  }

  // STATUS: CU-CP sends F1AP UE Context Release Command for old UE after the previous procedure times out.
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_command(f1ap_pdu));
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.ues.size(), 2) << "Old UE should not be removed yet as its RRC Setup procedure is not completed";

  // STATUS: UE Context Release Complete for old UE, and it should be finally removed.
  this->get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_release_complete(f1ap_pdu));
  report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.ues.size(), 1) << "Old UE was not removed";
}

TEST_F(cu_cp_reestablishment_test,
       when_f1_removal_request_is_sent_before_reestablishment_completion_then_cu_cp_ue_is_removed)
{
  // Attach UE 0x4601.
  EXPECT_TRUE(attach_ue(du_idx, cu_up_idx, old_du_ue_id, old_crnti, amf_ue_id, cu_up_e1ap_id));

  // Send RRC Reestablishment Request and DU receives RRC Reestablishment.
  gnb_du_ue_f1ap_id_t new_du_ue_id = int_to_gnb_du_ue_f1ap_id(1);
  rnti_t              new_crnti    = to_rnti(0x4602);
  ASSERT_TRUE(send_rrc_reest_request_and_wait_response(new_du_ue_id, new_crnti, old_crnti, old_pci))
      << "Reestablishment failed";

  // DU sends F1 Removal Request.
  get_du(du_idx).push_ul_pdu(test_helpers::generate_f1_removal_request(0));

  // Await F1 Removal Response.
  f1ap_message f1ap_pdu;
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));

  // Check UE is deleted.
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.ues.size(), 0);
}

TEST_F(cu_cp_reestablishment_test,
       when_reestablishment_request_for_same_ue_is_received_twice_then_second_reestablishment_fails)
{
  // Attach UE 0x4601.
  EXPECT_TRUE(attach_ue(du_idx, cu_up_idx, old_du_ue_id, old_crnti, amf_ue_id, cu_up_e1ap_id));

  // Send RRC Reestablishment Request and DU receives RRC Reestablishment.
  gnb_du_ue_f1ap_id_t du_ue_id2 = int_to_gnb_du_ue_f1ap_id(1);
  rnti_t              crnti2    = to_rnti(0x4602);
  ASSERT_TRUE(send_rrc_reest_request_and_wait_response(du_ue_id2, crnti2, old_crnti, old_pci))
      << "RRC Reestablishment should have been sent";

  // Run second Reestablishment. This should fail.
  auto du_ue_id3 = int_to_gnb_du_ue_f1ap_id(2);
  auto crnti3    = to_rnti(0x4603);
  ASSERT_FALSE(reestablish_ue(du_idx, cu_up_idx, du_ue_id3, crnti3, old_crnti, old_pci))
      << "Fallback should have occurred";
}

TEST_F(cu_cp_reestablishment_test,
       when_reestablishment_is_received_procedures_of_old_ue_are_canceled_and_reestablishment_succeeds)
{
  // Attach UE 0x4601.
  EXPECT_TRUE(attach_ue(du_idx, cu_up_idx, old_du_ue_id, old_crnti, amf_ue_id, cu_up_e1ap_id));

  //////////////////////////////////////////////////////////////////////////////////////////
  // Run PDU Session Resource Modification but the RRC Reconfiguration is never received.
  //////////////////////////////////////////////////////////////////////////////////////////

  // Inject PDU Session Resource Modify Request and wait for Bearer Context Modification Request.
  get_amf().push_tx_pdu(generate_valid_pdu_session_resource_modify_request_message(
      amf_ue_id, ran_ue_id_t::min, pdu_session_id_t::min, {uint_to_qos_flow_id(2)}, {}));
  e1ap_message e1ap_pdu;
  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu))
      << "Failed to receive Bearer Context Modification Request";
  ASSERT_TRUE(test_helpers::is_valid_bearer_context_modification_request(e1ap_pdu))
      << "Invalid Bearer Context Modification Request";

  // Inject Bearer Context Modification Response and await UE Context Modification Request.
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_ue_context_modification_request(
      du_idx, cu_up_idx, old_du_ue_id, pdu_session_id_t::min, drb_id_t::drb1, uint_to_qos_flow_id(2)));

  // Inject UE Context Modification Response and await Bearer Context Modification Request.
  ASSERT_TRUE(send_ue_context_modification_response_and_await_bearer_context_modification_request(
      du_idx, cu_up_idx, old_du_ue_id, old_crnti));

  // Inject E1AP Bearer Context Modification Response and wait for DL RRC Message (containing RRC Reconfiguration).
  get_cu_up(cu_up_idx).push_tx_pdu(generate_bearer_context_modification_response(
      gnb_cu_cp_ue_e1ap_id_t::min, cu_up_e1ap_id, {}, {{pdu_session_id_t::min, drb_id_t::drb1}}, {}));
  f1ap_message f1ap_pdu;
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu))
      << "Failed to receive F1AP DL RRC Message (containing RRC Reconfiguration)";
  ASSERT_TRUE(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu)) << "Invalid DL RRC Message Transfer";

  // RRC Reconfiguration is not sent to the DU so the old UE is stuck.

  // Run Reestablishment. This should cancel the procedures of the old UE and succeed.
  auto du_ue_id2 = int_to_gnb_du_ue_f1ap_id(1);
  auto crnti2    = to_rnti(0x4602);
  send_rrc_reestablishment_request(du_idx, du_ue_id2, crnti2, old_crnti, old_pci);

  // The CU-CP removes the DRB of the new QoS flow at the CU-UP and at the DU.
  ASSERT_TRUE(wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_bearer_context_modification_request(e1ap_pdu));
  {
    const auto& ng_ran_req = e1ap_pdu.pdu.init_msg()
                                 .value.bearer_context_mod_request()
                                 ->sys_bearer_context_mod_request.ng_ran_bearer_context_mod_request();
    ASSERT_EQ(ng_ran_req.pdu_session_res_to_modify_list.size(), 1);
    ASSERT_EQ(ng_ran_req.pdu_session_res_to_modify_list[0].drb_to_rem_list_ng_ran.size(), 1);
    ASSERT_EQ(ng_ran_req.pdu_session_res_to_modify_list[0].drb_to_rem_list_ng_ran[0].drb_id,
              to_underlying(drb_id_t::drb2));
  }
  get_cu_up(cu_up_idx).push_tx_pdu(
      generate_bearer_context_modification_response(gnb_cu_cp_ue_e1ap_id_t::min, cu_up_e1ap_id));
  ASSERT_TRUE(await_drb_release_at_du_and_respond(drb_id_t::drb2));

  // The CU-CP answers the PDU session modification with a failure.
  ngap_message ngap_pdu;
  ASSERT_TRUE(wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_pdu_session_resource_modify_response(ngap_pdu));

  // The reestablishment completes.
  ASSERT_TRUE(run_reestablishment_until_rrc_reconfiguration(du_idx, cu_up_idx, du_ue_id2, crnti2));
  send_rrc_reconfiguration_complete_after_reestablishment(du_idx, du_ue_id2);

  // Check metrics for successful RRC connection re-establishment.
  auto report = this->get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.dus[0].rrc_metrics.attempted_rrc_connection_reestablishments, 1);
  ASSERT_EQ(report.dus[0].rrc_metrics.successful_rrc_connection_establishments.get_count(establishment_cause_t::mo_sig),
            1);
  ASSERT_EQ(report.dus[0].rrc_metrics.successful_rrc_connection_reestablishments_with_ue_context, 1);
  // Old UE should not be removed at this stage.
  ASSERT_EQ(report.ues.size(), 1) << "Old UE should not be removed yet";

  // The CU-CP does not ask the AMF to release the reestablished UE.
  while (get_amf().try_pop_rx_pdu(ngap_pdu)) {
    ASSERT_FALSE(test_helpers::is_valid_ue_context_release_request(ngap_pdu)) << "Reestablished UE release requested";
  }
}

TEST_F(cu_cp_reestablishment_test, when_ue_context_is_transferred_then_ngap_procedures_pending_on_old_ue_are_dropped)
{
  // Attach UE 0x4601.
  ASSERT_TRUE(attach_ue(du_idx, cu_up_idx, old_du_ue_id, old_crnti, amf_ue_id, cu_up_e1ap_id));
  const ran_ue_id_t ran_ue_id = find_ue_context(du_idx, old_du_ue_id)->ran_ue_id.value();

  // The old UE awaits the Bearer Context Modification Response of a PDU Session Resource Modification.
  get_amf().push_tx_pdu(generate_valid_pdu_session_resource_modify_request_message(
      amf_ue_id, ran_ue_id, pdu_session_id_t::min, {uint_to_qos_flow_id(2)}, {}));
  e1ap_message e1ap_pdu;
  ASSERT_TRUE(wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_bearer_context_modification_request(e1ap_pdu));

  // The UE reestablishes. The transfer of the UE context waits in the task loop of the old UE.
  const gnb_du_ue_f1ap_id_t new_du_ue_id = int_to_gnb_du_ue_f1ap_id(1);
  const rnti_t              new_crnti    = to_rnti(0x4602);
  send_rrc_reestablishment_request(du_idx, new_du_ue_id, new_crnti, old_crnti, old_pci);

  // The AMF releases the PDU session and sends a NAS message. Both procedures wait behind the transfer.
  get_amf().push_tx_pdu(
      generate_valid_pdu_session_resource_release_command(amf_ue_id, ran_ue_id, pdu_session_id_t::min));
  get_amf().push_tx_pdu(generate_downlink_nas_transport_message(amf_ue_id, ran_ue_id));

  // The CU-UP rejects the modification, so that the old UE runs the transfer.
  get_cu_up(cu_up_idx).push_tx_pdu(
      generate_bearer_context_modification_failure(gnb_cu_cp_ue_e1ap_id_t::min, cu_up_e1ap_id));
  ngap_message ngap_pdu;
  ASSERT_TRUE(wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_pdu_session_resource_modify_response(ngap_pdu));

  // The CU-CP sends the RRC Reestablishment to the new UE.
  f1ap_message f1ap_pdu;
  ASSERT_TRUE(wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_dl_rrc_message_transfer_with_msg4(f1ap_pdu));

  // The UE does not complete the reestablishment. The CU-CP releases the new UE, which removes the NGAP UE context,
  // while the timers of the old UE run.
  const std::chrono::milliseconds timeout =
      rrc_test_timer_values.t311 + 2 * get_cu_cp_cfg().rrc.rrc_procedure_guard_time_ms + std::chrono::seconds{1};
  bool new_ue_released = false;
  for (unsigned i = 0; i != timeout.count(); ++i) {
    tick();
    while (get_amf().try_pop_rx_pdu(ngap_pdu)) {
      ASSERT_FALSE(test_helpers::is_valid_pdu_session_resource_release_response(ngap_pdu))
          << "A PDU Session Resource Release pending on the old UE ran after the transfer";
      if (test_helpers::is_valid_ue_context_release_request(ngap_pdu)) {
        get_amf().push_tx_pdu(generate_valid_ue_context_release_command_with_amf_ue_ngap_id(amf_ue_id));
      }
      if (test_helpers::is_valid_ue_context_release_complete(ngap_pdu)) {
        new_ue_released = true;
      }
    }
    while (get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu)) {
      if (test_helpers::is_valid_bearer_context_release_command(e1ap_pdu)) {
        get_cu_up(cu_up_idx).push_tx_pdu(
            generate_bearer_context_release_complete(gnb_cu_cp_ue_e1ap_id_t::min, cu_up_e1ap_id));
      }
    }
    while (get_du(du_idx).try_pop_dl_pdu(f1ap_pdu)) {
      if (test_helpers::is_valid_ue_context_release_command(f1ap_pdu)) {
        get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_release_complete(f1ap_pdu));
      }
    }
  }
  ASSERT_TRUE(new_ue_released);
}

TEST_F(
    cu_cp_reestablishment_test,
    when_reestablishment_cancels_pdu_session_setup_of_old_ue_then_new_bearers_are_removed_and_no_ue_release_is_requested)
{
  // Attach UE 0x4601 with PDU session 1.
  ASSERT_TRUE(attach_ue(du_idx, cu_up_idx, old_du_ue_id, old_crnti, amf_ue_id, cu_up_e1ap_id));
  const ran_ue_id_t ran_ue_id = find_ue_context(du_idx, old_du_ue_id)->ran_ue_id.value();

  // The AMF requests PDU session 2. The UE never acknowledges the RRC Reconfiguration.
  const pdu_session_id_t psi2 = uint_to_pdu_session_id(2);
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_modification_request(
      generate_valid_pdu_session_resource_setup_request_message(
          amf_ue_id, ran_ue_id, {{psi2, {pdu_session_type_t::ipv4, {{uint_to_qos_flow_id(1), 9}}}}}),
      cu_up_idx));
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_ue_context_modification_request(
      du_idx, cu_up_idx, old_du_ue_id, psi2, drb_id_t::drb2, uint_to_qos_flow_id(1)));
  ASSERT_TRUE(send_ue_context_modification_response_and_await_bearer_context_modification_request(
      du_idx, cu_up_idx, old_du_ue_id, old_crnti));
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_rrc_reconfiguration(
      du_idx, cu_up_idx, old_du_ue_id, {}, {{psi2, drb_id_t::drb2}}));

  // The UE reestablishes. This cancels the PDU session setup of the old UE.
  const gnb_du_ue_f1ap_id_t new_du_ue_id = int_to_gnb_du_ue_f1ap_id(1);
  const rnti_t              new_crnti    = to_rnti(0x4602);
  send_rrc_reestablishment_request(du_idx, new_du_ue_id, new_crnti, old_crnti, old_pci);

  // The CU-CP removes PDU session 2 at the CU-UP and its DRB at the DU.
  e1ap_message e1ap_pdu;
  ASSERT_TRUE(wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_bearer_context_modification_request(e1ap_pdu));
  {
    const auto& ng_ran_req = e1ap_pdu.pdu.init_msg()
                                 .value.bearer_context_mod_request()
                                 ->sys_bearer_context_mod_request.ng_ran_bearer_context_mod_request();
    ASSERT_EQ(ng_ran_req.pdu_session_res_to_rem_list.size(), 1);
    ASSERT_EQ(ng_ran_req.pdu_session_res_to_rem_list[0].pdu_session_id, to_underlying(psi2));
  }
  get_cu_up(cu_up_idx).push_tx_pdu(
      generate_bearer_context_modification_response(gnb_cu_cp_ue_e1ap_id_t::min, cu_up_e1ap_id, {}, {}));
  ASSERT_TRUE(await_drb_release_at_du_and_respond(drb_id_t::drb2));

  // The CU-CP answers the PDU session setup with a failure for PDU session 2.
  ngap_message ngap_pdu;
  ASSERT_TRUE(wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_expected_pdu_session_resource_setup_response(ngap_pdu, {}, {psi2}));

  // The reestablishment completes, and the CU-CP does not ask the AMF to release the UE.
  ASSERT_TRUE(run_reestablishment_until_rrc_reconfiguration(du_idx, cu_up_idx, new_du_ue_id, new_crnti));
  send_rrc_reconfiguration_complete_after_reestablishment(du_idx, new_du_ue_id);
  while (get_amf().try_pop_rx_pdu(ngap_pdu)) {
    ASSERT_FALSE(test_helpers::is_valid_ue_context_release_request(ngap_pdu)) << "Reestablished UE release requested";
  }
}

TEST_F(cu_cp_reestablishment_test,
       when_cu_up_rejects_removal_of_bearers_of_cancelled_pdu_session_setup_then_ue_release_is_requested)
{
  // Attach UE 0x4601 with PDU session 1.
  ASSERT_TRUE(attach_ue(du_idx, cu_up_idx, old_du_ue_id, old_crnti, amf_ue_id, cu_up_e1ap_id));
  const ran_ue_id_t ran_ue_id = find_ue_context(du_idx, old_du_ue_id)->ran_ue_id.value();

  // The AMF requests PDU session 2. The UE never acknowledges the RRC Reconfiguration.
  const pdu_session_id_t psi2 = uint_to_pdu_session_id(2);
  ASSERT_TRUE(send_pdu_session_resource_setup_request_and_await_bearer_context_modification_request(
      generate_valid_pdu_session_resource_setup_request_message(
          amf_ue_id, ran_ue_id, {{psi2, {pdu_session_type_t::ipv4, {{uint_to_qos_flow_id(1), 9}}}}}),
      cu_up_idx));
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_ue_context_modification_request(
      du_idx, cu_up_idx, old_du_ue_id, psi2, drb_id_t::drb2, uint_to_qos_flow_id(1)));
  ASSERT_TRUE(send_ue_context_modification_response_and_await_bearer_context_modification_request(
      du_idx, cu_up_idx, old_du_ue_id, old_crnti));
  ASSERT_TRUE(send_bearer_context_modification_response_and_await_rrc_reconfiguration(
      du_idx, cu_up_idx, old_du_ue_id, {}, {{psi2, drb_id_t::drb2}}));

  // The UE reestablishes, and the CU-UP rejects the removal of PDU session 2.
  send_rrc_reestablishment_request(du_idx, int_to_gnb_du_ue_f1ap_id(1), to_rnti(0x4602), old_crnti, old_pci);
  e1ap_message e1ap_pdu;
  ASSERT_TRUE(wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_bearer_context_modification_request(e1ap_pdu));
  get_cu_up(cu_up_idx).push_tx_pdu(
      generate_bearer_context_modification_failure(gnb_cu_cp_ue_e1ap_id_t::min, cu_up_e1ap_id));

  // The CU-CP asks the AMF to release the UE and answers the PDU session setup with a failure.
  ngap_message ngap_pdu;
  ASSERT_TRUE(wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_request(ngap_pdu));
  ASSERT_TRUE(wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_pdu_session_resource_setup_response(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_expected_pdu_session_resource_setup_response(ngap_pdu, {}, {psi2}));
}

TEST_F(cu_cp_reestablishment_test,
       when_reestablishment_cancels_modification_of_existing_drb_then_ue_release_is_requested)
{
  // Attach UE 0x4601 with PDU session 1.
  ASSERT_TRUE(attach_ue(du_idx, cu_up_idx, old_du_ue_id, old_crnti, amf_ue_id, cu_up_e1ap_id));

  // The AMF changes the 5QI of the existing QoS flow. The UE never acknowledges the RRC Reconfiguration.
  const uint16_t new_five_qi = 7;
  get_amf().push_tx_pdu(generate_valid_pdu_session_resource_modify_request_message(
      amf_ue_id, ran_ue_id_t::min, pdu_session_id_t::min, {qos_flow_id_t::min}, {}, new_five_qi));
  e1ap_message e1ap_pdu;
  ASSERT_TRUE(wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_bearer_context_modification_request(e1ap_pdu));
  get_cu_up(cu_up_idx).push_tx_pdu(
      generate_bearer_context_modification_response(gnb_cu_cp_ue_e1ap_id_t::min, cu_up_e1ap_id));
  f1ap_message f1ap_pdu;
  ASSERT_TRUE(wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_ue_context_modification_request(f1ap_pdu));
  get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_modification_response(
      old_du_ue_id,
      int_to_gnb_cu_ue_f1ap_id(f1ap_pdu.pdu.init_msg().value.ue_context_mod_request()->gnb_cu_ue_f1ap_id),
      old_crnti));
  ASSERT_TRUE(wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_bearer_context_modification_request(e1ap_pdu));
  get_cu_up(cu_up_idx).push_tx_pdu(
      generate_bearer_context_modification_response(gnb_cu_cp_ue_e1ap_id_t::min, cu_up_e1ap_id));
  ASSERT_TRUE(wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu));

  // The UE reestablishes. The CU-CP cannot restore the old DRB configuration, so it asks the AMF to release the UE.
  send_rrc_reestablishment_request(du_idx, int_to_gnb_du_ue_f1ap_id(1), to_rnti(0x4602), old_crnti, old_pci);
  ngap_message ngap_pdu;
  ASSERT_TRUE(wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_request(ngap_pdu));
  ASSERT_TRUE(wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_pdu_session_resource_modify_response(ngap_pdu));
  ASSERT_FALSE(get_amf().try_pop_rx_pdu(ngap_pdu)) << "UE release requested twice";
}

TEST_F(cu_cp_reestablishment_test,
       when_second_reestablishment_cancels_rrc_reconfiguration_of_first_then_no_ue_context_release_is_requested)
{
  // Attach UE 0x4601.
  ASSERT_TRUE(attach_ue(du_idx, cu_up_idx, old_du_ue_id, old_crnti, amf_ue_id, cu_up_e1ap_id));

  // The UE reestablishes as 0x4602. The UE never acknowledges the RRC Reconfiguration.
  const rnti_t crnti2 = to_rnti(0x4602);
  send_rrc_reestablishment_request(du_idx, int_to_gnb_du_ue_f1ap_id(1), crnti2, old_crnti, old_pci);
  ASSERT_TRUE(run_reestablishment_until_rrc_reconfiguration(du_idx, cu_up_idx, int_to_gnb_du_ue_f1ap_id(1), crnti2));

  // The UE reestablishes again from 0x4602. This cancels the RRC Reconfiguration of the first reestablishment.
  ASSERT_TRUE(send_rrc_reest_request_and_wait_response(int_to_gnb_du_ue_f1ap_id(2),
                                                       to_rnti(0x4603),
                                                       crnti2,
                                                       old_pci,
                                                       get_short_mac_i_after_first_reestablishment(crnti2)))
      << "Second reestablishment was rejected";

  // The CU-CP does not ask the AMF to release the UE.
  ngap_message ngap_pdu;
  while (get_amf().try_pop_rx_pdu(ngap_pdu)) {
    ASSERT_FALSE(test_helpers::is_valid_ue_context_release_request(ngap_pdu)) << "Reestablished UE release requested";
  }
}

class cu_cp_reestablishment_non_test_plmn_test : public cu_cp_reestablishment_test
{
public:
  cu_cp_reestablishment_non_test_plmn_test() : cu_cp_reestablishment_test(plmn_identity::parse("99902").value()) {}
};

TEST_F(cu_cp_reestablishment_non_test_plmn_test, when_reestablishment_succeeds_then_ue_keeps_its_plmn_and_amf)
{
  // Attach UE 0x4601.
  EXPECT_TRUE(attach_ue(du_idx, cu_up_idx, old_du_ue_id, old_crnti, amf_ue_id, cu_up_e1ap_id));

  // Send RRC Reestablishment Request and DU receives RRC Reestablishment.
  gnb_du_ue_f1ap_id_t new_du_ue_id = int_to_gnb_du_ue_f1ap_id(1);
  rnti_t              new_crnti    = to_rnti(0x4602);
  ASSERT_TRUE(reestablish_ue(du_idx, cu_up_idx, new_du_ue_id, new_crnti, old_crnti, old_pci))
      << "Reestablishment failed";

  // Check that the UE is connected to the AMF by injecting a deregistration request and make sure its forwarded.
  f1ap_message ul_rrc_msg_transfer = test_helpers::generate_ul_rrc_message_transfer(
      new_du_ue_id,
      this->find_ue_context(du_idx, new_du_ue_id)->cu_ue_id.value(),
      srb_id_t::srb1,
      make_byte_buffer("00023a0c3f016f19764701bf0022808005f9007888010020600003068014367cc5").value());
  get_du(du_idx).push_ul_pdu(ul_rrc_msg_transfer);
  ngap_message ngap_pdu;
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_ul_nas_transport_message(ngap_pdu));
}

/// Fixture where the CU-CP prepares a CHO for each UE once it has a DRB, and the UE supports CHO.
class cu_cp_reestablishment_with_cho_test : public cu_cp_reestablishment_test
{
public:
  cu_cp_reestablishment_with_cho_test() : cu_cp_reestablishment_test(plmn_identity::test_value(), true) {}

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
};

TEST_F(cu_cp_reestablishment_with_cho_test, when_reestablishment_succeeds_then_cho_is_prepared_again)
{
  // Attach UE 0x4601 with CHO support. No CHO is prepared yet, as no DU serves a neighbour cell.
  ASSERT_TRUE(connect_new_ue(du_idx, old_du_ue_id, old_crnti));
  ASSERT_TRUE(authenticate_ue(du_idx, old_du_ue_id, amf_ue_id));
  ASSERT_TRUE(setup_ue_security_and_ue_capabilities(
      du_idx, old_du_ue_id, std::nullopt, true, std::nullopt, make_cho_nr_capability()));
  ASSERT_TRUE(finish_ue_registration(du_idx, cu_up_idx, old_du_ue_id));
  ASSERT_TRUE(request_pdu_session_resource_setup(du_idx, cu_up_idx, old_du_ue_id));
  ASSERT_TRUE(setup_pdu_session(du_idx,
                                cu_up_idx,
                                old_du_ue_id,
                                old_crnti,
                                cu_up_e1ap_id,
                                pdu_session_id_t::min,
                                drb_id_t::drb1,
                                qos_flow_id_t::min,
                                make_byte_buffer("00070e00cc6fcda5").value(),
                                true));

  // A second DU serves the neighbour cell of the UE, which is a CHO candidate.
  std::optional<unsigned> ret = connect_new_du();
  ASSERT_TRUE(ret.has_value());
  const unsigned target_du_idx = ret.value();
  ASSERT_TRUE(this->run_f1_setup(
      target_du_idx,
      int_to_gnb_du_id(0x12),
      {test_helpers::served_cell_item_info{.nci = nr_cell_identity::create(gnb_id_t{411, 22}, 1).value(), .pci = 2}}));

  // The UE reestablishes in its cell.
  const gnb_du_ue_f1ap_id_t new_du_ue_id = int_to_gnb_du_ue_f1ap_id(1);
  const rnti_t              new_crnti    = to_rnti(0x4602);
  ASSERT_TRUE(reestablish_ue(du_idx, cu_up_idx, new_du_ue_id, new_crnti, old_crnti, old_pci))
      << "Reestablishment failed";

  // TEST: The reestablishment cancelled the CHO of the old UE, so the CU-CP prepares it again. It first fetches the
  // cell group configuration of the UE at the source DU.
  f1ap_message f1ap_pdu;
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "CHO not prepared after the reestablishment";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_modification_request(f1ap_pdu));
  get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_modification_response(
      new_du_ue_id, *this->find_ue_context(du_idx, new_du_ue_id)->cu_ue_id, new_crnti));

  // TEST: The CU-CP sets up the UE context at the candidate DU.
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(target_du_idx, f1ap_pdu)) << "CHO not prepared at the candidate DU";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_setup_request(f1ap_pdu, /*cell_group_config_present=*/true));

  // The candidate DU rejects the UE, which ends the CHO preparation.
  const auto& setup_req = f1ap_pdu.pdu.init_msg().value.ue_context_setup_request();
  get_du(target_du_idx)
      .push_ul_pdu(test_helpers::generate_ue_context_setup_failure(
          int_to_gnb_cu_ue_f1ap_id(setup_req->gnb_cu_ue_f1ap_id), int_to_gnb_du_ue_f1ap_id(0)));
}

/// Fixture where the UE has a CHO in execution towards a cell of a second DU.
class cu_cp_reestablishment_with_cho_execution_test : public cu_cp_reestablishment_with_cho_test
{
public:
  cu_cp_reestablishment_with_cho_execution_test()
  {
    // A second DU serves the neighbour cell of the UE, so the CU-CP prepares a CHO once the UE has a DRB.
    std::optional<unsigned> ret = connect_new_du();
    report_fatal_error_if_not(ret.has_value(), "Failed to connect the candidate DU");
    target_du_idx          = ret.value();
    const bool f1_setup_ok = this->run_f1_setup(
        target_du_idx,
        int_to_gnb_du_id(0x12),
        {test_helpers::served_cell_item_info{.nci = nr_cell_identity::create(gnb_id_t{411, 22}, 1).value(), .pci = 2}});
    report_fatal_error_if_not(f1_setup_ok, "F1 Setup of the candidate DU failed");

    // Attach UE 0x4601 with CHO support.
    report_fatal_error_if_not(connect_new_ue(du_idx, old_du_ue_id, old_crnti), "Failed to connect UE");
    report_fatal_error_if_not(authenticate_ue(du_idx, old_du_ue_id, amf_ue_id), "Failed to authenticate UE");
    report_fatal_error_if_not(setup_ue_security_and_ue_capabilities(
                                  du_idx, old_du_ue_id, std::nullopt, true, std::nullopt, make_cho_nr_capability()),
                              "Failed to setup UE security");
    report_fatal_error_if_not(finish_ue_registration(du_idx, cu_up_idx, old_du_ue_id), "Failed to register UE");
    report_fatal_error_if_not(request_pdu_session_resource_setup(du_idx, cu_up_idx, old_du_ue_id),
                              "Failed to request PDU session");
    report_fatal_error_if_not(setup_pdu_session(du_idx,
                                                cu_up_idx,
                                                old_du_ue_id,
                                                old_crnti,
                                                cu_up_e1ap_id,
                                                pdu_session_id_t::min,
                                                drb_id_t::drb1,
                                                qos_flow_id_t::min,
                                                make_byte_buffer("00070e00cc6fcda5").value(),
                                                true),
                              "Failed to setup PDU session");
    cu_ue_id = *this->find_ue_context(du_idx, old_du_ue_id)->cu_ue_id;

    // The CU-CP fetches the cell group configuration of the UE at the source DU.
    f1ap_message f1ap_pdu;
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu) and
                                  test_helpers::is_valid_ue_context_modification_request(f1ap_pdu),
                              "CHO not prepared");
    get_du(du_idx).push_ul_pdu(
        test_helpers::generate_ue_context_modification_response(old_du_ue_id, cu_ue_id, old_crnti));

    // The candidate DU accepts the UE.
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(target_du_idx, f1ap_pdu) and
                                  test_helpers::is_valid_ue_context_setup_request(f1ap_pdu, true),
                              "CHO not prepared at the candidate DU");
    get_du(target_du_idx)
        .push_ul_pdu(test_helpers::generate_ue_context_setup_response(
            int_to_gnb_cu_ue_f1ap_id(f1ap_pdu.pdu.init_msg().value.ue_context_setup_request()->gnb_cu_ue_f1ap_id),
            int_to_gnb_du_ue_f1ap_id(0),
            to_rnti(0x4602),
            make_byte_buffer(
                "5c04c00604b0701f00811a0f020001273b8c02692f30004d25e24040008c8040a26418d6d8d76006e08040000101000083446a"
                "48d802692f1200000464e35b63224f80b0664abff0124e9106e28dc61b8e372c6fbf56c70eb00442c0680182c4602c02052100"
                "4930b2a0003fe00000000060dc210800078059402830000002068c080a28500071c48000133557c841c001040c2050c1c9c48a"
                "163068e1e408800044280004045a8000860428000c605a80010064280014065a800185e428001c5e5a80020084280024588240"
                "a1620a02c5882c0c1620c034588340e1620e03c0e8201003a090440e829024b92a4a1814388e8acf1379343e9041e2efc0c10e"
                "000000131ffacc46a9aae502c0000432ec0000000000000000002108ad5450047001004082000e21009c400e0208108001c420"
                "138401c081041000388402708038182042000710804e18070404104000e21009c300080000008218081018201c1a0001c71000"
                "000080100020180020240088029800008c40089c72018000")
                .value()));

    // The CU-CP asks the source DU for a measurement gap, then sends the conditional reconfiguration through it.
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu) and
                                  test_helpers::is_valid_ue_context_modification_request(f1ap_pdu),
                              "No measurement gap request");
    get_du(du_idx).push_ul_pdu(
        test_helpers::generate_ue_context_modification_response(old_du_ue_id, cu_ue_id, old_crnti));
    report_fatal_error_if_not(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu) and
                                  test_helpers::is_valid_ue_context_modification_request(f1ap_pdu),
                              "No conditional reconfiguration");
    asn1::rrc_nr::dl_dcch_msg_s cond_recfg;
    byte_buffer                 dl_dcch = test_helpers::extract_dl_dcch_msg(test_helpers::get_rrc_container(f1ap_pdu));
    asn1::cbit_ref              bref(dl_dcch);
    report_fatal_error_if_not(asn1::unpack(cond_recfg, bref) == asn1::OCUDUASN_SUCCESS, "Invalid RRCReconfiguration");
    get_du(du_idx).push_ul_pdu(
        test_helpers::generate_ue_context_modification_response(old_du_ue_id, cu_ue_id, old_crnti));

    // The UE acknowledges the conditional reconfiguration, so the CHO is in execution.
    get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
        old_du_ue_id,
        cu_ue_id,
        srb_id_t::srb1,
        generate_rrc_reconfiguration_complete_pdu(cond_recfg.msg.c1().rrc_recfg().rrc_transaction_id, 8)));
    this->tick_until(std::chrono::milliseconds{10}, []() { return false; });
  }

  unsigned            target_du_idx = 0;
  gnb_cu_ue_f1ap_id_t cu_ue_id      = gnb_cu_ue_f1ap_id_t::invalid;
};

/// A UE that executes a CHO leaves its source cell without a word, so the source DU sees a radio link failure. The
/// UE may still be reaching a candidate, or reestablishing, after the DU gave up on it.
TEST_F(cu_cp_reestablishment_with_cho_execution_test,
       when_radio_link_failure_during_cho_execution_then_release_waits_for_the_ue)
{
  // The UE executes the CHO, and the source DU reports a radio link failure.
  get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_release_request(cu_ue_id, old_du_ue_id));

  // TEST: The release is held for at least T301 + 1s, without touching the candidate.
  ngap_message ngap_pdu;
  ASSERT_FALSE(this->wait_for_ngap_tx_pdu(ngap_pdu, rrc_test_timer_values.t301 + std::chrono::milliseconds{1000}))
      << "UE released while it may still reach a CHO candidate";
  f1ap_message f1ap_pdu;
  ASSERT_FALSE(this->get_du(target_du_idx).try_pop_dl_pdu(f1ap_pdu)) << "CHO candidate cancelled during the hold";

  // TEST: The UE never shows up, so the CU-CP releases it once the hold ends.
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu, std::chrono::milliseconds{12000})) << "UE never released";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_request(ngap_pdu));
}

TEST_F(cu_cp_reestablishment_with_cho_execution_test, when_ue_reestablishes_during_the_hold_then_it_is_not_released)
{
  get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_release_request(cu_ue_id, old_du_ue_id));
  this->tick_until(std::chrono::milliseconds{10}, []() { return false; });

  // The UE failed to reach the candidate and reestablishes in its source cell.
  const gnb_du_ue_f1ap_id_t new_du_ue_id = int_to_gnb_du_ue_f1ap_id(1);
  ASSERT_TRUE(reestablish_ue(du_idx, cu_up_idx, new_du_ue_id, to_rnti(0x4603), old_crnti, old_pci))
      << "Reestablishment failed";

  // The reestablishment cancelled the CHO, which releases the candidate.
  f1ap_message f1ap_pdu;
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(target_du_idx, f1ap_pdu)) << "CHO candidate not released";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_command(f1ap_pdu));
  get_du(target_du_idx).push_ul_pdu(test_helpers::generate_ue_context_release_complete(f1ap_pdu));

  // The CU-CP prepares the CHO again for the reestablished UE; the candidate DU rejects it this time.
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "CHO not prepared after the reestablishment";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_modification_request(f1ap_pdu));
  get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_modification_response(
      new_du_ue_id, *this->find_ue_context(du_idx, new_du_ue_id)->cu_ue_id, to_rnti(0x4603)));
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(target_du_idx, f1ap_pdu)) << "CHO not prepared at the candidate DU";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_setup_request(f1ap_pdu, /*cell_group_config_present=*/true));
  const auto& setup_req = f1ap_pdu.pdu.init_msg().value.ue_context_setup_request();
  get_du(target_du_idx)
      .push_ul_pdu(test_helpers::generate_ue_context_setup_failure(
          int_to_gnb_cu_ue_f1ap_id(setup_req->gnb_cu_ue_f1ap_id), int_to_gnb_du_ue_f1ap_id(1)));

  // TEST: The reestablishment ended the hold, so the UE is not released when the hold would have expired.
  ngap_message ngap_pdu;
  ASSERT_FALSE(this->wait_for_ngap_tx_pdu(ngap_pdu, std::chrono::milliseconds{7000}))
      << "Reestablished UE released by the CHO hold";
}

TEST_F(cu_cp_reestablishment_with_cho_execution_test,
       when_unverified_reestablishment_request_arrives_during_cho_then_cho_is_not_cancelled)
{
  // An RRC Reestablishment Request for the source UE with an invalid shortMAC-I arrives at the source DU.
  byte_buffer rrc_container = test_helpers::pack_ul_ccch_msg(
      test_helpers::create_rrc_reestablishment_request(old_crnti, old_pci, "0000000000000000"));
  get_du(du_idx).push_ul_pdu(test_helpers::generate_init_ul_rrc_message_transfer(
      int_to_gnb_du_ue_f1ap_id(5), to_rnti(0x4605), plmn_identity::test_value(), {}, std::move(rrc_container)));

  // The unverified request falls back to RRC Setup.
  f1ap_message f1ap_pdu;
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu));
  ASSERT_TRUE(test_helpers::is_valid_dl_rrc_message_transfer_with_msg4(f1ap_pdu));
  ASSERT_EQ(f1ap_pdu.pdu.init_msg().value.dl_rrc_msg_transfer()->srb_id, 0);

  // TEST: The CHO candidate is not cancelled by the unverified request.
  ASSERT_FALSE(this->wait_for_f1ap_tx_pdu(target_du_idx, f1ap_pdu, std::chrono::milliseconds{100}))
      << "CHO candidate was cancelled by an unverified RRC Reestablishment Request";
}

TEST(reestablishment_context_modification_routine_test,
     when_new_cell_config_only_removes_measurements_then_rrc_reconfiguration_carries_the_removals)
{
  // RRC UE of a UE that reestablished in a cell without neighbours and without periodic report. As in the RRC UE, the
  // regenerated configuration only removes the old one, and the stored configuration becomes empty.
  struct removal_only_rrc_ue : public dummy_rrc_ue {
    std::optional<rrc_meas_cfg> stored_meas_cfg;
    std::optional<rrc_meas_cfg> sent_meas_cfg;

    std::optional<rrc_meas_cfg> generate_meas_config(const std::optional<rrc_meas_cfg>& current_meas_config,
                                                     bool /*cond_meas*/,
                                                     span<const pci_t> /*candidate_pcis*/) override
    {
      rrc_meas_cfg removals;
      if (current_meas_config.has_value()) {
        for (const rrc_meas_obj_to_add_mod& meas_obj : current_meas_config->meas_obj_to_add_mod_list) {
          removals.meas_obj_to_rem_list.push_back(meas_obj.meas_obj_id);
        }
        for (const rrc_report_cfg_to_add_mod& report_cfg : current_meas_config->report_cfg_to_add_mod_list) {
          removals.report_cfg_to_rem_list.push_back(report_cfg.report_cfg_id);
        }
        for (const rrc_meas_id_to_add_mod& meas_id : current_meas_config->meas_id_to_add_mod_list) {
          removals.meas_id_to_rem_list.push_back(meas_id.meas_id);
        }
      }
      stored_meas_cfg = std::nullopt;
      return removals;
    }

    byte_buffer get_packed_meas_config(span<const pci_t> /*candidate_pcis*/) override
    {
      generate_meas_config(stored_meas_cfg, false, {});
      return {};
    }

    std::optional<rrc_meas_cfg> get_meas_config() override { return stored_meas_cfg; }

    async_task<rrc_procedure_outcome>
    handle_rrc_reconfiguration_request(const rrc_reconfiguration_procedure_request& msg) override
    {
      sent_meas_cfg = msg.meas_cfg;
      return dummy_rrc_ue::handle_rrc_reconfiguration_request(msg);
    }
  } rrc_ue;

  // The old UE measured one neighbour.
  rrc_meas_cfg old_meas_cfg;
  old_meas_cfg.meas_obj_to_add_mod_list.push_back(rrc_meas_obj_to_add_mod{.meas_obj_id = uint_to_meas_obj_id(1)});
  old_meas_cfg.report_cfg_to_add_mod_list.push_back(
      rrc_report_cfg_to_add_mod{.report_cfg_id = uint_to_report_cfg_id(2)});
  old_meas_cfg.meas_id_to_add_mod_list.push_back(rrc_meas_id_to_add_mod{
      .meas_id = uint_to_meas_id(1), .meas_obj_id = uint_to_meas_obj_id(1), .report_cfg_id = uint_to_report_cfg_id(2)});
  rrc_ue.stored_meas_cfg = old_meas_cfg;
  rrc_ue.set_rrc_reconfiguration_outcome(true);

  ocudulog::init();
  dummy_e1ap_bearer_context_manager e1ap;
  e1ap.set_first_message_outcome({true});
  e1ap.set_second_message_outcome({true});
  dummy_f1ap_ue_context_manager f1ap;
  f1ap.set_ue_context_modification_outcome({true});
  struct : public cu_cp_location_manager_handler {
    void handle_location_update(cu_cp_ue_index_t /*ue_index*/) override {}
  } loc_mng;
  struct : public dummy_cu_cp_rrc_ue_interface {
    bool handle_ue_setup_request(cu_cp_ue_index_t, establishment_cause_t) override { return false; }
    bool handle_ue_setup_complete_received(cu_cp_ue_index_t, const amf_selection_request&) override { return false; }
    async_task<rrc_resume_request_response> handle_rrc_resume_request(const rrc_resume_request&) override
    {
      return launch_no_op_task(rrc_resume_request_response{});
    }
    void handle_ran_paging_required(cu_cp_ue_index_t) override {}
    void handle_location_measurement_indication(cu_cp_ue_index_t) override {}
  } cu_cp_notifier;
  timer_manager           timers;
  manual_task_worker      worker{16};
  dummy_ue_task_scheduler scheduler{timers, worker};
  pdcp_config             pdcp_cfg{pdcp_rb_type::drb, pdcp_rlc_mode::am};
  up_resource_manager     up_mng{up_resource_manager_cfg{{{uint_to_five_qi(9), {pdcp_cfg}}}, 8}};

  auto task = launch_async<reestablishment_context_modification_routine>(cu_cp_ue_index_t::min,
                                                                         security::sec_as_config{},
                                                                         e1ap,
                                                                         f1ap,
                                                                         &rrc_ue,
                                                                         cu_cp_notifier,
                                                                         scheduler,
                                                                         up_mng,
                                                                         loc_mng,
                                                                         ocudulog::fetch_basic_logger("CU-CP"));

  lazy_task_launcher<rrc_procedure_outcome> launcher{task};
  ASSERT_TRUE(task.ready());
  ASSERT_EQ(task.get(), rrc_procedure_outcome::success);

  // TEST: The UE keeps the old configuration across the reestablishment (TS 38.331 section 5.3.7.3), so the RRC
  // Reconfiguration removes it.
  ASSERT_TRUE(rrc_ue.sent_meas_cfg.has_value()) << "RRC Reconfiguration is expected to carry a measConfig";
  EXPECT_EQ(rrc_ue.sent_meas_cfg->meas_obj_to_rem_list, std::vector<meas_obj_id_t>{uint_to_meas_obj_id(1)});
  EXPECT_EQ(rrc_ue.sent_meas_cfg->report_cfg_to_rem_list, std::vector<report_cfg_id_t>{uint_to_report_cfg_id(2)});
  EXPECT_EQ(rrc_ue.sent_meas_cfg->meas_id_to_rem_list, std::vector<meas_id_t>{uint_to_meas_id(1)});
}

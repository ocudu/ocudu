// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "cu_cp_test_environment.h"
#include "tests/ocudu_test_requirements.h"
#include "tests/test_doubles/e1ap/e1ap_cu_cp_test_messages.h"
#include "tests/test_doubles/e1ap/e1ap_test_message_validators.h"
#include "tests/test_doubles/f1ap/f1ap_test_message_validators.h"
#include "tests/test_doubles/f1ap/f1ap_test_messages.h"
#include "tests/test_doubles/ngap/ngap_test_message_validators.h"
#include "tests/unittests/cu_cp/test_helpers.h"
#include "tests/unittests/ngap/ngap_test_messages.h"
#include "ocudu/asn1/ngap/ngap_pdu_contents.h"
#include "ocudu/asn1/rrc_nr/dl_dcch_msg.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace ocucp;

namespace {

/// E-UTRA band and downlink EARFCN of the configured E-UTRA neighbor cell.
constexpr uint16_t eutra_band      = 7;
constexpr uint32_t eutra_dl_earfcn = 3350;

/// Builds the EPS fallback configuration with one E-UTRA neighbor cell for the cell of the test DU.
eps_fallback_configuration make_eps_fallback_config()
{
  eps_fallback_configuration cfg;
  cfg.eutra_ncells[nr_cell_identity::create(gnb_id_t{411, 22}, 0U).value()].push_back({eutra_dl_earfcn, eutra_band});
  return cfg;
}

cu_cp_test_env_params make_test_env_params(std::vector<uint16_t> ue_supported_eutra_bands)
{
  cu_cp_test_env_params params;
  params.eps_fallback             = make_eps_fallback_config();
  params.ue_supported_eutra_bands = std::move(ue_supported_eutra_bands);
  return params;
}

} // namespace

class cu_cp_eps_fallback_test : public cu_cp_test_environment, public ::testing::Test
{
public:
  explicit cu_cp_eps_fallback_test(std::vector<uint16_t> ue_supported_eutra_bands = {3, eutra_band}) :
    cu_cp_test_environment(make_test_env_params(std::move(ue_supported_eutra_bands)))
  {
    run_ng_setup();

    std::optional<unsigned> ret = connect_new_du();
    EXPECT_TRUE(ret.has_value());
    du_idx = ret.value();
    EXPECT_TRUE(this->run_f1_setup(du_idx));

    ret = connect_new_cu_up();
    EXPECT_TRUE(ret.has_value());
    cu_up_idx = ret.value();
    EXPECT_TRUE(this->run_e1_setup(cu_up_idx));
  }

  /// Attaches the UE with a PDU session for IMS signalling.
  [[nodiscard]] bool attach_ue_with_pdu_session()
  {
    if (!attach_ue(du_idx, cu_up_idx, du_ue_id, crnti, amf_ue_id, cu_up_e1ap_id, psi)) {
      return false;
    }
    ue_ctx = this->find_ue_context(du_idx, du_ue_id);
    return ue_ctx != nullptr;
  }

  /// Sends a PDU Session Resource Modify Request that adds a QoS flow for IMS voice.
  void send_ims_voice_qos_flow_request()
  {
    get_amf().push_tx_pdu(generate_valid_pdu_session_resource_modify_request_message(
        ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), psi, {voice_qfi}, {}, 1));
  }

  /// Checks that the CU-CP requests the UE release for the redirection, and that the RRCRelease redirects the UE to the
  /// E-UTRA carrier for the EPS fallback.
  void check_release_with_redirection_to_eutra(bool has_bearer_context)
  {
    ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "Failed to receive UE Context Release Request";
    ASSERT_TRUE(test_helpers::is_valid_ue_context_release_request(ngap_pdu));
    const auto& release_req = ngap_pdu.pdu.init_msg().value.ue_context_release_request();
    ASSERT_EQ(release_req->cause.type(), asn1::ngap::cause_c::types::radio_network);
    ASSERT_EQ(release_req->cause.radio_network(), asn1::ngap::cause_radio_network_opts::redirection);
    ASSERT_EQ(release_req->pdu_session_res_list_cxt_rel_req_present, has_bearer_context);

    get_amf().push_tx_pdu(generate_valid_ue_context_release_command_with_amf_ue_ngap_id(ue_ctx->amf_ue_id.value()));
    if (has_bearer_context) {
      ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu))
          << "Failed to receive Bearer Context Release Command";
      ASSERT_TRUE(test_helpers::is_valid_bearer_context_release_command(e1ap_pdu));
      get_cu_up(cu_up_idx).push_tx_pdu(
          generate_bearer_context_release_complete(ue_ctx->cu_cp_e1ap_id.value(), ue_ctx->cu_up_e1ap_id.value()));
    }
    ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "Failed to receive F1AP UE Context Release Command";
    ASSERT_TRUE(test_helpers::is_valid_ue_context_release_command(f1ap_pdu));
    std::optional<asn1::rrc_nr::rrc_release_ies_s> decoded_rrc_release = decode_rrc_release(f1ap_pdu);
    ASSERT_TRUE(decoded_rrc_release.has_value());
    const asn1::rrc_nr::rrc_release_ies_s& rrc_release = *decoded_rrc_release;
    ASSERT_TRUE(rrc_release.redirected_carrier_info_present);
    ASSERT_EQ(rrc_release.redirected_carrier_info.type(), asn1::rrc_nr::redirected_carrier_info_c::types::eutra);
    ASSERT_EQ(rrc_release.redirected_carrier_info.eutra().eutra_freq, eutra_dl_earfcn);
    ASSERT_TRUE(rrc_release.redirected_carrier_info.eutra().cn_type_present);
    ASSERT_EQ(rrc_release.redirected_carrier_info.eutra().cn_type,
              asn1::rrc_nr::redirected_carrier_info_eutra_s::cn_type_opts::epc);
    ASSERT_TRUE(rrc_release.non_crit_ext.non_crit_ext.voice_fallback_ind_r16_present);
    ASSERT_FALSE(rrc_release.suspend_cfg_present);
  }

  unsigned du_idx    = 0;
  unsigned cu_up_idx = 0;

  gnb_du_ue_f1ap_id_t    du_ue_id      = gnb_du_ue_f1ap_id_t::min;
  rnti_t                 crnti         = to_rnti(0x4601);
  amf_ue_id_t            amf_ue_id     = amf_ue_id_t::min;
  gnb_cu_up_ue_e1ap_id_t cu_up_e1ap_id = gnb_cu_up_ue_e1ap_id_t::min;
  pdu_session_id_t       psi           = uint_to_pdu_session_id(1);
  qos_flow_id_t          voice_qfi     = uint_to_qos_flow_id(2);

  const ue_context* ue_ctx = nullptr;

  ngap_message ngap_pdu;
  f1ap_message f1ap_pdu;
  e1ap_message e1ap_pdu;
};

TEST_F(cu_cp_eps_fallback_test,
       when_ims_voice_qos_flow_is_requested_then_pdu_session_modification_is_rejected_and_ue_is_redirected_to_eutra)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-SVCS-16-7");

  ASSERT_TRUE(attach_ue_with_pdu_session());
  send_ims_voice_qos_flow_request();

  // The CU-CP rejects the modification of the PDU session with the EPS fallback cause, without a bearer context
  // modification in the CU-UP.
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "Failed to receive PDU Session Resource Modify Response";
  ASSERT_TRUE(test_helpers::is_valid_pdu_session_resource_modify_response(ngap_pdu));
  const auto& modify_resp = ngap_pdu.pdu.successful_outcome().value.pdu_session_res_modify_resp();
  ASSERT_FALSE(modify_resp->pdu_session_res_modify_list_mod_res_present);
  ASSERT_TRUE(modify_resp->pdu_session_res_failed_to_modify_list_mod_res_present);
  ASSERT_EQ(modify_resp->pdu_session_res_failed_to_modify_list_mod_res.size(), 1);
  const auto& failed_item = modify_resp->pdu_session_res_failed_to_modify_list_mod_res[0];
  ASSERT_EQ(failed_item.pdu_session_id, to_underlying(psi));
  asn1::ngap::pdu_session_res_modify_unsuccessful_transfer_s unsuccessful_transfer;
  asn1::cbit_ref bref{failed_item.pdu_session_res_modify_unsuccessful_transfer};
  ASSERT_EQ(asn1::unpack(unsuccessful_transfer, bref), asn1::OCUDUASN_SUCCESS);
  ASSERT_EQ(unsuccessful_transfer.cause.type(), asn1::ngap::cause_c::types::radio_network);
  ASSERT_EQ(unsuccessful_transfer.cause.radio_network(),
            asn1::ngap::cause_radio_network_opts::ims_voice_eps_fallback_or_rat_fallback_triggered);
  ASSERT_FALSE(this->get_cu_up(cu_up_idx).try_pop_rx_pdu(e1ap_pdu)) << "Unexpected E1AP message";

  check_release_with_redirection_to_eutra(true);

  // The CU-CP counts the redirection (TS 28.552 section 5.1.1.6.4.1).
  cu_cp_metrics_report report = get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.dus.size(), 1);
  ASSERT_EQ(report.dus[0].rrc_metrics.nof_eps_fallback_redirections, 1);
}

TEST_F(cu_cp_eps_fallback_test,
       when_initial_context_setup_has_only_an_ims_voice_qos_flow_then_nas_pdu_is_sent_and_ue_is_redirected_to_eutra)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-SVCS-16-7");

  ASSERT_TRUE(connect_new_ue(du_idx, du_ue_id, crnti));
  ASSERT_TRUE(authenticate_ue(du_idx, du_ue_id, amf_ue_id));
  ue_ctx = this->find_ue_context(du_idx, du_ue_id);
  ASSERT_NE(ue_ctx, nullptr);

  // The AMF sends an Initial Context Setup Request with a NAS PDU and a PDU session that has only a voice QoS flow.
  ngap_message ics =
      generate_valid_initial_context_setup_request_message(ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value());
  ngap_message pdu_session_setup = generate_valid_pdu_session_resource_setup_request_message(
      ue_ctx->amf_ue_id.value(),
      ue_ctx->ran_ue_id.value(),
      {{psi, pdu_session_test_params{pdu_session_type_t::ipv4, {{voice_qfi, 1}}}}});
  const auto& setup_item =
      pdu_session_setup.pdu.init_msg().value.pdu_session_res_setup_request()->pdu_session_res_setup_list_su_req[0];
  asn1::ngap::pdu_session_res_setup_item_cxt_req_s ics_item;
  ics_item.pdu_session_id                             = setup_item.pdu_session_id;
  ics_item.s_nssai                                    = setup_item.s_nssai;
  ics_item.pdu_session_res_setup_request_transfer     = setup_item.pdu_session_res_setup_request_transfer.copy();
  auto& ics_req                                       = ics.pdu.init_msg().value.init_context_setup_request();
  ics_req->pdu_session_res_setup_list_cxt_req_present = true;
  ics_req->pdu_session_res_setup_list_cxt_req.push_back(ics_item);
  get_amf().push_tx_pdu(ics);

  // Security Mode procedure and UE capability transfer.
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "Failed to receive UE Context Setup Request";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_setup_request(f1ap_pdu));
  get_du(du_idx).push_ul_pdu(test_helpers::generate_ue_context_setup_response(ue_ctx->cu_ue_id.value(), du_ue_id));
  get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
      du_ue_id, ue_ctx->cu_ue_id.value(), srb_id_t::srb1, make_byte_buffer("00032a00fd5ec7ff").value()));
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "Failed to receive UE Capability Enquiry";
  get_du(du_idx).push_ul_pdu(test_helpers::generate_ul_rrc_message_transfer(
      du_ue_id,
      ue_ctx->cu_ue_id.value(),
      srb_id_t::srb1,
      generate_protected_ul_dcch_pdu(test_helpers::create_ue_capability_info(2, true, {eutra_band}), 4)));

  // The NAS PDU of the request reaches the UE, although no PDU session is set up.
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "Failed to receive DL RRC Message Transfer";
  ASSERT_TRUE(test_helpers::is_valid_dl_rrc_message_transfer(f1ap_pdu));
  byte_buffer    dl_dcch_bytes = test_helpers::extract_dl_dcch_msg(test_helpers::get_rrc_container(f1ap_pdu));
  asn1::cbit_ref dcch_bref{dl_dcch_bytes};
  asn1::rrc_nr::dl_dcch_msg_s dl_dcch;
  ASSERT_EQ(asn1::unpack(dl_dcch, dcch_bref), asn1::OCUDUASN_SUCCESS);
  ASSERT_EQ(dl_dcch.msg.c1().type(), asn1::rrc_nr::dl_dcch_msg_type_c::c1_c_::types::dl_info_transfer);
  const auto& ded_nas_msg = dl_dcch.msg.c1().dl_info_transfer().crit_exts.dl_info_transfer().ded_nas_msg;
  ASSERT_TRUE(ics_req->nas_pdu_present);
  ASSERT_TRUE(std::equal(ded_nas_msg.begin(), ded_nas_msg.end(), ics_req->nas_pdu.begin(), ics_req->nas_pdu.end()));

  // The Initial Context Setup Response rejects the PDU session with the EPS fallback cause.
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "Failed to receive Initial Context Setup Response";
  ASSERT_TRUE(test_helpers::is_valid_initial_context_setup_response(ngap_pdu));
  const auto& ics_resp = ngap_pdu.pdu.successful_outcome().value.init_context_setup_resp();
  ASSERT_FALSE(ics_resp->pdu_session_res_setup_list_cxt_res_present);
  ASSERT_TRUE(ics_resp->pdu_session_res_failed_to_setup_list_cxt_res_present);
  ASSERT_EQ(ics_resp->pdu_session_res_failed_to_setup_list_cxt_res.size(), 1);
  asn1::ngap::pdu_session_res_setup_unsuccessful_transfer_s unsuccessful_transfer;
  asn1::cbit_ref                                            bref{
      ics_resp->pdu_session_res_failed_to_setup_list_cxt_res[0].pdu_session_res_setup_unsuccessful_transfer};
  ASSERT_EQ(asn1::unpack(unsuccessful_transfer, bref), asn1::OCUDUASN_SUCCESS);
  ASSERT_EQ(unsuccessful_transfer.cause.radio_network(),
            asn1::ngap::cause_radio_network_opts::ims_voice_eps_fallback_or_rat_fallback_triggered);

  check_release_with_redirection_to_eutra(false);

  // The CU-CP still reports the UE capabilities to the AMF.
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "Failed to receive UE Radio Capability Info Indication";
  ASSERT_TRUE(test_helpers::is_valid_ue_radio_capability_info_indication(ngap_pdu));
}

TEST_F(cu_cp_eps_fallback_test,
       when_modification_of_the_pdu_session_with_the_voice_qos_flow_fails_then_ue_is_released_without_redirection)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-SVCS-16-7");

  ASSERT_TRUE(attach_ue_with_pdu_session());

  // The AMF adds the voice QoS flow and releases the existing QoS flow of the PDU session.
  get_amf().push_tx_pdu(generate_valid_pdu_session_resource_modify_request_message(
      ue_ctx->amf_ue_id.value(), ue_ctx->ran_ue_id.value(), psi, {voice_qfi}, {qos_flow_id_t::min}, 1));

  // The CU-CP fails the modification of the PDU session, because the release removes its last QoS flow. The response
  // reports the failure without the EPS fallback cause.
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "Failed to receive PDU Session Resource Modify Response";
  ASSERT_TRUE(test_helpers::is_valid_pdu_session_resource_modify_response(ngap_pdu));
  const auto& modify_resp = ngap_pdu.pdu.successful_outcome().value.pdu_session_res_modify_resp();
  ASSERT_FALSE(modify_resp->pdu_session_res_modify_list_mod_res_present);
  ASSERT_TRUE(modify_resp->pdu_session_res_failed_to_modify_list_mod_res_present);
  asn1::ngap::pdu_session_res_modify_unsuccessful_transfer_s unsuccessful_transfer;
  asn1::cbit_ref                                             bref{
      modify_resp->pdu_session_res_failed_to_modify_list_mod_res[0].pdu_session_res_modify_unsuccessful_transfer};
  ASSERT_EQ(asn1::unpack(unsuccessful_transfer, bref), asn1::OCUDUASN_SUCCESS);
  ASSERT_FALSE(unsuccessful_transfer.cause.type() == asn1::ngap::cause_c::types::radio_network and
               unsuccessful_transfer.cause.radio_network() ==
                   asn1::ngap::cause_radio_network_opts::ims_voice_eps_fallback_or_rat_fallback_triggered);

  // The CU-CP releases the UE without redirection.
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "Failed to receive UE Context Release Request";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_request(ngap_pdu));
  ASSERT_NE(ngap_pdu.pdu.init_msg().value.ue_context_release_request()->cause.radio_network(),
            asn1::ngap::cause_radio_network_opts::redirection);
  get_amf().push_tx_pdu(generate_valid_ue_context_release_command_with_amf_ue_ngap_id(ue_ctx->amf_ue_id.value()));
  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu)) << "Failed to receive Bearer Context Release Command";
  ASSERT_TRUE(test_helpers::is_valid_bearer_context_release_command(e1ap_pdu));
  get_cu_up(cu_up_idx).push_tx_pdu(
      generate_bearer_context_release_complete(ue_ctx->cu_cp_e1ap_id.value(), ue_ctx->cu_up_e1ap_id.value()));
  ASSERT_TRUE(this->wait_for_f1ap_tx_pdu(du_idx, f1ap_pdu)) << "Failed to receive F1AP UE Context Release Command";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_command(f1ap_pdu));
  std::optional<asn1::rrc_nr::rrc_release_ies_s> rrc_release = decode_rrc_release(f1ap_pdu);
  ASSERT_TRUE(rrc_release.has_value());
  ASSERT_FALSE(rrc_release->redirected_carrier_info_present);

  cu_cp_metrics_report report = get_cu_cp().get_metrics_handler().request_metrics_report();
  ASSERT_EQ(report.dus[0].rrc_metrics.nof_eps_fallback_redirections, 0);
}

TEST_F(cu_cp_eps_fallback_test,
       when_a_release_without_redirection_follows_the_eps_fallback_then_ue_is_redirected_to_eutra)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-SVCS-16-7");

  ASSERT_TRUE(attach_ue_with_pdu_session());
  send_ims_voice_qos_flow_request();
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "Failed to receive PDU Session Resource Modify Response";
  ASSERT_TRUE(test_helpers::is_valid_pdu_session_resource_modify_response(ngap_pdu));

  // A second release without redirection arrives before the AMF commands the release.
  run_on_cu_cp_worker([this]() {
    get_cu_cp().get_command_handler().get_ue_release_command_handler().trigger_release(pci_t{0}, crnti, std::nullopt);
  });

  check_release_with_redirection_to_eutra(true);
}

class cu_cp_eps_fallback_unsupported_band_test : public cu_cp_eps_fallback_test
{
public:
  cu_cp_eps_fallback_unsupported_band_test() : cu_cp_eps_fallback_test({20}) {}
};

TEST_F(cu_cp_eps_fallback_unsupported_band_test, when_ue_does_not_support_eutra_band_then_ims_voice_qos_flow_is_set_up)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-SVCS-16-7");

  ASSERT_TRUE(attach_ue_with_pdu_session());
  send_ims_voice_qos_flow_request();

  // The CU-CP sets up the QoS flow in the CU-UP.
  ASSERT_TRUE(this->wait_for_e1ap_tx_pdu(cu_up_idx, e1ap_pdu)) << "Failed to receive Bearer Context Modification";
  ASSERT_TRUE(test_helpers::is_valid_bearer_context_modification_request(e1ap_pdu));

  // The CU-UP fails the modification. The response carries the failure of the CU-UP, not the EPS fallback cause, and
  // the CU-CP requests a release without redirection.
  get_cu_up(cu_up_idx).push_tx_pdu(
      generate_bearer_context_modification_failure(ue_ctx->cu_cp_e1ap_id.value(), ue_ctx->cu_up_e1ap_id.value()));
  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "Failed to receive PDU Session Resource Modify Response";
  ASSERT_TRUE(test_helpers::is_valid_pdu_session_resource_modify_response(ngap_pdu));
  const auto& modify_resp = ngap_pdu.pdu.successful_outcome().value.pdu_session_res_modify_resp();
  ASSERT_TRUE(modify_resp->pdu_session_res_failed_to_modify_list_mod_res_present);
  asn1::ngap::pdu_session_res_modify_unsuccessful_transfer_s unsuccessful_transfer;
  asn1::cbit_ref                                             bref{
      modify_resp->pdu_session_res_failed_to_modify_list_mod_res[0].pdu_session_res_modify_unsuccessful_transfer};
  ASSERT_EQ(asn1::unpack(unsuccessful_transfer, bref), asn1::OCUDUASN_SUCCESS);
  ASSERT_FALSE(unsuccessful_transfer.cause.type() == asn1::ngap::cause_c::types::radio_network and
               unsuccessful_transfer.cause.radio_network() ==
                   asn1::ngap::cause_radio_network_opts::ims_voice_eps_fallback_or_rat_fallback_triggered);

  ASSERT_TRUE(this->wait_for_ngap_tx_pdu(ngap_pdu)) << "Failed to receive UE Context Release Request";
  ASSERT_TRUE(test_helpers::is_valid_ue_context_release_request(ngap_pdu));
  ASSERT_NE(ngap_pdu.pdu.init_msg().value.ue_context_release_request()->cause.radio_network(),
            asn1::ngap::cause_radio_network_opts::redirection);
}

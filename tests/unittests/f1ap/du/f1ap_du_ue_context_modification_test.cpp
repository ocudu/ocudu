// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "f1ap_du_test_helpers.h"
#include "test_doubles/f1ap/f1ap_test_message_validators.h"
#include "tests/test_doubles/f1ap/f1ap_test_messages.h"
#include "tests/test_doubles/utils/test_rng.h"
#include "ocudu/adt/format.h"
#include "ocudu/asn1/f1ap/f1ap_pdu_contents.h"
#include "ocudu/asn1/f1ap/f1ap_pdu_contents_ue.h"
#include "ocudu/du/du_cell_config_helpers.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace odu;
using namespace asn1::f1ap;

class f1ap_du_ue_context_modification_test : public f1ap_du_test
{
protected:
  f1ap_du_ue_context_modification_test()
  {
    // Test Preamble.
    run_f1_setup_procedure();
    run_f1ap_ue_create(test_ue_index);
    f1ap_message msg = test_helpers::generate_ue_context_setup_request(
        gnb_cu_ue_f1ap_id_t{0}, gnb_du_ue_f1ap_id_t{0}, 1, {}, config_helpers::make_default_du_cell_config().nr_cgi);
    run_ue_context_setup_procedure(test_ue_index, msg);

    this->f1c_gw.clear_tx_pdus();
  }

  void start_procedure(const std::initializer_list<drb_id_t>& drbs,
                       byte_buffer                            rrc_container        = {},
                       bool                                   rrc_delivery_request = false)
  {
    this->f1c_gw.clear_tx_pdus();

    // Prepare DU manager response to F1AP.
    this->f1ap_du_cfg_handler.next_ue_context_update_response.result = true;
    for (drb_id_t drb_id : drbs) {
      this->f1ap_du_cfg_handler.next_ue_context_update_response.drbs_setup.emplace_back();
      auto& drb  = this->f1ap_du_cfg_handler.next_ue_context_update_response.drbs_setup.back();
      drb.drb_id = drb_id;
      drb.dluptnl_info_list.resize(1);
      drb.dluptnl_info_list[0].gtp_teid   = int_to_gtpu_teid(test_rng::uniform_int<uint32_t>());
      drb.dluptnl_info_list[0].tp_address = transport_layer_address::create_from_string("127.0.0.1");
    }
    this->f1ap_du_cfg_handler.next_ue_context_update_response.cell_group_cfg =
        byte_buffer::create({0x1, 0x2, 0x3}).value();

    // Initiate procedure in F1AP.
    f1ap_message msg = test_helpers::generate_ue_context_modification_request(
        int_to_gnb_du_ue_f1ap_id(0), int_to_gnb_cu_ue_f1ap_id(0), drbs, {}, {}, std::move(rrc_container));
    if (rrc_delivery_request) {
      msg.pdu.init_msg().value.ue_context_mod_request()->rrc_delivery_status_request_present = true;
      msg.pdu.init_msg().value.ue_context_mod_request()->rrc_delivery_status_request.value =
          asn1::f1ap::rrc_delivery_status_request_opts::true_value;
    }
    f1ap->handle_message(msg);

    last_ue_ctxt_mod_req = msg;
  }

  void rrc_container_was_delivered(uint32_t pdcp_sn)
  {
    ue_test_context& ue = test_ues[test_ue_index];
    ue.f1c_bearers[LCID_SRB1].bearer->handle_transmit_notification(pdcp_sn);
    ue.f1c_bearers[LCID_SRB1].bearer->handle_delivery_notification(pdcp_sn);
    ctrl_worker.run_pending_tasks();
  }

  bool is_ue_context_modification_response_valid(const f1ap_message& resp)
  {
    return test_helpers::is_valid_ue_context_modification_response(resp, last_ue_ctxt_mod_req);
  }

  du_ue_index_t test_ue_index = to_du_ue_index(test_rng::uniform_int<unsigned>(0, MAX_DU_UE_INDEX));

  f1ap_message last_ue_ctxt_mod_req;
};

/// Verifies that an invalid SpCell PLMN is rejected before updating the UE configuration.
TEST_F(f1ap_du_ue_context_modification_test, invalid_sp_cell_plmn_returns_modification_failure)
{
  f1ap_message msg =
      test_helpers::generate_ue_context_modification_request(gnb_du_ue_f1ap_id_t{0}, gnb_cu_ue_f1ap_id_t{0});
  auto& request              = *msg.pdu.init_msg().value.ue_context_mod_request();
  request.sp_cell_id_present = true;
  request.sp_cell_id.plmn_id.from_number(0xffffff);
  request.sp_cell_id.nr_cell_id.from_number(1);

  f1ap_du_cfg_handler.last_ue_context_update_req.reset();
  f1ap->handle_message(msg);

  EXPECT_FALSE(f1ap_du_cfg_handler.last_ue_context_update_req.has_value());
  ASSERT_TRUE(f1c_gw.tx_pdus_sent());
  ASSERT_EQ(f1c_gw.last_tx_pdu().pdu.type().value, f1ap_pdu_c::types_opts::unsuccessful_outcome);
  EXPECT_EQ(f1c_gw.last_tx_pdu().pdu.unsuccessful_outcome().value.type().value,
            f1ap_elem_procs_o::unsuccessful_outcome_c::types_opts::ue_context_mod_fail);
  const auto& cause = f1c_gw.last_tx_pdu().pdu.unsuccessful_outcome().value.ue_context_mod_fail()->cause;
  ASSERT_EQ(cause.type().value, cause_c::types_opts::radio_network);
  EXPECT_EQ(cause.radio_network().value, cause_radio_network_opts::cell_not_available);
}

TEST_F(f1ap_du_ue_context_modification_test, when_request_has_srb_id_beyond_srb3_then_srb_is_reported_as_failed)
{
  this->f1ap_du_cfg_handler.next_ue_context_update_response.result = true;
  f1ap_message msg =
      test_helpers::generate_ue_context_modification_request(gnb_du_ue_f1ap_id_t{0}, gnb_cu_ue_f1ap_id_t{0});
  // The SRB ID IE is extensible, so SRB IDs beyond SRB3 are decoded.
  auto& request                             = *msg.pdu.init_msg().value.ue_context_mod_request();
  request.srbs_to_be_setup_mod_list_present = true;
  request.srbs_to_be_setup_mod_list.resize(1);
  request.srbs_to_be_setup_mod_list[0].load_info_obj(ASN1_F1AP_ID_SRBS_TO_BE_SETUP_MOD_ITEM);
  request.srbs_to_be_setup_mod_list[0]->srbs_to_be_setup_mod_item().srb_id = 4;

  f1ap_du_cfg_handler.last_ue_context_update_req.reset();
  f1ap->handle_message(msg);

  // The DU is not asked to set up the invalid SRB.
  ASSERT_TRUE(f1ap_du_cfg_handler.last_ue_context_update_req.has_value());
  EXPECT_TRUE(f1ap_du_cfg_handler.last_ue_context_update_req->srbs_to_setup.empty());

  // The response reports the invalid SRB as failed to be setup.
  ASSERT_TRUE(f1c_gw.tx_pdus_sent());
  ASSERT_EQ(f1c_gw.last_tx_pdu().pdu.type().value, f1ap_pdu_c::types_opts::successful_outcome);
  const auto& resp = f1c_gw.last_tx_pdu().pdu.successful_outcome().value.ue_context_mod_resp();
  EXPECT_FALSE(resp->srbs_setup_mod_list_present);
  ASSERT_TRUE(resp->srbs_failed_to_be_setup_mod_list_present);
  ASSERT_EQ(resp->srbs_failed_to_be_setup_mod_list.size(), 1);
  EXPECT_EQ(resp->srbs_failed_to_be_setup_mod_list[0]->srbs_failed_to_be_setup_mod_item().srb_id, 4);
}

TEST_F(f1ap_du_ue_context_modification_test, when_drbs_have_invalid_ul_up_tnl_info_then_drbs_are_reported_as_failed)
{
  this->f1ap_du_cfg_handler.next_ue_context_update_response.result = true;
  f1ap_message msg = test_helpers::generate_ue_context_modification_request(
      gnb_du_ue_f1ap_id_t{0}, gnb_cu_ue_f1ap_id_t{0}, {drb_id_t::drb1}, {drb_id_t::drb2});
  auto& request = *msg.pdu.init_msg().value.ue_context_mod_request();
  // The TransportLayerAddress is extensible, so a peer may send more than 160 bits.
  request.drbs_to_be_setup_mod_list[0]
      ->drbs_to_be_setup_mod_item()
      .ul_up_tnl_info_to_be_setup_list[0]
      .ul_up_tnl_info.gtp_tunnel()
      .transport_layer_address.resize(168);
  // The UP TNL Information may carry the choice extension instead of a GTP tunnel.
  request.drbs_to_be_modified_list[0]->drbs_to_be_modified_item().ul_up_tnl_info_to_be_setup_list.resize(1);
  request.drbs_to_be_modified_list[0]
      ->drbs_to_be_modified_item()
      .ul_up_tnl_info_to_be_setup_list[0]
      .ul_up_tnl_info.set_choice_ext();

  f1ap_du_cfg_handler.last_ue_context_update_req.reset();
  f1ap->handle_message(msg);

  // The DU is not asked to set up or modify the DRBs.
  ASSERT_TRUE(f1ap_du_cfg_handler.last_ue_context_update_req.has_value());
  EXPECT_TRUE(f1ap_du_cfg_handler.last_ue_context_update_req->drbs_to_setup.empty());
  EXPECT_TRUE(f1ap_du_cfg_handler.last_ue_context_update_req->drbs_to_mod.empty());

  // The response reports the DRBs as failed to be setup and modified.
  ASSERT_TRUE(f1c_gw.tx_pdus_sent());
  ASSERT_EQ(f1c_gw.last_tx_pdu().pdu.type().value, f1ap_pdu_c::types_opts::successful_outcome);
  const auto& resp = f1c_gw.last_tx_pdu().pdu.successful_outcome().value.ue_context_mod_resp();
  ASSERT_TRUE(resp->drbs_failed_to_be_setup_mod_list_present);
  ASSERT_EQ(resp->drbs_failed_to_be_setup_mod_list.size(), 1);
  EXPECT_EQ(resp->drbs_failed_to_be_setup_mod_list[0]->drbs_failed_to_be_setup_mod_item().drb_id, 1);
  ASSERT_TRUE(resp->drbs_failed_to_be_modified_list_present);
  ASSERT_EQ(resp->drbs_failed_to_be_modified_list.size(), 1);
  EXPECT_EQ(resp->drbs_failed_to_be_modified_list[0]->drbs_failed_to_be_modified_item().drb_id, 2);
}

TEST_F(f1ap_du_ue_context_modification_test, when_request_with_tx_action_stop_succeeds_then_drbs_are_deactivated)
{
  f1ap_message msg =
      test_helpers::generate_ue_context_modification_request(gnb_du_ue_f1ap_id_t{0}, gnb_cu_ue_f1ap_id_t{0});
  auto& request                                              = *msg.pdu.init_msg().value.ue_context_mod_request();
  request.tx_action_ind_present                              = true;
  request.tx_action_ind.value                                = asn1::f1ap::tx_action_ind_opts::stop;
  f1ap_du_cfg_handler.next_ue_context_update_response.result = true;

  f1ap->handle_message(msg);

  EXPECT_EQ(f1ap_du_cfg_handler.last_ue_drb_deactivation, test_ue_index);
  ASSERT_TRUE(f1c_gw.tx_pdus_sent());
  EXPECT_EQ(f1c_gw.last_tx_pdu().pdu.type().value, f1ap_pdu_c::types_opts::successful_outcome);
}

/// A failed modification leaves the UE as it was, including its data transmission (TS 38.473 section 8.3.4.3).
TEST_F(f1ap_du_ue_context_modification_test, when_request_with_tx_action_stop_fails_then_drbs_are_not_deactivated)
{
  f1ap_message msg =
      test_helpers::generate_ue_context_modification_request(gnb_du_ue_f1ap_id_t{0}, gnb_cu_ue_f1ap_id_t{0});
  auto& request                                              = *msg.pdu.init_msg().value.ue_context_mod_request();
  request.tx_action_ind_present                              = true;
  request.tx_action_ind.value                                = asn1::f1ap::tx_action_ind_opts::stop;
  f1ap_du_cfg_handler.next_ue_context_update_response.result = false;

  f1ap->handle_message(msg);

  EXPECT_FALSE(f1ap_du_cfg_handler.last_ue_drb_deactivation.has_value());
  ASSERT_TRUE(f1c_gw.tx_pdus_sent());
  ASSERT_EQ(f1c_gw.last_tx_pdu().pdu.type().value, f1ap_pdu_c::types_opts::unsuccessful_outcome);
  EXPECT_EQ(f1c_gw.last_tx_pdu().pdu.unsuccessful_outcome().value.type().value,
            f1ap_elem_procs_o::unsuccessful_outcome_c::types_opts::ue_context_mod_fail);
}

TEST_F(f1ap_du_ue_context_modification_test, when_partly_applied_update_fails_then_release_is_requested_after_failure)
{
  f1ap_message msg =
      test_helpers::generate_ue_context_modification_request(gnb_du_ue_f1ap_id_t{0}, gnb_cu_ue_f1ap_id_t{0});
  f1ap_du_cfg_handler.next_ue_context_update_response.result              = false;
  f1ap_du_cfg_handler.next_ue_context_update_response.ue_release_required = true;
  f1c_gw.clear_tx_pdus();

  f1ap->handle_message(msg);

  // The failure goes first, so the CU-CP closes the modification before it handles the release request.
  std::optional<f1ap_message> fail = f1c_gw.pop_tx_pdu();
  ASSERT_TRUE(fail.has_value());
  ASSERT_EQ(fail->pdu.type().value, f1ap_pdu_c::types_opts::unsuccessful_outcome);
  EXPECT_EQ(fail->pdu.unsuccessful_outcome().value.type().value,
            f1ap_elem_procs_o::unsuccessful_outcome_c::types_opts::ue_context_mod_fail);
  std::optional<f1ap_message> rel_req = f1c_gw.pop_tx_pdu();
  ASSERT_TRUE(rel_req.has_value());
  ASSERT_EQ(rel_req->pdu.type().value, f1ap_pdu_c::types_opts::init_msg);
  ASSERT_EQ(rel_req->pdu.init_msg().value.type().value,
            f1ap_elem_procs_o::init_msg_c::types_opts::ue_context_release_request);
  EXPECT_EQ(rel_req->pdu.init_msg().value.ue_context_release_request()->cause.radio_network().value,
            asn1::f1ap::cause_radio_network_opts::unspecified);
}

TEST_F(f1ap_du_ue_context_modification_test, when_update_fails_without_changes_then_no_release_is_requested)
{
  f1ap_message msg =
      test_helpers::generate_ue_context_modification_request(gnb_du_ue_f1ap_id_t{0}, gnb_cu_ue_f1ap_id_t{0});
  f1ap_du_cfg_handler.next_ue_context_update_response.result = false;
  f1c_gw.clear_tx_pdus();

  f1ap->handle_message(msg);

  ASSERT_TRUE(f1c_gw.pop_tx_pdu().has_value());
  EXPECT_FALSE(f1c_gw.pop_tx_pdu().has_value());
}

TEST_F(f1ap_du_ue_context_modification_test, when_f1ap_receives_request_then_f1ap_notifies_du_of_ue_context_update)
{
  start_procedure({drb_id_t::drb1});

  // DU manager receives UE Context Update Request.
  ASSERT_TRUE(this->f1ap_du_cfg_handler.last_ue_context_update_req.has_value());
  const f1ap_ue_context_update_request& req = *this->f1ap_du_cfg_handler.last_ue_context_update_req;
  ASSERT_EQ(req.ue_index, test_ue_index);
  ASSERT_EQ(req.srbs_to_setup.size(), 0);
  ASSERT_EQ(req.drbs_to_setup.size(), 1);
  ASSERT_EQ(req.drbs_to_setup[0].drb_id, drb_id_t::drb1);
}

TEST_F(f1ap_du_ue_context_modification_test,
       when_request_contains_location_meas_info_then_f1ap_forwards_it_to_du_and_returns_the_meas_gap_config)
{
  const byte_buffer location_meas_info = byte_buffer::create({0x10, 0x20, 0x30}).value();
  const byte_buffer meas_gap_cfg       = byte_buffer::create({0x40, 0x50}).value();

  this->f1ap_du_cfg_handler.next_ue_context_update_response.result         = true;
  this->f1ap_du_cfg_handler.next_ue_context_update_response.cell_group_cfg = byte_buffer::create({0x1, 0x2}).value();
  this->f1ap_du_cfg_handler.next_ue_context_update_response.meas_gap_cfg   = meas_gap_cfg.copy();

  f1ap_message msg = test_helpers::generate_ue_context_modification_request(
      int_to_gnb_du_ue_f1ap_id(0), int_to_gnb_cu_ue_f1ap_id(0), {}, {}, {});
  auto& req                                                 = msg.pdu.init_msg().value.ue_context_mod_request();
  req->cu_to_du_rrc_info_present                            = true;
  req->cu_to_du_rrc_info.ie_exts_present                    = true;
  req->cu_to_du_rrc_info.ie_exts.location_meas_info_present = true;
  req->cu_to_du_rrc_info.ie_exts.location_meas_info         = location_meas_info.copy();
  f1ap->handle_message(msg);
  this->last_ue_ctxt_mod_req = msg;

  // DU manager receives the LocationMeasurementInfo.
  ASSERT_TRUE(this->f1ap_du_cfg_handler.last_ue_context_update_req.has_value());
  ASSERT_EQ(this->f1ap_du_cfg_handler.last_ue_context_update_req->location_meas_info, location_meas_info);

  // F1AP returns the measGapConfig computed by the DU.
  auto sent_pdu = this->f1c_gw.pop_tx_pdu();
  ASSERT_TRUE(sent_pdu.has_value());
  ASSERT_TRUE(is_ue_context_modification_response_valid(sent_pdu.value()));
  const ue_context_mod_resp_s& resp = sent_pdu.value().pdu.successful_outcome().value.ue_context_mod_resp();
  ASSERT_TRUE(resp->du_to_cu_rrc_info_present);
  ASSERT_EQ(resp->du_to_cu_rrc_info.meas_gap_cfg, meas_gap_cfg);
}

TEST_F(f1ap_du_ue_context_modification_test,
       when_request_contains_gnb_du_cfg_query_then_f1ap_forwards_it_to_du_and_returns_the_cell_group_config)
{
  const byte_buffer cell_group_cfg = byte_buffer::create({0x1, 0x2, 0x3}).value();

  this->f1ap_du_cfg_handler.next_ue_context_update_response.result         = true;
  this->f1ap_du_cfg_handler.next_ue_context_update_response.cell_group_cfg = cell_group_cfg.copy();

  f1ap_message msg = test_helpers::generate_ue_context_modification_request(
      int_to_gnb_du_ue_f1ap_id(0), int_to_gnb_cu_ue_f1ap_id(0), {}, {}, {});
  auto& req                     = msg.pdu.init_msg().value.ue_context_mod_request();
  req->gnb_du_cfg_query_present = true;
  req->gnb_du_cfg_query.value   = asn1::f1ap::gnb_du_cfg_query_opts::true_value;
  f1ap->handle_message(msg);
  this->last_ue_ctxt_mod_req = msg;

  // DU manager receives the query.
  ASSERT_TRUE(this->f1ap_du_cfg_handler.last_ue_context_update_req.has_value());
  ASSERT_TRUE(this->f1ap_du_cfg_handler.last_ue_context_update_req->gnb_du_cfg_query);

  // F1AP returns the cellGroupConfig of the DU.
  auto sent_pdu = this->f1c_gw.pop_tx_pdu();
  ASSERT_TRUE(sent_pdu.has_value());
  ASSERT_TRUE(is_ue_context_modification_response_valid(sent_pdu.value()));
  const ue_context_mod_resp_s& resp = sent_pdu.value().pdu.successful_outcome().value.ue_context_mod_resp();
  ASSERT_TRUE(resp->du_to_cu_rrc_info_present);
  ASSERT_EQ(resp->du_to_cu_rrc_info.cell_group_cfg, cell_group_cfg);
}

TEST_F(f1ap_du_ue_context_modification_test,
       when_ue_context_mod_req_contains_rrc_container_then_rrc_container_is_sent_to_lower_layers)
{
  byte_buffer dl_dcch_msg   = byte_buffer::create(test_rng::vector_of_uniform_ints<uint8_t>(100)).value();
  byte_buffer rrc_container = test_helpers::create_dl_dcch_rrc_container(2, dl_dcch_msg);
  start_procedure({drb_id_t::drb1}, rrc_container.copy());

  // Check if RRC container is sent to lower layers.
  ASSERT_EQ(this->test_ues[test_ue_index].f1c_bearers[1].rx_sdu_notifier.last_pdu, rrc_container);
}

TEST_F(f1ap_du_ue_context_modification_test,
       when_ue_context_mod_has_rrc_container_then_f1ap_waits_for_delivery_notification)
{
  uint32_t pdcp_sn = 2;
  start_procedure({drb_id_t::drb1}, test_helpers::create_dl_dcch_rrc_container(pdcp_sn, {0x1, 0x2, 0x3}));

  ASSERT_FALSE(this->f1c_gw.pop_tx_pdu().has_value());
  rrc_container_was_delivered(pdcp_sn);
  auto sent_pdu = this->f1c_gw.pop_tx_pdu();
  ASSERT_TRUE(sent_pdu.has_value());
  ASSERT_TRUE(is_ue_context_modification_response_valid(sent_pdu.value()));
  ASSERT_FALSE(this->f1c_gw.pop_tx_pdu().has_value()) << "Only UEContextModificationResponse should have been sent";
}

TEST_F(f1ap_du_ue_context_modification_test,
       when_f1ap_receives_request_then_f1ap_responds_to_cu_with_ue_context_modification_response)
{
  uint32_t pdcp_sn = 2;
  start_procedure({drb_id_t::drb1}, test_helpers::create_dl_dcch_rrc_container(pdcp_sn, {0x1, 0x2, 0x3}));
  rrc_container_was_delivered(pdcp_sn);

  // F1AP sends UE CONTEXT SETUP RESPONSE to CU-CP.
  auto sent_pdu = this->f1c_gw.pop_tx_pdu();
  ASSERT_TRUE(is_ue_context_modification_response_valid(sent_pdu.value()));
  const ue_context_mod_resp_s& resp = sent_pdu.value().pdu.successful_outcome().value.ue_context_mod_resp();
  ASSERT_FALSE(resp->srbs_failed_to_be_setup_mod_list_present);
  ASSERT_FALSE(resp->srbs_modified_list_present);
  ASSERT_FALSE(resp->srbs_setup_mod_list_present);
  ASSERT_FALSE(resp->drbs_failed_to_be_modified_list_present);
  ASSERT_FALSE(resp->drbs_modified_list_present);
  ASSERT_FALSE(resp->drbs_failed_to_be_setup_mod_list_present);
  ASSERT_TRUE(resp->drbs_setup_mod_list_present);
  ASSERT_EQ(resp->drbs_setup_mod_list.size(), 1);
  auto& drb_setup = resp->drbs_setup_mod_list[0].value().drbs_setup_mod_item();
  ASSERT_EQ(drb_setup.drb_id, 1);
  ASSERT_EQ(drb_setup.dl_up_tnl_info_to_be_setup_list.size(), 1);
  ASSERT_EQ(
      int_to_gtpu_teid(drb_setup.dl_up_tnl_info_to_be_setup_list[0].dl_up_tnl_info.gtp_tunnel().gtp_teid.to_number()),
      this->f1ap_du_cfg_handler.next_ue_context_update_response.drbs_setup[0].dluptnl_info_list[0].gtp_teid);
  ASSERT_EQ(tla_from_asn1_bitstring(
                drb_setup.dl_up_tnl_info_to_be_setup_list[0].dl_up_tnl_info.gtp_tunnel().transport_layer_address)
                .value(),
            this->f1ap_du_cfg_handler.next_ue_context_update_response.drbs_setup[0].dluptnl_info_list[0].tp_address);
  ASSERT_EQ(resp->du_to_cu_rrc_info.cell_group_cfg,
            this->f1ap_du_cfg_handler.next_ue_context_update_response.cell_group_cfg);
}

TEST_F(
    f1ap_du_ue_context_modification_test,
    when_ue_context_mod_has_rrc_container_and_rrc_delivery_status_request_then_f1ap_waits_for_delivery_notification_before_sending_rrc_delivery_request)
{
  uint32_t pdcp_sn = 2;
  start_procedure({drb_id_t::drb1}, test_helpers::create_dl_dcch_rrc_container(pdcp_sn, {0x1, 0x2, 0x3}), true);

  ASSERT_FALSE(this->f1c_gw.pop_tx_pdu().has_value());
  rrc_container_was_delivered(pdcp_sn);
  auto sent_pdu = this->f1c_gw.pop_tx_pdu();
  ASSERT_TRUE(is_ue_context_modification_response_valid(sent_pdu.value()));

  // Pop RRC Delivery Status Report (after UE context modification response).
  auto msg = this->f1c_gw.pop_tx_pdu();
  ASSERT_EQ(msg.value().pdu.init_msg().value.type().value,
            asn1::f1ap::f1ap_elem_procs_o::init_msg_c::types_opts::rrc_delivery_report);
  ASSERT_EQ(msg.value().pdu.init_msg().value.rrc_delivery_report()->srb_id, 1);
  ASSERT_EQ(msg.value().pdu.init_msg().value.rrc_delivery_report()->rrc_delivery_status.trigger_msg, pdcp_sn);
  msg = this->f1c_gw.pop_tx_pdu();
  ASSERT_FALSE(msg.has_value()) << "No more messages should have been sent";
}

TEST_F(f1ap_du_ue_context_modification_test,
       when_du_fails_to_create_drb_then_f1ap_adds_the_failed_drb_in_ue_context_modification_response)
{
  // Prepare DU manager response to F1AP with failed DRB.
  this->f1ap_du_cfg_handler.next_ue_context_update_response.result = true;
  this->f1ap_du_cfg_handler.next_ue_context_update_response.failed_drbs_setups.push_back(
      {drb_id_t::drb1, f1ap_cause_radio_network_t::no_radio_res_available});
  this->f1ap_du_cfg_handler.next_ue_context_update_response.cell_group_cfg =
      byte_buffer::create({0x1, 0x2, 0x3}).value();

  // Initiate procedure in F1AP.
  f1ap_message msg = test_helpers::generate_ue_context_modification_request(
      int_to_gnb_du_ue_f1ap_id(0), int_to_gnb_cu_ue_f1ap_id(0), {drb_id_t::drb1}, {}, {});
  f1ap->handle_message(msg);
  this->last_ue_ctxt_mod_req = msg;

  // F1AP sends UE CONTEXT MODIFICATION RESPONSE to CU-CP with failed DRB.
  auto ret = this->f1c_gw.pop_tx_pdu();
  ASSERT_TRUE(is_ue_context_modification_response_valid(ret.value()));
  const ue_context_mod_resp_s& resp = ret.value().pdu.successful_outcome().value.ue_context_mod_resp();
  ASSERT_FALSE(resp->srbs_failed_to_be_setup_mod_list_present);
  ASSERT_FALSE(resp->srbs_modified_list_present);
  ASSERT_FALSE(resp->srbs_setup_mod_list_present);
  ASSERT_FALSE(resp->drbs_failed_to_be_modified_list_present);
  ASSERT_FALSE(resp->drbs_modified_list_present);
  ASSERT_TRUE(resp->drbs_failed_to_be_setup_mod_list_present);
  ASSERT_EQ(resp->drbs_failed_to_be_setup_mod_list.size(), 1);
  ASSERT_EQ(resp->drbs_failed_to_be_setup_mod_list[0].value().drbs_failed_to_be_setup_mod_item().drb_id, 1);
  ASSERT_FALSE(resp->drbs_setup_mod_list_present);
  ASSERT_EQ(resp->drbs_setup_mod_list.size(), 0);
  ASSERT_EQ(resp->du_to_cu_rrc_info.cell_group_cfg,
            this->f1ap_du_cfg_handler.next_ue_context_update_response.cell_group_cfg);
}

TEST_F(f1ap_du_ue_context_modification_test,
       when_multiple_drbs_are_to_be_setup_then_response_contains_the_drbs_in_the_drbs_setup_list)
{
  start_procedure({drb_id_t::drb1, drb_id_t::drb2});

  // F1AP sends UE CONTEXT MODIFICATION RESPONSE to CU-CP.
  auto ret = this->f1c_gw.pop_tx_pdu();
  ASSERT_TRUE(ret.has_value());
  ASSERT_TRUE(is_ue_context_modification_response_valid(ret.value()));
  const ue_context_mod_resp_s& resp = ret.value().pdu.successful_outcome().value.ue_context_mod_resp();
  ASSERT_FALSE(resp->srbs_setup_mod_list_present);
  ASSERT_FALSE(resp->drbs_failed_to_be_modified_list_present);
  ASSERT_FALSE(resp->drbs_modified_list_present);
  ASSERT_FALSE(resp->drbs_failed_to_be_setup_mod_list_present);
  ASSERT_TRUE(resp->drbs_setup_mod_list_present);
  ASSERT_EQ(resp->drbs_setup_mod_list.size(), 2);
  auto& drb1_setup = resp->drbs_setup_mod_list[0].value().drbs_setup_mod_item();
  ASSERT_EQ(drb1_setup.drb_id, 1);
  ASSERT_EQ(drb1_setup.dl_up_tnl_info_to_be_setup_list.size(), 1);
  auto& drb2_setup = resp->drbs_setup_mod_list[1].value().drbs_setup_mod_item();
  ASSERT_EQ(drb2_setup.drb_id, 2);
  ASSERT_EQ(drb2_setup.dl_up_tnl_info_to_be_setup_list.size(), 1);
}

class f1ap_du_ue_config_confirmation_test : public f1ap_du_ue_context_modification_test
{
protected:
  f1ap_du_ue_config_confirmation_test()
  {
    // UE Context Modification without RRC container. The RRC Reconfiguration follows in a DL RRC Message Transfer.
    start_procedure({drb_id_t::drb1});
    this->f1ap_du_cfg_handler.last_ue_cfg_applied.reset();
  }

  f1c_bearer& srb1() { return *this->test_ues[test_ue_index].f1c_bearers[LCID_SRB1].bearer; }

  void send_ul_rrc_message()
  {
    srb1().handle_sdu(byte_buffer_chain::create(byte_buffer::create({0x1, 0x2, 0x3}).value()).value());
    this->ctrl_worker.run_pending_tasks();
  }

  void send_dl_rrc_message(uint32_t pdcp_sn)
  {
    f1ap->handle_message(test_helpers::generate_dl_rrc_message_transfer(
        int_to_gnb_du_ue_f1ap_id(0),
        int_to_gnb_cu_ue_f1ap_id(0),
        srb_id_t::srb1,
        test_helpers::create_dl_dcch_rrc_container(pdcp_sn, {0x1, 0x2, 0x3})));
    this->ctrl_worker.run_pending_tasks();
  }

  void notify_transmission(uint32_t pdcp_sn)
  {
    srb1().handle_transmit_notification(pdcp_sn);
    this->ctrl_worker.run_pending_tasks();
  }

  void notify_delivery(uint32_t pdcp_sn)
  {
    srb1().handle_delivery_notification(pdcp_sn);
    this->ctrl_worker.run_pending_tasks();
  }

  bool ue_config_applied() const { return this->f1ap_du_cfg_handler.last_ue_cfg_applied == test_ue_index; }

  static constexpr uint32_t recfg_pdcp_sn = 3;
};

TEST_F(f1ap_du_ue_config_confirmation_test, ul_rrc_message_sent_before_rrc_reconfiguration_is_forwarded_is_ignored)
{
  // UL RRC message sent by the UE before the RRC Reconfiguration reaches the DU (e.g. NAS Deregistration Request).
  send_ul_rrc_message();
  ASSERT_FALSE(ue_config_applied());

  send_dl_rrc_message(recfg_pdcp_sn);
  notify_transmission(recfg_pdcp_sn);
  notify_delivery(recfg_pdcp_sn);
  ASSERT_FALSE(ue_config_applied());

  // RRC Reconfiguration Complete.
  send_ul_rrc_message();
  ASSERT_TRUE(ue_config_applied());
}

TEST_F(f1ap_du_ue_config_confirmation_test,
       ul_rrc_message_received_while_rrc_reconfiguration_is_in_transit_only_confirms_config_once_it_is_delivered)
{
  send_dl_rrc_message(recfg_pdcp_sn);
  notify_transmission(recfg_pdcp_sn);

  // UL RRC message sent by the UE before receiving all segments of the RRC Reconfiguration (e.g. NAS request).
  send_ul_rrc_message();
  ASSERT_FALSE(ue_config_applied());

  // The UE ACKs the RRC Reconfiguration.
  notify_delivery(recfg_pdcp_sn);
  ASSERT_TRUE(ue_config_applied());
}

TEST_F(f1ap_du_ue_config_confirmation_test, ul_rrc_message_after_rrc_reconfiguration_delivery_confirms_config)
{
  send_dl_rrc_message(recfg_pdcp_sn);
  notify_transmission(recfg_pdcp_sn);
  notify_delivery(recfg_pdcp_sn);
  ASSERT_FALSE(ue_config_applied());

  send_ul_rrc_message();
  ASSERT_TRUE(ue_config_applied());
}

TEST_F(f1ap_du_ue_config_confirmation_test, delivery_of_an_earlier_dl_rrc_message_does_not_confirm_config)
{
  send_dl_rrc_message(recfg_pdcp_sn);
  send_ul_rrc_message();

  // Delivery report covering only the previous DL RRC message.
  notify_delivery(recfg_pdcp_sn - 1);
  ASSERT_FALSE(ue_config_applied());

  notify_delivery(recfg_pdcp_sn);
  ASSERT_TRUE(ue_config_applied());
}

TEST_F(f1ap_du_ue_config_confirmation_test, delivery_is_detected_across_pdcp_sn_wraparound)
{
  const uint32_t last_sn = 4095;
  send_dl_rrc_message(last_sn);
  send_ul_rrc_message();

  // Delivery report already covering the next DL RRC message, after the 12-bit PDCP SN wrapped around.
  notify_delivery(0);
  ASSERT_TRUE(ue_config_applied());
}

TEST_F(f1ap_du_ue_context_modification_test,
       when_ue_context_mod_has_rrc_container_then_ue_config_is_confirmed_after_delivery_and_ul_rrc_message)
{
  const uint32_t pdcp_sn = 2;
  start_procedure({drb_id_t::drb1}, test_helpers::create_dl_dcch_rrc_container(pdcp_sn, {0x1, 0x2, 0x3}));
  rrc_container_was_delivered(pdcp_sn);
  this->f1ap_du_cfg_handler.last_ue_cfg_applied.reset();

  this->test_ues[test_ue_index].f1c_bearers[LCID_SRB1].bearer->handle_sdu(
      byte_buffer_chain::create(byte_buffer::create({0x1, 0x2, 0x3}).value()).value());
  this->ctrl_worker.run_pending_tasks();
  ASSERT_EQ(this->f1ap_du_cfg_handler.last_ue_cfg_applied, test_ue_index);
}

TEST_F(f1ap_du_ue_context_modification_test,
       when_ue_context_mod_has_rrc_reconfiguration_complete_indicator_then_ue_config_is_considered_applied)
{
  start_procedure({drb_id_t::drb1});
  this->f1ap_du_cfg_handler.last_ue_cfg_applied.reset();

  // CU-CP reports the completion of the RRC Reconfiguration, with no further configuration changes.
  this->f1ap_du_cfg_handler.next_ue_context_update_response        = {};
  this->f1ap_du_cfg_handler.next_ue_context_update_response.result = true;
  f1ap_message msg =
      test_helpers::generate_ue_context_modification_request(int_to_gnb_du_ue_f1ap_id(0), int_to_gnb_cu_ue_f1ap_id(0));
  auto& req                          = *msg.pdu.init_msg().value.ue_context_mod_request();
  req.rrc_recfg_complete_ind_present = true;
  req.rrc_recfg_complete_ind.value   = asn1::f1ap::rrc_recfg_complete_ind_opts::true_value;
  f1ap->handle_message(msg);

  ASSERT_EQ(this->f1ap_du_cfg_handler.last_ue_cfg_applied, test_ue_index);
}

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "lib/f1ap/f1ap_asn1_packer.h"
#include "test_helpers.h"
#include "tests/test_doubles/f1ap/f1ap_test_messages.h"
#include "tests/unittests/gateways/test_helpers.h"
#include "ocudu/asn1/f1ap/f1ap_pdu_contents.h"
#include <gtest/gtest.h>

using namespace ocudu;

/// Fixture class for F1AP ASN1 packer
class f1ap_asn1_packer_test : public ::testing::Test
{
protected:
  void SetUp() override
  {
    ocudulog::fetch_basic_logger("TEST").set_level(ocudulog::basic_levels::debug);
    ocudulog::fetch_basic_logger("F1AP-ASN1-PCK").set_level(ocudulog::basic_levels::debug);
    ocudulog::init();

    gw     = std::make_unique<dummy_network_gateway_data_handler>();
    f1ap   = std::make_unique<dummy_f1ap_message_handler>();
    packer = std::make_unique<ocudu::f1ap_asn1_packer>(*gw, *f1ap);
  }

  void TearDown() override
  {
    // flush logger after each test
    ocudulog::flush();
  }

  std::unique_ptr<dummy_network_gateway_data_handler> gw;
  std::unique_ptr<dummy_f1ap_message_handler>         f1ap;
  std::unique_ptr<ocudu::f1ap_asn1_packer>            packer;
  ocudulog::basic_logger&                             test_logger = ocudulog::fetch_basic_logger("TEST");
};

/// Test successful packing and unpacking
TEST_F(f1ap_asn1_packer_test, when_packing_successful_then_unpacking_successful)
{
  // Action 1: Create valid f1ap message
  f1ap_message f1_setup_request = test_helpers::generate_f1_setup_request();

  // Action 2: Pack message and forward to gateway
  packer->handle_message(f1_setup_request);

  // Action 3: Unpack message and forward to f1ap
  packer->handle_packed_pdu(std::move(gw->last_pdu));

  // Assert that the originally created message is equal to the unpacked message
  ASSERT_EQ(f1ap->last_msg.pdu.type(), f1_setup_request.pdu.type());
}

/// Test unsuccessful packing
TEST_F(f1ap_asn1_packer_test, when_packing_unsuccessful_then_message_not_forwarded)
{
  // Action 1: Generate, pack and forward valid message to bring gw into known state
  f1ap_message f1_setup_request = test_helpers::generate_f1_setup_request();
  packer->handle_message(f1_setup_request);
  // store size of valid pdu
  int valid_pdu_size = gw->last_pdu.length();

  // Action 2: Create invalid f1ap message
  f1ap_message f1ap_msg                       = test_helpers::generate_f1_setup_request();
  auto&        setup_req                      = f1ap_msg.pdu.init_msg().value.f1_setup_request();
  setup_req->gnb_du_served_cells_list_present = true;
  setup_req->gnb_du_served_cells_list.clear();

  // Action 3: Pack message and forward to gateway
  packer->handle_message(f1ap_msg);

  // check that msg was not forwarded to gw
  ASSERT_EQ(gw->last_pdu.length(), valid_pdu_size);
}

/// Test packing of the UE context responses that carry DRBs
TEST_F(f1ap_asn1_packer_test, when_ue_context_response_has_drbs_then_packing_successful)
{
  const gnb_cu_ue_f1ap_id_t cu_ue_id = int_to_gnb_cu_ue_f1ap_id(0);
  const gnb_du_ue_f1ap_id_t du_ue_id = int_to_gnb_du_ue_f1ap_id(0);
  const rnti_t              crnti    = to_rnti(0x4601);

  const std::vector<f1ap_message> msgs = {
      test_helpers::generate_ue_context_setup_response(
          cu_ue_id, du_ue_id, crnti, test_helpers::create_cell_group_config(), {drb_id_t::drb1}),
      test_helpers::generate_ue_context_modification_response(
          du_ue_id, cu_ue_id, crnti, {drb_id_t::drb1}, {drb_id_t::drb2})};
  for (const f1ap_message& msg : msgs) {
    gw->last_pdu.clear();
    packer->handle_message(msg);
    ASSERT_FALSE(gw->last_pdu.empty()) << "Failed to pack " << msg.pdu.successful_outcome().value.type().to_string();
  }
}

// TODO: test unsuccessful unpacking

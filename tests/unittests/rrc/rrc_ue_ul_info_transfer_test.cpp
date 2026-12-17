// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "rrc_ue_test_helpers.h"
#include "tests/test_doubles/rrc/rrc_test_messages.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace ocucp;

/// Fixture feeding ULInformationTransfers to an RRC UE whose connection is set up.
class rrc_ue_ul_info_transfer : public rrc_ue_test_helper, public ::testing::Test
{
protected:
  static void SetUpTestSuite() { ocudulog::init(); }

  void SetUp() override
  {
    init();
    receive_setup_request();
    receive_setup_complete();
  }

  void TearDown() override { ocudulog::flush(); }
};

TEST_F(rrc_ue_ul_info_transfer, when_ul_info_transfer_received_then_nas_pdu_is_forwarded)
{
  asn1::rrc_nr::ul_dcch_msg_s msg;
  msg.msg.set_c1().set_ul_info_transfer().crit_exts.set_ul_info_transfer().ded_nas_msg =
      make_byte_buffer("7e004179000d0100f110000000000000000010").value();

  rrc_ue->handle_ul_dcch_pdu(srb_id_t::srb1, test_helpers::pack_ul_dcch_msg(msg), true);

  EXPECT_EQ(rrc_ue_ngap_notifier.nof_ul_nas_transport_msgs, 1);
}

TEST_F(rrc_ue_ul_info_transfer, when_ul_info_transfer_with_future_critical_extension_received_then_it_is_ignored)
{
  asn1::rrc_nr::ul_dcch_msg_s msg;
  msg.msg.set_c1().set_ul_info_transfer().crit_exts.set_crit_exts_future();

  rrc_ue->handle_ul_dcch_pdu(srb_id_t::srb1, test_helpers::pack_ul_dcch_msg(msg), true);

  // The ULInformationTransfer carries no NAS PDU to forward, and the UE stays.
  EXPECT_EQ(rrc_ue_ngap_notifier.nof_ul_nas_transport_msgs, 0);
  check_ue_release_not_requested();
}

/// Fixture with an RRC UE created from the transfer context of a source RRC UE, as the target of an intra-CU
/// handover, so without an RRC setup.
class rrc_ue_ul_info_transfer_after_handover : public rrc_ue_test_helper, public ::testing::Test
{
protected:
  static void SetUpTestSuite() { ocudulog::init(); }

  void SetUp() override
  {
    init();
    receive_setup_request();
    receive_setup_complete();
    ASSERT_TRUE(init_security_context());
    rrc_ue_transfer_context transfer_context = rrc_ue->get_transfer_context();

    rrc_ue.reset();
    init({}, std::move(transfer_context));

    // The CU-CP takes the PLMN over from the source. It differs from the default PLMN of a UE.
    ASSERT_TRUE(ue_mng.set_plmn(allocated_ue_index, ue_plmn));
  }

  void TearDown() override { ocudulog::flush(); }

  const plmn_identity ue_plmn = plmn_identity::parse("90170").value();
};

TEST_F(rrc_ue_ul_info_transfer_after_handover, when_ul_info_transfer_received_then_location_carries_plmn_of_the_ue)
{
  asn1::rrc_nr::ul_dcch_msg_s msg;
  msg.msg.set_c1().set_ul_info_transfer().crit_exts.set_ul_info_transfer().ded_nas_msg =
      make_byte_buffer("7e004179000d0100f110000000000000000010").value();

  rrc_ue->handle_ul_dcch_pdu(srb_id_t::srb1, test_helpers::pack_ul_dcch_msg(msg), true);

  ASSERT_EQ(rrc_ue_ngap_notifier.nof_ul_nas_transport_msgs, 1);
  ASSERT_TRUE(rrc_ue_ngap_notifier.last_ul_nas_transport_location.has_value());
  const cu_cp_user_location_info_nr& location = rrc_ue_ngap_notifier.last_ul_nas_transport_location.value();
  EXPECT_EQ(location.nr_cgi.plmn_id, ue_plmn);
  EXPECT_EQ(location.tai.plmn_id, ue_plmn);
}

TEST_F(rrc_ue_ul_info_transfer_after_handover, when_ue_is_released_then_location_carries_plmn_of_the_ue)
{
  rrc_ue_release_context release_context =
      get_rrc_ue_control_message_handler()->get_rrc_ue_release_context(/*requires_rrc_msg=*/false);

  EXPECT_EQ(release_context.user_location_info.nr_cgi.plmn_id, ue_plmn);
  EXPECT_EQ(release_context.user_location_info.tai.plmn_id, ue_plmn);
}

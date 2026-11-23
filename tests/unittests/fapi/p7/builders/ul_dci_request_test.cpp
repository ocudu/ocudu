// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/adt/format.h"
#include "ocudu/fapi/p7/builders/ul_dci_request_builder.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

TEST(ul_dci_request_builder_test, set_slot_stores_the_slot_and_leaves_the_request_empty)
{
  slot_point             slot(subcarrier_spacing::kHz30, 16, 18);
  ul_dci_request         msg;
  ul_dci_request_builder builder(msg);

  builder.set_slot(slot);

  EXPECT_EQ(slot, msg.slot);
  EXPECT_TRUE(msg.pdus.empty());
}

TEST(ul_dci_request_builder_test, add_pdcch_pdu_appends_a_pdu_that_the_builder_writes)
{
  rnti_t                 first_rnti  = to_rnti(0x4601);
  rnti_t                 second_rnti = to_rnti(0x4602);
  ul_dci_request         msg;
  ul_dci_request_builder builder(msg);

  builder.add_pdcch_pdu().get_dl_dci_pdu_builder().set_ue_specific_parameters(first_rnti);
  builder.add_pdcch_pdu().get_dl_dci_pdu_builder().set_ue_specific_parameters(second_rnti);

  ASSERT_EQ(2, msg.pdus.size());
  EXPECT_EQ(first_rnti, msg.pdus[0].pdu.dl_dci.rnti);
  EXPECT_EQ(second_rnti, msg.pdus[1].pdu.dl_dci.rnti);
}

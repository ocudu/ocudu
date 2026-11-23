// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/adt/format.h"
#include "ocudu/fapi/p7/builders/dl_tti_request_builder.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

/// Number of PDU lists in a DL_TTI.request message.
static constexpr unsigned nof_pdu_lists = 5;

/// Returns the number of PDUs of each list of the given message, in declaration order.
static std::array<size_t, nof_pdu_lists> get_nof_pdus(const dl_tti_request& msg)
{
  return {
      msg.pdcch_pdus.size(), msg.pdsch_pdus.size(), msg.ssb_pdus.size(), msg.csi_rs_pdus.size(), msg.prs_pdus.size()};
}

TEST(dl_tti_request_builder_test, set_slot_stores_the_slot_and_leaves_the_request_empty)
{
  slot_point             slot(subcarrier_spacing::kHz30, 599, 13);
  dl_tti_request         msg;
  dl_tti_request_builder builder(msg);

  builder.set_slot(slot);

  EXPECT_EQ(slot, msg.slot);
  EXPECT_TRUE(msg.empty());
}

TEST(dl_tti_request_builder_test, add_pdsch_pdu_with_rnti_stores_the_rnti)
{
  rnti_t                 rnti = to_rnti(0x4601);
  dl_tti_request         msg;
  dl_tti_request_builder builder(msg);

  builder.add_pdsch_pdu(rnti);

  ASSERT_EQ(1, msg.pdsch_pdus.size());
  EXPECT_EQ(rnti, msg.pdsch_pdus.front().rnti);
}

TEST(dl_tti_request_builder_test, pdu_builders_write_into_the_message_pdus)
{
  static constexpr pci_t              pci  = 500;
  static constexpr unsigned           n_id = 32;
  static constexpr subcarrier_spacing scs  = subcarrier_spacing::kHz30;
  static constexpr cyclic_prefix      cp   = cyclic_prefix::NORMAL;

  // Start and size are multiples of 4 and the size is at least 24 RBs, so the interval is also valid for a CSI-RS.
  crb_interval           crbs    = {24, 72};
  beam_identifier        beam_id = to_beam_id(2);
  dl_tti_request         msg;
  dl_tti_request_builder builder(msg);

  builder.add_pdcch_pdu().set_bwp_parameters(crbs, scs, cp);
  builder.add_pdsch_pdu().set_bwp_parameters(crbs, scs, cp);
  builder.add_ssb_pdu().set_cell_parameters(pci);
  builder.add_csi_rs_pdu().set_resource_block_parameters(crbs);
  builder.add_prs_pdu().set_n_id(n_id).get_tx_precoding_and_beamforming_pdu_builder().set_beams({beam_id});

  ASSERT_EQ((std::array<size_t, nof_pdu_lists>{1, 1, 1, 1, 1}), get_nof_pdus(msg));
  EXPECT_EQ(crbs, msg.pdcch_pdus.front().coreset_bwp);
  EXPECT_EQ(crbs, msg.pdsch_pdus.front().bwp);
  EXPECT_EQ(pci, msg.ssb_pdus.front().phys_cell_id);
  EXPECT_EQ(crbs, msg.csi_rs_pdus.front().crbs);
  EXPECT_EQ(n_id, msg.prs_pdus.front().nid_prs);
  EXPECT_EQ(precoding_beam_list({beam_id}), msg.prs_pdus.front().precoding_and_beamforming.prg.beams);
}

namespace {

/// DL_TTI.request PDU type, with the builder method that adds it.
struct dl_tti_pdu_type_param {
  /// PDU type name.
  const char* name;
  /// Index of the PDU list in the result of \c get_nof_pdus.
  unsigned list_index;
  /// Adds a PDU of this type to the message.
  void (*add_pdu)(dl_tti_request_builder&);
};

/// Formatter for test params (the default raw byte dump would read the uninitialized padding bytes).
void PrintTo(const dl_tti_pdu_type_param& param, std::ostream* os)
{
  *os << fmt::format("{} list_index={}", param.name, param.list_index);
}

class dl_tti_request_builder_pdu_type_fixture : public ::testing::TestWithParam<dl_tti_pdu_type_param>
{};

} // namespace

TEST_P(dl_tti_request_builder_pdu_type_fixture, added_pdu_goes_to_its_list_and_makes_the_request_non_empty)
{
  dl_tti_request         msg;
  dl_tti_request_builder builder(msg);

  GetParam().add_pdu(builder);

  EXPECT_FALSE(msg.empty());
  std::array<size_t, nof_pdu_lists> nof_pdus = get_nof_pdus(msg);
  for (unsigned i = 0; i != nof_pdu_lists; ++i) {
    SCOPED_TRACE(fmt::format("list {}", i));
    EXPECT_EQ((i == GetParam().list_index) ? 1 : 0, nof_pdus[i]);
  }
}

INSTANTIATE_TEST_SUITE_P(
    pdu_types,
    dl_tti_request_builder_pdu_type_fixture,
    ::testing::Values(
        dl_tti_pdu_type_param{.name       = "pdcch",
                              .list_index = 0,
                              .add_pdu    = [](dl_tti_request_builder& builder) { builder.add_pdcch_pdu(); }},
        dl_tti_pdu_type_param{.name       = "pdsch",
                              .list_index = 1,
                              .add_pdu    = [](dl_tti_request_builder& builder) { builder.add_pdsch_pdu(); }},
        dl_tti_pdu_type_param{.name       = "ssb",
                              .list_index = 2,
                              .add_pdu    = [](dl_tti_request_builder& builder) { builder.add_ssb_pdu(); }},
        dl_tti_pdu_type_param{.name       = "csi_rs",
                              .list_index = 3,
                              .add_pdu    = [](dl_tti_request_builder& builder) { builder.add_csi_rs_pdu(); }},
        dl_tti_pdu_type_param{.name       = "prs",
                              .list_index = 4,
                              .add_pdu    = [](dl_tti_request_builder& builder) { builder.add_prs_pdu(); }}),
    [](const ::testing::TestParamInfo<dl_tti_pdu_type_param>& param_info) {
      return std::string(param_info.param.name);
    });

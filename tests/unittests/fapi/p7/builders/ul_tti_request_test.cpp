// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/adt/format.h"
#include "ocudu/fapi/p7/builders/ul_tti_request_builder.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

/// RNTI of the UE that the PDUs are addressed to.
static constexpr rnti_t test_rnti = to_rnti(0x4601);

/// Number of PDU lists in a UL_TTI.request message.
static constexpr unsigned nof_pdu_lists = 4;

/// Returns the number of PDUs of each list of the given message, in declaration order.
static std::array<size_t, nof_pdu_lists> get_nof_pdus(const ul_tti_request& msg)
{
  return {msg.prach_pdus.size(), msg.pusch_pdus.size(), msg.pucch_pdus.size(), msg.srs_pdus.size()};
}

TEST(ul_tti_request_builder_test, set_slot_stores_the_slot_and_leaves_the_request_empty)
{
  slot_point             slot(subcarrier_spacing::kHz30, 599, 13);
  ul_tti_request         msg;
  ul_tti_request_builder builder(msg);

  builder.set_slot(slot);

  EXPECT_EQ(slot, msg.slot);
  EXPECT_TRUE(msg.empty());
}

TEST(ul_tti_request_builder_test, add_pusch_pdu_with_rnti_stores_the_rnti)
{
  ul_tti_request         msg;
  ul_tti_request_builder builder(msg);

  builder.add_pusch_pdu(test_rnti);

  ASSERT_EQ(1, msg.pusch_pdus.size());
  EXPECT_EQ(test_rnti, msg.pusch_pdus.front().rnti);
}

TEST(ul_tti_request_builder_test, pdu_builders_write_into_the_message_pdus)
{
  static constexpr unsigned prach_start_symbol = 7;

  crb_interval           bwp = {0, 52};
  ul_tti_request         msg;
  ul_tti_request_builder builder(msg);

  builder.add_prach_pdu().set_time_domain_parameters(prach_start_symbol);
  builder.add_pusch_pdu().set_ue_specific_parameters(test_rnti);
  builder.add_pucch_pdu(pucch_format::FORMAT_1)
      .set_bwp_parameters(bwp, subcarrier_spacing::kHz30, cyclic_prefix::NORMAL);
  builder.add_srs_pdu().set_ue_specific_parameters(test_rnti);

  ASSERT_EQ((std::array<size_t, nof_pdu_lists>{1, 1, 1, 1}), get_nof_pdus(msg));
  EXPECT_EQ(prach_start_symbol, msg.prach_pdus.front().prach_start_symbol);
  EXPECT_EQ(test_rnti, msg.pusch_pdus.front().rnti);
  EXPECT_EQ(bwp, msg.pucch_pdus.front().bwp);
  EXPECT_EQ(test_rnti, msg.srs_pdus.front().rnti);
}

namespace {

/// UL_TTI.request PDU type, with the builder method that adds it.
struct ul_tti_pdu_type_param {
  /// PDU type name.
  const char* name;
  /// Index of the PDU list in the result of \c get_nof_pdus.
  unsigned list_index;
  /// Adds a PDU of this type to the message.
  void (*add_pdu)(ul_tti_request_builder&);
};

/// Formatter for test params (the default raw byte dump would read the uninitialized padding bytes).
void PrintTo(const ul_tti_pdu_type_param& param, std::ostream* os)
{
  *os << fmt::format("{} list_index={}", param.name, param.list_index);
}

class ul_tti_request_builder_pdu_type_fixture : public ::testing::TestWithParam<ul_tti_pdu_type_param>
{};

} // namespace

TEST_P(ul_tti_request_builder_pdu_type_fixture, added_pdu_goes_to_its_list_and_makes_the_request_non_empty)
{
  ul_tti_request         msg;
  ul_tti_request_builder builder(msg);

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
    ul_tti_request_builder_pdu_type_fixture,
    ::testing::Values(
        ul_tti_pdu_type_param{.name       = "prach",
                              .list_index = 0,
                              .add_pdu    = [](ul_tti_request_builder& builder) { builder.add_prach_pdu(); }},
        ul_tti_pdu_type_param{.name       = "pusch",
                              .list_index = 1,
                              .add_pdu    = [](ul_tti_request_builder& builder) { builder.add_pusch_pdu(); }},
        ul_tti_pdu_type_param{
            .name       = "pucch",
            .list_index = 2,
            .add_pdu    = [](ul_tti_request_builder& builder) { builder.add_pucch_pdu(pucch_format::FORMAT_0); }},
        ul_tti_pdu_type_param{.name       = "srs",
                              .list_index = 3,
                              .add_pdu    = [](ul_tti_request_builder& builder) { builder.add_srs_pdu(); }}),
    [](const ::testing::TestParamInfo<ul_tti_pdu_type_param>& param_info) {
      return std::string(param_info.param.name);
    });

namespace {

/// PUCCH format with the index of its alternative in \c ul_pucch_pdu::ul_pucch_pdu_format.
struct pucch_format_param {
  pucch_format format;
  unsigned     variant_index;
};

/// Formatter for test params (the default raw byte dump would read the uninitialized padding bytes).
void PrintTo(const pucch_format_param& param, std::ostream* os)
{
  *os << fmt::format("format {} variant_index={}", fmt::underlying(param.format), param.variant_index);
}

class ul_tti_request_builder_pucch_format_fixture : public ::testing::TestWithParam<pucch_format_param>
{};

} // namespace

TEST_P(ul_tti_request_builder_pucch_format_fixture, add_pucch_pdu_selects_the_format_and_stores_the_rnti)
{
  ul_tti_request         msg;
  ul_tti_request_builder builder(msg);

  builder.add_pucch_pdu(test_rnti, GetParam().format);

  ASSERT_EQ(1, msg.pucch_pdus.size());
  const ul_pucch_pdu& pdu = msg.pucch_pdus.front();
  EXPECT_EQ(test_rnti, pdu.rnti);
  EXPECT_EQ(GetParam().variant_index, pdu.format.index());
}

INSTANTIATE_TEST_SUITE_P(pucch_formats,
                         ul_tti_request_builder_pucch_format_fixture,
                         ::testing::Values(pucch_format_param{.format = pucch_format::FORMAT_0, .variant_index = 1},
                                           pucch_format_param{.format = pucch_format::FORMAT_1, .variant_index = 2},
                                           pucch_format_param{.format = pucch_format::FORMAT_2, .variant_index = 3},
                                           pucch_format_param{.format = pucch_format::FORMAT_3, .variant_index = 4},
                                           pucch_format_param{.format = pucch_format::FORMAT_4, .variant_index = 5}),
                         [](const ::testing::TestParamInfo<pucch_format_param>& param_info) {
                           return fmt::format("format_{}", fmt::underlying(param_info.param.format));
                         });

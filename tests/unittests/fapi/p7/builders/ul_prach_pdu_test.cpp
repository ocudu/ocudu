// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/fapi/p7/builders/ul_prach_pdu_builder.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

TEST(ul_prach_pdu_builder_test, new_pdu_has_handle_zero)
{
  ul_prach_pdu pdu;

  EXPECT_EQ(0, pdu.handle);
}

TEST(ul_prach_pdu_builder_test, preamble_parameters_are_stored)
{
  ul_prach_pdu::preambles_interval preambles = {12, 64};
  ul_prach_pdu                     pdu;
  ul_prach_pdu_builder             builder(pdu);

  builder.set_preamble_parameters(preambles);

  EXPECT_EQ(preambles, pdu.preambles);
}

TEST(ul_prach_pdu_builder_test, prach_parameters_are_stored)
{
  static constexpr unsigned          num_prach_ocas = 4;
  static constexpr unsigned          num_cs         = 15;
  static constexpr prach_format_type format         = prach_format_type::B4;

  ul_prach_pdu         pdu;
  ul_prach_pdu_builder builder(pdu);

  builder.set_prach_parameters(num_prach_ocas, num_cs, format);

  EXPECT_EQ(num_prach_ocas, pdu.num_prach_ocas);
  EXPECT_EQ(num_cs, pdu.num_cs);
  EXPECT_EQ(format, pdu.prach_format);
}

TEST(ul_prach_pdu_builder_test, frequency_domain_parameters_are_stored)
{
  static constexpr unsigned index_fd_ra = 5;
  static constexpr unsigned num_fd_ra   = 8;

  ul_prach_pdu         pdu;
  ul_prach_pdu_builder builder(pdu);

  builder.set_frequency_domain_parameters(index_fd_ra, num_fd_ra);

  EXPECT_EQ(index_fd_ra, pdu.index_fd_ra);
  EXPECT_EQ(num_fd_ra, pdu.num_fd_ra);
}

TEST(ul_prach_pdu_builder_test, time_domain_parameters_are_stored)
{
  static constexpr unsigned prach_start_symbol = 7;

  ul_prach_pdu         pdu;
  ul_prach_pdu_builder builder(pdu);

  builder.set_time_domain_parameters(prach_start_symbol);

  EXPECT_EQ(prach_start_symbol, pdu.prach_start_symbol);
}

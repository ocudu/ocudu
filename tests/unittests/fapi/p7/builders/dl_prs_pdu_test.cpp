// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu_test_requirements.h"
#include "ocudu/adt/format.h"
#include "ocudu/fapi/p7/builders/dl_prs_pdu_builder.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

TEST(dl_prs_pdu_builder_test, bwp_parameters_are_stored)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-POS-16-2");

  static constexpr subcarrier_spacing scs = subcarrier_spacing::kHz60;
  static constexpr cyclic_prefix      cp  = cyclic_prefix::EXTENDED;

  dl_prs_pdu         pdu;
  dl_prs_pdu_builder builder(pdu);

  builder.set_bwp_parameters(scs, cp);

  EXPECT_EQ(scs, pdu.scs);
  EXPECT_EQ(cp, pdu.cp);
}

TEST(dl_prs_pdu_builder_test, sequence_identifier_is_stored)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-POS-16-2");

  static constexpr unsigned n_id = 4095;

  dl_prs_pdu         pdu;
  dl_prs_pdu_builder builder(pdu);

  builder.set_n_id(n_id);

  EXPECT_EQ(n_id, pdu.nid_prs);
}

TEST(dl_prs_pdu_builder_test, symbol_parameters_are_stored)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-POS-16-2");

  static constexpr prs_num_symbols nof_symbols  = prs_num_symbols::six;
  static constexpr unsigned        first_symbol = 2;

  dl_prs_pdu         pdu;
  dl_prs_pdu_builder builder(pdu);

  builder.set_symbol_parameters(nof_symbols, first_symbol);

  EXPECT_EQ(nof_symbols, pdu.num_symbols);
  EXPECT_EQ(first_symbol, pdu.first_symbol);
}

TEST(dl_prs_pdu_builder_test, resource_block_parameters_are_stored)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-POS-16-2");

  crb_interval       crbs = {24, 72};
  dl_prs_pdu         pdu;
  dl_prs_pdu_builder builder(pdu);

  builder.set_rb_parameters(crbs);

  EXPECT_EQ(crbs, pdu.crbs);
}

TEST(dl_prs_pdu_builder_test, power_offset_is_stored)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-POS-16-2");

  static constexpr float power_offset_dB = -10.5F;

  dl_prs_pdu         pdu;
  dl_prs_pdu_builder builder(pdu);

  builder.set_power_offset(power_offset_dB);

  EXPECT_EQ(power_offset_dB, pdu.prs_power_offset_db);
}

TEST(dl_prs_pdu_builder_test, missing_power_offset_leaves_it_empty)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-POS-16-2");

  dl_prs_pdu         pdu;
  dl_prs_pdu_builder builder(pdu);

  builder.set_power_offset(std::nullopt);

  EXPECT_FALSE(pdu.prs_power_offset_db.has_value());
}

TEST(dl_prs_pdu_builder_test, comb_parameters_are_stored)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-POS-16-2");

  static constexpr prs_comb_size comb_size   = prs_comb_size::twelve;
  static constexpr unsigned      comb_offset = 11;

  dl_prs_pdu         pdu;
  dl_prs_pdu_builder builder(pdu);

  builder.set_comb_parameters(comb_size, comb_offset);

  EXPECT_EQ(comb_size, pdu.comb_size);
  EXPECT_EQ(comb_offset, pdu.comb_offset);
}

TEST(dl_prs_pdu_builder_test, precoding_builder_writes_the_pdu_precoding)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-POS-16-2");

  static constexpr unsigned prg_size = 52;

  beam_identifier    beam_id = to_beam_id(3);
  dl_prs_pdu         pdu;
  dl_prs_pdu_builder builder(pdu);

  builder.get_tx_precoding_and_beamforming_pdu_builder().set_prg_parameters(prg_size).set_beams({beam_id});

  EXPECT_EQ(prg_size, pdu.precoding_and_beamforming.prg_size);
  EXPECT_EQ(precoding_beam_list({beam_id}), pdu.precoding_and_beamforming.prg.beams);
}

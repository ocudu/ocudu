// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/fapi/p7/builders/tx_precoding_and_beamforming_pdu_builder.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

TEST(tx_precoding_and_beamforming_pdu_builder_test, set_prg_parameters_stores_the_prg_size)
{
  static constexpr unsigned prg_size = 51;

  tx_precoding_and_beamforming_pdu         pdu;
  tx_precoding_and_beamforming_pdu_builder builder(pdu);

  builder.set_prg_parameters(prg_size);

  EXPECT_EQ(prg_size, pdu.prg_size);
}

TEST(tx_precoding_and_beamforming_pdu_builder_test, precoding_is_unset_until_a_builder_method_sets_it)
{
  tx_precoding_and_beamforming_pdu pdu;

  EXPECT_TRUE(std::holds_alternative<std::monostate>(pdu.prg.precoding));
  EXPECT_TRUE(pdu.prg.beams.empty());
}

TEST(tx_precoding_and_beamforming_pdu_builder_test, set_pmi_stores_the_precoding_matrix_index)
{
  static constexpr unsigned pm_index = 4;

  tx_precoding_and_beamforming_pdu         pdu;
  tx_precoding_and_beamforming_pdu_builder builder(pdu);

  builder.set_pmi(pm_index);

  const auto* index = std::get_if<precoding_matrix_index>(&pdu.prg.precoding);
  ASSERT_NE(index, nullptr);
  EXPECT_EQ(pm_index, *index);
}

TEST(tx_precoding_and_beamforming_pdu_builder_test, set_pmi_zero_is_told_apart_from_an_unset_precoding)
{
  tx_precoding_and_beamforming_pdu         pdu;
  tx_precoding_and_beamforming_pdu_builder builder(pdu);

  builder.set_pmi(0);

  const auto* index = std::get_if<precoding_matrix_index>(&pdu.prg.precoding);
  ASSERT_NE(index, nullptr);
  EXPECT_EQ(0, *index);
}

TEST(tx_precoding_and_beamforming_pdu_builder_test, set_precoding_weights_copies_every_weight)
{
  static constexpr unsigned nof_layers = 2;
  static constexpr unsigned nof_ports  = 4;

  precoding_weight_matrix weights(
      {{1, 0}, {0, 1}, {-1, 0}, {0, -1}, {0.5, 0.5}, {-0.5, 0.5}, {0.5, -0.5}, {-0.5, -0.5}}, nof_layers, nof_ports);
  tx_precoding_and_beamforming_pdu         pdu;
  tx_precoding_and_beamforming_pdu_builder builder(pdu);

  builder.set_precoding_weights(weights);

  const auto* stored = std::get_if<prg_precoding_weights>(&pdu.prg.precoding);
  ASSERT_NE(stored, nullptr);
  ASSERT_EQ(nof_layers, stored->get_nof_layers());
  ASSERT_EQ(nof_ports, stored->get_nof_ports());
  for (unsigned i_layer = 0; i_layer != nof_layers; ++i_layer) {
    for (unsigned i_port = 0; i_port != nof_ports; ++i_port) {
      EXPECT_EQ(weights.get_coefficient(i_layer, i_port), stored->get_coefficient(i_layer, i_port))
          << "layer=" << i_layer << " port=" << i_port;
    }
  }
}

TEST(tx_precoding_and_beamforming_pdu_builder_test, set_beams_stores_one_beam_per_virtual_port)
{
  precoding_beam_list                      beams = {to_beam_id(6), to_beam_id(2)};
  tx_precoding_and_beamforming_pdu         pdu;
  tx_precoding_and_beamforming_pdu_builder builder(pdu);

  builder.set_beams(beams);

  EXPECT_EQ(beams, pdu.prg.beams);
  EXPECT_TRUE(std::holds_alternative<std::monostate>(pdu.prg.precoding));
}

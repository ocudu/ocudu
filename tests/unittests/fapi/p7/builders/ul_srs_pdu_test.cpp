// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/adt/format.h"
#include "ocudu/fapi/p7/builders/ul_srs_pdu_builder.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

TEST(ul_srs_pdu_builder_test, ue_specific_parameters_are_stored)
{
  rnti_t             rnti = to_rnti(0x4601);
  ul_srs_pdu         pdu;
  ul_srs_pdu_builder builder(pdu);

  builder.set_ue_specific_parameters(rnti);

  EXPECT_EQ(rnti, pdu.rnti);
  EXPECT_EQ(0, pdu.handle);
}

TEST(ul_srs_pdu_builder_test, bwp_parameters_are_stored)
{
  static constexpr subcarrier_spacing scs = subcarrier_spacing::kHz60;
  static constexpr cyclic_prefix      cp  = cyclic_prefix::EXTENDED;

  crb_interval       bwp = {69, 100};
  ul_srs_pdu         pdu;
  ul_srs_pdu_builder builder(pdu);

  builder.set_bwp_parameters(bwp, scs, cp);

  EXPECT_EQ(bwp, pdu.bwp);
  EXPECT_EQ(scs, pdu.scs);
  EXPECT_EQ(cp, pdu.cp);
}

TEST(ul_srs_pdu_builder_test, timing_parameters_are_stored)
{
  static constexpr unsigned        time_start_position = 8;
  static constexpr unsigned        t_offset            = 17;
  static constexpr srs_periodicity t_srs               = srs_periodicity::sl20;

  ul_srs_pdu         pdu;
  ul_srs_pdu_builder builder(pdu);

  builder.set_timing_params(time_start_position, t_srs, t_offset);

  EXPECT_EQ(time_start_position, pdu.time_start_position);
  EXPECT_EQ(t_srs, pdu.t_srs);
  EXPECT_EQ(t_offset, pdu.t_offset);
}

TEST(ul_srs_pdu_builder_test, comb_parameters_are_stored)
{
  static constexpr unsigned     comb_offset = 3;
  static constexpr tx_comb_size comb_size   = tx_comb_size::n4;

  ul_srs_pdu         pdu;
  ul_srs_pdu_builder builder(pdu);

  builder.set_comb_params(comb_size, comb_offset);

  EXPECT_EQ(comb_size, pdu.comb_size);
  EXPECT_EQ(comb_offset, pdu.comb_offset);
}

TEST(ul_srs_pdu_builder_test, frequency_parameters_are_stored)
{
  static constexpr unsigned                      frequency_position = 4;
  static constexpr unsigned                      frequency_shift    = 3;
  static constexpr unsigned                      frequency_hopping  = 2;
  static constexpr srs_group_or_sequence_hopping hopping            = srs_group_or_sequence_hopping::group_hopping;

  ul_srs_pdu         pdu;
  ul_srs_pdu_builder builder(pdu);

  builder.set_frequency_params(frequency_position, frequency_shift, frequency_hopping, hopping);

  EXPECT_EQ(frequency_position, pdu.frequency_position);
  EXPECT_EQ(frequency_shift, pdu.frequency_shift);
  EXPECT_EQ(frequency_hopping, pdu.frequency_hopping);
  EXPECT_EQ(hopping, pdu.group_or_sequence_hopping);
}

TEST(ul_srs_pdu_builder_test, reports_are_disabled_by_default)
{
  ul_srs_pdu pdu;

  EXPECT_FALSE(pdu.enable_normalized_iq_matrix_report);
  EXPECT_FALSE(pdu.enable_positioning_report);
}

TEST(ul_srs_pdu_builder_test, report_parameters_enable_each_report_independently)
{
  for (bool enable_iq_report : {false, true}) {
    for (bool enable_positioning_report : {false, true}) {
      SCOPED_TRACE(fmt::format("iq_report={} positioning_report={}", enable_iq_report, enable_positioning_report));
      ul_srs_pdu         pdu;
      ul_srs_pdu_builder builder(pdu);

      builder.set_report_params(enable_iq_report, enable_positioning_report);

      EXPECT_EQ(enable_iq_report, pdu.enable_normalized_iq_matrix_report);
      EXPECT_EQ(enable_positioning_report, pdu.enable_positioning_report);
    }
  }
}

TEST(ul_srs_pdu_builder_test, srs_parameters_are_stored)
{
  static constexpr srs_resource_configuration::one_two_four_enum nof_antenna_ports =
      srs_resource_configuration::one_two_four_enum::four;
  static constexpr srs_nof_symbols   nof_repetitions = srs_nof_symbols::n2;
  static constexpr srs_resource_type resource_type   = srs_resource_type::periodic;
  static constexpr unsigned          config_index    = 2;
  static constexpr unsigned          sequence_id     = 500;
  static constexpr unsigned          bandwidth_index = 1;
  static constexpr unsigned          cyclic_shift    = 7;

  ofdm_symbol_range  ofdm_symbols = {10, 14};
  ul_srs_pdu         pdu;
  ul_srs_pdu_builder builder(pdu);

  builder.set_srs_params(nof_antenna_ports,
                         ofdm_symbols,
                         nof_repetitions,
                         config_index,
                         sequence_id,
                         bandwidth_index,
                         cyclic_shift,
                         resource_type);

  EXPECT_EQ(nof_antenna_ports, pdu.num_ant_ports);
  EXPECT_EQ(ofdm_symbols, pdu.ofdm_symbols);
  EXPECT_EQ(nof_repetitions, pdu.num_repetitions);
  EXPECT_EQ(config_index, pdu.config_index);
  EXPECT_EQ(sequence_id, pdu.sequence_id);
  EXPECT_EQ(bandwidth_index, pdu.bandwidth_index);
  EXPECT_EQ(cyclic_shift, pdu.cyclic_shift);
  EXPECT_EQ(resource_type, pdu.resource_type);
}

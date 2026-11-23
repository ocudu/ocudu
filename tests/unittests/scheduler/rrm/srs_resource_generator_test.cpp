// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "lib/scheduler/rrm/srs_resource_generator.h"
#include "tests/ocudu_test_requirements.h"
#include "ocudu/adt/format.h"
#include "ocudu/du/du_cell_config_helpers.h"
#include "ocudu/support/test_utils.h"
#include <gtest/gtest.h>

using namespace ocudu;

namespace {
struct srs_cfg_builder_params {
  std::optional<unsigned>           nof_ul_symbols            = std::nullopt;
  bounded_integer<unsigned, 1U, 6U> max_nof_symbols           = 2U;
  tx_comb_size                      tx_comb                   = tx_comb_size::n4;
  srs_nof_symbols                   nof_symbols               = n1;
  nof_cyclic_shifts                 cyclic_shift_reuse_factor = nof_cyclic_shifts::no_cyclic_shift;
  unsigned                          sequence_id_reuse_factor  = 1;
};

void PrintTo(const srs_cfg_builder_params& p, std::ostream* os)
{
  *os << fmt::format("nof_ul_symbols={} max_nof_symbols={} tx_comb=n{} nof_symbols=n{} cyclic_shift_reuse={} "
                     "sequence_id_reuse={}",
                     p.nof_ul_symbols.has_value() ? std::to_string(p.nof_ul_symbols.value()) : "default",
                     p.max_nof_symbols.value(),
                     fmt::underlying(p.tx_comb),
                     fmt::underlying(p.nof_symbols),
                     fmt::underlying(p.cyclic_shift_reuse_factor),
                     p.sequence_id_reuse_factor);
}
} // namespace

class test_srs_res_list_builder : public ::testing::TestWithParam<srs_cfg_builder_params>
{
protected:
  test_srs_res_list_builder()
  {
    // Validate the input parameters.
    ocudu_assert(GetParam().max_nof_symbols.value() >= static_cast<unsigned>(GetParam().nof_symbols),
                 "The number of symbols per SRS resource cannot be larger than the maximum number of symbols for the "
                 "entire SRS area");

    // Default PCI.
    cell_cfg.pci = 1U;

    // In the TDD configuration, the only parameter that matters is the number of UL symbols.
    if (GetParam().nof_ul_symbols.has_value()) {
      tdd_ul_dl_config_common tdd_cfg = {.ref_scs  = ocudu::subcarrier_spacing::kHz30,
                                         .pattern1 = tdd_ul_dl_pattern{10U, 6, 0, 3, GetParam().nof_ul_symbols.value()},
                                         .pattern2 = std::nullopt};
      cell_cfg.tdd_cfg.emplace(tdd_cfg);
    }

    auto& srs_cfg                     = cell_cfg.init_bwp.srs_cfg.emplace();
    srs_cfg.srs_period_prohib_time    = srs_periodicity::sl20;
    srs_cfg.tx_comb                   = GetParam().tx_comb;
    srs_cfg.nof_symbols               = GetParam().nof_symbols;
    srs_cfg.cyclic_shift_reuse_factor = GetParam().cyclic_shift_reuse_factor;
    srs_cfg.sequence_id_reuse_factor  = GetParam().sequence_id_reuse_factor;
    srs_cfg.max_nof_symbols           = GetParam().max_nof_symbols;

    nof_symbols_srs_area = cell_cfg.init_bwp.srs_cfg->max_nof_symbols.value();
    if (cell_cfg.tdd_cfg.has_value()) {
      const auto& tdd_cfg  = cell_cfg.tdd_cfg.value();
      nof_symbols_srs_area = std::max(nof_symbols_srs_area, tdd_cfg.pattern1.nof_ul_symbols);
      if (tdd_cfg.pattern2.has_value()) {
        nof_symbols_srs_area = std::max(nof_symbols_srs_area, tdd_cfg.pattern2.value().nof_ul_symbols);
      }
      // The number of SRS symbols cannot be larger than 6.
      nof_symbols_srs_area = std::min(nof_symbols_srs_area, 6U);
    }
    nof_symbol_intervals = nof_symbols_srs_area / static_cast<unsigned>(cell_cfg.init_bwp.srs_cfg->nof_symbols);
  }

  unsigned compute_expected_srs_list_size() const
  {
    return nof_symbol_intervals *
           get_srs_nof_res_per_symbol_interval(cell_cfg.init_bwp.srs_cfg->tx_comb,
                                               cell_cfg.init_bwp.srs_cfg->cyclic_shift_reuse_factor,
                                               cell_cfg.init_bwp.srs_cfg->sequence_id_reuse_factor);
  }

  bool check_res_list_elements(span<const cell_srs_resource> srs_res_list) const
  {
    const unsigned max_cs = cell_cfg.init_bwp.srs_cfg->tx_comb == ocudu::tx_comb_size::n2 ? 8U : 12U;
    for (const auto& srs_res : srs_res_list) {
      if (srs_res.tx_comb_offset >= static_cast<unsigned>(cell_cfg.init_bwp.srs_cfg->tx_comb)) {
        return false;
      }
      if (srs_res.cs >= max_cs) {
        return false;
      }
    }

    // Count the number of SRS resources for each TX comb offset.
    const std::vector<unsigned> tx_comb_offsets = cell_cfg.init_bwp.srs_cfg->tx_comb == ocudu::tx_comb_size::n2
                                                      ? std::vector<unsigned>{0U, 1U}
                                                      : std::vector<unsigned>{0U, 1U, 2U, 3U};
    for (const auto& comb_offset : tx_comb_offsets) {
      const auto nof_elements = static_cast<unsigned>(
          std::count_if(srs_res_list.begin(), srs_res_list.end(), [comb_offset](const cell_srs_resource& res) {
            return res.tx_comb_offset.value() == comb_offset;
          }));

      if (nof_elements != compute_expected_srs_list_size() / tx_comb_offsets.size()) {
        return false;
      }
    }

    // Count the number of SRS resources for each cyclic shift value.
    const unsigned cs_step = max_cs / static_cast<unsigned>(cell_cfg.init_bwp.srs_cfg->cyclic_shift_reuse_factor);
    std::vector<unsigned> cs_values;
    for (unsigned cs = 0; cs < max_cs; cs += cs_step) {
      cs_values.push_back(cs);
    }
    for (auto cs : cs_values) {
      const auto nof_elements = static_cast<unsigned>(std::count_if(
          srs_res_list.begin(), srs_res_list.end(), [cs](const cell_srs_resource& res) { return res.cs == cs; }));
      if (nof_elements != compute_expected_srs_list_size() / cs_values.size()) {
        return false;
      }
    }

    // Count the number of SRS resources for each Sequence Index.
    constexpr unsigned max_seq_id_values = 30U;
    const unsigned     seq_id_step =
        max_seq_id_values / static_cast<unsigned>(cell_cfg.init_bwp.srs_cfg->sequence_id_reuse_factor);
    std::vector<unsigned> seq_id_values;
    for (unsigned seq_id = 0; seq_id < max_seq_id_values; seq_id += seq_id_step) {
      seq_id_values.push_back(static_cast<unsigned>(cell_cfg.pci) + seq_id);
    }
    for (auto seq_id : seq_id_values) {
      const auto nof_elements = static_cast<unsigned>(
          std::count_if(srs_res_list.begin(), srs_res_list.end(), [seq_id](const cell_srs_resource& res) {
            return res.sequence_id == seq_id;
          }));
      if (nof_elements != compute_expected_srs_list_size() / seq_id_values.size()) {
        return false;
      }
    }

    // Count the number of SRS resources for each symbol interval.
    for (unsigned sym_start =
             NOF_OFDM_SYM_PER_SLOT_NORMAL_CP - static_cast<unsigned>(cell_cfg.init_bwp.srs_cfg->nof_symbols);
         sym_start >= NOF_OFDM_SYM_PER_SLOT_NORMAL_CP - nof_symbols_srs_area;
         sym_start -= static_cast<unsigned>(cell_cfg.init_bwp.srs_cfg->nof_symbols)) {
      const auto nof_elements = static_cast<unsigned>(std::count_if(
          srs_res_list.begin(),
          srs_res_list.end(),
          [sym_start, srs_sym_length = cell_cfg.init_bwp.srs_cfg->nof_symbols](const cell_srs_resource& res) {
            return res.symbols == ofdm_symbol_range{sym_start, sym_start + static_cast<unsigned>(srs_sym_length)};
          }));
      if (nof_elements != compute_expected_srs_list_size() / nof_symbol_intervals) {
        return false;
      }
    }

    return true;
  }

  ran_cell_config cell_cfg;
  // Values that are used to check the SRS list.
  // Number of symbols that are reserved for SRS.
  unsigned nof_symbols_srs_area = 0;
  unsigned nof_symbol_intervals = 0;
};

TEST_P(test_srs_res_list_builder, test_whether_list_is_generated_and_has_correct_size)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-PHY-16-3");

  auto srs_res_list = generate_cell_srs_list(cell_cfg);
  ASSERT_FALSE(srs_res_list.empty());
  ASSERT_EQ(compute_expected_srs_list_size(), srs_res_list.size());
  ASSERT_TRUE(check_res_list_elements(srs_res_list));
}

INSTANTIATE_TEST_SUITE_P(
    test_both_fdd_and_tdd_srs_res_list_builder,
    test_srs_res_list_builder,
    // clang-format off
    ::testing::Values(
        // FDD.
        srs_cfg_builder_params{std::nullopt, 2, tx_comb_size::n4, srs_nof_symbols::n1, nof_cyclic_shifts::no_cyclic_shift,1},
        srs_cfg_builder_params{std::nullopt, 2, tx_comb_size::n4, srs_nof_symbols::n2, nof_cyclic_shifts::no_cyclic_shift, 1},
        srs_cfg_builder_params{std::nullopt, 3, tx_comb_size::n2, srs_nof_symbols::n1, nof_cyclic_shifts::two, 1},
        srs_cfg_builder_params{std::nullopt, 6, tx_comb_size::n2, srs_nof_symbols::n1, nof_cyclic_shifts::no_cyclic_shift, 6},
        srs_cfg_builder_params{std::nullopt, 6, tx_comb_size::n4, srs_nof_symbols::n2, nof_cyclic_shifts::twelve, 5},
        srs_cfg_builder_params{std::nullopt, 4, tx_comb_size::n4, srs_nof_symbols::n2, nof_cyclic_shifts::six, 15},
        srs_cfg_builder_params{std::nullopt, 4, tx_comb_size::n4, srs_nof_symbols::n4, nof_cyclic_shifts::six, 15},
        srs_cfg_builder_params{std::nullopt, 6, tx_comb_size::n4, srs_nof_symbols::n1, nof_cyclic_shifts::twelve, 30},
        srs_cfg_builder_params{std::nullopt, 2, tx_comb_size::n2, srs_nof_symbols::n1, nof_cyclic_shifts::three, 2},
        srs_cfg_builder_params{std::nullopt, 1, tx_comb_size::n2, srs_nof_symbols::n1, nof_cyclic_shifts::six, 2},
        // TDD.
        srs_cfg_builder_params{3, 2, tx_comb_size::n4, srs_nof_symbols::n1, nof_cyclic_shifts::no_cyclic_shift,1},
        srs_cfg_builder_params{5, 2, tx_comb_size::n4, srs_nof_symbols::n1, nof_cyclic_shifts::no_cyclic_shift,1},
        srs_cfg_builder_params{4, 2, tx_comb_size::n4, srs_nof_symbols::n2, nof_cyclic_shifts::no_cyclic_shift, 1},
        srs_cfg_builder_params{5, 2, tx_comb_size::n4, srs_nof_symbols::n2, nof_cyclic_shifts::no_cyclic_shift, 1},
        srs_cfg_builder_params{2, 3, tx_comb_size::n2, srs_nof_symbols::n1, nof_cyclic_shifts::two, 1},
        srs_cfg_builder_params{3, 6, tx_comb_size::n2, srs_nof_symbols::n1, nof_cyclic_shifts::no_cyclic_shift, 6},
        srs_cfg_builder_params{2, 4, tx_comb_size::n4, srs_nof_symbols::n4, nof_cyclic_shifts::six, 15},
        srs_cfg_builder_params{6, 4, tx_comb_size::n4, srs_nof_symbols::n2, nof_cyclic_shifts::twelve, 6}
    )
    // clang-format on
);

TEST(srs_res_per_symbol_interval_test, reuse_factors_that_do_not_divide_the_cyclic_shifts_give_more_resources)
{
  // TX comb 4 has 12 cyclic shifts, which every reuse factor divides.
  ASSERT_EQ(get_srs_nof_cyclic_shifts(tx_comb_size::n4, nof_cyclic_shifts::three), 3U);
  ASSERT_EQ(get_srs_nof_cyclic_shifts(tx_comb_size::n4, nof_cyclic_shifts::six), 6U);
  ASSERT_EQ(get_srs_nof_cyclic_shifts(tx_comb_size::n4, nof_cyclic_shifts::twelve), 12U);
  // TX comb 2 has 8 cyclic shifts: a reuse factor of 3 gives a step of 2, hence 4 cyclic shifts, and a reuse factor of
  // 6 or 12 gives a step of 1, hence 8 cyclic shifts.
  ASSERT_EQ(get_srs_nof_cyclic_shifts(tx_comb_size::n2, nof_cyclic_shifts::two), 2U);
  ASSERT_EQ(get_srs_nof_cyclic_shifts(tx_comb_size::n2, nof_cyclic_shifts::three), 4U);
  ASSERT_EQ(get_srs_nof_cyclic_shifts(tx_comb_size::n2, nof_cyclic_shifts::four), 4U);
  ASSERT_EQ(get_srs_nof_cyclic_shifts(tx_comb_size::n2, nof_cyclic_shifts::six), 8U);
  ASSERT_EQ(get_srs_nof_cyclic_shifts(tx_comb_size::n2, nof_cyclic_shifts::twelve), 8U);

  // Every sequence ID reuse factor the gNB accepts divides 30.
  for (unsigned seq_id_reuse : {1U, 2U, 3U, 5U, 6U, 10U, 15U, 30U}) {
    ASSERT_EQ(get_srs_nof_sequence_ids(seq_id_reuse), seq_id_reuse);
  }

  // 2 TX comb offsets x 4 cyclic shifts x 2 sequence IDs.
  ASSERT_EQ(get_srs_nof_res_per_symbol_interval(tx_comb_size::n2, nof_cyclic_shifts::three, 2), 16U);
}

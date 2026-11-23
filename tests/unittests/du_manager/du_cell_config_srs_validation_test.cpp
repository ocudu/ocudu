// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/du/du_cell_config_helpers.h"
#include "ocudu/du/du_cell_config_validation.h"
#include "ocudu/du/du_update_config_helpers.h"
#include "ocudu/ran/band_helper.h"
#include "ocudu/scheduler/config/scheduler_expert_config_factory.h"
#include "fmt/format.h"
#include <gtest/gtest.h>

using namespace ocudu;

namespace {

const scheduler_expert_config default_sched_cfg = config_helpers::make_default_scheduler_expert_config();

constexpr const char* special_slot_error = "do not fit in the";

/// Builds a TDD cell with the given TDD pattern and SRS parameters.
odu::du_cell_config make_tdd_srs_cell_config(const tdd_ul_dl_config_common& tdd_cfg,
                                             std::optional<srs_type>        type,
                                             srs_nof_symbols                nof_srs_symbols)
{
  cell_config_builder_params params;
  params.scs_common             = subcarrier_spacing::kHz30;
  params.dl_carrier.arfcn_f_ref = 520002;
  params.dl_carrier.band        = band_helper::get_band_from_dl_arfcn(params.dl_carrier.arfcn_f_ref);
  params.dl_carrier.carrier_bw  = bs_channel_bandwidth::MHz20;
  params.tdd_ul_dl_cfg_common   = tdd_cfg;
  odu::du_cell_config cell_cfg  = config_helpers::make_default_du_cell_config(params);

  if (not type.has_value()) {
    cell_cfg.ran.init_bwp.srs_cfg.reset();
    return cell_cfg;
  }
  auto& srs_cfg                  = cell_cfg.ran.init_bwp.srs_cfg.emplace();
  srs_cfg.srs_type_enabled       = type.value();
  srs_cfg.nof_symbols            = nof_srs_symbols;
  srs_cfg.max_nof_symbols        = 4U;
  srs_cfg.srs_period_prohib_time = srs_periodicity::sl20;
  // Keep the PUCCH resources off the SRS symbols, as the DU does.
  pucch_helper::cap_pucch_symbols(cell_cfg.ran.init_bwp.pucch.resources,
                                  config_helpers::compute_max_nof_pucch_symbols(srs_cfg).value());
  return cell_cfg;
}

struct special_slot_params {
  std::optional<srs_type> type;
  unsigned                nof_ul_symbols;
  srs_nof_symbols         nof_srs_symbols;
  bool                    is_valid;
};

void PrintTo(const special_slot_params& params, std::ostream* os)
{
  *os << fmt::format("type={} nof_ul_symbols={} nof_srs_symbols={}",
                     params.type.has_value() ? static_cast<int>(fmt::underlying(*params.type)) : -1,
                     params.nof_ul_symbols,
                     static_cast<unsigned>(params.nof_srs_symbols));
}

class du_cell_config_srs_validation_test : public ::testing::TestWithParam<special_slot_params>
{
protected:
  du_cell_config_srs_validation_test() :
    cell_cfg(make_tdd_srs_cell_config(tdd_ul_dl_config_common{.ref_scs  = subcarrier_spacing::kHz30,
                                                              .pattern1 = {10, 6, 8, 3, GetParam().nof_ul_symbols}},
                                      GetParam().type,
                                      GetParam().nof_srs_symbols))
  {
  }

  odu::du_cell_config cell_cfg;
};

} // namespace

TEST_P(du_cell_config_srs_validation_test, srs_resources_must_fit_in_the_special_slot_with_aperiodic_srs)
{
  const auto result = is_du_cell_config_valid(cell_cfg, default_sched_cfg);
  if (GetParam().is_valid) {
    ASSERT_TRUE(result.has_value()) << result.error();
  } else {
    ASSERT_FALSE(result.has_value());
    ASSERT_NE(result.error().find(special_slot_error), std::string::npos) << result.error();
  }
}

INSTANTIATE_TEST_SUITE_P(
    special_slot_ul_symbols,
    du_cell_config_srs_validation_test,
    ::testing::Values(special_slot_params{srs_type::aperiodic, 1, srs_nof_symbols::n1, true},
                      special_slot_params{srs_type::aperiodic, 1, srs_nof_symbols::n2, false},
                      special_slot_params{srs_type::aperiodic, 2, srs_nof_symbols::n2, true},
                      special_slot_params{srs_type::aperiodic, 2, srs_nof_symbols::n4, false},
                      special_slot_params{srs_type::aperiodic, 4, srs_nof_symbols::n4, true},
                      // Without UL symbols in the special slot, aperiodic SRS uses the fully-UL slots.
                      special_slot_params{srs_type::aperiodic, 0, srs_nof_symbols::n4, true},
                      // Periodic SRS also uses the fully-UL slots.
                      special_slot_params{srs_type::periodic, 1, srs_nof_symbols::n4, true}));

TEST(du_cell_config_srs_validation_test, aperiodic_srs_with_ul_symbols_only_in_the_pattern2_special_slot_is_invalid)
{
  // Aperiodic SRS uses the special slots of both TDD patterns, so they must have the same number of UL symbols. A
  // pattern2 special slot whose UL symbols pattern1 does not have would receive SRS resources built for the fully-UL
  // slots.
  const tdd_ul_dl_config_common tdd_cfg{
      .ref_scs = subcarrier_spacing::kHz30, .pattern1 = {5, 3, 0, 2, 0}, .pattern2 = tdd_ul_dl_pattern{5, 2, 8, 2, 2}};
  ASSERT_TRUE(
      is_du_cell_config_valid(make_tdd_srs_cell_config(tdd_cfg, std::nullopt, srs_nof_symbols::n1), default_sched_cfg)
          .has_value())
      << "the TDD pattern is expected to be valid without SRS";

  const auto result = is_du_cell_config_valid(
      make_tdd_srs_cell_config(tdd_cfg, srs_type::aperiodic, srs_nof_symbols::n1), default_sched_cfg);
  ASSERT_FALSE(result.has_value());
  ASSERT_NE(result.error().find("must have the same number of symbols"), std::string::npos) << result.error();
}

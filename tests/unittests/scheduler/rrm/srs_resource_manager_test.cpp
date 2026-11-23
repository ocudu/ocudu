// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "tests/test_doubles/scheduler/cell_config_builder_profiles.h"
#include "ocudu/du/du_cell_config_helpers.h"
#include "ocudu/scheduler/config/serving_cell_config_factory.h"
#include "ocudu/scheduler/rrm/cell_rrm_config.h"
#include "ocudu/scheduler/rrm/srs_resource_manager_factory.h"
#include <gtest/gtest.h>

using namespace ocudu;

namespace {

/// Tests a DU whose cells use different SRS types.
class srs_resource_manager_mixed_types_test : public ::testing::TestWithParam<std::vector<std::optional<srs_type>>>
{
protected:
  srs_resource_manager_mixed_types_test()
  {
    const cell_config_builder_params params = cell_config_builder_profiles::create(duplex_mode::TDD);
    for (const std::optional<srs_type> type : GetParam()) {
      ran_cell_config cell_cfg = config_helpers::make_default_du_cell_config(params).ran;
      if (type.has_value()) {
        cell_cfg.init_bwp.srs_cfg.emplace().srs_type_enabled = type.value();
      } else {
        cell_cfg.init_bwp.srs_cfg.reset();
      }
      cell_cfg_list.push_back(cell_cfg);
      cell_srs_list.push_back(make_cell_srs_rrm_config(cell_cfg));
    }
    for (unsigned cell_idx = 0; cell_idx != cell_cfg_list.size(); ++cell_idx) {
      srs_res_mng->add_cell(to_du_cell_index(cell_idx), cell_cfg_list[cell_idx], cell_srs_list[cell_idx]);
    }
  }

  // Creates the configuration of a UE in the given cell, with the SRS resources allocated by the manager.
  ue_cell_config alloc_ue(unsigned cell_idx)
  {
    ue_cell_config ue_cfg           = config_helpers::make_default_ue_cell_config(cell_cfg_list[cell_idx]);
    ue_cfg.serv_cell_cfg.cell_index = to_du_cell_index(cell_idx);
    ue_cfg.rrm.srs.reset();
    EXPECT_TRUE(srs_res_mng->alloc_resources(ue_cfg));
    return ue_cfg;
  }

  unsigned find_cell(std::optional<srs_type> type) const
  {
    const auto& types = GetParam();
    return static_cast<unsigned>(std::distance(types.begin(), std::find(types.begin(), types.end(), type)));
  }

  std::vector<ran_cell_config>                    cell_cfg_list;
  std::vector<std::optional<cell_srs_rrm_config>> cell_srs_list;
  std::unique_ptr<srs_resource_manager>           srs_res_mng = create_srs_resource_manager();
};

} // namespace

TEST_P(srs_resource_manager_mixed_types_test, each_ue_gets_the_srs_resource_of_its_cell_srs_type)
{
  for (unsigned cell_idx = 0; cell_idx != cell_cfg_list.size(); ++cell_idx) {
    const ue_cell_config ue_cfg = alloc_ue(cell_idx);
    const auto&          cell   = cell_srs_list[cell_idx];

    // The UE of a cell without SRS has no SRS resource.
    ASSERT_EQ(ue_cfg.rrm.srs.has_value(), cell.has_value());
    if (not cell.has_value()) {
      continue;
    }
    ASSERT_LT(ue_cfg.rrm.srs->cell_res_id, cell->res.size());
    if (cell->type == srs_type::periodic) {
      ASSERT_LT(ue_cfg.rrm.srs->offset, static_cast<unsigned>(cell->period_or_prohibit_time));
    }
  }
}

TEST_P(srs_resource_manager_mixed_types_test, alloc_and_dealloc_change_only_the_free_resources_of_the_ue_cell)
{
  const unsigned periodic_cell_idx = find_cell(srs_type::periodic);
  const auto     periodic_cell     = to_du_cell_index(periodic_cell_idx);
  const unsigned nof_free_start    = srs_res_mng->get_nof_srs_free_res_offsets(periodic_cell);
  ASSERT_GT(nof_free_start, 0);

  // UEs of the other cells do not use the SRS resources of the periodic cell.
  std::vector<ue_cell_config> other_ues;
  for (unsigned cell_idx = 0; cell_idx != cell_cfg_list.size(); ++cell_idx) {
    if (cell_idx != periodic_cell_idx) {
      other_ues.push_back(alloc_ue(cell_idx));
    }
  }
  ASSERT_EQ(srs_res_mng->get_nof_srs_free_res_offsets(periodic_cell), nof_free_start);

  // A UE of the periodic cell takes one resource, and gives it back.
  const ue_cell_config periodic_ue = alloc_ue(periodic_cell_idx);
  ASSERT_EQ(srs_res_mng->get_nof_srs_free_res_offsets(periodic_cell), nof_free_start - 1);
  for (const auto& ue : other_ues) {
    srs_res_mng->dealloc_resources(ue);
  }
  ASSERT_EQ(srs_res_mng->get_nof_srs_free_res_offsets(periodic_cell), nof_free_start - 1);
  srs_res_mng->dealloc_resources(periodic_ue);
  ASSERT_EQ(srs_res_mng->get_nof_srs_free_res_offsets(periodic_cell), nof_free_start);
}

INSTANTIATE_TEST_SUITE_P(
    srs_resource_manager_test,
    srs_resource_manager_mixed_types_test,
    ::testing::Values(std::vector<std::optional<srs_type>>{std::nullopt, srs_type::periodic, srs_type::aperiodic},
                      std::vector<std::optional<srs_type>>{srs_type::aperiodic, std::nullopt, srs_type::periodic},
                      std::vector<std::optional<srs_type>>{srs_type::periodic, srs_type::aperiodic, std::nullopt}));

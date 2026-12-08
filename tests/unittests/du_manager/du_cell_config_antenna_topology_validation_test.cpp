// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/du/du_cell_config_helpers.h"
#include "ocudu/du/du_cell_config_validation.h"
#include "ocudu/scheduler/config/scheduler_expert_config_factory.h"
#include <gtest/gtest.h>

using namespace ocudu;

static const scheduler_expert_config default_sched_cfg = config_helpers::make_default_scheduler_expert_config();

/// Returns a cell configuration with the given DL antennas and topology.
static odu::du_cell_config make_cell_config(unsigned nof_ant, antenna_topology topology)
{
  cell_config_builder_params params;
  params.dl_carrier.nof_ant = nof_ant;

  odu::du_cell_config cell_cfg     = config_helpers::make_default_du_cell_config(params);
  cell_cfg.ran.dl_carrier.topology = topology;
  return cell_cfg;
}

/// Enables the Type-II codebook in the cell, which requires aperiodic CSI reporting.
static void enable_type2_codebook(odu::du_cell_config& cell_cfg)
{
  cell_cfg.ran.init_bwp.csi->csi_report_slot_offset.reset();
  cell_cfg.ran.init_bwp.csi->enable_aperiodic_report = true;
  cell_cfg.ran.init_bwp.csi->type2_codebook.emplace();
}

TEST(du_cell_config_antenna_topology_validation_test, eight_port_two_two_topology_is_accepted)
{
  const auto result =
      is_du_cell_config_valid(make_cell_config(8, antenna_topology::single_panel_two_two), default_sched_cfg);
  ASSERT_TRUE(result.has_value()) << result.error();
}

TEST(du_cell_config_antenna_topology_validation_test, type2_codebook_on_a_two_two_topology_is_rejected)
{
  /// Error reported for a Type-II codebook that does not support the panel of the topology.
  static constexpr const char* type2_panel_error = "The Type-II codebook does not support";

  odu::du_cell_config cell_cfg = make_cell_config(8, antenna_topology::single_panel_two_two);
  enable_type2_codebook(cell_cfg);

  const auto result = is_du_cell_config_valid(cell_cfg, default_sched_cfg);
  ASSERT_FALSE(result.has_value());
  ASSERT_NE(result.error().find(type2_panel_error), std::string::npos) << result.error();
}

TEST(du_cell_config_antenna_topology_validation_test, type2_codebook_on_a_four_one_topology_is_accepted)
{
  odu::du_cell_config cell_cfg = make_cell_config(8, antenna_topology::single_panel_four_one);
  enable_type2_codebook(cell_cfg);

  const auto result = is_du_cell_config_valid(cell_cfg, default_sched_cfg);
  ASSERT_TRUE(result.has_value()) << result.error();
}

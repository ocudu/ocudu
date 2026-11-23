// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "lib/du/du_high/du_manager/ran_resource_management/du_ran_resource_manager_impl.h"
#include "ocudu/du/du_cell_config_helpers.h"
#include "ocudu/du/du_high/du_qos_config_helpers.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace odu;

namespace {

/// Builds a cell with periodic SRS, whose PUSCH supports up to the given number of layers.
du_cell_config make_cell_config(unsigned pusch_max_rank, bool with_srs = true)
{
  du_cell_config cell_cfg                    = config_helpers::make_default_du_cell_config();
  cell_cfg.ran.init_bwp.pusch.max_nof_layers = pusch_max_rank;
  if (with_srs) {
    cell_cfg.ran.init_bwp.srs_cfg.emplace();
  }
  return cell_cfg;
}

class du_pusch_mimo_config_tester : public ::testing::TestWithParam<unsigned>
{
protected:
  explicit du_pusch_mimo_config_tester(du_test_mode_config test_mode_cfg_ = {}, bool with_srs = true) :
    test_mode_cfg(test_mode_cfg_),
    cell_cfg_list({make_cell_config(GetParam(), with_srs)}),
    qos_cfg_list(config_helpers::make_default_du_qos_config_list(/* warn_on_drop */ true, 1000)),
    res_mng(cell_cfg_list,
            scheduler_expert_config{.ue = {.max_pucchs_per_slot = 31}},
            srb_cfg_list,
            qos_cfg_list,
            test_mode_cfg)
  {
    auto result = res_mng.create_ue_resource_configurator(ue_idx, to_du_cell_index(0), true);
    report_fatal_error_if_not(result.has_value(), "Failed to create UE resources");
    ue_res.emplace(std::move(result.value()));
  }

  const ue_cell_config& pcell_cfg() const { return ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX); }

  /// Runs a UE configuration carrying the given UL-MIMO capabilities for the band of the cell.
  void update_ue_caps(unsigned pusch_max_rank, uint8_t nof_srs_tx_ports, tx_scheme_codebook_subset coherence)
  {
    ue_capability_summary caps;
    auto&                 band_caps = caps.bands[cell_cfg_list[0].ran.ul_carrier.band];
    band_caps.pusch_max_rank        = pusch_max_rank;
    band_caps.nof_srs_tx_ports      = nof_srs_tx_ports;
    band_caps.pusch_tx_coherence    = coherence;

    f1ap_ue_context_update_request req;
    req.ue_index = ue_idx;
    req.srbs_to_setup.push_back(srb_id_t::srb1);
    const du_ue_resource_update_response resp = ue_res->update(to_du_cell_index(0), req, nullptr, &caps);
    report_fatal_error_if_not(not resp.failed(), "UE configuration failed");
  }

  /// Returns the PUSCH codebook subset of the UE.
  tx_scheme_codebook_subset codebook_subset() const { return pcell_cfg().rrm.pusch.tx_cfg.codebook_subset; }

  /// Returns the maximum PUSCH rank of the UE.
  unsigned max_rank() const { return pcell_cfg().rrm.pusch.tx_cfg.max_rank.value(); }

  /// Returns the number of SRS ports of the UE.
  unsigned nof_srs_ports() const
  {
    return pcell_cfg().rrm.srs.has_value() ? static_cast<unsigned>(pcell_cfg().rrm.srs->nof_ports) : 1U;
  }

  static constexpr du_ue_index_t ue_idx = to_du_ue_index(0);

  du_test_mode_config                         test_mode_cfg;
  std::vector<du_cell_config>                 cell_cfg_list;
  std::map<srb_id_t, du_srb_config>           srb_cfg_list;
  std::map<five_qi_t, du_qos_config>          qos_cfg_list;
  du_ran_resource_manager_impl                res_mng;
  std::optional<ue_ran_resource_configurator> ue_res;
};

/// Runs the same cell in test mode, where the UE capabilities are never decoded.
class du_pusch_mimo_config_test_mode_tester : public du_pusch_mimo_config_tester
{
protected:
  du_pusch_mimo_config_test_mode_tester() :
    du_pusch_mimo_config_tester(du_test_mode_config{.test_ue = du_test_mode_config::test_mode_ue_config{}})
  {
  }
};

class du_pusch_mimo_config_no_srs_tester : public du_pusch_mimo_config_tester
{
protected:
  du_pusch_mimo_config_no_srs_tester() :
    du_pusch_mimo_config_tester(du_test_mode_config{.test_ue = du_test_mode_config::test_mode_ue_config{}},
                                /* with_srs */ false)
  {
  }
};

} // namespace

TEST_P(du_pusch_mimo_config_no_srs_tester, a_cell_without_srs_has_a_single_layer_and_srs_port)
{
  ASSERT_FALSE(pcell_cfg().rrm.srs.has_value());
  ASSERT_EQ(max_rank(), 1);
  ASSERT_EQ(nof_srs_ports(), 1);
}

TEST_P(du_pusch_mimo_config_tester, a_single_layer_and_srs_port_are_configured_before_the_capabilities_are_decoded)
{
  ASSERT_EQ(max_rank(), 1);
  ASSERT_EQ(nof_srs_ports(), 1);
}

TEST_P(du_pusch_mimo_config_test_mode_tester, the_cell_rank_is_configured_for_a_test_mode_ue)
{
  const unsigned cell_max_rank = GetParam();

  ASSERT_EQ(max_rank(), cell_max_rank);
  // SRS resources have 1, 2 or 4 ports.
  ASSERT_EQ(nof_srs_ports(), cell_max_rank == 3 ? 4 : cell_max_rank);
}

TEST_P(du_pusch_mimo_config_tester, when_ue_reports_more_layers_than_srs_ports_then_rank_is_limited_to_srs_ports)
{
  // The UE reports four PUSCH layers, but a single SRS port.
  update_ue_caps(4, 1, tx_scheme_codebook_subset::fully_and_partial_and_non_coherent);

  ASSERT_EQ(nof_srs_ports(), 1);
  ASSERT_EQ(max_rank(), 1);
}

TEST_P(du_pusch_mimo_config_tester, when_ue_reports_partial_coherence_with_two_srs_ports_then_it_is_non_coherent)
{
  // Partial coherence only exists for four ports.
  update_ue_caps(2, 2, tx_scheme_codebook_subset::partial_and_non_coherent);

  ASSERT_EQ(nof_srs_ports(), 2);
  ASSERT_EQ(max_rank(), std::min(GetParam(), 2U));
  ASSERT_EQ(codebook_subset(), tx_scheme_codebook_subset::non_coherent);
}

INSTANTIATE_TEST_SUITE_P(pusch_max_rank, du_pusch_mimo_config_tester, ::testing::Values(1U, 2U, 4U));
INSTANTIATE_TEST_SUITE_P(pusch_max_rank, du_pusch_mimo_config_no_srs_tester, ::testing::Values(1U, 2U, 4U));
INSTANTIATE_TEST_SUITE_P(pusch_max_rank, du_pusch_mimo_config_test_mode_tester, ::testing::Values(1U, 2U, 3U, 4U));

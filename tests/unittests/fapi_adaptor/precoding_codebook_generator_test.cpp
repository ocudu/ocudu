// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/fapi_adaptor/precoding_codebook_generator.h"
#include "ocudu/ran/csi_report/csi_report_formatters.h"
#include "ocudu/ran/precoding/precoding_codebook_configuration.h"
#include "ocudu/ran/precoding/precoding_codebook_type1_helpers.h"
#include "ocudu/ran/precoding/precoding_codebooks.h"
#include "ocudu/ran/precoding/precoding_weight_matrix_formatters.h"
#include "fmt/ostream.h"
#include "fmt/std.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi_adaptor;

namespace ocudu {

std::ostream& operator<<(std::ostream& os, const precoding_weight_matrix& matrix)
{
  fmt::print(os, "{}", matrix);
  return os;
}

std::ostream& operator<<(std::ostream& os, const pmi_codebook_typeI_single_panel& config)
{
  pmi_codebook_single_panel_info info = get_single_panel_info(config.n1_n2);
  fmt::print(os, "N1={} N2={} mode={}", info.n1, info.n2, fmt::underlying(config.mode));
  return os;
}

} // namespace ocudu

TEST(precoding_codebook_generator, one_port)
{
  std::unique_ptr<precoding_codebook_mapper>     mapper;
  std::unique_ptr<precoding_codebook_repository> repository;
  std::tie(mapper, repository) = generate_precoding_codebooks(pmi_codebook_one_port{}, antenna_topology::one_port, 0);

  mac_pdsch_precoding_info info;
  info.report.reset();

  unsigned index = mapper->map(info, 1);

  precoding_weight_matrix matrix = repository->get_precoding_config(index).mimo;

  precoding_weight_matrix expected_matrix = make_single_port();

  ASSERT_EQ(matrix, expected_matrix);
}

TEST(precoding_codebook_generator, two_port_one_layer)
{
  std::unique_ptr<precoding_codebook_mapper>     mapper;
  std::unique_ptr<precoding_codebook_repository> repository;
  std::tie(mapper, repository) = generate_precoding_codebooks(pmi_codebook_two_port{}, antenna_topology::two_port, 0);

  // Iterate over all possible PMI.
  for (uint8_t pmi = 0; pmi != 4; ++pmi) {
    mac_pdsch_precoding_info info;
    info.report.emplace(precoding_matrix_indicator{pmi_two_antenna_port{pmi}});

    unsigned index = mapper->map(info, 1);

    precoding_weight_matrix matrix = repository->get_precoding_config(index).mimo;

    precoding_weight_matrix expected_matrix = make_precoding(pmi_two_antenna_port{pmi}, 1);

    ASSERT_EQ(matrix, expected_matrix);
  }
}

TEST(precoding_codebook_generator, two_port_two_layer)
{
  std::unique_ptr<precoding_codebook_mapper>     mapper;
  std::unique_ptr<precoding_codebook_repository> repository;
  std::tie(mapper, repository) = generate_precoding_codebooks(pmi_codebook_two_port{}, antenna_topology::two_port, 0);

  // Iterate over all possible PMI.
  for (uint8_t pmi = 0; pmi != 2; ++pmi) {
    mac_pdsch_precoding_info info;
    info.report.emplace(precoding_matrix_indicator{pmi_two_antenna_port{pmi}});

    unsigned index = mapper->map(info, 2);

    precoding_weight_matrix matrix = repository->get_precoding_config(index).mimo;

    precoding_weight_matrix expected_matrix = make_precoding(pmi_two_antenna_port{pmi}, 2);

    ASSERT_EQ(matrix, expected_matrix);
  }
}

class typeI_single_panel_fixture : public ::testing::TestWithParam<pmi_codebook_typeI_single_panel>
{};

TEST_P(typeI_single_panel_fixture, TypeI_single_panel)
{
  const pmi_codebook_typeI_single_panel& codebook_config = GetParam();

  unsigned         nof_ports = get_precoding_codebook_antenna_ports(codebook_config);
  antenna_topology topology  = get_single_panel_antenna_topology(nof_ports).value();

  std::unique_ptr<precoding_codebook_mapper>     mapper;
  std::unique_ptr<precoding_codebook_repository> repository;
  std::tie(mapper, repository) = generate_precoding_codebooks(codebook_config, topology, 0);

  for (unsigned nof_layers = 1; nof_layers <= nof_ports; ++nof_layers) {
    pmi_typeI_single_panel_param_ranges param_ranges = get_pmi_ranges_typeI_single_panel(codebook_config, nof_layers);

    unsigned nof_i_1_1 = param_ranges.i_1_1;
    unsigned nof_i_1_2 = param_ranges.i_1_2;
    unsigned nof_i_1_3 = param_ranges.i_1_3;
    unsigned nof_i_2   = param_ranges.i_2;

    for (uint8_t i_1_1 = 0; i_1_1 != nof_i_1_1; ++i_1_1) {
      for (uint8_t i_1_2 = 0; i_1_2 != nof_i_1_2; ++i_1_2) {
        for (uint8_t i_1_3 = 0; i_1_3 != nof_i_1_3; ++i_1_3) {
          for (uint8_t i_2 = 0; i_2 != nof_i_2; ++i_2) {
            mac_pdsch_precoding_info info;
            std::optional<uint8_t>   i_1_2_opt = (param_ranges.i_1_2 > 0) ? std::optional(i_1_2) : std::nullopt;
            std::optional<uint8_t>   i_1_3_opt = (param_ranges.i_1_3 > 0) ? std::optional(i_1_3) : std::nullopt;
            pmi_typeI_single_panel   pmi       = {
                        .panel_config = codebook_config, .i_1_1 = i_1_1, .i_1_2 = i_1_2_opt, .i_1_3 = i_1_3_opt, .i_2 = i_2};
            info.report.emplace(pmi);

            unsigned index = mapper->map(info, nof_layers);

            precoding_weight_matrix matrix = repository->get_precoding_config(index).mimo;

            precoding_weight_matrix expected_matrix = make_precoding(pmi, nof_layers);

            ASSERT_EQ(matrix, expected_matrix) << fmt::format("nof_layers={} i_1_1={} i_1_2={} i_1_3={} i_2={}",
                                                              nof_layers,
                                                              pmi.i_1_1,
                                                              pmi.i_1_2,
                                                              pmi.i_1_3,
                                                              pmi.i_2);
          }
        }
      }
    }
  }
}

INSTANTIATE_TEST_SUITE_P(SinglePanelConfigs,
                         typeI_single_panel_fixture,
                         ::testing::Values(pmi_codebook_typeI_single_panel{pmi_codebook_single_panel_config::two_one,
                                                                           pmi_codebook_typeI_mode::one},
                                           pmi_codebook_typeI_single_panel{pmi_codebook_single_panel_config::two_two,
                                                                           pmi_codebook_typeI_mode::one},
                                           pmi_codebook_typeI_single_panel{pmi_codebook_single_panel_config::four_one,
                                                                           pmi_codebook_typeI_mode::one}));

class beam_grid_topology_fixture : public ::testing::TestWithParam<antenna_topology>
{
protected:
  /// Returns every Type I single-panel PMI of the codebook for the given number of layers.
  static std::vector<pmi_typeI_single_panel> get_all_pmis(const pmi_codebook_typeI_single_panel& codebook_config,
                                                          unsigned                               nof_layers)
  {
    pmi_typeI_single_panel_param_ranges param_ranges = get_pmi_ranges_typeI_single_panel(codebook_config, nof_layers);

    std::vector<pmi_typeI_single_panel> pmis;
    for (uint8_t i_1_1 = 0; i_1_1 != param_ranges.i_1_1; ++i_1_1) {
      for (uint8_t i_1_2 = 0; i_1_2 != std::max(param_ranges.i_1_2, 1U); ++i_1_2) {
        for (uint8_t i_1_3 = 0; i_1_3 != std::max(param_ranges.i_1_3, 1U); ++i_1_3) {
          for (uint8_t i_2 = 0; i_2 != param_ranges.i_2; ++i_2) {
            pmis.push_back({.panel_config = codebook_config,
                            .i_1_1        = i_1_1,
                            .i_1_2        = (param_ranges.i_1_2 > 0) ? std::optional(i_1_2) : std::nullopt,
                            .i_1_3        = (param_ranges.i_1_3 > 0) ? std::optional(i_1_3) : std::nullopt,
                            .i_2          = i_2});
          }
        }
      }
    }
    return pmis;
  }
};

// With a beam grid, the codebook takes the panel geometry of the topology and only holds the ranks the beam grid split
// supports.
TEST_P(beam_grid_topology_fixture, generates_mimo_matrix_and_beams)
{
  antenna_topology topology  = GetParam();
  unsigned         nof_ports = get_total_nof_ports(topology);

  pmi_codebook_config codebook = get_pmi_codebook_config(topology, nof_ports);
  const auto*         typeI_sp = std::get_if<pmi_codebook_typeI_single_panel>(&codebook);
  ASSERT_NE(typeI_sp, nullptr);
  ASSERT_EQ(get_single_panel_topology(typeI_sp->n1_n2), topology);

  std::unique_ptr<precoding_codebook_mapper>     mapper;
  std::unique_ptr<precoding_codebook_repository> repository;
  std::tie(mapper, repository) = generate_precoding_codebooks(codebook, topology, 0);

  // Only the identity (index 0) and the CSI-RS matrices exceed the layers of the beam grid split.
  unsigned csi_rs_index = mapper->map(mac_csi_rs_precoding_info{});
  for (unsigned i_entry = 1, nof_entries = repository->size(); i_entry != nof_entries; ++i_entry) {
    if (i_entry != csi_rs_index) {
      ASSERT_LE(repository->get_precoding_config(i_entry).mimo.get_nof_layers(), max_nof_typeI_sp_two_beam_layers)
          << fmt::format("entry={}", i_entry);
    }
  }

  unsigned max_nof_layers = std::min(nof_ports, max_nof_typeI_sp_two_beam_layers);
  for (unsigned nof_layers = 1; nof_layers <= max_nof_layers; ++nof_layers) {
    for (const pmi_typeI_single_panel& pmi : get_all_pmis(*typeI_sp, nof_layers)) {
      mac_pdsch_precoding_info info;
      info.report.emplace(pmi);

      const precoding_beamforming_composite& entry    = repository->get_precoding_config(mapper->map(info, nof_layers));
      precoding_beamforming_composite        expected = get_mimo_matrix_from_pmi(pmi, nof_layers);

      ASSERT_EQ(entry.mimo, expected.mimo)
          << fmt::format("nof_layers={} pmi={}", nof_layers, precoding_matrix_indicator{pmi});
      ASSERT_TRUE(std::equal(entry.beams.begin(), entry.beams.end(), expected.beams.begin(), expected.beams.end()))
          << fmt::format("nof_layers={} pmi={}", nof_layers, precoding_matrix_indicator{pmi});
    }
  }
}

INSTANTIATE_TEST_SUITE_P(BeamGridTopologies,
                         beam_grid_topology_fixture,
                         ::testing::Values(antenna_topology::single_panel_two_one,
                                           antenna_topology::single_panel_two_two,
                                           antenna_topology::single_panel_four_one),
                         [](const ::testing::TestParamInfo<antenna_topology>& param_info) {
                           return std::string(to_string(param_info.param));
                         });

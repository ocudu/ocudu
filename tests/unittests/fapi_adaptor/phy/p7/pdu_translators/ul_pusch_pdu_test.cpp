// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "../message_builder_helpers.h"
#include "pusch.h"
#include "ocudu/adt/format.h"
#include "ocudu/fapi_adaptor/uci_part2_correspondence_generator.h"
#include <gtest/gtest.h>
#include <random>

using namespace ocudu;
using namespace fapi_adaptor;
using namespace unittest;

// Random generator.
static std::mt19937 rgen;

TEST(fapi_phy_ul_pusch_adaptor_test, valid_pdu_pass)
{
  fapi::ul_pusch_pdu fapi_pdu = build_valid_ul_pusch_pdu();

  auto     scs        = subcarrier_spacing::kHz30;
  unsigned sfn        = 1U;
  unsigned slot_index = 2U;
  auto     slot       = slot_point(scs, sfn, slot_index);

  std::uniform_int_distribution<unsigned> nof_antenna_ports_dist(1, 4);
  unsigned                                nof_antenna_ports = nof_antenna_ports_dist(rgen);
  auto                                    uci_part2_tools   = fapi_adaptor::generate_uci_part2_correspondence(1);
  unsigned                                ntn_k_mac_slots   = 4U;

  uplink_pdu_slot_repository::pusch_pdu pdu;
  error_type<std::string>               result =
      convert_pusch_fapi_to_phy(pdu,
                                fapi_pdu,
                                slot,
                                nof_antenna_ports,
                                *std::get<std::unique_ptr<uci_part2_correspondence_repository>>(uci_part2_tools),
                                ntn_k_mac_slots);
  ASSERT_TRUE(result.has_value()) << result.error();

  const pusch_processor::common_parameters& phy_pdu = pdu.common;
  ASSERT_EQ(1, pdu.ues.size());
  const pusch_processor::ue_grant& ue = pdu.ues.front().grant;
  ASSERT_EQ(slot, phy_pdu.slot);
  ASSERT_EQ(ntn_k_mac_slots, phy_pdu.slot_offset);
  ASSERT_EQ(fapi_pdu.symbols.start(), phy_pdu.start_symbol_index);
  ASSERT_EQ(fapi_pdu.symbols.length(), phy_pdu.nof_symbols);
  ASSERT_EQ(fapi_pdu.rnti, ue.context.rnti);
  ASSERT_EQ(fapi_pdu.bwp.start(), phy_pdu.bwp_start_rb);
  ASSERT_EQ(fapi_pdu.bwp.length(), phy_pdu.bwp_size_rb);
  ASSERT_EQ(fapi_pdu.cp, phy_pdu.cp);
  ASSERT_EQ(fapi_pdu.qam_mod_order, ue.mcs_descr.modulation);
  ASSERT_EQ(fapi_pdu.nid_pusch, ue.n_id);
  ASSERT_EQ(fapi_pdu.dmrs_ports, ue.dmrs_ports);
  ASSERT_EQ(nof_antenna_ports, phy_pdu.rx_ports.size());

  if (fapi_pdu.tx_direct_current_location < 3300) {
    ASSERT_TRUE(phy_pdu.dc_position.has_value());
    ASSERT_EQ(fapi_pdu.tx_direct_current_location, phy_pdu.dc_position.value());
  } else {
    ASSERT_FALSE(phy_pdu.dc_position.has_value());
  }

  // DM-RS.
  ASSERT_EQ(fapi_pdu.ul_dmrs_symb_pos, phy_pdu.dmrs_symbol_mask);
  if (const auto* tp_enabled =
          std::get_if<fapi::ul_pusch_pdu::transform_precoding_enabled>(&fapi_pdu.transform_precoding)) {
    const auto& dmrs_config = std::get<pusch_processor::dmrs_transform_precoding_configuration>(phy_pdu.dmrs);
    ASSERT_EQ(tp_enabled->pusch_dmrs_identity, dmrs_config.n_rs_id);
  } else if (const auto* tp_disabled =
                 std::get_if<fapi::ul_pusch_pdu::transform_precoding_disabled>(&fapi_pdu.transform_precoding)) {
    const auto& dmrs_config = std::get<pusch_processor::dmrs_configuration>(phy_pdu.dmrs);
    ASSERT_EQ(fapi_pdu.dmrs_type, dmrs_config.dmrs);
    ASSERT_EQ(fapi_pdu.pusch_dmrs_scrambling_id, dmrs_config.scrambling_id);
    ASSERT_EQ(fapi_pdu.nscid, dmrs_config.n_scid);
    ASSERT_EQ(tp_disabled->num_dmrs_cdm_grps_no_data, dmrs_config.nof_cdm_groups_without_data);
  }
  ASSERT_EQ(fapi_pdu.tb_size_lbrm_bytes, ue.tbs_lbrm);

  // RB allocation.
  rb_allocation alloc = rb_allocation::make_type1(
      fapi_pdu.resource_allocation_1.vrbs.start(), fapi_pdu.resource_allocation_1.vrbs.length(), {});

  ASSERT_EQ(alloc, phy_pdu.freq_alloc);

  // Codeword.
  ASSERT_TRUE(ue.codeword.has_value());
  ASSERT_EQ(fapi_pdu.pusch_data->rv_index, ue.codeword.value().rv);
  ASSERT_EQ(fapi_pdu.pusch_data->new_data, ue.codeword.value().new_data);
  ASSERT_EQ(fapi_pdu.ldpc_base_graph, ue.codeword.value().ldpc_base_graph);
  ASSERT_EQ(fapi_pdu.pusch_data->tb_size.value(), pdu.ues.front().tb_size.value());
  ASSERT_EQ(fapi_pdu.pusch_data->harq_process_id, ue.context.harq_id);
  ASSERT_TRUE(ue.codeword.value().last_repetition);

  // Rapid.
  ASSERT_EQ(fapi_pdu.rapid, ue.context.n_rapid);
}

/// Converts the given FAPI PUSCH PDU with a default UCI Part2 correspondence repository.
static error_type<std::string> convert_with_default_part2_repository(const fapi::ul_pusch_pdu& fapi_pdu)
{
  auto uci_part2_tools = fapi_adaptor::generate_uci_part2_correspondence(1);

  uplink_pdu_slot_repository::pusch_pdu pdu;
  return convert_pusch_fapi_to_phy(pdu,
                                   fapi_pdu,
                                   slot_point(subcarrier_spacing::kHz30, 1, 2),
                                   1,
                                   *std::get<std::unique_ptr<uci_part2_correspondence_repository>>(uci_part2_tools),
                                   0);
}

/// Verify that a PDU without UCI clears every UCI field of the PHY PDU, including the values left by a previous PDU.
TEST(fapi_phy_ul_pusch_adaptor_test, pdu_without_uci_clears_uci_parameters)
{
  auto       uci_part2_tools = fapi_adaptor::generate_uci_part2_correspondence(1);
  auto&      part2_repo      = *std::get<std::unique_ptr<uci_part2_correspondence_repository>>(uci_part2_tools);
  slot_point slot(subcarrier_spacing::kHz30, 1, 2);

  // Convert a PDU with UCI first, so that the PHY PDU holds non-zero UCI values.
  uplink_pdu_slot_repository::pusch_pdu pdu;
  fapi::ul_pusch_pdu                    fapi_pdu = build_valid_ul_pusch_pdu();
  ASSERT_TRUE(convert_pusch_fapi_to_phy(pdu, fapi_pdu, slot, 1, part2_repo, 0).has_value());
  ASSERT_FALSE(pdu.ues.front().grant.uci.csi_part2_size.entries.empty());

  fapi_pdu.pusch_uci.reset();
  fapi_pdu.uci_correspondence.reset();
  ASSERT_TRUE(convert_pusch_fapi_to_phy(pdu, fapi_pdu, slot, 1, part2_repo, 0).has_value());

  const pusch_processor::uci_description& uci = pdu.ues.front().grant.uci;
  ASSERT_EQ(uci.nof_harq_ack, 0U);
  ASSERT_EQ(uci.nof_csi_part1, 0U);
  ASSERT_TRUE(uci.csi_part2_size.entries.empty());
  ASSERT_EQ(uci.alpha_scaling, 0);
  ASSERT_EQ(uci.beta_offset_harq_ack, 0);
  ASSERT_EQ(uci.beta_offset_csi_part1, 0);
  ASSERT_EQ(uci.beta_offset_csi_part2, 0);
}

/// Verify that a PDU with UCI and without UCI Part1 to Part2 correspondence has no CSI Part2 size entries.
TEST(fapi_phy_ul_pusch_adaptor_test, pdu_without_part2_correspondence_has_no_part2_entries)
{
  auto       uci_part2_tools = fapi_adaptor::generate_uci_part2_correspondence(1);
  auto&      part2_repo      = *std::get<std::unique_ptr<uci_part2_correspondence_repository>>(uci_part2_tools);
  slot_point slot(subcarrier_spacing::kHz30, 1, 2);

  // Convert a PDU with UCI Part2 first, so that the PHY PDU holds CSI Part2 size entries.
  uplink_pdu_slot_repository::pusch_pdu pdu;
  fapi::ul_pusch_pdu                    fapi_pdu = build_valid_ul_pusch_pdu();
  ASSERT_TRUE(convert_pusch_fapi_to_phy(pdu, fapi_pdu, slot, 1, part2_repo, 0).has_value());
  ASSERT_FALSE(pdu.ues.front().grant.uci.csi_part2_size.entries.empty());

  fapi_pdu.uci_correspondence.reset();
  ASSERT_TRUE(convert_pusch_fapi_to_phy(pdu, fapi_pdu, slot, 1, part2_repo, 0).has_value());

  const pusch_processor::uci_description& uci = pdu.ues.front().grant.uci;
  ASSERT_EQ(uci.nof_harq_ack, fapi_pdu.pusch_uci->harq_ack_bit.value());
  ASSERT_EQ(uci.nof_csi_part1, fapi_pdu.pusch_uci->csi_part1_bit.value());
  ASSERT_TRUE(uci.csi_part2_size.entries.empty());
}

/// Verify that the conversion fails when the UCI Part2 size map index is equal to or greater than the repository size,
/// and succeeds for the last valid index.
TEST(fapi_phy_ul_pusch_adaptor_test, part2_size_map_index_out_of_range_fails)
{
  fapi::ul_pusch_pdu fapi_pdu = build_valid_ul_pusch_pdu();
  ASSERT_TRUE(fapi_pdu.uci_correspondence.has_value());

  unsigned repo_size =
      std::get<std::unique_ptr<uci_part2_correspondence_repository>>(generate_uci_part2_correspondence(1))->size();
  ASSERT_GT(repo_size, 0U);

  // The first index past the end and the largest value of the FAPI field.
  for (uint16_t index : {static_cast<uint16_t>(repo_size), std::numeric_limits<uint16_t>::max()}) {
    fapi_pdu.uci_correspondence->part2.front().part2_size_map_index = index;
    ASSERT_FALSE(convert_with_default_part2_repository(fapi_pdu).has_value()) << "index=" << index;
  }

  // The last valid index passes.
  fapi_pdu.uci_correspondence->part2.front().part2_size_map_index = repo_size - 1;
  error_type<std::string> result                                  = convert_with_default_part2_repository(fapi_pdu);
  ASSERT_TRUE(result.has_value()) << result.error();
}

/// Verify that the conversion fails when a UCI Part2 entry has more Part1 parameters than the PHY supports.
TEST(fapi_phy_ul_pusch_adaptor_test, part2_too_many_parameters_fails)
{
  fapi::ul_pusch_pdu fapi_pdu = build_valid_ul_pusch_pdu();
  ASSERT_TRUE(fapi_pdu.uci_correspondence.has_value());

  // The FAPI PDU holds one parameter more than the PHY UCI Part2 entry.
  static_assert(uci_part2_size_description::max_nof_parameters == 3, "The test assumes three PHY parameters");
  auto& part2         = fapi_pdu.uci_correspondence->part2.front();
  part2.param_offsets = {0, 1, 2, 3};
  part2.param_sizes   = {1, 1, 1, 1};

  ASSERT_FALSE(convert_with_default_part2_repository(fapi_pdu).has_value());
}

/// Verify that the conversion fails when a UCI Part2 entry has a different number of parameter offsets and sizes.
TEST(fapi_phy_ul_pusch_adaptor_test, part2_parameter_offsets_and_sizes_mismatch_fails)
{
  fapi::ul_pusch_pdu fapi_pdu = build_valid_ul_pusch_pdu();
  ASSERT_TRUE(fapi_pdu.uci_correspondence.has_value());

  auto& part2         = fapi_pdu.uci_correspondence->part2.front();
  part2.param_offsets = {0, 1};
  part2.param_sizes   = {1};

  ASSERT_FALSE(convert_with_default_part2_repository(fapi_pdu).has_value());
}

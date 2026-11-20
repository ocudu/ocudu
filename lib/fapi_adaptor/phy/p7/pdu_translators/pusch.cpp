// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "pusch.h"
#include "ocudu/adt/format.h"
#include "ocudu/fapi_adaptor/uci_part2_correspondence_repository.h"
#include "ocudu/ran/pusch/pusch_uci_beta_offset.h"

using namespace ocudu;
using namespace fapi_adaptor;

/// Fills the optional codeword description parameter of the PUSCH UE grant, if present.
static void fill_codeword(uplink_pdu_slot_repository::pusch_ue_pdu& pdu, const fapi::ul_pusch_pdu& fapi_pdu)
{
  if (!fapi_pdu.pusch_data.has_value()) {
    return;
  }
  pusch_processor::codeword_description cw;
  cw.rv              = fapi_pdu.pusch_data->rv_index;
  cw.ldpc_base_graph = fapi_pdu.ldpc_base_graph;
  cw.new_data        = fapi_pdu.pusch_data->new_data;
  cw.last_repetition = !fapi_pdu.repetitions.has_value() || (fapi_pdu.repetitions->tb_over_ms_remaining_slots == 0);

  pdu.tb_size = fapi_pdu.pusch_data->tb_size;

  pdu.grant.codeword = std::optional<pusch_processor::codeword_description>(cw);
}

/// Fills the \c rb_allocation parameter of the PUSCH PDU.
static void fill_rb_allocation(pusch_processor::common_parameters& proc_pdu, const fapi::ul_pusch_pdu& fapi_pdu)
{
  proc_pdu.freq_alloc = rb_allocation::make_type1(
      fapi_pdu.resource_allocation_1.vrbs.start(), fapi_pdu.resource_allocation_1.vrbs.length(), std::nullopt);
}

/// Fills the \c UCI parameters of the PUSCH UE grant. Returns an error if the UCI Part1 to Part2 correspondence is
/// invalid.
static error_type<std::string> fill_uci(pusch_processor::uci_description&    phy_uci,
                                        const fapi::ul_pusch_pdu&            fapi_pdu,
                                        uci_part2_correspondence_repository& part2_repo)
{
  if (!fapi_pdu.pusch_uci.has_value()) {
    // Set every bitlength to 0.
    phy_uci.nof_harq_ack          = 0U;
    phy_uci.nof_csi_part1         = 0U;
    phy_uci.csi_part2_size        = {};
    phy_uci.alpha_scaling         = 0;
    phy_uci.beta_offset_harq_ack  = 0;
    phy_uci.beta_offset_csi_part1 = 0;
    phy_uci.beta_offset_csi_part2 = 0;
    return default_success_t();
  }

  // Fill the UCI parameters.
  const fapi::ul_pusch_uci& fapi_uci = *fapi_pdu.pusch_uci;

  phy_uci.nof_harq_ack          = fapi_uci.harq_ack_bit.value();
  phy_uci.nof_csi_part1         = fapi_uci.csi_part1_bit.value();
  phy_uci.alpha_scaling         = alpha_scaling_to_float(fapi_uci.alpha_scaling);
  phy_uci.beta_offset_harq_ack  = beta_harq_ack_to_float(fapi_uci.beta_offset_harq_ack);
  phy_uci.beta_offset_csi_part1 = beta_csi_to_float(fapi_uci.beta_offset_csi1);
  phy_uci.beta_offset_csi_part2 = beta_csi_to_float(fapi_uci.beta_offset_csi2);
  phy_uci.csi_part2_size        = {};
  if (!fapi_pdu.uci_correspondence.has_value()) {
    return default_success_t();
  }

  // UCI Part2 present. Check CSI Part 2 parameters before indexing the repository or filling fixed-capacity containers.
  for (const auto& part2 : fapi_pdu.uci_correspondence->part2) {
    if (part2.param_offsets.size() != part2.param_sizes.size()) {
      return make_unexpected(fmt::format("UCI Part2 number of parameter offsets (i.e., {}) does not match the number "
                                         "of parameter sizes (i.e., {})",
                                         part2.param_offsets.size(),
                                         part2.param_sizes.size()));
    }

    if (part2.param_offsets.size() > uci_part2_size_description::max_nof_parameters) {
      return make_unexpected(fmt::format("UCI Part2 number of parameters (i.e., {}) exceeds the maximum (i.e., {})",
                                         part2.param_offsets.size(),
                                         uci_part2_size_description::max_nof_parameters));
    }

    if (part2.part2_size_map_index >= part2_repo.size()) {
      return make_unexpected(
          fmt::format("UCI Part2 size map index (i.e., {}) is out of range, the repository has {} entries",
                      part2.part2_size_map_index,
                      part2_repo.size()));
    }

    uci_part2_size_description::entry& entry = phy_uci.csi_part2_size.entries.emplace_back();

    for (unsigned i = 0, e = part2.param_offsets.size(); i != e; ++i) {
      entry.parameters.push_back({part2.param_offsets[i], part2.param_sizes[i]});
    }

    span<const uint16_t> indices = part2_repo.get_uci_part2_correspondence(part2.part2_size_map_index);
    entry.map.assign(indices.begin(), indices.end());
  }

  return default_success_t();
}

error_type<std::string> ocudu::fapi_adaptor::convert_pusch_fapi_to_phy(uplink_pdu_slot_repository::pusch_pdu& pdu,
                                                                       const fapi::ul_pusch_pdu&              fapi_pdu,
                                                                       slot_point                             slot,
                                                                       uint16_t                             num_rx_ant,
                                                                       uci_part2_correspondence_repository& part2_repo,
                                                                       unsigned ntn_k_mac_slots)
{
  // Fill the PUSCH processor common parameters.
  pusch_processor::common_parameters& proc_pdu = pdu.common;
  proc_pdu.slot                                = slot;
  proc_pdu.slot_offset                         = ntn_k_mac_slots;
  proc_pdu.bwp_start_rb                        = fapi_pdu.bwp.start();
  proc_pdu.bwp_size_rb                         = fapi_pdu.bwp.length();
  proc_pdu.cp                                  = fapi_pdu.cp;
  // This value is defined in field UL DMRS symbol position in SCF-222 v4.0 Section 3.4.3.2, in table PUSCH PDU, DMRS
  // subsection.
  proc_pdu.dmrs_symbol_mask = fapi_pdu.ul_dmrs_symb_pos;

  if (const auto* tp_enabled =
          std::get_if<fapi::ul_pusch_pdu::transform_precoding_enabled>(&fapi_pdu.transform_precoding)) {
    proc_pdu.dmrs = pusch_processor::dmrs_transform_precoding_configuration{.n_rs_id = tp_enabled->pusch_dmrs_identity};
  } else if (const auto* tp_disabled =
                 std::get_if<fapi::ul_pusch_pdu::transform_precoding_disabled>(&fapi_pdu.transform_precoding)) {
    proc_pdu.dmrs =
        pusch_processor::dmrs_configuration{.dmrs                        = fapi_pdu.dmrs_type,
                                            .scrambling_id               = fapi_pdu.pusch_dmrs_scrambling_id,
                                            .n_scid                      = (fapi_pdu.nscid == 1),
                                            .nof_cdm_groups_without_data = tp_disabled->num_dmrs_cdm_grps_no_data};
  }
  proc_pdu.start_symbol_index = fapi_pdu.symbols.start();
  proc_pdu.nof_symbols        = fapi_pdu.symbols.length();

  if (fapi_pdu.tx_direct_current_location < 3300) {
    proc_pdu.dc_position = static_cast<unsigned>(fapi_pdu.tx_direct_current_location);
  }

  fill_rb_allocation(proc_pdu, fapi_pdu);

  // Fill the antenna port indices starting from 0.
  proc_pdu.rx_ports.resize(num_rx_ant);
  std::iota(proc_pdu.rx_ports.begin(), proc_pdu.rx_ports.end(), 0);

  // Fill the UE grant. Each FAPI PUSCH PDU carries a single UE.
  pdu.ues.clear();
  uplink_pdu_slot_repository::pusch_ue_pdu& ue_pdu = pdu.ues.emplace_back();
  pusch_processor::ue_grant&                ue     = ue_pdu.grant;
  ue.context                    = {.rnti = fapi_pdu.rnti, .harq_id = fapi_pdu.harq_id, .n_rapid = fapi_pdu.rapid};
  ue.mcs_descr.modulation       = fapi_pdu.qam_mod_order;
  ue.mcs_descr.target_code_rate = fapi_pdu.target_code_rate;
  ue.n_id                       = fapi_pdu.nid_pusch;
  ue.tbs_lbrm                   = fapi_pdu.tb_size_lbrm_bytes;
  ue.dmrs_ports                 = fapi_pdu.dmrs_ports;

  fill_codeword(ue_pdu, fapi_pdu);

  return fill_uci(ue.uci, fapi_pdu, part2_repo);
}

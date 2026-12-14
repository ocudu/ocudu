// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ue_capability_manager.h"
#include "ocudu/adt/format.h"
#include "ocudu/asn1/rrc_nr/rrc_nr.h" // for ho_prep_info_s
#include "ocudu/asn1/rrc_nr/ul_dcch_msg_ies.h"
#include "ocudu/du/du_cell_config.h"
#include "ocudu/du/du_high/du_test_mode_config.h"
#include "ocudu/ran/band_helper.h"
#include "ocudu/ran/pusch/tx_scheme_configuration.h"
#include "ocudu/rrc/ue_cap_utils.h"

using namespace ocudu;
using namespace odu;

static const asn1::rrc_nr::ntn_params_r17_s* get_ntn_params_r17(const asn1::rrc_nr::ue_nr_cap_s& ue_cap)
{
  const auto* v1700 = asn1::rrc_nr::get_ue_nr_cap_v1700(ue_cap);
  if (!v1700 || !v1700->non_terrestrial_network_r17_present || !v1700->ntn_params_r17_present) {
    return nullptr;
  }
  return &v1700->ntn_params_r17;
}

/// \brief Decodes the maximum number of PDSCH layers that the UE supports in each band.
///
/// It is given by \e maxNumberMIMO-LayersPDSCH of the \e FeatureSetDownlinkPerCC of the band carriers, in any of the
/// band combinations the UE reports. The UE omits the fallback band combinations, such as the single-carrier ones, from
/// \e supportedBandCombinationList (TS 38.331, Section 5.6.1.4), so the carriers of a band in a carrier aggregation
/// combination are also considered.
static void decode_pdsch_max_rank(ue_capability_summary& ue_capability, const asn1::rrc_nr::ue_nr_cap_s& ue_cap)
{
  const asn1::rrc_nr::feature_sets_s& feature_sets = ue_cap.feature_sets;

  for (const auto& band_combination : ue_cap.rf_params.supported_band_combination_list) {
    if (band_combination.feature_set_combination >= ue_cap.feature_set_combinations.size()) {
      continue;
    }
    const auto& feature_sets_per_band = ue_cap.feature_set_combinations[band_combination.feature_set_combination];

    for (unsigned i_band = 0, i_band_end = std::min(band_combination.band_list.size(), feature_sets_per_band.size());
         i_band != i_band_end;
         ++i_band) {
      const asn1::rrc_nr::band_params_c& band_params = band_combination.band_list[i_band];
      if (band_params.type() != asn1::rrc_nr::band_params_c::types_opts::nr) {
        continue;
      }
      auto band_it = ue_capability.bands.find(static_cast<nr_band>(band_params.nr().band_nr));
      if (band_it == ue_capability.bands.end()) {
        continue;
      }

      for (const asn1::rrc_nr::feature_set_c& feature_set : feature_sets_per_band[i_band]) {
        if ((feature_set.type() != asn1::rrc_nr::feature_set_c::types_opts::nr) || (feature_set.nr().dl_set_nr == 0) ||
            (feature_set.nr().dl_set_nr > feature_sets.feature_sets_dl.size())) {
          continue;
        }

        for (uint16_t feature_set_per_cc_id :
             feature_sets.feature_sets_dl[feature_set.nr().dl_set_nr - 1].feature_set_list_per_dl_cc) {
          if ((feature_set_per_cc_id == 0) || (feature_set_per_cc_id > feature_sets.feature_sets_dl_per_cc.size())) {
            continue;
          }
          const auto& feature_set_per_cc = feature_sets.feature_sets_dl_per_cc[feature_set_per_cc_id - 1];
          if (feature_set_per_cc.max_num_mimo_layers_pdsch_present) {
            band_it->second.pdsch_max_rank =
                std::max(band_it->second.pdsch_max_rank,
                         static_cast<unsigned>(feature_set_per_cc.max_num_mimo_layers_pdsch.to_number()));
          }
        }
      }
    }
  }
}

/// Helper function to convert advanced UE NR capabilities.
static expected<ue_capability_summary, std::string> decode_advanced_ue_nr_caps(ue_capability_summary& ue_capability,
                                                                               const asn1::rrc_nr::ue_nr_cap_s& ue_cap)
{
  for (const auto& band : ue_cap.rf_params.supported_band_list_nr) {
    // Select band.
    auto                                   band_id  = static_cast<nr_band>(band.band_nr);
    ue_capability_summary::supported_band& band_cap = ue_capability.bands.at(band_id);

    // Convert UL-MIMO related parameter.
    tx_scheme_codebook_subset pusch_tx_coherence = tx_scheme_codebook_subset::non_coherent;
    if (band.mimo_params_per_band_present) {
      if (band.mimo_params_per_band.pusch_trans_coherence_present) {
        switch (band.mimo_params_per_band.pusch_trans_coherence) {
          case asn1::rrc_nr::mimo_params_per_band_s::pusch_trans_coherence_opts::non_coherent:
          case asn1::rrc_nr::mimo_params_per_band_s::pusch_trans_coherence_opts::nulltype:
            pusch_tx_coherence = tx_scheme_codebook_subset::non_coherent;
            break;
          case asn1::rrc_nr::mimo_params_per_band_s::pusch_trans_coherence_opts::partial_coherent:
            pusch_tx_coherence = tx_scheme_codebook_subset::partial_and_non_coherent;
            break;
          case asn1::rrc_nr::mimo_params_per_band_s::pusch_trans_coherence_opts::full_coherent:
            pusch_tx_coherence = tx_scheme_codebook_subset::fully_and_partial_and_non_coherent;
            break;
          default:
            return make_unexpected("Invalid MIMO PUSCH coherence option");
        }
      }
    }
    band_cap.pusch_tx_coherence = pusch_tx_coherence;

    if (band.mimo_params_per_band_present) {
      const asn1::rrc_nr::mimo_params_per_band_s& mimo_params = band.mimo_params_per_band;

      // Convert PDSCH TDRA repetition capability.
      if (mimo_params.support_inter_slot_tdm_r16.is_present()) {
        band_cap.max_pdsch_tdra_rep_number =
            mimo_params.support_inter_slot_tdm_r16->support_rep_num_pdsch_tdra_r16.to_number();
      }

      // Convert Type-II codebook capability.
      if (mimo_params.codebook_params.is_present() and mimo_params.codebook_params->type2_present) {
        const auto& asn1_type2 = mimo_params.codebook_params->type2;

        ue_capability_summary::type2_codebook_params& type2_cap = band_cap.type2_codebook.emplace();
        type2_cap.max_nof_beams                                 = asn1_type2.param_lx;
        type2_cap.subband_amplitude_supported =
            asn1_type2.amplitude_scaling_type.value ==
            asn1::rrc_nr::codebook_params_s::type2_s_::amplitude_scaling_type_opts::wideband_and_subband;
        for (const auto& csi_rs_res : asn1_type2.supported_csi_rs_res_list) {
          type2_cap.max_nof_tx_ports_per_resource =
              std::max(type2_cap.max_nof_tx_ports_per_resource, csi_rs_res.max_num_tx_ports_per_res.to_number());
        }
      }
    }
  }

  for (const auto& band_combination : ue_cap.rf_params.supported_band_combination_list) {
    // Ignore empty and CA band combinations.
    if (band_combination.band_list.size() != 1) {
      continue;
    }

    // Skip if the band parameters is not for NR.
    const asn1::rrc_nr::band_params_c& band_params = band_combination.band_list[0];
    if (band_params.type() != asn1::rrc_nr::band_params_c::types_opts::nr) {
      continue;
    }

    // Get band identifier. Skip if the band is not in the band list.
    auto band_id = static_cast<nr_band>(band_params.nr().band_nr);
    if (ue_capability.bands.count(band_id) == 0) {
      continue;
    }
    ue_capability_summary::supported_band& band_cap = ue_capability.bands.at(band_id);

    // Select feature set identifier.
    uint16_t feature_set_id = band_combination.feature_set_combination;

    // Skip if the selected feature set combination is empty or not for NR.
    if ((ue_cap.feature_set_combinations.size() <= feature_set_id) ||
        (ue_cap.feature_set_combinations[feature_set_id].size() == 0) ||
        (ue_cap.feature_set_combinations[feature_set_id][0].size() == 0) ||
        (ue_cap.feature_set_combinations[feature_set_id][0][0].type() != asn1::rrc_nr::feature_set_c::types_opts::nr)) {
      continue;
    }

    // Extract feature set identifiers for each direction.
    const auto& feature_set   = ue_cap.feature_set_combinations[feature_set_id][0][0].nr();
    uint16_t    feature_ul_id = feature_set.ul_set_nr;
    uint16_t    feature_dl_id = feature_set.dl_set_nr;

    // Skip if any of the feature identifiers is zero.
    if ((feature_ul_id == 0) || (feature_dl_id == 0)) {
      continue;
    }
    --feature_ul_id;
    --feature_dl_id;

    // Skip if the selected UL feature set combination is empty or not for NR.
    if (ue_cap.feature_sets.feature_sets_ul.size() <= feature_ul_id) {
      continue;
    }

    // Select feature set for UL.
    const auto& feature_set_ul = ue_cap.feature_sets.feature_sets_ul[feature_ul_id];

    // Parse SRS capabilities.
    if (feature_set_ul.supported_srs_res_features_present) {
      switch (feature_set_ul.supported_srs_res_features.max_num_srs_ports_per_res) {
        case asn1::rrc_nr::srs_resources_s::max_num_srs_ports_per_res_opts::n1:
        case asn1::rrc_nr::srs_resources_s::max_num_srs_ports_per_res_opts::nulltype:
          band_cap.nof_srs_tx_ports = std::max(band_cap.nof_srs_tx_ports, static_cast<uint8_t>(1U));
          break;
        case asn1::rrc_nr::srs_resources_s::max_num_srs_ports_per_res_opts::n2:
          band_cap.nof_srs_tx_ports = std::max(band_cap.nof_srs_tx_ports, static_cast<uint8_t>(2U));
          break;
        case asn1::rrc_nr::srs_resources_s::max_num_srs_ports_per_res_opts::n4:
          band_cap.nof_srs_tx_ports = std::max(band_cap.nof_srs_tx_ports, static_cast<uint8_t>(4U));
          break;
      }
    }

    // Select the UL feature per CC identifier.
    uint16_t feature_ul_per_cc_id = feature_set_ul.feature_set_list_per_ul_cc[0];

    // Skip if the identifier is zero.
    if (feature_ul_per_cc_id == 0) {
      continue;
    }
    --feature_ul_per_cc_id;

    // Skip if the UL feature set per CC identifier does not point to a reported entry.
    if (ue_cap.feature_sets.feature_sets_ul_per_cc.size() <= feature_ul_per_cc_id) {
      continue;
    }

    // Extract UL feature set per CC.
    const auto& feature_set_per_cc_ul = ue_cap.feature_sets.feature_sets_ul_per_cc[feature_ul_per_cc_id];

    // Parse maximum number of layers.
    if (feature_set_per_cc_ul.mimo_cb_pusch_present &&
        feature_set_per_cc_ul.mimo_cb_pusch.max_num_mimo_layers_cb_pusch_present) {
      switch (feature_set_per_cc_ul.mimo_cb_pusch.max_num_mimo_layers_cb_pusch) {
        case asn1::rrc_nr::mimo_layers_ul_opts::one_layer:
        case asn1::rrc_nr::mimo_layers_ul_opts::nulltype:
          band_cap.pusch_max_rank = std::max(band_cap.pusch_max_rank, 1U);
          break;
        case asn1::rrc_nr::mimo_layers_ul_opts::two_layers:
          band_cap.pusch_max_rank = std::max(band_cap.pusch_max_rank, 2U);
          break;
        case asn1::rrc_nr::mimo_layers_ul_opts::four_layers:
          band_cap.pusch_max_rank = std::max(band_cap.pusch_max_rank, 4U);
          break;
      }
    }
  }

  return {};
}

/// Helper function to convert advanced UE NR capabilities.
static void decode_advanced_ue_nr_ntn_caps(ue_capability_summary&           ue_capability,
                                           const asn1::rrc_nr::ue_nr_cap_s& ue_cap)
{
  if (auto* ntn = get_ntn_params_r17(ue_cap)) {
    const auto& ntn_params_r17  = *ntn;
    ue_capability.ntn_supported = true;
    if (ntn_params_r17.mac_params_ntn_r17_present) {
      if (ntn_params_r17.mac_params_ntn_r17.mac_params_common_present) {
        // A UE supporting those features shall also indicate the support of nonTerrestrialNetwork-r17.
        ue_capability.disabled_dl_harq_feedback_supported =
            ntn_params_r17.mac_params_ntn_r17.mac_params_common.harq_feedback_disabled_r17_present;
        ue_capability.ul_harq_mode_b_supported =
            ntn_params_r17.mac_params_ntn_r17.mac_params_common.ul_harq_mode_b_r17_present;
      }
    }
  } else {
    // No NTN support.
    return;
  }

  for (const auto& band : ue_cap.rf_params.supported_band_list_nr) {
    nr_band band_id = static_cast<nr_band>(band.band_nr);

    // The following fields are only applicable for NTN bands. (See Table 5.2.2-1 in TS 38.101-5).
    if (not band_helper::is_ntn_band(band_id)) {
      continue;
    }

    ue_capability_summary::supported_band& band_cap = ue_capability.bands.at(band_id);

    // Support of this feature in NTN bands is mandatory for UE supporting nonTerrestrialNetwork-r17.
    if (not band.ul_pre_compensation_r17_present) {
      band_cap.ul_pre_compensation_supported = false;
      ue_capability.ntn_supported            = false;
      return;
    }
    band_cap.ul_pre_compensation_supported = true;

    if (band.max_harq_process_num_r17_present) {
      if (band.max_harq_process_num_r17 == asn1::rrc_nr::band_nr_s::max_harq_process_num_r17_opts::u16d32) {
        band_cap.max_ul_harq_process_num = 16;
        band_cap.max_dl_harq_process_num = 32;
      } else if (band.max_harq_process_num_r17 == asn1::rrc_nr::band_nr_s::max_harq_process_num_r17_opts::u32d16) {
        band_cap.max_ul_harq_process_num = 32;
        band_cap.max_dl_harq_process_num = 16;
      } else if (band.max_harq_process_num_r17 == asn1::rrc_nr::band_nr_s::max_harq_process_num_r17_opts::u32d32) {
        band_cap.max_ul_harq_process_num = 32;
        band_cap.max_dl_harq_process_num = 32;
      }
    }

    // UE indicating support of this feature shall also indicate support of uplinkPreCompensation-r17 for this band.
    band_cap.ul_ta_reporting_supported = band.ul_ta_report_r17_present && band_cap.ul_pre_compensation_supported;

    // A UE indicating this feature also indicates uplinkPreCompensation-r17 and uplink-TA-Reporting-r17 for the band,
    // as per TS 38.306, Section 4.2.7.1.
    band_cap.ue_specific_k_offset_supported =
        band.ue_specific_k_offset_r17_present && band_cap.ul_ta_reporting_supported;
  }
}

static void decode_advanced_ue_nr_redcap_caps(ue_capability_summary&           capabilities,
                                              const asn1::rrc_nr::ue_nr_cap_s& ue_cap)
{
  const auto* v1700 = asn1::rrc_nr::get_ue_nr_cap_v1700(ue_cap);
  if (v1700 == nullptr or not v1700->red_cap_params_r17_present or
      not v1700->red_cap_params_r17.support_of_red_cap_r17_present) {
    return;
  }
  capabilities.is_redcap = true;
  capabilities.redcap_rlc_am_long_sn_supported =
      ue_cap.rlc_params_present and ue_cap.rlc_params.am_with_long_sn_red_cap_r17_present;
}

expected<ue_capability_summary, std::string> odu::decode_ue_nr_cap_container(const byte_buffer& ue_cap_container)
{
  asn1::rrc_nr::ue_nr_cap_s ue_cap;
  {
    asn1::cbit_ref bref{ue_cap_container};
    if (asn1::unpack(ue_cap, bref) != asn1::OCUDUASN_SUCCESS) {
      return make_unexpected(std::string("Couldn't unpack UE NR Capability RRC container"));
    }
  }

  ue_capability_summary ue_caps;

  // fill UE capability summary.
  if (ue_cap.phy_params.phy_params_fr1_present) {
    ue_caps.pdsch_qam256_supported = ue_cap.phy_params.phy_params_fr1.pdsch_256_qam_fr1_present;
  }
  if (ue_cap.phy_params.phy_params_frx_diff_present) {
    ue_caps.pdsch_qam64lowse_supported = ue_cap.phy_params.phy_params_frx_diff.dl_64_qam_mcs_table_alt_present;
    ue_caps.pusch_qam64lowse_supported = ue_cap.phy_params.phy_params_frx_diff.ul_64_qam_mcs_table_alt_present;
  }
  if (ue_cap.phy_params.phy_params_common_present) {
    ue_caps.pdsch_interleaving_vrb_to_prb_supported =
        ue_cap.phy_params.phy_params_common.interleaving_vrb_to_prb_pdsch_present;
    ue_caps.pdsch_dyn_switch_ra_type0_1_supported =
        ue_cap.phy_params.phy_params_common.dyn_switch_ra_type0_1_pdsch_present;
    if (ue_cap.phy_params.phy_params_common.pusch_repeat_type_a_r16.is_present()) {
      ue_caps.pusch_rep_type_a_supported =
          ue_cap.phy_params.phy_params_common.pusch_repeat_type_a_r16->non_shared_spec_ch_access_r16_present;
    }
    ue_caps.pucch_repeat_f1_3_4_supported = ue_cap.phy_params.phy_params_common.pucch_repeat_f1_3_4_present;
    ue_caps.slot_based_dyn_pucch_rep_r17_supported =
        ue_cap.phy_params.phy_params_common.slot_based_dyn_pucch_rep_r17_present;
  }
  for (const auto& band : ue_cap.rf_params.supported_band_list_nr) {
    // Create and convert band capability.
    ue_capability_summary::supported_band band_cap;
    band_cap.pusch_qam256_supported                = band.pusch_256_qam_present;
    band_cap.pusch_rep_type_a_avail_slot_supported = band.pusch_type_a_repeats_avail_slot_r17_present;
    band_cap.pusch_qam256_supported                = band.pusch_256_qam_present;
    band_cap.pucch_repeat_f0_2_r17_supported       = band.pucch_repeat_f0_2_r17_present;
    band_cap.rach_less_ho_dg_supported             = band.rach_less_ho_dg_r18_present;
    band_cap.rach_less_ho_cg_supported             = band.rach_less_ho_cg_r18_present;

    // Emplace the band capability in the map.
    ue_caps.bands.emplace(static_cast<nr_band>(band.band_nr), band_cap);
  }
  if (ue_cap.mac_params_present and ue_cap.mac_params.mac_params_xdd_diff_present) {
    ue_caps.long_drx_cycle_supported  = ue_cap.mac_params.mac_params_xdd_diff.long_drx_cycle_present;
    ue_caps.short_drx_cycle_supported = ue_cap.mac_params.mac_params_xdd_diff.short_drx_cycle_present;
  }
  if (ue_cap.mac_params_present and ue_cap.mac_params.mac_params_common_present) {
    ue_caps.sr_triggered_by_ta_report_supported =
        ue_cap.mac_params.mac_params_common.sr_triggered_by_ta_report_r17_present;
  }
  if (ue_cap.meas_and_mob_params_present and ue_cap.meas_and_mob_params.meas_and_mob_params_common_present) {
    const auto& meas_common = ue_cap.meas_and_mob_params.meas_and_mob_params_common;
    if (meas_common.supported_gap_pattern_present) {
      ue_caps.supported_meas_gaps = supported_meas_gap_patterns{meas_common.supported_gap_pattern};
    }
    if (meas_common.supported_gap_pattern_r16_present) {
      ue_caps.supported_meas_gaps.set_r16_patterns(meas_common.supported_gap_pattern_r16);
    }
    ue_caps.rach_less_ho_inter_freq_supported = meas_common.rach_less_ho_inter_freq_r18_present;
  }

  // Convert advanced UE NR capabilities.
  if (auto err = decode_advanced_ue_nr_caps(ue_caps, ue_cap); not err.has_value()) {
    return err;
  }

  // Convert advanced UE NR NTN capabilities.
  decode_advanced_ue_nr_ntn_caps(ue_caps, ue_cap);
  decode_advanced_ue_nr_redcap_caps(ue_caps, ue_cap);

  // Decode the maximum number of PDSCH layers per band.
  decode_pdsch_max_rank(ue_caps, ue_cap);

  return ue_caps;
}

ue_capability_manager::ue_capability_manager(span<const du_cell_config> cell_cfg_list_,
                                             ocudulog::basic_logger&    logger_) :
  base_cell_cfg_list(cell_cfg_list_), logger(logger_)
{
}

void ue_capability_manager::update(const ue_capability_summary& summary)
{
  ue_caps = summary;
}

bool ue_capability_manager::update(const byte_buffer& ue_cap_rat_list)
{
  using namespace asn1::rrc_nr;

  if (ue_cap_rat_list.empty()) {
    // No update.
    return false;
  }

  ue_cap_rat_container_list_l asn1_cap_list;
  {
    asn1::cbit_ref bref{ue_cap_rat_list};
    if (asn1::unpack_dyn_seq_of(asn1_cap_list, bref, 0, 8) != asn1::OCUDUASN_SUCCESS) {
      logger.error("Couldn't unpack UE Capability RAT Container List RRC container");
      return false;
    }
  }

  bool invalid_nr_container = false;
  for (const ue_cap_rat_container_s& ue_cap_rat : asn1_cap_list) {
    if (ue_cap_rat.rat_type.value != rat_type_opts::nr) {
      logger.warning("Unsupported RAT type in UE Capability RAT Container List RRC container");
      continue;
    }
    expected<ue_capability_summary, std::string> asn1_cap = decode_ue_nr_cap_container(ue_cap_rat.ue_cap_rat_container);
    if (not asn1_cap.has_value()) {
      logger.warning("{}", asn1_cap.error());
      invalid_nr_container = true;
      continue;
    }
    ue_caps = asn1_cap.value();
    return true;
  }

  // A list without NR capabilities leaves the current summary unchanged.
  return not invalid_nr_container;
}

bool ue_capability_manager::update_from_ho_prep_info(const byte_buffer& ho_prep_info)
{
  using namespace asn1::rrc_nr;

  if (ho_prep_info.empty()) {
    return false;
  }

  ho_prep_info_s ho_prep;
  asn1::cbit_ref bref{ho_prep_info};
  if (asn1::unpack(ho_prep, bref) != asn1::OCUDUASN_SUCCESS or
      ho_prep.crit_exts.type() != ho_prep_info_s::crit_exts_c_::types::c1 or
      ho_prep.crit_exts.c1().type() != ho_prep_info_s::crit_exts_c_::c1_c_::types::ho_prep_info) {
    logger.warning("Couldn't unpack HandoverPreparationInformation for UE capability extraction");
    return false;
  }

  byte_buffer   packed;
  asn1::bit_ref bref_out{packed};
  if (asn1::pack_dyn_seq_of(bref_out, ho_prep.crit_exts.c1().ho_prep_info().ue_cap_rat_list, 0, 8) !=
      asn1::OCUDUASN_SUCCESS) {
    logger.warning("Couldn't repack UE-CapabilityRAT-ContainerList from HandoverPreparationInformation");
    return false;
  }

  return update(packed);
}

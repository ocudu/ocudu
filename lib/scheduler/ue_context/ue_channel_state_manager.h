// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ocudulog/logger.h"
#include "ocudu/ran/csi_report/csi_report_data.h"
#include "ocudu/ran/pdsch/pdsch_constants.h"
#include "ocudu/ran/positioning/srs_resource.h"
#include "ocudu/ran/precoding/precoding_codebook_configuration.h"
#include "ocudu/ran/pusch/pusch_tpmi_select.h"
#include "ocudu/ran/srs/srs_channel_matrix.h"
#include "ocudu/scheduler/config/scheduler_expert_config.h"
#include "ocudu/scheduler/result/pdsch_info.h"
#include "ocudu/support/math/exponential_averager.h"
#include <algorithm>

namespace ocudu {

/// \brief This classes manages all the information related with the channel state that has been received from the UE
/// via CSI (e.g. CQI) or via gNB PHY measurements (e.g. UL SINR).
class ue_channel_state_manager
{
public:
  /// \brief Creates the channel state of a UE.
  ///
  /// \param[in] expert_cfg_       Scheduler UE expert configuration.
  /// \param[in] nof_dl_ports_     Number of DL antenna ports of the cell.
  /// \param[in] dl_panel_codebook Type I single-panel codebook of the cell, present for more than two DL ports. It sets
  ///                              the initial PMI before the first CSI report.
  ue_channel_state_manager(const scheduler_ue_expert_config&              expert_cfg_,
                           unsigned                                       nof_dl_ports_,
                           std::optional<pmi_codebook_typeI_single_panel> dl_panel_codebook);

  const std::optional<csi_report_data>& get_latest_csi_report() const { return latest_csi_report; }

  const std::optional<pusch_tpmi_select_info>& get_latest_tpmi_select_info() const
  {
    return last_pusch_tpmi_select_info;
  }

  void update_pusch_snr(float snr_db);

  /// \brief Get PUSCH SNR in dB.
  float get_pusch_snr() const { return pusch_snr_db; }

  /// \brief Get average PUSCH SNR in dB.
  float get_pusch_average_sinr() const { return average_pusch_sinr_dB.average(); }

  csi_report_wideband_cqi_type get_wideband_cqi() const { return wideband_cqi; }

  /// \brief Gets the number of recommended layers to be used in DL based on reported RI.
  ///
  /// The number of layers does not exceed the maximum number of PDSCH layers the UE is configured with.
  unsigned get_nof_dl_layers() const { return std::min(recommended_dl_layers, max_dl_layers); }

  /// \brief Sets the maximum number of PDSCH layers the UE is configured with.
  ///
  /// It is given by \c maxMIMO-Layers of \c PDSCH-ServingCellConfig (TS 38.331), which limits the number of layers of
  /// all the PDSCH transmissions to the UE in the serving cell.
  void set_max_dl_layers(unsigned max_dl_layers_) { max_dl_layers = max_dl_layers_; }

  /// \brief Gets the number of recommended layers to be used in PUSCH based on the reported channel coefficients.
  unsigned get_nof_ul_layers() const;

  /// Gets the most suitable TPMI for a given number of layers.
  unsigned get_recommended_pusch_tpmi(unsigned nof_layers) const;

  /// \brief Fetches the precoding codebook to be used in DL based on reported PMI and the chosen nof layers.
  precoding_and_beamforming_info get_precoding(unsigned chosen_nof_layers) const
  {
    ocudu_assert(chosen_nof_layers <= nof_dl_ports, "Invalid number of layers chosen");
    if (nof_dl_ports <= 1) {
      // In case of 1 DL port, no precoding is used.
      return make_default_precoding();
    }
    return precoding_and_beamforming_info{recommended_prg_info[nof_layers_to_index(chosen_nof_layers)]};
  }

  /// Gets the beam that the UE reached the cell on, if it is known.
  std::optional<beam_identifier> get_recommended_beam() const { return recommended_beam; }

  /// Sets the beam that the UE reached the cell on.
  void set_recommended_beam(beam_identifier beam_id) { recommended_beam = beam_id; }

  /// Update UE with the latest CSI report for a given cell.
  bool handle_csi_report(const csi_report_data& csi_report);

  /// Update UE with the latest Sounding Reference Signal (SRS) channel matrix.
  void update_srs_channel_matrix(const srs_channel_matrix& channel_matrix, tx_scheme_codebook codebook_cfg);

  /// Checks if an aperiodic CSI report can be scheduled in the given PUSCH slot.
  bool is_aperiodic_csi_allowed(slot_point pusch_slot, unsigned aperiodic_csi_prohibit_time_slots) const
  {
    if (not last_aperiodic_csi_slot.valid()) {
      return true;
    }
    return pusch_slot > last_aperiodic_csi_slot and
           (pusch_slot - last_aperiodic_csi_slot) >= static_cast<int>(aperiodic_csi_prohibit_time_slots);
  }

  /// Records the slot of the latest scheduled aperiodic CSI report.
  void on_scheduled_aperiodic_csi_pusch(slot_point pusch_slot) { last_aperiodic_csi_slot = pusch_slot; }

  void on_scheduled_aperiodic_srs(slot_point srs_slot) { last_aperiodic_srs_slot = srs_slot; }

  /// Slot of the latest aperiodic SRS report scheduled.
  slot_point last_aperiodic_srs_slot;

private:
  /// \brief Number of indexes -> nof_layers for precoding (Options: 1, 2, 3, 4 layers).
  static constexpr size_t NOF_LAYER_CHOICES = 4;

  /// Mapping of number of layers to array index.
  static size_t nof_layers_to_index(unsigned nof_layers) { return nof_layers - 1U; }

  /// \brief Number of DL ports.
  unsigned nof_dl_ports;

  /// Estimated PUSCH SNR, in dB.
  float pusch_snr_db;

  /// Time-averaged PUSCH SINR, in dB.
  exp_average_fast_start<float> average_pusch_sinr_dB;

  /// \brief Recommended CQI to be used to derive the DL MCS.
  csi_report_wideband_cqi_type wideband_cqi;

  /// \brief Recommended nof layers based on reports.
  unsigned recommended_dl_layers = 1;

  /// Maximum number of PDSCH layers the UE is configured with.
  unsigned max_dl_layers = pdsch_constants::MAX_NOF_LAYERS;

  /// \brief List of Recommended PMIs for different number of active layers. Position n is for layer n+1.
  static_vector<precoding_matrix_indicator, NOF_LAYER_CHOICES> recommended_prg_info;

  /// Beam that the UE reached the cell on.
  std::optional<beam_identifier> recommended_beam;

  /// Latest CSI report received from the UE.
  std::optional<csi_report_data> latest_csi_report;

  /// Slot of the latest aperiodic CSI report scheduled.
  slot_point last_aperiodic_csi_slot;

  /// \brief Latest PUSCH Transmit Precoding Matrix Indication (TPMI) information.
  ///
  /// The TPMI selection information is calculated assuming a noise variance equal to the square of channel coefficients
  /// matrix Frobenius norm. See \ref get_pusch_tpmi_select_info for more information.
  ///
  /// Set to \c std::nullopt if no SRS channel coefficients have been reported.
  std::optional<pusch_tpmi_select_info> last_pusch_tpmi_select_info;
};

} // namespace ocudu

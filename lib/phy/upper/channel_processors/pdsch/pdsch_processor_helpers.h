// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// \brief Helper functions for PDSCH processor implementations.

#pragma once

#include "ocudu/instrumentation/traces/du_traces.h"
#include "ocudu/phy/upper/channel_processors/pdsch/pdsch_block_processor.h"
#include "ocudu/phy/upper/channel_processors/pdsch/pdsch_processor.h"
#include "ocudu/phy/upper/dmrs_mapping.h"
#include "ocudu/phy/upper/signal_processors/pdsch/dmrs_pdsch_processor.h"
#include "ocudu/phy/upper/signal_processors/ptrs/ptrs_pdsch_generator.h"
#include "ocudu/ran/pdsch/pdsch_constants.h"
#include "ocudu/ran/ptrs/ptrs_pattern.h"
#include "ocudu/support/math/math_utils.h"
#include "ocudu/support/tracing/event_tracing.h"

namespace ocudu {

/// \brief Generates and maps DM-RS for the PDSCH transmission as per TS38.211 Section 7.4.1.1.
/// \param[out] grid Resource grid writer interface.
/// \param[out] dmrs DM-RS PDSCH processor interface.
/// \param[in]  pdu  Provides the PDSCH processor PDU.
inline void
pdsch_process_dmrs(resource_grid_writer& grid, dmrs_pdsch_processor& dmrs, const pdsch_processor::pdu_t& pdu)
{
  trace_point process_dmrs_tp = l1_dl_tracer.now();

  crb_bitmap rb_mask_bitset = pdu.freq_alloc.get_crb_mask(pdu.bwp_start_rb, pdu.bwp_size_rb);

  // Select the DM-RS reference point.
  unsigned dmrs_reference_point_k_rb = 0;
  if (pdu.ref_point == pdsch_processor::pdu_t::PRB0) {
    dmrs_reference_point_k_rb = pdu.bwp_start_rb;
  }

  // Prepare DM-RS configuration.
  dmrs_pdsch_processor::config_t dmrs_config = {
      .slot                      = pdu.slot,
      .reference_point_k_rb      = dmrs_reference_point_k_rb,
      .type                      = pdu.dmrs,
      .scrambling_id             = pdu.scrambling_id,
      .n_scid                    = pdu.n_scid,
      .amplitude                 = convert_dB_to_amplitude(-pdu.ratio_pdsch_dmrs_to_sss_dB),
      .symbols_mask              = pdu.dmrs_symbol_mask,
      .rb_mask                   = rb_mask_bitset,
      .dmrs_ports                = pdu.dmrs_ports,
      .precoding_and_beamforming = pdu.precoding_and_beamforming,
  };

  // Put DM-RS.
  dmrs.map(grid, dmrs_config);

  l1_dl_tracer << trace_event("process_dmrs", process_dmrs_tp);
}

/// \brief Generates and maps PT-RS for the PDSCH transmission as per TS38.211 Section 7.4.1.2.
/// \param[out] grid           Resource grid writer interface.
/// \param[out] ptrs_generator PT-RS PDSCH generator interface.
/// \param[in]  pdu            Provides the PDSCH processor PDU.
inline void
pdsch_process_ptrs(resource_grid_writer& grid, ptrs_pdsch_generator& ptrs_generator, const pdsch_processor::pdu_t& pdu)
{
  trace_point process_ptrs_tp = l1_dl_tracer.now();

  // Extract PT-RS configuration parameters.
  const pdsch_processor::ptrs_configuration& ptrs = *pdu.ptrs;

  crb_bitmap rb_mask_bitset = pdu.freq_alloc.get_crb_mask(pdu.bwp_start_rb, pdu.bwp_size_rb);

  // Select the DM-RS reference point.
  unsigned ptrs_reference_point_k_rb = 0;
  if (pdu.ref_point == pdsch_processor::pdu_t::PRB0) {
    ptrs_reference_point_k_rb = pdu.bwp_start_rb;
  }

  // Calculate the PT-RS sequence amplitude following TS38.214 Section 4.1.
  float amplitude = convert_dB_to_amplitude(ptrs.ratio_ptrs_to_pdsch_data_dB - pdu.ratio_pdsch_data_to_sss_dB);

  // Prepare PT-RS configuration.
  ptrs_pdsch_generator::configuration ptrs_config = {
      .slot                      = pdu.slot,
      .rnti                      = pdu.rnti,
      .dmrs_type                 = pdu.dmrs,
      .reference_point_k_rb      = ptrs_reference_point_k_rb,
      .scrambling_id             = pdu.scrambling_id,
      .n_scid                    = pdu.n_scid,
      .amplitude                 = amplitude,
      .dmrs_symbols_mask         = pdu.dmrs_symbol_mask,
      .rb_mask                   = rb_mask_bitset,
      .time_allocation           = {pdu.start_symbol_index, pdu.start_symbol_index + pdu.nof_symbols},
      .freq_density              = ptrs.freq_density,
      .time_density              = ptrs.time_density,
      .re_offset                 = ptrs.re_offset,
      .reserved                  = pdu.reserved,
      .precoding_and_beamforming = pdu.precoding_and_beamforming};

  // Put PT-RS.
  ptrs_generator.generate(grid, ptrs_config);

  l1_dl_tracer << trace_event("process_ptrs", process_ptrs_tp);
}

/// \brief Computes the number of RE used for mapping PDSCH data.
///
/// The number of RE excludes the elements described by \c pdu as reserved and the RE used for DM-RS.
///
/// \param[in] pdu Describes a PDSCH transmission.
/// \return The number of resource elements.
inline unsigned pdsch_compute_nof_data_re(const pdsch_processor::pdu_t& pdu)
{
  // Get PRB mask.
  crb_bitmap crb_mask = pdu.freq_alloc.get_crb_mask(pdu.bwp_start_rb, pdu.bwp_size_rb);

  // Get number of RB.
  unsigned nof_prb = crb_mask.count();

  // Calculate the number of RE allocated in the grid.
  unsigned nof_grid_re = nof_prb * NOF_SUBCARRIERS_PER_RB * pdu.nof_symbols;

  // Generate DM-RS pattern.
  re_pattern dmrs_pattern = get_dmrs_pattern(
      pdu.dmrs, pdu.bwp_start_rb, pdu.bwp_size_rb, pdu.nof_cdm_groups_without_data, pdu.dmrs_symbol_mask);

  // Calculate the number of RE used by DM-RS. It assumes it does not overlap with reserved elements.
  unsigned nof_grid_dmrs = nof_prb * dmrs_pattern.re_mask.count() * dmrs_pattern.symbols.count();

  // Generate reserved pattern.
  re_pattern_list reserved = pdu.reserved;

  // If the pattern contains PT-RS, append the reserved elements to the list.
  if (pdu.ptrs.has_value()) {
    // Extract specific PT-RS configuration.
    const pdsch_processor::ptrs_configuration& ptrs_config = *pdu.ptrs;

    // Create PT-RS pattern configuration.
    ptrs_pattern_configuration ptrs_pattern_config = {
        .rnti             = pdu.rnti,
        .dmrs_type        = pdu.dmrs,
        .dmrs_symbol_mask = pdu.dmrs_symbol_mask,
        .rb_mask          = crb_mask,
        .time_allocation  = {pdu.start_symbol_index, pdu.start_symbol_index + pdu.nof_symbols},
        .freq_density     = ptrs_config.freq_density,
        .time_density     = ptrs_config.time_density,
        .re_offset        = ptrs_config.re_offset,
        .nof_ports        = 1,
    };

    // Calculate PT-RS pattern and convert it to an RE pattern.
    ptrs_pattern ptrs_reserved_pattern = get_ptrs_pattern(ptrs_pattern_config);

    re_pattern ptrs_reserved_re_pattern;
    ptrs_reserved_re_pattern.crb_mask = ptrs_reserved_pattern.rb_mask;
    ptrs_reserved_re_pattern.symbols  = ptrs_reserved_pattern.symbol_mask;
    ptrs_reserved_re_pattern.re_mask.set(ptrs_reserved_pattern.re_offset.front());

    reserved.merge(ptrs_reserved_re_pattern);
  }

  // Calculate the number of reserved resource elements.
  unsigned nof_reserved_re = reserved.get_inclusion_count(pdu.start_symbol_index, pdu.nof_symbols, crb_mask);

  // Subtract the number of reserved RE from the number of allocated RE.
  ocudu_assert(nof_grid_re > nof_reserved_re,
               "The number of reserved RE ({}) exceeds the number of RE allocated in the transmission ({})",
               nof_grid_re,
               nof_reserved_re);
  return nof_grid_re - nof_reserved_re - nof_grid_dmrs;
}

/// Mask of precoding matrix columns, that is, of beams in the beam list.
using pdsch_beam_mask = bounded_bitset<precoding_constants::MAX_NOF_PORTS>;

/// \brief Gets the range of layers that a codeword is mapped onto.
///
/// The transmission carries \f$N_{CW} = \lceil \nu / 4 \rceil\f$ codewords. The first codeword takes
/// \f$\lfloor \nu / N_{CW} \rfloor\f$ layers and the second codeword takes the rest, as per TS38.211
/// Table 7.3.1.3-1, where:
/// - \f$\nu\f$ is the number of transmission layers; and
/// - \f$N_{CW}\f$ is the number of codewords.
///
/// \param[in] nof_layers Number of transmission layers.
/// \param[in] i_cw       Codeword index.
/// \return The range of layer indices of the codeword.
/// \remark An assertion is triggered if the codeword index is not lower than the number of codewords.
inline interval<unsigned> pdsch_get_codeword_layers(unsigned nof_layers, unsigned i_cw)
{
  unsigned nof_codewords = divide_ceil(nof_layers, pdsch_constants::MAX_NOF_LAYERS_PER_CODEWORD);
  ocudu_assert(i_cw < nof_codewords,
               "The codeword index (i.e., {}) must be lower than the number of codewords (i.e., {}) for {} layers.",
               i_cw,
               nof_codewords,
               nof_layers);

  unsigned nof_layers_cw0 = nof_layers / nof_codewords;
  if (i_cw == 0) {
    return {0, nof_layers_cw0};
  }
  return {nof_layers_cw0, nof_layers};
}

/// \brief Gets the beams that carry a codeword.
///
/// A beam carries the codeword if its precoding matrix column has a non-zero coefficient in any of the codeword layers,
/// in any PRG.
///
/// \param[in] precoding Precoding and beamforming configuration of the transmission.
/// \param[in] i_cw      Codeword index.
/// \return The mask of precoding matrix columns that carry the codeword.
inline pdsch_beam_mask pdsch_get_codeword_beams(const precoding_beamforming_configuration& precoding, unsigned i_cw)
{
  interval<unsigned> layers    = pdsch_get_codeword_layers(precoding.get_nof_layers(), i_cw);
  unsigned           nof_beams = precoding.get_nof_beams();
  unsigned           nof_prg   = precoding.get_nof_prg();

  pdsch_beam_mask beams(nof_beams);
  for (unsigned i_beam = 0; i_beam != nof_beams; ++i_beam) {
    for (unsigned i_prg = 0; (i_prg != nof_prg) && !beams.test(i_beam); ++i_prg) {
      const precoding_weight_matrix& mimo = precoding.get_prg(i_prg).mimo;
      for (unsigned i_layer = layers.start(), i_layer_end = layers.stop(); i_layer != i_layer_end; ++i_layer) {
        if (mimo.get_coefficient(i_layer, i_beam) != cf_t()) {
          beams.set(i_beam);
          break;
        }
      }
    }
  }

  return beams;
}

/// \brief Determines whether the codewords of a transmission share resource grid ports.
///
/// \param[in] precoding     Precoding and beamforming configuration of the transmission.
/// \param[in] nof_codewords Number of codewords of the transmission.
/// \return \c true if a resource grid port carries layers of both codewords, \c false otherwise.
/// \remark Each beam of a PRG must select a different resource grid port, as the PDSCH validator requires.
inline bool pdsch_codewords_overlap(const precoding_beamforming_configuration& precoding, unsigned nof_codewords)
{
  if (nof_codewords < 2) {
    return false;
  }

  pdsch_beam_mask beams_cw0 = pdsch_get_codeword_beams(precoding, 0);
  pdsch_beam_mask beams_cw1 = pdsch_get_codeword_beams(precoding, 1);

  return (beams_cw0 & beams_cw1).any();
}

/// \brief Extracts the precoding and beamforming configuration of a codeword.
///
/// The codewords split the transmission layers as described in TS38.211 Table 7.3.1.3-1. The codeword configuration
/// keeps the rows of the codeword layers and the columns of the beams that carry the codeword, as given by
/// \ref pdsch_get_codeword_beams. For a single codeword, the configuration is returned unchanged.
///
/// \param[in] precoding     Precoding and beamforming configuration of the transmission.
/// \param[in] nof_codewords Number of codewords of the transmission.
/// \param[in] i_cw          Codeword index.
/// \return The precoding and beamforming configuration of the given codeword.
/// \remark An assertion is triggered if the codewords share resource grid ports.
/// \remark An assertion is triggered if no beam carries the codeword.
inline precoding_beamforming_configuration
pdsch_extract_codeword_precoding(const precoding_beamforming_configuration& precoding,
                                 unsigned                                   nof_codewords,
                                 unsigned                                   i_cw)
{
  if (nof_codewords < 2) {
    return precoding;
  }

  ocudu_assert(!pdsch_codewords_overlap(precoding, nof_codewords),
               "The codewords share resource grid ports, the codeword precoding cannot be extracted.");

  interval<unsigned> layers       = pdsch_get_codeword_layers(precoding.get_nof_layers(), i_cw);
  pdsch_beam_mask    beams        = pdsch_get_codeword_beams(precoding, i_cw);
  unsigned           nof_beams_cw = beams.count();
  ocudu_assert(nof_beams_cw != 0, "No beam carries codeword {}.", i_cw);

  precoding_beamforming_configuration result(
      layers.length(), nof_beams_cw, precoding.get_nof_prg(), precoding.get_prg_size());

  for (unsigned i_prg = 0, i_prg_end = precoding.get_nof_prg(); i_prg != i_prg_end; ++i_prg) {
    const precoding_beamforming_composite& prg_composite = precoding.get_prg(i_prg);

    precoding_weight_matrix mimo(layers.length(), nof_beams_cw);
    precoding_beam_list     beam_list;
    beams.for_each(0, beams.size(), [&](unsigned i_beam) {
      unsigned i_beam_cw = beam_list.size();
      for (unsigned i_layer = layers.start(), i_layer_end = layers.stop(); i_layer != i_layer_end; ++i_layer) {
        mimo.set_coefficient(prg_composite.mimo.get_coefficient(i_layer, i_beam), i_layer - layers.start(), i_beam_cw);
      }
      beam_list.push_back(prg_composite.beams[i_beam]);
    });

    result.set_prg({mimo, beam_list}, i_prg);
  }

  return result;
}

/// \brief Scales the precoding weights of the layers of each codeword by the scaling factor of that codeword.
///
/// For every PRG, the precoding weight of each layer \f$l\f$ of codeword \f$c\f$ and beam \f$p\f$ becomes
/// \f$s_c \cdot w(l, p)\f$, where:
/// - \f$w(l, p)\f$ is the precoding weight of layer \f$l\f$ and beam \f$p\f$;
/// - \f$s_c\f$ is the scaling factor of codeword \f$c\f$; and
/// - the layers of each codeword are given by \ref pdsch_get_codeword_layers.
///
/// \param[in,out] precoding Precoding and beamforming configuration of the transmission.
/// \param[in]     scaling   Scaling factor \f$s_c\f$ of each codeword \f$c\f$.
/// \remark An assertion is triggered if the number of scaling factors does not correspond to the number of layers, as
/// per TS38.211 Table 7.3.1.3-1.
inline void pdsch_scale_codeword_layers(precoding_beamforming_configuration& precoding, span<const float> scaling)
{
  unsigned nof_layers    = precoding.get_nof_layers();
  unsigned nof_beams     = precoding.get_nof_beams();
  unsigned nof_codewords = scaling.size();
  ocudu_assert(nof_codewords == divide_ceil(nof_layers, pdsch_constants::MAX_NOF_LAYERS_PER_CODEWORD),
               "The number of scaling factors (i.e., {}) does not correspond to the number of layers (i.e., {}).",
               nof_codewords,
               nof_layers);

  // The first codeword takes the layers below this index and the second codeword, if any, takes the rest.
  unsigned nof_layers_cw0 = pdsch_get_codeword_layers(nof_layers, 0).stop();

  for (unsigned i_prg = 0, i_prg_end = precoding.get_nof_prg(); i_prg != i_prg_end; ++i_prg) {
    precoding_beamforming_composite prg_composite = precoding.get_prg(i_prg);
    for (unsigned i_layer = 0; i_layer != nof_layers; ++i_layer) {
      // Scaling of the codeword that the layer belongs to.
      float layer_scaling = (i_layer < nof_layers_cw0) ? scaling[0] : scaling[1];
      for (unsigned i_beam = 0; i_beam != nof_beams; ++i_beam) {
        prg_composite.mimo.set_coefficient(
            prg_composite.mimo.get_coefficient(i_layer, i_beam) * layer_scaling, i_layer, i_beam);
      }
    }
    precoding.set_prg(prg_composite, i_prg);
  }
}

/// \brief Maps the codeblocks of a codeword onto the PDSCH resource elements.
///
/// Each codeblock spans a contiguous range of resource elements. The first \f$C_s = C - (N_{RE} \bmod C)\f$
/// codeblocks span \f$\lfloor N_{RE} / C \rfloor\f$ resource elements and the rest span
/// \f$\lceil N_{RE} / C \rceil\f$, as per TS38.212 Section 5.4.2.1, where:
/// - \f$N_{RE} = G / (N_L Q_m)\f$ is the codeword length in resource elements;
/// - \f$G\f$ is the codeword length in bits;
/// - \f$N_L\f$ is the number of layers of the codeword;
/// - \f$Q_m\f$ is the modulation order;
/// - \f$C\f$ is the number of codeblocks; and
/// - \f$C_s\f$ is the number of short codeblocks.
class pdsch_codeblock_re_map
{
public:
  /// Creates an empty map.
  pdsch_codeblock_re_map() = default;

  /// \brief Creates the map of a codeword.
  /// \param[in] nof_re_     Codeword length in resource elements, \f$N_{RE}\f$.
  /// \param[in] nof_layers_ Number of layers of the codeword, \f$N_L\f$.
  /// \param[in] nof_cb_     Number of codeblocks of the codeword, \f$C\f$.
  /// \remark An assertion is triggered if the codeword length in resource elements is lower than the number of
  /// codeblocks.
  pdsch_codeblock_re_map(unsigned nof_re_, unsigned nof_layers_, unsigned nof_cb_) :
    nof_re(nof_re_),
    nof_layers(nof_layers_),
    nof_cb(nof_cb_),
    nof_short_cb(nof_cb_ - (nof_re_ % nof_cb_)),
    short_cb_length(nof_re_ / nof_cb_),
    long_cb_length(divide_ceil(nof_re_, nof_cb_))
  {
    ocudu_assert(short_cb_length > 0,
                 "The number of resource elements (i.e., {}) is lower than the number of codeblocks (i.e., {}).",
                 nof_re,
                 nof_cb);
  }

  /// Gets the number of codeblocks.
  unsigned get_nof_codeblocks() const { return nof_cb; }

  /// Gets the index of the first resource element of a codeblock. A codeblock index equal to the number of codeblocks
  /// gives the number of resource elements.
  unsigned get_offset(unsigned i_cb) const
  {
    if (i_cb < nof_short_cb) {
      return i_cb * short_cb_length;
    }
    return nof_short_cb * short_cb_length + (i_cb - nof_short_cb) * long_cb_length;
  }

  /// Gets the range of resource elements that a batch delivers.
  interval<unsigned> get_re_range(const pdsch_block_processor::batch_configuration& batch_config) const
  {
    unsigned re_start = get_offset(batch_config.first_cb) + batch_config.nof_discarded_modulation_symbols / nof_layers;
    return {re_start, re_start + batch_config.nof_modulation_symbols / nof_layers};
  }

  /// Gets the index of the codeblock that carries a resource element.
  unsigned get_codeblock(unsigned i_re) const
  {
    unsigned short_cb_re = nof_short_cb * short_cb_length;
    if (i_re < short_cb_re) {
      return i_re / short_cb_length;
    }
    return nof_short_cb + (i_re - short_cb_re) / long_cb_length;
  }

  /// \brief Gets the batch configuration of a batch of whole codeblocks.
  /// \remark An assertion is triggered if the batch is empty or exceeds the number of codeblocks.
  pdsch_block_processor::batch_configuration get_batch_configuration(unsigned first_cb, unsigned nof_cb_batch) const
  {
    ocudu_assert((nof_cb_batch > 0) && (first_cb + nof_cb_batch <= nof_cb),
                 "The codeblock batch [{}, {}) is empty or exceeds the number of codeblocks (i.e., {}).",
                 first_cb,
                 first_cb + nof_cb_batch,
                 nof_cb);
    return {.first_cb                         = first_cb,
            .nof_cb                           = nof_cb_batch,
            .nof_discarded_modulation_symbols = 0,
            .nof_modulation_symbols = (get_offset(first_cb + nof_cb_batch) - get_offset(first_cb)) * nof_layers};
  }

  /// \brief Gets the batch configuration of the codeblocks that carry a range of resource elements.
  /// \remark An assertion is triggered if the range is empty or exceeds the number of resource elements.
  pdsch_block_processor::batch_configuration get_batch_configuration(interval<unsigned> re_range) const
  {
    ocudu_assert(!re_range.empty() && (re_range.stop() <= nof_re),
                 "The resource element range {} is empty or exceeds the number of resource elements (i.e., {}).",
                 re_range,
                 nof_re);
    unsigned first_cb = get_codeblock(re_range.start());
    unsigned last_cb  = get_codeblock(re_range.stop() - 1);
    return {.first_cb                         = first_cb,
            .nof_cb                           = last_cb - first_cb + 1,
            .nof_discarded_modulation_symbols = (re_range.start() - get_offset(first_cb)) * nof_layers,
            .nof_modulation_symbols           = re_range.length() * nof_layers};
  }

private:
  /// Number of resource elements of the transmission.
  unsigned nof_re = 0;
  /// Number of layers of the codeword.
  unsigned nof_layers = 0;
  /// Number of codeblocks.
  unsigned nof_cb = 0;
  /// Number of codeblocks with the short length.
  unsigned nof_short_cb = 0;
  /// Number of resource elements of a short codeblock.
  unsigned short_cb_length = 0;
  /// Number of resource elements of a long codeblock.
  unsigned long_cb_length = 0;
};

} // namespace ocudu

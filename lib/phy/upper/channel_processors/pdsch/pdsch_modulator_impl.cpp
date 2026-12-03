// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "pdsch_modulator_impl.h"
#include "pdsch_codeword_interleaver.h"
#include "pdsch_processor_helpers.h"
#include "ocudu/adt/format.h"
#include "ocudu/phy/support/resource_grid_mapper.h"
#include "ocudu/phy/upper/dmrs_mapping.h"
#include "ocudu/ran/precoding/precoding_weight_matrix_formatters.h"

using namespace ocudu;

const bit_buffer& pdsch_modulator_impl::scramble(const bit_buffer& b, unsigned q, const config_t& config)
{
  temp_b_hat.resize(b.size());

  // Calculate initial scrambling state.
  unsigned c_init = (static_cast<unsigned>(config.rnti) << 15U) + (q << 14U) + config.n_id;

  // Initialize scrambling sequence.
  scrambler->init(c_init);

  // Apply scrambling sequence.
  scrambler->apply_xor(temp_b_hat, b);

  return temp_b_hat;
}

float pdsch_modulator_impl::modulate(span<ci8_t> d_pdsch, const bit_buffer& b_hat, modulation_scheme modulation)
{
  // Actual modulate.
  return modulator->modulate(d_pdsch, b_hat, modulation);
}

void pdsch_modulator_impl::map(resource_grid_writer&                      grid,
                               resource_grid_mapper::symbol_buffer&       buffer,
                               const precoding_beamforming_configuration& precoding,
                               const config_t&                            config)
{
  ocudu_assert(config.time_alloc.stop() <= MAX_NSYMB_PER_SLOT,
               "The time allocation of the transmission {} exceeds the slot boundary.",
               config.time_alloc);

  // PDSCH OFDM symbol mask.
  symbol_slot_mask symbols;
  symbols.fill(config.time_alloc.start(), config.time_alloc.stop());

  // Reserved REs, including DM-RS and CSI-RS.
  re_pattern_list reserved(config.reserved);

  // Get DM-RS RE pattern.
  re_pattern dmrs_pattern = get_dmrs_pattern(config.dmrs_type,
                                             config.bwp.start(),
                                             config.bwp.length(),
                                             config.nof_cdm_groups_without_data,
                                             config.dmrs_symb_pos);

  // Merge DM-RS RE pattern into the reserved RE patterns.
  reserved.merge(dmrs_pattern);

  // Prepare resource grid mapper allocation.
  resource_grid_mapper::allocation_configuration allocation = {
      .bwp = config.bwp, .freq_alloc = config.freq_allocation, .time_alloc = config.time_alloc};

  // Map into the resource grid.
  mapper->map(grid, buffer, allocation, reserved, precoding);
}

void pdsch_modulator_impl::modulate(resource_grid_writer&            grid,
                                    span<const bit_buffer>           codewords,
                                    const pdsch_modulator::config_t& config)
{
  // Number of modulated codewords.
  unsigned nof_codewords = codewords.size();

  // Ensure that if the second codeword is being mapped, the modulation is provided.
  ocudu_assert((nof_codewords == 1) || (config.modulation2.has_value()),
               "Missing second codeword modulation in a two-codeword modulation.");

  // Codewords that share resource grid ports are mapped together with the precoding of the whole transmission.
  bool overlapped = pdsch_codewords_overlap(config.precoding_and_beamforming.get(), nof_codewords);

  // Modulated symbols and scaling of each codeword, kept until mapping when the codewords overlap.
  std::array<span<const ci8_t>, pdsch_constants::MAX_NOF_CODEWORDS> cw_symbols;
  std::array<float, pdsch_constants::MAX_NOF_CODEWORDS>             cw_scaling;
  span<ci8_t>                                                       free_symbols = temp_pdsch_symbols;

  for (unsigned i_cw = 0; i_cw != nof_codewords; ++i_cw) {
    modulation_scheme mod = (i_cw == 0) ? config.modulation1 : *config.modulation2;
    unsigned          Qm  = get_bits_per_symbol(mod);

    // Calculate number of REs.
    unsigned nof_bits = codewords[i_cw].size();
    unsigned nof_re   = nof_bits / Qm;

    // Scramble.
    const bit_buffer& b_hat = scramble(codewords[i_cw], i_cw, config);

    // View over the PDSCH symbols buffer.
    span<ci8_t> pdsch_symbols = free_symbols.first(nof_re);
    free_symbols              = free_symbols.last(free_symbols.size() - nof_re);

    // Modulate codeword.
    float scaling = modulate(pdsch_symbols, b_hat, mod);

    // Apply scaling.
    if (std::isnormal(config.scaling)) {
      scaling *= config.scaling;
    }

    cw_symbols[i_cw] = pdsch_symbols;
    cw_scaling[i_cw] = scaling;

    // Overlapped codewords are mapped together after modulating all of them.
    if (overlapped) {
      continue;
    }

    // Extract the precoding and beamforming of the codeword.
    precoding_beamforming_configuration precoding =
        pdsch_extract_codeword_precoding(config.precoding_and_beamforming, nof_codewords, i_cw);
    precoding *= scaling;

    // Map resource elements.
    resource_grid_mapper::symbol_buffer_adapter buffer(pdsch_symbols);
    map(grid, buffer, precoding, config);
  }

  if (!overlapped) {
    return;
  }

  precoding_beamforming_configuration precoding = config.precoding_and_beamforming.get();
  pdsch_scale_codeword_layers(precoding, span<const float>(cw_scaling).first(nof_codewords));

  unsigned nof_layers     = precoding.get_nof_layers();
  unsigned nof_layers_cw0 = pdsch_get_codeword_layers(nof_layers, 0).length();
  unsigned nof_layers_cw1 = pdsch_get_codeword_layers(nof_layers, 1).length();

  resource_grid_mapper::symbol_buffer_adapter buffer_cw0(cw_symbols[0]);
  resource_grid_mapper::symbol_buffer_adapter buffer_cw1(cw_symbols[1]);
  pdsch_codeword_interleaver                  interleaver(buffer_cw0, nof_layers_cw0, buffer_cw1, nof_layers_cw1);
  map(grid, interleaver, precoding, config);
}

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "pdsch_block_processor_impl.h"
#include "pdsch_processor_helpers.h"
#include "ocudu/adt/format.h"

using namespace ocudu;

resource_grid_mapper::symbol_buffer&
pdsch_block_processor_impl::configure_new_transmission(span<const uint8_t>          data,
                                                       unsigned                     i_cw,
                                                       const configuration&         config,
                                                       const ldpc_segmenter_buffer& segment_buffer_,
                                                       const batch_configuration&   batch_config)
{
  // Save the segmenter.
  segment_buffer = &segment_buffer_;

  ocudu_assert(batch_config.first_cb + batch_config.nof_cb <= segment_buffer->get_nof_codeblocks(),
               "The codeblock batch [{}, {}) exceeds the number of codeblocks (i.e., {}).",
               batch_config.first_cb,
               batch_config.first_cb + batch_config.nof_cb,
               segment_buffer->get_nof_codeblocks());
  ocudu_assert(batch_config.nof_discarded_modulation_symbols <
                   segment_buffer->get_rm_length(batch_config.first_cb) / get_bits_per_symbol(config.modulation),
               "The discarded modulation symbols (i.e., {}) cover the whole first codeblock (i.e., {}).",
               batch_config.nof_discarded_modulation_symbols,
               segment_buffer->get_rm_length(batch_config.first_cb) / get_bits_per_symbol(config.modulation));

  // Initialize the scrambling state.
  scrambler->init((static_cast<unsigned>(config.rnti) << 15U) + (i_cw << 14U) + config.n_id);

  // Advance the scrambling sequence to the specific offset of the starting CB.
  scrambler->advance(segment_buffer->get_cb_metadata(batch_config.first_cb).cb_specific.cw_offset);

  // Select the codeword-specific parameters.
  modulation = config.modulation;
  cb_size    = segment_buffer->get_segment_length();

  // Discard the symbols that a previous transmission left unread.
  codeblock_symbols = {};

  // Initialize the codeblock counter and the pending modulation symbol counters.
  next_i_cb                            = batch_config.first_cb;
  pending_discarded_modulation_symbols = batch_config.nof_discarded_modulation_symbols;
  pending_modulation_symbols           = batch_config.nof_modulation_symbols;

  // Save the pointer to the input data.
  transport_block = data;

  return *this;
}

void pdsch_block_processor_impl::new_codeblock()
{
  // Prepare codeblock data.
  static_bit_buffer<ldpc::MAX_CODEBLOCK_SIZE> cb_data(cb_size.value());

  // Retrieve segment description.
  const codeblock_metadata cb_metadata = segment_buffer->get_cb_metadata(next_i_cb);

  // Rate Matching output length.
  unsigned rm_length = segment_buffer->get_rm_length(next_i_cb);

  // Number of symbols.
  unsigned nof_symbols = rm_length / get_bits_per_symbol(modulation);

  // Copy codeblock data, including TB and/or CB CRC if applicable, as well as filler and zero padding bits.
  segment_buffer->read_codeblock(cb_data, transport_block, next_i_cb);

  // Encode the segment into a codeblock.
  ldpc_encoder::configuration encoder_config = {
      .base_graph   = cb_metadata.tb_common.base_graph,
      .lifting_size = cb_metadata.tb_common.lifting_size,
      .Nref         = cb_metadata.tb_common.Nref,
  };
  const ldpc_encoder_buffer& rm_buffer = encoder->encode(cb_data, encoder_config);

  // Rate match the codeblock.
  static_bit_buffer<ldpc::MAX_CODEBLOCK_RM_SIZE> temp_codeblock(rm_length);
  rate_matcher->rate_match(temp_codeblock, rm_buffer, cb_metadata);

  // Apply scrambling sequence in-place.
  scrambler->apply_xor(temp_codeblock, temp_codeblock);

  // Apply modulation.
  span<ci8_t> cb_symbols = span<ci8_t>(temp_codeblock_symbols).first(nof_symbols);
  modulator->modulate(cb_symbols, temp_codeblock, modulation);

  // Drop the discarded symbols of the first codeblock and the symbols beyond the batch.
  unsigned nof_delivered_symbols =
      std::min(nof_symbols - pending_discarded_modulation_symbols, pending_modulation_symbols);
  codeblock_symbols = cb_symbols.subspan(pending_discarded_modulation_symbols, nof_delivered_symbols);
  pending_discarded_modulation_symbols = 0;

  // Increment codeblock counter.
  ++next_i_cb;
}

span<const ci8_t> pdsch_block_processor_impl::pop_symbols(unsigned block_size)
{
  // Process a new codeblock if the buffer with codeblock symbols is empty.
  if (codeblock_symbols.empty()) {
    new_codeblock();
  }

  ocudu_assert(block_size <= codeblock_symbols.size(),
               "The block size (i.e., {}) exceeds the number of available symbols (i.e., {}).",
               block_size,
               codeblock_symbols.size());

  // Select view of the current block.
  span<ci8_t> symbols = codeblock_symbols.first(block_size);

  // Advance read pointer.
  codeblock_symbols = codeblock_symbols.last(codeblock_symbols.size() - block_size);
  pending_modulation_symbols -= block_size;

  return symbols;
}

unsigned pdsch_block_processor_impl::get_max_block_size() const
{
  if (!codeblock_symbols.empty()) {
    return codeblock_symbols.size();
  }

  if (pending_modulation_symbols == 0) {
    return 0;
  }

  unsigned rm_length       = segment_buffer->get_rm_length(next_i_cb);
  unsigned bits_per_symbol = get_bits_per_symbol(modulation);
  return std::min(rm_length / bits_per_symbol - pending_discarded_modulation_symbols, pending_modulation_symbols);
}

bool pdsch_block_processor_impl::empty() const
{
  return pending_modulation_symbols == 0;
}

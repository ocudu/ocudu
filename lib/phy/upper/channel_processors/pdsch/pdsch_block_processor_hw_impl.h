// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/hal/phy/upper/channel_processors/hw_accelerator_pdsch_enc.h"
#include "ocudu/phy/support/resource_grid_mapper.h"
#include "ocudu/phy/upper/channel_coding/ldpc/ldpc_segmenter_buffer.h"
#include "ocudu/phy/upper/channel_coding/ldpc/ldpc_segmenter_tx.h"
#include "ocudu/phy/upper/channel_modulation/modulation_mapper.h"
#include "ocudu/phy/upper/channel_processors/pdsch/pdsch_block_processor.h"
#include "ocudu/phy/upper/channel_processors/pdsch/pdsch_processor.h"
#include "ocudu/phy/upper/sequence_generators/pseudo_random_generator.h"
#include "ocudu/ran/pdsch/pdsch_constants.h"

namespace ocudu {

/// \brief Hardware-accelerated PDSCH block processor.
///
/// Contains the required dependencies to process batches of PDSCH codeblocks
/// using a hardware accelerator, with low memory footprint and parameterizable
/// parallelization.
///
/// For each codeblock in the batch, the processing consists of:
/// 1. Extracts the codeblock information bits from the transport block;
/// 2. Appends transport block CRC (if applicable);
/// 3. Appends zero padding;
/// 4. Appends codeblock CRC (if applicable);
/// 5. Appends filler bits as zeros;
/// 6. Applies LDPC encode;
/// 7. Applies LDPC rate matching;
/// 8. Applies scrambling; and
/// 9. Maps bits into modulation symbols onto the resource grid.
class pdsch_block_processor_hw_impl : public pdsch_block_processor, private resource_grid_mapper::symbol_buffer
{
public:
  pdsch_block_processor_hw_impl(std::unique_ptr<hal::hw_accelerator_pdsch_enc> encoder_,
                                std::unique_ptr<pseudo_random_generator>       scrambler_,
                                std::unique_ptr<modulation_mapper>             modulator_) :
    encoder(std::move(encoder_)), scrambler(std::move(scrambler_)), modulator(std::move(modulator_))
  {
    ocudu_assert(encoder, "Invalid LDPC encoder.");
    ocudu_assert(scrambler, "Invalid LDPC scrambler.");
    ocudu_assert(modulator, "Invalid modulator.");
  }

  // See the pdsch_block_processor interface for documentation.
  resource_grid_mapper::symbol_buffer& configure_new_transmission(span<const uint8_t>          data,
                                                                  unsigned                     i_cw,
                                                                  const configuration&         config,
                                                                  const ldpc_segmenter_buffer& segment_buffer_,
                                                                  const batch_configuration&   batch_config) override;

  // See the resource_grid_mapper::symbol_buffer interface for documentation.
  unsigned get_max_block_size() const override;

  // See the resource_grid_mapper::symbol_buffer interface for documentation.
  bool empty() const override;

  // See the resource_grid_mapper::symbol_buffer interface for documentation.
  span<const ci8_t> pop_symbols(unsigned block_size) override;

  /// \brief Configures the encoding parameters as required by the hardware-accelerated PDSCH encoder function.
  /// \param[out] hw_cfg        Hardware-accelerated PDSCH encoder configuration parameters.
  /// \param[in]  descr_seg     Structure with both the CB data and related encoding parameters.
  /// \param[in]  cb_index      Index of the CB (within the TB).
  void set_hw_enc_configuration(hal::hw_pdsch_encoder_configuration& hw_cfg,
                                const codeblock_metadata&            cb_metadata,
                                unsigned                             cb_index);

private:
  /// Pointer to a hardware-accelerated PDSCH encoder.
  std::unique_ptr<hal::hw_accelerator_pdsch_enc> encoder;
  /// Pointer to scrambling pseudo-random generator.
  std::unique_ptr<pseudo_random_generator> scrambler;
  /// Pointer to modulation mapper.
  std::unique_ptr<modulation_mapper> modulator;
  /// Pointer to an LDPC segmenter output buffer interface.
  const ldpc_segmenter_buffer* segment_buffer;
  /// \brief Temporary codeblock message.
  ///
  /// It contains codeblock information bits, codeblock CRC (if applicable) and filler bits.
  static_bit_buffer<ldpc::MAX_CODEBLOCK_SIZE> cb_data;
  /// Temporary packed bits.
  static_bit_buffer<ldpc::MAX_CODEBLOCK_RM_SIZE> temp_codeblock;
  /// Current transmission modulation.
  modulation_scheme modulation;
  /// Current enqueueing codeblock index.
  unsigned next_i_cb_enq = 0;
  /// Current dequeueing codeblock index.
  unsigned next_i_cb_deq = 0;
  /// Start codeblock index.
  unsigned start_i_cb = 0;
  /// Index of the last codeblock that carries delivered modulation symbols.
  unsigned last_i_cb = 0;
  /// Number of modulation symbols to discard from the first codeblock.
  unsigned pending_discarded_modulation_symbols = 0;
  /// \brief Number of modulation symbols of the batch not delivered yet.
  ///
  /// It counts the symbols left in \ref codeblock_symbols and the symbols of the batched codeblocks not processed yet.
  /// It marks the end of the batch, which can be in the middle of a codeblock:
  /// - the view of the last codeblock is limited to this number of symbols; and
  /// - the processor is empty when it reaches zero.
  unsigned pending_modulation_symbols = 0;
  /// Controls the enqueueing to the hardware accelerator.
  bool enqueue;
  /// Controls the dequeueing to the hardware accelerator.
  bool dequeue;
  /// Number of CBs consecutively dequeued from the hardware accelerator.
  unsigned nof_dequeued = 0;

  /// Temporary storage of codeblock symbols.
  std::array<ci8_t, ldpc::MAX_CODEBLOCK_RM_SIZE> temp_codeblock_symbols;
  /// Current view of the codeblock modulated symbols.
  span<ci8_t> codeblock_symbols;
  /// Codeblock size. It includes information, CRC, and filler bits.
  units::bits cb_size;
  /// Local pointer to the input data.
  span<const uint8_t> transport_block;

  /// Enqueues a batch of codeblocks into the hardware-accelerated PDSCH encoder.
  void enqueue_codeblocks();

  /// Dequeues one codeblock from the hardware-accelerated PDSCH encoder and writes the new data in \ref
  /// temp_codeblock_symbols.
  bool dequeue_codeblock(bool force_dequeue);
};

} // namespace ocudu

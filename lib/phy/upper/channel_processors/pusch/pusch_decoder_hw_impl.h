// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// \brief Generic hardware-accelerated PUSCH decoder functions declaration.

#pragma once

#include "ocudu/adt/mutexed_mpsc_queue.h"
#include "ocudu/hal/hw_accelerator.h"
#include "ocudu/hal/phy/upper/channel_processors/pusch/hw_accelerator_pusch_dec.h"
#include "ocudu/ocudulog/ocudulog.h"
#include "ocudu/phy/upper/channel_coding/crc_calculator.h"
#include "ocudu/phy/upper/channel_coding/ldpc/ldpc_segmenter_rx.h"
#include "ocudu/phy/upper/channel_processors/pusch/pusch_decoder.h"
#include "ocudu/phy/upper/channel_processors/pusch/pusch_decoder_buffer.h"
#include "ocudu/phy/upper/codeblock_metadata.h"
#include "ocudu/phy/upper/rx_buffer_decoder_callback.h"
#include "ocudu/phy/upper/unique_rx_buffer.h"
#include "ocudu/ran/pdsch/pdsch_constants.h"
#include "ocudu/support/executors/task_executor.h"
#include "ocudu/support/memory_pool/bounded_object_pool.h"

namespace ocudu {

/// Maximum accepted transport block size.
constexpr unsigned MAX_TBS = 1277992;

/// \brief Number of bits in the long CRC.
///
/// A CRC of this length is used either for TB CRCs, when the TB is longer than
/// MAX_BITS_CRC16, or as a codeblock CRC, when the TB consists of multiple codeblocks.
constexpr unsigned LONG_CRC_LENGTH = 24;

/// Generic hardware-accelerated implementation of the PUSCH decoder.
class pusch_decoder_hw_impl : public pusch_decoder, private pusch_decoder_buffer, private rx_buffer_decoder_callback
{
public:
  /// Code block decoder pool type.
  using hw_decoder_pool = bounded_unique_object_pool<hal::hw_accelerator_pusch_dec>;

  /// CRC calculators used in shared channels.
  struct sch_crc {
    /// For short TB checksums.
    std::unique_ptr<crc_calculator> crc16;
    /// For long TB checksums.
    std::unique_ptr<crc_calculator> crc24A;
    /// For segment-specific checksums.
    std::unique_ptr<crc_calculator> crc24B;
  };

  /// \brief PUSCH decoder constructor.
  ///
  /// Sets up the internal components, namely LDPC segmenter, all the CRC calculators and the hardware accelerator.
  ///
  /// \param[in] seg           Pointer to an LDPC segmenter object.
  /// \param[in] crcs          Structure with pointers to three CRC calculator objects, with generator polynomials of
  ///                          type \c CRC16, \c CRC24A and \c CRC24B.
  /// \param[in] decoder_pool_ Hardware decoder pool.
  /// \param[in] executor_     Optional asynchronous processing task executor. Set to \c nullptr for synchronous
  /// operation.
  pusch_decoder_hw_impl(std::unique_ptr<ldpc_segmenter_rx> seg,
                        sch_crc&                           c,
                        std::shared_ptr<hw_decoder_pool>   decoder_pool_,
                        task_executor*                     executor_) :
    logger(ocudulog::fetch_basic_logger("PHY")),
    segmenter(std::move(seg)),
    crc_set({std::move(c.crc16), std::move(c.crc24A), std::move(c.crc24B)}),
    decoder_pool(std::move(decoder_pool_)),
    executor(executor_),
    softbits_buffer(pdsch_constants::CODEWORD_MAX_SIZE.value()),
    cb_stats(MAX_NOF_SEGMENTS)
  {
    ocudu_assert(segmenter, "Invalid LDPC segmenter factory.");
    ocudu_assert(crc_set.crc16, "Invalid CRC16 calculator.");
    ocudu_assert(crc_set.crc24A, "Invalid CRC24A calculator.");
    ocudu_assert(crc_set.crc24B, "Invalid CRC24B calculator.");
    ocudu_assert(crc_set.crc16->get_generator_poly() == crc_generator_poly::CRC16,
                 "Not a CRC generator of type CRC16.");
    ocudu_assert(crc_set.crc24A->get_generator_poly() == crc_generator_poly::CRC24A,
                 "Not a CRC generator of type CRC24A.");
    ocudu_assert(crc_set.crc24B->get_generator_poly() == crc_generator_poly::CRC24B,
                 "Not a CRC generator of type CRC24B.");
    ocudu_assert(decoder_pool, "Invalid hardware-accelerated PUSCH decoder pool.");
    absolute_cb_ids.resize(MAX_NOF_SEGMENTS);
  }

  // See interface for the documentation.
  pusch_decoder_buffer& new_data(span<uint8_t>           transport_block,
                                 unique_rx_buffer        softbuffer,
                                 pusch_decoder_notifier& notifier,
                                 const configuration&    cfg) override;

  // See interface for the documentation.
  void set_nof_softbits(units::bits nof_softbits) override
  {
    // Not implemented.
  }

private:
  ocudulog::basic_logger& logger;
  /// Pointer to an LDPC segmenter.
  std::unique_ptr<ldpc_segmenter_rx> segmenter;
  /// \brief Pointer to a CRC calculator for TB-wise checksum.
  ///
  /// Only the CRC calculator with generator polynomial crc_generator_poly::CRC24A, used for long transport blocks, is
  /// needed. Indeed, if a transport block is short enough not to be segmented, the CRC is verified by the decoder.
  sch_crc crc_set;
  /// Hardware decoder pool. It provides a hardware decoder for each processing thread.
  std::shared_ptr<hw_decoder_pool> decoder_pool;
  /// Asynchronous task executor. Set it to \c nullptr for disabling the asynchronous operation.
  task_executor* executor = nullptr;
  /// Soft bit buffer.
  std::vector<log_likelihood_ratio> softbits_buffer;
  /// Counts the number of soft bits in the buffer.
  unsigned softbits_count;
  /// Current transport block.
  span<uint8_t> transport_block;
  /// Current soft bits buffer.
  unique_rx_buffer softbuffer;
  /// Current notifier.
  pusch_decoder_notifier* result_notifier = nullptr;
  /// Current PUSCH decoder configuration.
  pusch_decoder::configuration current_config;
  /// New data flag of the current transmission, read from the soft bits buffer when decoding starts.
  bool is_new_data = true;
  /// Set of unique IDs associated to the CBs in the soft-buffer and HARQ ACK context entries.
  static_vector<unsigned, MAX_NOF_SEGMENTS> absolute_cb_ids;
  /// Temporary buffer to store the rate-matched codeblocks (represented by LLRs) and their metadata.
  static_vector<described_rx_codeblock, MAX_NOF_SEGMENTS> codeblock_llrs = {};
  /// Temporary buffer to store the unpacked transport block (and, if applicable, its CRC).
  static_bit_buffer<MAX_TBS + LONG_CRC_LENGTH> tmp_tb_bits;
  /// Enqueues code block decoder statistics.
  concurrent_queue<unsigned, concurrent_queue_policy::locking_mpsc, concurrent_queue_wait_policy::sleep> cb_stats;

  // See interface for the documentation.
  span<log_likelihood_ratio> get_next_block_view(unsigned block_size) override;

  // See interface for the documentation.
  void on_new_softbits(span<const log_likelihood_ratio> softbits) override;

  // See interface for the documentation.
  void on_end_softbits() override;

  /// \brief Processes
  void run_asynch_hw_decoder();

  // See the rx_buffer_decoder_callback interface for the documentation.
  void codeblock_decode(unsigned codeblock_id) override;

  /// \brief Checks the results of a decoding operation for a certain code block.
  ///
  /// It combines the decoder statistics \c stats and updates the code block CRC flag.
  ///
  /// \param[in,out] cb_crcs  Set of CRC flags.
  /// \param[in,out] decoder  Hardware decoder used to process the codeblocks.
  /// \param[in]     cb_id    Index of the CB (within the TB).
  /// \param[in]     crc_type Type of the CB CRC.
  /// \param[in]     data     Decoded data.
  /// \return Results of the decoding operation (CRC and number of LDPC decoder iterations).
  void check_hw_results(span<bool>                     cb_crcs,
                        hal::hw_accelerator_pusch_dec& decoder,
                        unsigned                       cb_id,
                        hal::hw_dec_cb_crc_type        crc_type,
                        bit_buffer                     data);

  /// \brief Copies the decoded bits and notifies the end of the operation.
  /// \param[in,out] decoder Hardware decoder used to process the codeblocks.
  /// \param[in]     cb_crcs Set of CRC flags.
  void copy_tb_and_notify(hw_decoder_pool::ptr decoder, span<const bool> cb_crcs);

  /// \brief Sets the segmentation and decoding parameters required by the hardware-accelerated PUSCH decoder function.
  /// \param[in,out] decoder          Selected hardware decoder to configure.
  /// \param[in]     nof_segments     Number of segments in the transport block.
  /// \param[in]     rm_length        Length of the rate-matched codeblock in bits.
  /// \param[in]     lifting_size     Length of the circular buffer in bits, as described in TS38.212 Section 5.4.2.1.
  /// \param[in]     nof_segment_bits Number of information bits that is assigned to a segment.
  /// \param[in]     nof_filler_bits  Number of filler bits in a segment.
  /// \param[in]     crc_len          Length of the CB CRC in bits,
  /// \param[in]     crc_type         Type of the CB CRC.
  /// \param[in]     cb_index         Index of the CB (within the TB).
  void set_hw_dec_configuration(hal::hw_accelerator_pusch_dec& decoder,
                                unsigned                       nof_segments,
                                unsigned                       rm_length,
                                unsigned                       lifting_size,
                                unsigned                       nof_segment_bits,
                                unsigned                       nof_filler_bits,
                                unsigned                       crc_len,
                                hal::hw_dec_cb_crc_type        crc_type,
                                unsigned                       cb_index);
};

} // namespace ocudu

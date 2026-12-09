// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ldpc_decoder_impl.h"
#include "ldpc_luts_impl.h"
#include "ocudu/ocuduvec/binary.h"
#include "ocudu/ocuduvec/circ_shift.h"
#include "ocudu/ocuduvec/copy.h"
#include "ocudu/ocuduvec/zero.h"
#include "ocudu/support/math/math_utils.h"
#include "ocudu/support/ocudu_assert.h"

using namespace ocudu;
using namespace ocudu::ldpc;

/// Returns the number of LLRs up to and including the last non-zero one.
static unsigned get_nof_significant_llrs(span<const log_likelihood_ratio> llrs)
{
  static constexpr unsigned block_size = 64;

  unsigned nof_llrs = llrs.size();

  // Skip the blocks of zero LLRs at the end. A block is tested without an early exit, which compilers vectorize. Not
  // every compiler vectorizes an early exit loop such as a reverse std::find_if.
  while (nof_llrs >= block_size) {
    bool is_zero = true;
    for (log_likelihood_ratio llr : llrs.subspan(nof_llrs - block_size, block_size)) {
      is_zero &= (llr == 0);
    }
    if (!is_zero) {
      break;
    }
    nof_llrs -= block_size;
  }

  // Find the last non-zero LLR in the remaining block.
  while ((nof_llrs != 0) && (llrs[nof_llrs - 1] == 0)) {
    --nof_llrs;
  }

  return nof_llrs;
}

ldpc_decoder_impl::ldpc_decoder_impl(bool cfg_force_decoding, bool cfg_early_stop_syndrome, unsigned simd_size_byte_) :
  simd_size_byte(simd_size_byte_), force_decoding(cfg_force_decoding), early_stop_syndrome(cfg_early_stop_syndrome)
{
  ocudu_assert((scaling_factor > 0) && (scaling_factor < 1), "Scaling factor must be between 0 and 1, not included.");
  ocudu_assert(
      (simd_size_byte != 0) && (MAX_NODE_SIZE_BYTE % simd_size_byte == 0), "Invalid SIMD size {}.", simd_size_byte);
}

void ldpc_decoder_impl::init(const configuration& cfg)
{
  uint8_t  pos       = get_lifting_size_position(cfg.lifting_size);
  unsigned skip      = (cfg.base_graph == ldpc_base_graph_type::BG2) ? NOF_LIFTING_SIZES : 0;
  current_graph      = &graph_array[skip + pos];
  unsigned bg_N_full = current_graph->get_nof_BG_var_nodes_full();
  bg_N_short         = current_graph->get_nof_BG_var_nodes_short();
  bg_M               = current_graph->get_nof_BG_check_nodes();
  bg_K               = current_graph->get_nof_BG_info_nodes();
  bg_N_high_rate     = bg_K + 4;
  ocudu_assert(bg_K == bg_N_full - bg_M, "Invalid bg_K value '{}'", bg_K);
  lifting_size   = static_cast<uint16_t>(cfg.lifting_size);
  node_size_byte = divide_ceil(lifting_size, simd_size_byte) * simd_size_byte;

  max_iterations = cfg.max_iterations;
  ocudu_assert(max_iterations > 0, "Max iterations must be different to 0");

  unsigned nof_crc_bits = cfg.nof_crc_bits;
  ocudu_assert((nof_crc_bits == 16) || (nof_crc_bits == 24), "Invalid number of CRC bits.");

  nof_significant_bits = bg_K * lifting_size - cfg.nof_filler_bits;
}

std::optional<unsigned> ldpc_decoder_impl::decode(bit_buffer&                      output,
                                                  span<const log_likelihood_ratio> input,
                                                  crc_calculator*                  crc,
                                                  const configuration&             cfg)
{
  init(cfg);

  uint16_t message_length   = bg_K * lifting_size;
  uint16_t max_input_length = bg_N_short * lifting_size;
  ocudu_assert(output.size() == message_length,
               "The output size {} is not equal to the message length {}.",
               output.size(),
               message_length);
  ocudu_assert(input.size() <= max_input_length,
               "The input size {} exceeds the maximum message length {}.",
               input.size(),
               max_input_length);

  // The minimum input length is message_length + two times the lifting size.
  uint16_t min_input_length = message_length + 2 * lifting_size;
  ocudu_assert(input.size() >= min_input_length,
               "The input length {} does not reach minimum {}",
               input.size(),
               min_input_length);

  // Determine the input length, up to the last non-zero soft bit.
  unsigned input_size = get_nof_significant_llrs(input);

  // The input meaningful number of bits must contain the message length number of bits to successfully decode the
  // codeblock.
  if ((input_size < message_length) && !force_decoding) {
    // If the codeblock CRC check is external, set all bits to one (so that the CRC will fail).
    if (crc == nullptr) {
      output.one();
    }
    return std::nullopt;
  }

  // Ensure check-to-variable messages are not initialized.
  std::fill(is_check_to_var_initialized.begin(), is_check_to_var_initialized.end(), false);

  load_soft_bits(input, input_size);

  // The minimum codeblock length is message_length + four times the lifting size
  // (that is, the length of the high-rate region).
  uint16_t min_codeblock_length = message_length + 4 * lifting_size;
  // The decoder works with at least min_codeblock_length bits. Recall that the encoder also shortens
  // the codeblock by 2 * lifting size before returning it as output.
  codeblock_length = std::max(input_size + 2UL * lifting_size, static_cast<size_t>(min_codeblock_length));
  // The decoder works with a codeblock length that is a multiple of the lifting size.
  if (codeblock_length % lifting_size != 0) {
    codeblock_length = (codeblock_length / lifting_size + 1) * lifting_size;
  }

  unsigned nof_layers = codeblock_length / lifting_size - bg_K;

  for (unsigned i_iteration = 0; i_iteration != max_iterations; ++i_iteration) {
    run_iteration(nof_layers);

    // If a CRC calculator was passed with the configuration parameters.
    if (crc != nullptr) {
      // Get hard bits.
      bool hard_bits_success = get_hard_bits(output);

      // Early stop condition: CRC check must be zero.
      if (hard_bits_success && crc->calculate(output.first(nof_significant_bits)) == 0) {
        return i_iteration + 1;
      }
    } else if (early_stop_syndrome) {
      // Get hard bits.
      bool hard_bits_success = get_hard_bits(output);

      // Early stop condition: check syndrome.
      if (hard_bits_success && check_syndrome()) {
        return i_iteration + 1;
      }
    }
  }

  // Skip any further decisions if an early stop condition is configured.
  if ((crc != nullptr) || early_stop_syndrome) {
    return std::nullopt;
  }

  // Get current hard bits.
  bool hard_bits_success = get_hard_bits(output);

  // Check syndrome for determining if the codeblock decoding is successful.
  if (!hard_bits_success || !check_syndrome()) {
    return std::nullopt;
  }

  return max_iterations;
}

void ldpc_decoder_impl::load_soft_bits(span<const log_likelihood_ratio> llrs, unsigned nof_llr)
{
  // Compute the number of data nodes fully occupied by the llrs (the + 2 is due to the shortened nodes at the beginning
  // of the codeblock).
  unsigned nof_full_nodes = llrs.size() / lifting_size + 2;

  // Copy input llrs and organize them by nodes.
  span<const log_likelihood_ratio> llr_view = llrs;
  // Recall that the first 2 * lifting_size bits (2 nodes) are not transmitted.
  span<log_likelihood_ratio> soft_bits_view(soft_bits);
  ocuduvec::zero(soft_bits_view.first(2 * node_size_byte));
  soft_bits_view = soft_bits_view.last(soft_bits_view.size() - 2 * node_size_byte);
  for (unsigned i_node = 2 * node_size_byte, max_node = nof_full_nodes * node_size_byte; i_node != max_node;
       i_node += node_size_byte) {
    // Copy input LLR in the soft bits.
    if (nof_llr != 0) {
      clamp(
          soft_bits_view.first(lifting_size), llr_view.first(lifting_size), soft_bits_clamp_low, soft_bits_clamp_high);
    } else {
      ocuduvec::zero(soft_bits_view.first(lifting_size));
    }

    // Advance input LLR.
    llr_view = llr_view.last(llr_view.size() - lifting_size);
    nof_llr  = (nof_llr >= lifting_size) ? (nof_llr - lifting_size) : 0;

    // Zero node tail soft bits.
    ocuduvec::zero(soft_bits_view.subspan(lifting_size, node_size_byte - lifting_size));

    // Recall that soft bits may have zero padding in SIMD implementations (i.e., when node_size_byte != lifting_size).
    soft_bits_view = soft_bits_view.last(soft_bits_view.size() - node_size_byte);
  }

  // The length of llrs may not be an exact multiple of the lifting size.
  unsigned tail_positions = llr_view.size();
  if (tail_positions != 0) {
    // Copy last LLRs.
    ocuduvec::copy(soft_bits_view.first(tail_positions), llr_view);
    // Zero the remaining soft bits.
    ocuduvec::zero(soft_bits_view.subspan(tail_positions, node_size_byte - lifting_size));
  }
}

bool ldpc_decoder_impl::get_hard_bits(bit_buffer& out) const
{
  if (lifting_size == node_size_byte) {
    span<const log_likelihood_ratio> llrs = span<const log_likelihood_ratio>(soft_bits).first(out.size());
    return hard_decision(out, llrs);
  }

  // Perform hard-decision of the LLRs from the soft_bits array directly into the output without any padding.
  bool valid = true;
  for (unsigned i_node = 0; i_node != bg_K; ++i_node) {
    // View over the LLR.
    span<const log_likelihood_ratio> current_soft =
        span<const log_likelihood_ratio>(soft_bits).subspan(node_size_byte * i_node, lifting_size);

    // Perform hard decision of the node.
    valid &= hard_decision(out, current_soft, lifting_size * i_node);
  }

  return valid;
}

bool ldpc_decoder_impl::check_syndrome() const
{
  // Temporary buffers.
  static_vector<log_likelihood_ratio, ldpc::MAX_LIFTING_SIZE> soft_shifted_bits(lifting_size);
  static_bit_buffer<ldpc::MAX_LIFTING_SIZE>                   hard_shifted_bits(lifting_size);
  static_bit_buffer<ldpc::MAX_LIFTING_SIZE>                   hard_syndrome_bits(lifting_size);

  // Make sure the last byte is zero for the static bit buffers.
  hard_shifted_bits.get_buffer().back()  = 0;
  hard_syndrome_bits.get_buffer().back() = 0;

  // Calculate number of layers or check nodes.
  unsigned nof_check_nodes = codeblock_length / lifting_size - bg_K;

  // Iterate all check nodes.
  for (unsigned i_check_node = 0; i_check_node != nof_check_nodes; ++i_check_node) {
    // Obtain parity check node.
    const BG_adjacency_row_t& current_var_indices = current_graph->get_adjacency_row(i_check_node);

    // Iterate over all check nodes.
    for (BG_adjacency_row_t::const_iterator this_var_index = current_var_indices.cbegin(); *this_var_index != NO_EDGE;
         ++this_var_index) {
      // Get shift.
      unsigned shift = current_graph->get_lifted_node(i_check_node, *this_var_index);

      // Select view of the soft bits.
      span<const log_likelihood_ratio> this_soft_bits =
          span<const log_likelihood_ratio>(soft_bits).subspan((*this_var_index) * node_size_byte, lifting_size);

      // Circular shift of bits.
      ocuduvec::circ_shift_backward(soft_shifted_bits, this_soft_bits, shift);

      // Perform hard decision in-place for the first node. Early return if there is any undetermined soft bit.
      if (this_var_index == current_var_indices.cbegin()) {
        if (!hard_decision(hard_syndrome_bits, soft_shifted_bits)) {
          return false;
        }
        continue;
      }

      // Hard decision on shifted soft bits. Early return if there is any undetermined soft bit.
      if (!hard_decision(hard_shifted_bits, soft_shifted_bits)) {
        return false;
      }

      // XOR this node hard-bits with the current syndrome.
      ocuduvec::binary_xor(
          hard_syndrome_bits.get_buffer(), hard_shifted_bits.get_buffer(), hard_syndrome_bits.get_buffer());
    }

    // Check that all syndrome bits are zero. Early return false otherwise.
    span<const uint8_t> hard_syndrome_bytes = hard_syndrome_bits.get_buffer();
    if (std::any_of(hard_syndrome_bytes.begin(), hard_syndrome_bytes.end(), [](uint8_t byte) { return byte != 0; })) {
      return false;
    }
  }

  return true;
}

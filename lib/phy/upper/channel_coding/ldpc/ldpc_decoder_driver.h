// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// \brief LDPC decoder driver - layered min-sum iterations parametrized by a SIMD kernel.
///
/// Include this file only from the translation unit that defines the kernel, compiled with the instruction set
/// extensions the kernel requires. Define the kernel in an anonymous namespace: the driver instance then has internal
/// linkage and none of its code is shared with translation units compiled for other instruction sets.

#pragma once

#include "ldpc_decoder_impl.h"
#include "ocudu/adt/span.h"
#include "ocudu/adt/static_vector.h"
#include <algorithm>
#include <type_traits>

namespace ocudu {

/// True if the elements of the buffer type \c T are \c int8_t or \c log_likelihood_ratio.
template <typename T>
constexpr bool is_llr_buffer_v = std::is_same_v<std::remove_cv_t<typename T::value_type>, int8_t> ||
                                 std::is_same_v<std::remove_cv_t<typename T::value_type>, log_likelihood_ratio>;

/// \brief LDPC decoder driver.
///
/// Implements the message-passing part of the layered min-sum algorithm. All the loops live in the driver and the
/// arithmetic in the kernel, so that the compiler inlines the whole iteration.
///
/// The kernel processes one SIMD register of LLRs at a time and provides:
///   - \c vector_type: the SIMD register type;
///   - \c size: the number of LLRs in a register;
///   - \c data_alignment: the alignment of the buffers the driver allocates, in bytes;
///   - <tt>vector_type get_at(const T& buffer, unsigned i_block)</tt> and
///     <tt>void set_at(T& buffer, unsigned i_block, vector_type value)</tt>: load and store of the register \c i_block
///     of any buffer \c T of \c int8_t or \c log_likelihood_ratio with \c data() and \c size(), asserting that the
///     register fits in the buffer;
///   - <tt>vector_type zero()</tt>: a register with all elements set to zero;
///   - <tt>vector_type fill(int8_t)</tt>: a register with all elements set to the same value;
///   - <tt>vector_type var_to_check(vector_type soft, vector_type c2v)</tt>: variable-to-check messages;
///   - <tt>void analyze(vector_type& min, vector_type& second_min, vector_type& min_index, vector_type& sign_prod,
///     vector_type v2c, vector_type var_index)</tt>: updates the two minimum absolute values, the index of the minimum
///     and the sign product of the variable-to-check messages reaching a check node;
///   - <tt>vector_type scale(vector_type in, float scaling_factor)</tt>: scales the finite messages;
///   - <tt>vector_type check_to_var(vector_type v2c, vector_type min, vector_type second_min, vector_type min_index,
///     vector_type sign_prod, vector_type var_index)</tt>: check-to-variable messages;
///   - <tt>vector_type soft_bits(vector_type v2c, vector_type c2v)</tt>: soft bits.
///
/// \tparam Kernel SIMD kernel.
template <typename Kernel>
class ldpc_decoder_driver final : public ldpc_decoder_impl
{
  /// SIMD register type.
  using vector_type = typename Kernel::vector_type;

  /// Number of LLRs in a SIMD register.
  static constexpr unsigned simd_size = Kernel::size;

  static_assert(MAX_NODE_SIZE_BYTE % simd_size == 0, "The maximum node size must be a multiple of the SIMD size.");
  static_assert(MAX_DATA_ALIGNMENT % Kernel::data_alignment == 0,
                "The decoder buffers must be aligned to the kernel data alignment.");

  /// \brief Alignment of the local buffers, in bytes.
  ///
  /// It is the kernel data alignment, unless the buffer type requires a stricter one.
  static constexpr std::size_t buffer_alignment =
      std::max<std::size_t>(Kernel::data_alignment, alignof(static_vector<int8_t, 2 * MAX_NODE_SIZE_BYTE>));

public:
  /// Constructor: configures the \c force_decoding and \c early_stop_syndrome flags.
  ldpc_decoder_driver(bool cfg_force_decoding, bool cfg_early_stop_syndrome) :
    ldpc_decoder_impl(cfg_force_decoding, cfg_early_stop_syndrome, simd_size)
  {
  }

protected:
  // See ldpc_decoder_impl for the documentation.
  void run_iteration(unsigned nof_layers) override
  {
    for (unsigned i_layer = 0; i_layer != nof_layers; ++i_layer) {
      update_variable_to_check_messages(i_layer);
      update_check_to_variable_messages(i_layer);
      update_soft_bits(i_layer);
    }
  }

private:
  /// Returns the number of SIMD registers of a lifted node.
  unsigned get_nof_blocks() const { return node_size_byte / simd_size; }

  /// Returns a view of the soft bits of base graph variable node \c i_node.
  span<log_likelihood_ratio> get_soft_bits(unsigned i_node)
  {
    return span<log_likelihood_ratio>(soft_bits).subspan(i_node * node_size_byte, node_size_byte);
  }

  /// Returns a view of the check-to-variable messages from layer \c i_layer to message node \c i_node.
  span<log_likelihood_ratio> get_check_to_var(unsigned i_layer, unsigned i_node)
  {
    return span<log_likelihood_ratio>(check_to_var[i_layer]).subspan(i_node * node_size_byte, node_size_byte);
  }

  /// \brief Returns a view of the variable-to-check messages from message node \c i_node to the current layer.
  ///
  /// Each node stores two consecutive copies of its \c lifting_size messages, so the view spans two nodes. Reading
  /// \c node_size_byte elements from an index equal to the lifted-edge shift gives the cyclically-shifted messages.
  span<log_likelihood_ratio> get_var_to_check(unsigned i_node)
  {
    return span<log_likelihood_ratio>(var_to_check).subspan(2 * i_node * node_size_byte, 2 * node_size_byte);
  }

  /// Returns a view of \c node_size_byte elements of \c buffer starting at element \c offset.
  template <typename T>
  span<const T> get_shifted(span<const T> buffer, unsigned offset) const
  {
    return buffer.subspan(offset, node_size_byte);
  }

  /// \brief Writes the second copy of the first \c lifting_size elements of \c buffer right after them.
  ///
  /// The stores past \c lifting_size overwrite the padding of the first copy, which only affects padding elements.
  template <typename T>
  void duplicate_node(span<T> buffer)
  {
    unsigned      nof_blocks  = get_nof_blocks();
    span<const T> source      = buffer.first(node_size_byte);
    span<T>       destination = buffer.subspan(lifting_size, node_size_byte);

    // The destination registers overlap the source ones when lifting_size is not a multiple of the register size, so
    // ocuduvec::copy does not apply. The stores only reach elements from lifting_size onward, so they never overwrite a
    // valid source element.
    for (unsigned i_block = 0; i_block != nof_blocks; ++i_block) {
      vector_type value = Kernel::get_at(source, i_block);
      Kernel::set_at(destination, i_block, value);
    }
  }

  /// Updates the messages going from the variable nodes to the check node \c i_layer.
  void update_variable_to_check_messages(unsigned i_layer)
  {
    const ldpc::BG_adjacency_row_t& var_indices = current_graph->get_adjacency_row(i_layer);
    unsigned                        nof_blocks  = get_nof_blocks();
    bool                            is_c2v_init = is_check_to_var_initialized[i_layer];

    for (const auto* var_index = var_indices.cbegin(); *var_index != ldpc::NO_EDGE; ++var_index) {
      // Messages are stored for the high-rate region nodes and for one extension region node, in position
      // bg_N_high_rate.
      unsigned                         msg_node = std::min(*var_index, bg_N_high_rate);
      span<const log_likelihood_ratio> soft     = get_soft_bits(*var_index);
      span<const log_likelihood_ratio> c2v      = get_check_to_var(i_layer, msg_node);
      span<log_likelihood_ratio>       v2c_node = get_var_to_check(msg_node);
      span<log_likelihood_ratio>       v2c      = v2c_node.first(node_size_byte);

      if (is_c2v_init) {
        for (unsigned i_block = 0; i_block != nof_blocks; ++i_block) {
          vector_type soft_bit = Kernel::get_at(soft, i_block);
          vector_type c2v_msg  = Kernel::get_at(c2v, i_block);
          vector_type v2c_msg  = Kernel::var_to_check(soft_bit, c2v_msg);
          Kernel::set_at(v2c, i_block, v2c_msg);
        }
      } else {
        // A register copy stays inline, while ocuduvec::copy calls memmove and is shared with translation units
        // compiled for other instruction sets.
        for (unsigned i_block = 0; i_block != nof_blocks; ++i_block) {
          vector_type soft_bit = Kernel::get_at(soft, i_block);
          Kernel::set_at(v2c, i_block, soft_bit);
        }
      }

      duplicate_node(v2c_node);
    }
  }

  /// Updates the messages going from the check node \c i_layer to the variable nodes.
  void update_check_to_variable_messages(unsigned i_layer)
  {
    const ldpc::BG_adjacency_row_t& var_indices = current_graph->get_adjacency_row(i_layer);
    unsigned                        nof_blocks  = get_nof_blocks();

    // Minimum absolute value of the variable-to-check messages.
    alignas(buffer_alignment) static_vector<int8_t, MAX_NODE_SIZE_BYTE> min_v2c(node_size_byte);

    // Second minimum absolute value of the variable-to-check messages.
    alignas(buffer_alignment) static_vector<int8_t, MAX_NODE_SIZE_BYTE> second_min_v2c(node_size_byte);

    // Edge index of the minimum absolute value.
    alignas(buffer_alignment) static_vector<int8_t, MAX_NODE_SIZE_BYTE> min_v2c_index(node_size_byte);

    // Sign product of the variable-to-check messages, carried by the most significant bit.
    alignas(buffer_alignment) static_vector<int8_t, MAX_NODE_SIZE_BYTE> sign_prod_v2c(node_size_byte);

    // Two consecutive copies of the shifted check-to-variable messages of a node.
    alignas(buffer_alignment) static_vector<int8_t, 2 * MAX_NODE_SIZE_BYTE> help_c2v(2 * node_size_byte);

    // Fill check-to-var vectors with their default data.
    vector_type llr_max = Kernel::fill(LLR_MAX.to_value_type());
    vector_type zero    = Kernel::zero();
    for (unsigned i_block = 0; i_block != nof_blocks; ++i_block) {
      Kernel::set_at(min_v2c, i_block, llr_max);
      Kernel::set_at(second_min_v2c, i_block, llr_max);
      Kernel::set_at(min_v2c_index, i_block, zero);
      Kernel::set_at(sign_prod_v2c, i_block, zero);
    }

    unsigned i_edge = 0;
    for (const auto* var_index = var_indices.cbegin(); *var_index != ldpc::NO_EDGE; ++var_index, ++i_edge) {
      // Messages are stored for the high-rate region nodes and for one extension region node, in position
      // bg_N_high_rate.
      unsigned                         msg_node = std::min(*var_index, bg_N_high_rate);
      unsigned                         shift    = current_graph->get_lifted_node(i_layer, *var_index);
      span<const log_likelihood_ratio> v2c_shifted =
          get_shifted<log_likelihood_ratio>(get_var_to_check(msg_node), shift);
      vector_type edge_index = Kernel::fill(static_cast<int8_t>(i_edge));

      for (unsigned i_block = 0; i_block != nof_blocks; ++i_block) {
        vector_type min        = Kernel::get_at(min_v2c, i_block);
        vector_type second_min = Kernel::get_at(second_min_v2c, i_block);
        vector_type min_index  = Kernel::get_at(min_v2c_index, i_block);
        vector_type sign_prod  = Kernel::get_at(sign_prod_v2c, i_block);
        vector_type v2c_msg    = Kernel::get_at(v2c_shifted, i_block);

        Kernel::analyze(min, second_min, min_index, sign_prod, v2c_msg, edge_index);

        Kernel::set_at(min_v2c, i_block, min);
        Kernel::set_at(second_min_v2c, i_block, second_min);
        Kernel::set_at(min_v2c_index, i_block, min_index);
        Kernel::set_at(sign_prod_v2c, i_block, sign_prod);
      }
    }

    // Scale the messages to compensate for the min-sum approximation.
    for (unsigned i_block = 0; i_block != nof_blocks; ++i_block) {
      vector_type min        = Kernel::get_at(min_v2c, i_block);
      vector_type second_min = Kernel::get_at(second_min_v2c, i_block);

      min        = Kernel::scale(min, scaling_factor);
      second_min = Kernel::scale(second_min, scaling_factor);

      Kernel::set_at(min_v2c, i_block, min);
      Kernel::set_at(second_min_v2c, i_block, second_min);
    }

    i_edge = 0;
    for (const auto* var_index = var_indices.cbegin(); *var_index != ldpc::NO_EDGE; ++var_index, ++i_edge) {
      // Messages are stored for the high-rate region nodes and for one extension region node, in position
      // bg_N_high_rate.
      unsigned                         msg_node = std::min(*var_index, bg_N_high_rate);
      unsigned                         shift    = current_graph->get_lifted_node(i_layer, *var_index);
      span<const log_likelihood_ratio> v2c_shifted =
          get_shifted<log_likelihood_ratio>(get_var_to_check(msg_node), shift);
      span<log_likelihood_ratio> c2v        = get_check_to_var(i_layer, msg_node);
      vector_type                edge_index = Kernel::fill(static_cast<int8_t>(i_edge));

      // The messages are computed in the shifted domain. Two consecutive copies of them allow reading the messages
      // shifted back as a contiguous block.
      for (unsigned i_block = 0; i_block != nof_blocks; ++i_block) {
        vector_type v2c_msg    = Kernel::get_at(v2c_shifted, i_block);
        vector_type min        = Kernel::get_at(min_v2c, i_block);
        vector_type second_min = Kernel::get_at(second_min_v2c, i_block);
        vector_type min_index  = Kernel::get_at(min_v2c_index, i_block);
        vector_type sign_prod  = Kernel::get_at(sign_prod_v2c, i_block);

        vector_type c2v_msg = Kernel::check_to_var(v2c_msg, min, second_min, min_index, sign_prod, edge_index);

        Kernel::set_at(help_c2v, i_block, c2v_msg);
      }
      duplicate_node<int8_t>(help_c2v);

      span<const int8_t> c2v_shifted_back = get_shifted<int8_t>(help_c2v, lifting_size - shift);
      for (unsigned i_block = 0; i_block != nof_blocks; ++i_block) {
        vector_type c2v_msg = Kernel::get_at(c2v_shifted_back, i_block);
        Kernel::set_at(c2v, i_block, c2v_msg);
      }
    }

    is_check_to_var_initialized[i_layer] = true;
  }

  /// Updates the soft bits of the variable nodes connected to the check node \c i_layer.
  void update_soft_bits(unsigned i_layer)
  {
    const ldpc::BG_adjacency_row_t& var_indices = current_graph->get_adjacency_row(i_layer);
    unsigned                        nof_blocks  = get_nof_blocks();

    for (const auto* var_index = var_indices.cbegin(); *var_index != ldpc::NO_EDGE; ++var_index) {
      // Messages are stored for the high-rate region nodes and for one extension region node, in position
      // bg_N_high_rate.
      unsigned                         msg_node = std::min(*var_index, bg_N_high_rate);
      span<log_likelihood_ratio>       soft     = get_soft_bits(*var_index);
      span<const log_likelihood_ratio> c2v      = get_check_to_var(i_layer, msg_node);
      span<const log_likelihood_ratio> v2c      = get_var_to_check(msg_node).first(node_size_byte);

      for (unsigned i_block = 0; i_block != nof_blocks; ++i_block) {
        vector_type v2c_msg  = Kernel::get_at(v2c, i_block);
        vector_type c2v_msg  = Kernel::get_at(c2v, i_block);
        vector_type soft_bit = Kernel::soft_bits(v2c_msg, c2v_msg);
        Kernel::set_at(soft, i_block, soft_bit);
      }
    }
  }
};

} // namespace ocudu

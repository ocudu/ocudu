// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// \brief LDPC decoder - definition of the generic implementation.

#include "ldpc_decoder_generic.h"
#include "ldpc_decoder_driver.h"
#include <cmath>
#include <cstring>

using namespace ocudu;

namespace {

/// \brief LDPC decoder kernel processing one LLR at a time. See \ref ldpc_decoder_driver for the documentation.
///
/// The arithmetic follows the log_likelihood_ratio operators.
struct ldpc_decoder_kernel_generic {
  /// Processing unit type: a single LLR. See \ref ldpc_decoder_driver for more information.
  using vector_type = int8_t;
  /// Number of LLRs in a processing unit. See \ref ldpc_decoder_driver for more information.
  static constexpr unsigned size = 1;
  /// Alignment of the buffers accessed by the kernel, in bytes. See \ref ldpc_decoder_driver for more information.
  static constexpr unsigned data_alignment = 1;

  /// Loads the processing unit \c i_block of \c buffer. See \ref ldpc_decoder_driver for more information.
  template <typename T>
  static int8_t get_at(const T& buffer, unsigned i_block)
  {
    static_assert(is_llr_buffer_v<T>, "The buffer elements must be int8_t or log_likelihood_ratio.");
    ocudu_assert(
        (i_block + 1) * size <= buffer.size(), "Register {} exceeds the buffer size {}.", i_block, buffer.size());
    // Copy the element representation: the elements of a log_likelihood_ratio buffer are not int8_t objects.
    int8_t value;
    std::memcpy(&value, &buffer.data()[i_block], sizeof(value));
    return value;
  }

  /// Stores \c value in the processing unit \c i_block of \c buffer. See \ref ldpc_decoder_driver for more information.
  template <typename T>
  static void set_at(T& buffer, unsigned i_block, int8_t value)
  {
    static_assert(is_llr_buffer_v<T>, "The buffer elements must be int8_t or log_likelihood_ratio.");
    ocudu_assert(
        (i_block + 1) * size <= buffer.size(), "Register {} exceeds the buffer size {}.", i_block, buffer.size());
    // log_likelihood_ratio is trivially copyable, so writing its representation is well defined.
    std::memcpy(static_cast<void*>(&buffer.data()[i_block]), &value, sizeof(value));
  }

  /// Returns zero. See \ref ldpc_decoder_driver for more information.
  static int8_t zero() { return 0; }

  /// Returns \c value. See \ref ldpc_decoder_driver for more information.
  static int8_t fill(int8_t value) { return value; }

  /// Computes the variable-to-check messages. See \ref ldpc_decoder_driver for more information.
  static int8_t var_to_check(int8_t soft, int8_t c2v)
  {
    // By definition, the difference between two LLRs saturates at +/- LLR_MAX. Moreover, if either term is infinite,
    // so is the result, with proper sign.
    return (log_likelihood_ratio(soft) - log_likelihood_ratio(c2v)).to_value_type();
  }

  /// Updates the minimum, second minimum, index of the minimum and sign product of the messages.
  /// See \ref ldpc_decoder_driver for more information.
  static void
  analyze(int8_t& min, int8_t& second_min, int8_t& min_index, int8_t& sign_prod, int8_t v2c, int8_t var_index)
  {
    int8_t abs_v2c = log_likelihood_ratio::abs(v2c);
    bool   is_min  = (abs_v2c < min);
    second_min     = (abs_v2c < second_min) ? (is_min ? min : abs_v2c) : second_min;
    min            = is_min ? abs_v2c : min;
    min_index      = is_min ? var_index : min_index;
    sign_prod ^= v2c;
  }

  /// Scales the finite messages. See \ref ldpc_decoder_driver for more information.
  static int8_t scale(int8_t in, float scaling_factor)
  {
    if (log_likelihood_ratio::isinf(in)) {
      return in;
    }

    // Since scaling_factor belongs to (0, 1), there is no risk of overflow.
    return static_cast<int8_t>(std::round(static_cast<float>(in) * scaling_factor));
  }

  /// Computes the check-to-variable messages. See \ref ldpc_decoder_driver for more information.
  static int8_t
  check_to_var(int8_t v2c, int8_t min, int8_t second_min, int8_t min_index, int8_t sign_prod, int8_t var_index)
  {
    int8_t c2v = (var_index != min_index) ? min : second_min;

    // Sign of the product of all variable-to-check messages but the current one.
    bool is_negative = static_cast<int8_t>(v2c ^ sign_prod) < 0;
    return log_likelihood_ratio::copysign(c2v, is_negative ? -1 : 1).to_value_type();
  }

  /// Computes the soft bits. See \ref ldpc_decoder_driver for more information.
  static int8_t soft_bits(int8_t v2c, int8_t c2v)
  {
    // Soft bits absolutely larger than LLR_MAX are set to infinity. As a result, they become fixed bits, that is they
    // do not change their value from now on.
    return log_likelihood_ratio::promotion_sum(c2v, v2c).to_value_type();
  }
};

} // namespace

std::unique_ptr<ldpc_decoder> ocudu::create_ldpc_decoder_generic(bool force_decoding, bool early_stop_syndrome)
{
  return std::make_unique<ldpc_decoder_driver<ldpc_decoder_kernel_generic>>(force_decoding, early_stop_syndrome);
}

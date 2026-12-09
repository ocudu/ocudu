// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// \brief LDPC decoder - definition of the NEON-optimized implementation.

#include "ldpc_decoder_neon.h"
#include "ldpc_decoder_driver.h"
#include "neon_support.h"

using namespace ocudu;

namespace {

/// LDPC decoder kernel based on NEON intrinsics. See \ref ldpc_decoder_driver for the documentation.
struct ldpc_decoder_kernel_neon {
  /// SIMD register type. See \ref ldpc_decoder_driver for more information.
  using vector_type = int8x16_t;
  /// Number of LLRs in a SIMD register. See \ref ldpc_decoder_driver for more information.
  static constexpr unsigned size = NEON_SIZE_BYTE;
  /// Alignment of the buffers accessed by the kernel, in bytes. See \ref ldpc_decoder_driver for more information.
  static constexpr unsigned data_alignment = size;

  /// Loads the register \c i_block of \c buffer. See \ref ldpc_decoder_driver for more information.
  template <typename T>
  static __always_inline int8x16_t get_at(const T& buffer, unsigned i_block)
  {
    static_assert(is_llr_buffer_v<T>, "The buffer elements must be int8_t or log_likelihood_ratio.");
    ocudu_assert(
        (i_block + 1) * size <= buffer.size(), "Register {} exceeds the buffer size {}.", i_block, buffer.size());
    return vld1q_s8(reinterpret_cast<const int8_t*>(buffer.data() + i_block * size));
  }

  /// Stores \c value in the register \c i_block of \c buffer. See \ref ldpc_decoder_driver for more information.
  template <typename T>
  static __always_inline void set_at(T& buffer, unsigned i_block, int8x16_t value)
  {
    static_assert(is_llr_buffer_v<T>, "The buffer elements must be int8_t or log_likelihood_ratio.");
    ocudu_assert(
        (i_block + 1) * size <= buffer.size(), "Register {} exceeds the buffer size {}.", i_block, buffer.size());
    vst1q_s8(reinterpret_cast<int8_t*>(buffer.data() + i_block * size), value);
  }

  /// Returns a register with all elements set to zero. See \ref ldpc_decoder_driver for more information.
  static __always_inline int8x16_t zero() { return vdupq_n_s8(0); }

  /// Returns a register with all elements set to \c value. See \ref ldpc_decoder_driver for more information.
  static __always_inline int8x16_t fill(int8_t value) { return vdupq_n_s8(value); }

  /// Computes the variable-to-check messages. See \ref ldpc_decoder_driver for more information.
  static __always_inline int8x16_t var_to_check(int8x16_t soft_s8, int8x16_t c2v_s8)
  {
    const int8x16_t llr_max_s8     = vdupq_n_s8(LLR_MAX.to_value_type());
    const int8x16_t llr_min_s8     = vdupq_n_s8(LLR_MIN.to_value_type());
    const int8x16_t llr_inf_s8     = vdupq_n_s8(LLR_INFINITY.to_value_type());
    const int8x16_t llr_neg_inf_s8 = vdupq_n_s8(-LLR_INFINITY.to_value_type());

    // By definition, the difference between two LLRs saturates at +/- LLR_MAX. Moreover, if either term is infinite,
    // so is the result, with proper sign.
    // v2c = (soft - c2v > LLR_MAX) ? LLR_MAX : (soft - c2v)
    int8x16_t v2c_s8 = vminq_s8(vqsubq_s8(soft_s8, c2v_s8), llr_max_s8);

    // v2c = (v2c < MIN_LLR) ? MIN_LLR : v2c
    v2c_s8 = vmaxq_s8(v2c_s8, llr_min_s8);

    // Ensure that soft = +/- infinity implies v2c = +/- infinity.
    // v2c = (soft < infinity) ? v2c : infinity
    uint8x16_t mask_u8 = vcgtq_s8(llr_inf_s8, soft_s8);
    v2c_s8             = vbslq_s8(mask_u8, v2c_s8, llr_inf_s8);

    // v2c = (soft > - infinity) ? v2c : - infinity
    mask_u8 = vcgtq_s8(soft_s8, llr_neg_inf_s8);
    return vbslq_s8(mask_u8, v2c_s8, llr_neg_inf_s8);
  }

  /// Updates the minimum, second minimum, index of the minimum and sign product of the messages.
  /// See \ref ldpc_decoder_driver for more information.
  static __always_inline void analyze(int8x16_t& min_s8,
                                      int8x16_t& second_min_s8,
                                      int8x16_t& min_index_s8,
                                      int8x16_t& sign_prod_s8,
                                      int8x16_t  v2c_s8,
                                      int8x16_t  var_index_s8)
  {
    // Store the sign of the cumulative product of all variable nodes.
    sign_prod_s8 = veorq_s8(sign_prod_s8, v2c_s8);

    // Find the minimum variable-to-check message (in absolute value).
    int8x16_t  abs_v2c_s8  = vabsq_s8(v2c_s8);
    uint8x16_t mask_min_u8 = vcgtq_s8(min_s8, abs_v2c_s8);

    // The following quantity is needed to find the second-smallest message.
    int8x16_t help_min_s8 = vbslq_s8(mask_min_u8, min_s8, abs_v2c_s8);
    min_s8                = vbslq_s8(mask_min_u8, abs_v2c_s8, min_s8);

    // Store the index corresponding to the minimum.
    min_index_s8 = vbslq_s8(mask_min_u8, var_index_s8, min_index_s8);

    // Find the second-minimum value.
    mask_min_u8   = vcgtq_s8(second_min_s8, abs_v2c_s8);
    second_min_s8 = vbslq_s8(mask_min_u8, help_min_s8, second_min_s8);
  }

  /// \brief Scales the finite messages. See \ref ldpc_decoder_driver for more information.
  ///
  /// Messages larger than \c LLR_MAX or smaller than \c -LLR_MAX, that is, infinite, are not altered.
  static __always_inline int8x16_t scale(int8x16_t in_s8, float scaling_factor)
  {
    ocudu_assert((scaling_factor > 0) && (scaling_factor <= 1), "Scaling factor out of range.");
    const int8_t llr_max = LLR_MAX.to_value_type();

    if (scaling_factor >= .9999) {
      return in_s8;
    }
    // Scaling factor to convert from floating-point to integer.
    static constexpr unsigned float_to_int_scaling = 1U << 8;
    const int8x16_t           MAX_s8               = vdupq_n_s8(llr_max);
    const int8x16_t           MIN_s8               = vdupq_n_s8(-llr_max);
    const uint16x8_t          mask_even_bytes      = vdupq_n_u16(0x00ff);
    const uint16x8_t          mask_odd_bytes       = vdupq_n_u16(0xff00);

    // Scaling factor times float_to_int_scaling. Note that the upper bound on scaling_factor implies
    // that (scaling_factor * float_to_int_scaling) can be represented over 8 bits.
    uint8x8_t    sf_u8               = vdup_n_u8(static_cast<uint8_t>(scaling_factor * float_to_int_scaling));
    uint8x16x2_t even_odd_deinterlvd = vuzpq_u8(vreinterpretq_u8_s8(in_s8), vreinterpretq_u8_s8(in_s8));
    // The above instruction results in:
    // even bytes of input vector placed in interleaved.val[0]
    // odd bytes of input vector  placed in interleaved.val[1]
    uint16x8_t p_even_u16 = vmull_u8(vget_low_u8(even_odd_deinterlvd.val[0]), sf_u8);
    uint16x8_t p_odd_u16  = vmull_u8(vget_low_u8(even_odd_deinterlvd.val[1]), sf_u8);
    // Shift right MSB byte in every element of p_even_u16, mask it and xor with odd bytes stored in p_odd_u16.
    p_odd_u16        = vandq_u16(p_odd_u16, mask_odd_bytes);
    p_even_u16       = vandq_u16(vshrq_n_u16(p_even_u16, 8), mask_even_bytes);
    int8x16_t result = vreinterpretq_s8_u16(vorrq_u16(p_even_u16, p_odd_u16));

    // Replace values corresponding to "large" inputs with their original values.
    uint8x16_t mask_u8 = vcgtq_s8(in_s8, MAX_s8);
    result             = vbslq_s8(mask_u8, in_s8, result);
    mask_u8            = vcgtq_s8(MIN_s8, in_s8);
    result             = vbslq_s8(mask_u8, in_s8, result);
    return result;
  }

  /// Computes the check-to-variable messages. See \ref ldpc_decoder_driver for more information.
  static __always_inline int8x16_t check_to_var(int8x16_t v2c_s8,
                                                int8x16_t min_s8,
                                                int8x16_t second_min_s8,
                                                int8x16_t min_index_s8,
                                                int8x16_t sign_prod_s8,
                                                int8x16_t var_index_s8)
  {
    // The check-to-variable message is the minimum of all variable-to-check messages but the current one: that is, if
    // the current one is the minimum, take the second-minimum.
    uint8x16_t mask_is_min_u8 = vceqq_s8(var_index_s8, min_index_s8);
    int8x16_t  c2v_s8         = vbslq_s8(mask_is_min_u8, second_min_s8, min_s8);

    // Sign of the cumulative product of all variable-to-check messages but the current one (same as multiplying the
    // sign of all messages by the sign of the current one).
    int8x16_t  final_sign_s8 = veorq_s8(v2c_s8, sign_prod_s8);
    uint8x16_t sign_mask_u8  = vreinterpretq_u8_s8(vshrq_n_s8(final_sign_s8, 7));

    // Assign the sign to the message.
    return vbslq_s8(sign_mask_u8, vnegq_s8(c2v_s8), c2v_s8);
  }

  /// Computes the soft bits. See \ref ldpc_decoder_driver for more information.
  static __always_inline int8x16_t soft_bits(int8x16_t v2c_s8, int8x16_t c2v_s8)
  {
    const int8x16_t llr_max_s8     = vdupq_n_s8(LLR_MAX.to_value_type());
    const int8x16_t llr_min_s8     = vdupq_n_s8(LLR_MIN.to_value_type());
    const int8x16_t llr_inf_s8     = vdupq_n_s8(LLR_INFINITY.to_value_type());
    const int8x16_t llr_neg_inf_s8 = vdupq_n_s8(-LLR_INFINITY.to_value_type());

    // Get a mask of the infinite check-to-var messages.
    uint8x16_t is_check_plus_infty_u8  = vcgtq_s8(c2v_s8, llr_max_s8);
    uint8x16_t is_check_minus_infty_u8 = vcgtq_s8(llr_min_s8, c2v_s8);

    // Get a mask of the infinite var-to_check messages.
    uint8x16_t is_var_plus_infty_u8  = vcgtq_s8(v2c_s8, llr_max_s8);
    uint8x16_t is_var_minus_infty_u8 = vcgtq_s8(llr_min_s8, v2c_s8);

    // Add check-to-variable and variable-to-check messages (note: we use saturated addition).
    int8x16_t soft_s8 = vqaddq_s8(c2v_s8, v2c_s8);

    // Soft bits are +INFINITY if they are larger than LLR_MAX or if at least one of the addends is (but not if the two
    // addends are both infinity but with opposite signs).
    uint8x16_t mask_u8        = vcgtq_s8(soft_s8, llr_max_s8);
    uint8x16_t mask_inputs_u8 = vbicq_u8(is_check_plus_infty_u8, is_var_minus_infty_u8);
    uint8x16_t mask_tmp_u8    = vbicq_u8(is_var_plus_infty_u8, is_check_minus_infty_u8);
    mask_inputs_u8            = vorrq_u8(mask_inputs_u8, mask_tmp_u8);
    mask_u8                   = vorrq_u8(mask_u8, mask_inputs_u8);
    soft_s8                   = vbslq_s8(mask_u8, llr_inf_s8, soft_s8);

    // Soft bits are -INFINITY if they are smaller than LLR_MIN or if at least one of the addends is (but not if the two
    // addends are both infinity but with opposite signs).
    mask_u8        = vcgtq_s8(llr_min_s8, soft_s8);
    mask_inputs_u8 = vbicq_u8(is_check_minus_infty_u8, is_var_plus_infty_u8);
    mask_tmp_u8    = vbicq_u8(is_var_minus_infty_u8, is_check_plus_infty_u8);
    mask_inputs_u8 = vorrq_u8(mask_inputs_u8, mask_tmp_u8);
    mask_u8        = vorrq_u8(mask_u8, mask_inputs_u8);
    return vbslq_s8(mask_u8, llr_neg_inf_s8, soft_s8);
  }
};

} // namespace

std::unique_ptr<ldpc_decoder> ocudu::create_ldpc_decoder_neon(bool force_decoding, bool early_stop_syndrome)
{
  return std::make_unique<ldpc_decoder_driver<ldpc_decoder_kernel_neon>>(force_decoding, early_stop_syndrome);
}

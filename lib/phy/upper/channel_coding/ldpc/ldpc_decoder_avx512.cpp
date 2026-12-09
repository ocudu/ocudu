// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// \brief LDPC decoder - definition of the AVX512-optimized implementation.

#include "ldpc_decoder_avx512.h"
#include "avx512_support.h"
#include "ldpc_decoder_driver.h"

using namespace ocudu;

namespace {

/// LDPC decoder kernel based on AVX512 intrinsics. See \ref ldpc_decoder_driver for the documentation.
struct ldpc_decoder_kernel_avx512 {
  /// SIMD register type. See \ref ldpc_decoder_driver for more information.
  using vector_type = __m512i;
  /// Number of LLRs in a SIMD register. See \ref ldpc_decoder_driver for more information.
  static constexpr unsigned size = AVX512_SIZE_BYTE;
  /// Alignment of the buffers accessed by the kernel, in bytes. See \ref ldpc_decoder_driver for more information.
  static constexpr unsigned data_alignment = size;

  /// Loads the register \c i_block of \c buffer. See \ref ldpc_decoder_driver for more information.
  template <typename T>
  static __always_inline __m512i get_at(const T& buffer, unsigned i_block)
  {
    static_assert(is_llr_buffer_v<T>, "The buffer elements must be int8_t or log_likelihood_ratio.");
    ocudu_assert(
        (i_block + 1) * size <= buffer.size(), "Register {} exceeds the buffer size {}.", i_block, buffer.size());
    return _mm512_loadu_si512(buffer.data() + i_block * size);
  }

  /// Stores \c value in the register \c i_block of \c buffer. See \ref ldpc_decoder_driver for more information.
  template <typename T>
  static __always_inline void set_at(T& buffer, unsigned i_block, __m512i value)
  {
    static_assert(is_llr_buffer_v<T>, "The buffer elements must be int8_t or log_likelihood_ratio.");
    ocudu_assert(
        (i_block + 1) * size <= buffer.size(), "Register {} exceeds the buffer size {}.", i_block, buffer.size());
    _mm512_storeu_si512(buffer.data() + i_block * size, value);
  }

  /// Returns a register with all elements set to zero. See \ref ldpc_decoder_driver for more information.
  static __always_inline __m512i zero() { return _mm512_setzero_si512(); }

  /// Returns a register with all elements set to \c value. See \ref ldpc_decoder_driver for more information.
  static __always_inline __m512i fill(int8_t value) { return _mm512_set1_epi8(value); }

  /// Computes the variable-to-check messages. See \ref ldpc_decoder_driver for more information.
  static __always_inline __m512i var_to_check(__m512i soft_epi8, __m512i c2v_epi8)
  {
    const __m512i llr_max_epi8     = _mm512_set1_epi8(LLR_MAX.to_value_type());
    const __m512i llr_min_epi8     = _mm512_set1_epi8(LLR_MIN.to_value_type());
    const __m512i llr_inf_epi8     = _mm512_set1_epi8(LLR_INFINITY.to_value_type());
    const __m512i llr_neg_inf_epi8 = _mm512_set1_epi8(-LLR_INFINITY.to_value_type());

    // By definition, the difference between two LLRs saturates at +/- LLR_MAX. Moreover, if either term is infinite,
    // so is the result, with proper sign.
    // v2c = (soft - c2v > LLR_MAX) ? LLR_MAX : (soft - c2v)
    __m512i v2c_epi8 = _mm512_min_epi8(_mm512_subs_epi8(soft_epi8, c2v_epi8), llr_max_epi8);

    // v2c = (v2c < MIN_LLR) ? MIN_LLR : v2c
    v2c_epi8 = _mm512_max_epi8(v2c_epi8, llr_min_epi8);

    // Ensure that soft = +/- infinity implies v2c = +/- infinity.
    // v2c = (soft < infinity) ? v2c : infinity
    __mmask64 mask = _mm512_cmpgt_epi8_mask(llr_inf_epi8, soft_epi8);
    v2c_epi8       = _mm512_mask_blend_epi8(mask, llr_inf_epi8, v2c_epi8);

    // v2c = (soft > - infinity) ? v2c : - infinity
    mask = _mm512_cmpgt_epi8_mask(soft_epi8, llr_neg_inf_epi8);
    return _mm512_mask_blend_epi8(mask, llr_neg_inf_epi8, v2c_epi8);
  }

  /// Updates the minimum, second minimum, index of the minimum and sign product of the messages.
  /// See \ref ldpc_decoder_driver for more information.
  static __always_inline void analyze(__m512i& min_epi8,
                                      __m512i& second_min_epi8,
                                      __m512i& min_index_epi8,
                                      __m512i& sign_prod_epi8,
                                      __m512i  v2c_epi8,
                                      __m512i  var_index_epi8)
  {
    // Store the sign of the cumulative product of all variable nodes.
    sign_prod_epi8 = _mm512_xor_si512(sign_prod_epi8, v2c_epi8);

    // Find the minimum variable-to-check message (in absolute value).
    __m512i   abs_v2c_epi8 = _mm512_abs_epi8(v2c_epi8);
    __mmask64 mask_min     = _mm512_cmpgt_epi8_mask(min_epi8, abs_v2c_epi8);

    // The following quantity is needed to find the second-smallest message.
    __m512i help_min_epi8 = _mm512_mask_blend_epi8(mask_min, abs_v2c_epi8, min_epi8);
    min_epi8              = _mm512_mask_blend_epi8(mask_min, min_epi8, abs_v2c_epi8);

    // Store the index corresponding to the minimum.
    min_index_epi8 = _mm512_mask_blend_epi8(mask_min, min_index_epi8, var_index_epi8);

    // Find the second-minimum value.
    mask_min        = _mm512_cmpgt_epi8_mask(second_min_epi8, abs_v2c_epi8);
    second_min_epi8 = _mm512_mask_blend_epi8(mask_min, second_min_epi8, help_min_epi8);
  }

  /// \brief Scales the finite messages. See \ref ldpc_decoder_driver for more information.
  ///
  /// Messages larger than \c LLR_MAX or smaller than \c -LLR_MAX, that is, infinite, are not altered.
  static __always_inline __m512i scale(__m512i in_epi8, float scaling_factor)
  {
    ocudu_assert((scaling_factor > 0) && (scaling_factor <= 1), "Scaling factor out of range.");
    const int8_t llr_max = LLR_MAX.to_value_type();

    if (scaling_factor >= .9999) {
      return in_epi8;
    }

    const __m512i mask_even_epi8 = _mm512_set1_epi16(0x00ff);
    const __m512i MAX_epi8       = _mm512_set1_epi8(llr_max);
    const __m512i MIN_epi8       = _mm512_set1_epi8(-llr_max);
    // Scaling factor to convert from floating-point to integer.
    static constexpr unsigned float_to_int_scaling = 1U << 16;

    // Create a register filled with copies of the scaling factor times float_to_int_scaling. Note that the upper bound
    // on scaling_factor implies that (scaling_factor * float_to_int_scaling) can be represented over 16 bits.
    __m512i sf_epi16 = _mm512_set1_epi16(static_cast<uint16_t>(scaling_factor * float_to_int_scaling));
    // Even bytes in in_epi8, alternated with a zero-valued byte.
    __m512i even_epi16 = _mm512_and_si512(in_epi8, mask_even_epi8);
    // Odd bytes in in_epi8, moved to the even positions and alternated with a zero-valued byte.
    __m512i odd_epi16 = _mm512_srli_epi16(in_epi8, 8);

    // This is equivalent to multiply each byte by scaling_factor: indeed, we multiply each byte by (scaling_factor *
    // float_to_int_scaling), store the result in over 32 bit and pick only the 16 most significant bits (i.e., we
    // divide by float_to_int_scaling).
    __m512i p_even_epi16 = _mm512_mulhi_epu16(even_epi16, sf_epi16);
    __m512i p_odd_epi16  = _mm512_mulhi_epu16(odd_epi16, sf_epi16);

    // Move the odd bits back to their original positions.
    p_odd_epi16 = _mm512_slli_epi16(p_odd_epi16, 8);

    // Combine even and odd bits. Note that the "odd" bytes of p_even_epi16 are equal to 0 (the result of multiplying
    // a byte by a 16-bit value will occupy at most 24 of the 32 bits).
    __m512i product_epi8 = _mm512_xor_si512(p_even_epi16, p_odd_epi16);

    // Replace values corresponding to "large" inputs with their original values.
    __mmask64 mask_epi8 = _mm512_cmpgt_epi8_mask(in_epi8, MAX_epi8);
    product_epi8        = _mm512_mask_blend_epi8(mask_epi8, product_epi8, in_epi8);
    mask_epi8           = _mm512_cmpgt_epi8_mask(MIN_epi8, in_epi8);
    product_epi8        = _mm512_mask_blend_epi8(mask_epi8, product_epi8, in_epi8);

    return product_epi8;
  }

  /// Computes the check-to-variable messages. See \ref ldpc_decoder_driver for more information.
  static __always_inline __m512i check_to_var(__m512i v2c_epi8,
                                              __m512i min_epi8,
                                              __m512i second_min_epi8,
                                              __m512i min_index_epi8,
                                              __m512i sign_prod_epi8,
                                              __m512i var_index_epi8)
  {
    // The check-to-variable message is the minimum of all variable-to-check messages but the current one: that is, if
    // the current one is the minimum, take the second-minimum.
    __mmask64 mask_is_min = _mm512_cmpeq_epi8_mask(var_index_epi8, min_index_epi8);
    __m512i   c2v_epi8    = _mm512_mask_blend_epi8(mask_is_min, min_epi8, second_min_epi8);

    // Sign of the cumulative product of all variable-to-check messages but the current one (same as multiplying the
    // sign of all messages by the sign of the current one).
    __m512i final_sign_epi8 = _mm512_xor_si512(v2c_epi8, sign_prod_epi8);

    // Assign the sign to the message:
    //   - first compute the negative message by taking the two's complement (invert all bits and add one);
    __m512i negative_c2v_epi8 = _mm512_xor_si512(c2v_epi8, _mm512_set1_epi8(-1));
    negative_c2v_epi8         = _mm512_add_epi8(negative_c2v_epi8, _mm512_set1_epi8(1));

    //   - then look at "final_sign_epi8" to decide which messages are positive and which not;
    __mmask64 mask_pos = _mm512_cmpge_epi8_mask(final_sign_epi8, _mm512_setzero_si512());

    //   - finally, take either the positive or the negative message according to the computed mask.
    return _mm512_mask_blend_epi8(mask_pos, negative_c2v_epi8, c2v_epi8);
  }

  /// Computes the soft bits. See \ref ldpc_decoder_driver for more information.
  static __always_inline __m512i soft_bits(__m512i v2c_epi8, __m512i c2v_epi8)
  {
    const __m512i llr_max_epi8     = _mm512_set1_epi8(LLR_MAX.to_value_type());
    const __m512i llr_min_epi8     = _mm512_set1_epi8(LLR_MIN.to_value_type());
    const __m512i llr_inf_epi8     = _mm512_set1_epi8(LLR_INFINITY.to_value_type());
    const __m512i llr_neg_inf_epi8 = _mm512_set1_epi8(-LLR_INFINITY.to_value_type());

    // Get a mask of the infinite check-to-var messages.
    __mmask64 is_check_plus_infty  = _mm512_cmpgt_epi8_mask(c2v_epi8, llr_max_epi8);
    __mmask64 is_check_minus_infty = _mm512_cmpgt_epi8_mask(llr_min_epi8, c2v_epi8);

    // Get a mask of the infinite var-to_check messages.
    __mmask64 is_var_plus_infty  = _mm512_cmpgt_epi8_mask(v2c_epi8, llr_max_epi8);
    __mmask64 is_var_minus_infty = _mm512_cmpgt_epi8_mask(llr_min_epi8, v2c_epi8);

    // Add check-to-variable and variable-to-check messages.
    __m512i soft_epi8 = _mm512_adds_epi8(c2v_epi8, v2c_epi8);

    // Soft bits are +INFINITY if they are larger than LLR_MAX or if at least one of the addends is (but not if the two
    // addends are both infinity but with opposite signs).
    __mmask64 mask        = _mm512_cmpgt_epi8_mask(soft_epi8, llr_max_epi8);
    __mmask64 mask_inputs = _kandn_mask64(is_var_minus_infty, is_check_plus_infty);
    __mmask64 mask_tmp    = _kandn_mask64(is_check_minus_infty, is_var_plus_infty);
    mask_inputs           = _kor_mask64(mask_inputs, mask_tmp);
    mask                  = _kor_mask64(mask, mask_inputs);
    soft_epi8             = _mm512_mask_blend_epi8(mask, soft_epi8, llr_inf_epi8);

    // Soft bits are -INFINITY if they are smaller than LLR_MIN or if at least one of the addends is (but not if the two
    // addends are both infinity but with opposite signs).
    mask        = _mm512_cmpgt_epi8_mask(llr_min_epi8, soft_epi8);
    mask_inputs = _kandn_mask64(is_var_plus_infty, is_check_minus_infty);
    mask_tmp    = _kandn_mask64(is_check_plus_infty, is_var_minus_infty);
    mask_inputs = _kor_mask64(mask_inputs, mask_tmp);
    mask        = _kor_mask64(mask, mask_inputs);
    return _mm512_mask_blend_epi8(mask, soft_epi8, llr_neg_inf_epi8);
  }
};

} // namespace

std::unique_ptr<ldpc_decoder> ocudu::create_ldpc_decoder_avx512(bool force_decoding, bool early_stop_syndrome)
{
  return std::make_unique<ldpc_decoder_driver<ldpc_decoder_kernel_avx512>>(force_decoding, early_stop_syndrome);
}

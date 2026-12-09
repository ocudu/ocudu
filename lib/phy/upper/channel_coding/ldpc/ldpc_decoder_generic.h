// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// \brief LDPC decoder - declaration of the generic implementation.

#pragma once

#include "ocudu/phy/upper/channel_coding/ldpc/ldpc_decoder.h"
#include <memory>

namespace ocudu {

/// \brief Creates an LDPC decoder with a scalar kernel, which processes one LLR at a time.
///
/// The kernel uses no SIMD intrinsics. The compiler still targets the instruction set of the build, so it may
/// vectorize the kernel with the extensions that the build enables.
///
/// \param[in] force_decoding      Forces the decoder to decode even if there are not enough soft bits at the input.
/// \param[in] early_stop_syndrome Uses the LDPC syndrome as an early stop mechanism.
std::unique_ptr<ldpc_decoder> create_ldpc_decoder_generic(bool force_decoding, bool early_stop_syndrome);

} // namespace ocudu

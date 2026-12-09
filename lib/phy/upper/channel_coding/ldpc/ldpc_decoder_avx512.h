// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// \brief LDPC decoder - declaration of the AVX512-optimized implementation.

#pragma once

#include "ocudu/phy/upper/channel_coding/ldpc/ldpc_decoder.h"
#include <memory>

namespace ocudu {

/// \brief Creates an LDPC decoder based on AVX512 intrinsics.
/// \param[in] force_decoding      Forces the decoder to decode even if there are not enough soft bits at the input.
/// \param[in] early_stop_syndrome Uses the LDPC syndrome as an early stop mechanism.
/// \remark The CPU must support AVX512F and AVX512BW.
std::unique_ptr<ldpc_decoder> create_ldpc_decoder_avx512(bool force_decoding, bool early_stop_syndrome);

} // namespace ocudu

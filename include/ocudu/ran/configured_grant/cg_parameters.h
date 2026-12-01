// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/dmrs/dmrs.h"
#include "ocudu/ran/pusch/pusch_mcs.h"
#include <cstdint>

namespace ocudu {

/// \brief Periodicity of the Configured Grant resource, in slots, as per available values in TS 38.331,
/// "ConfiguredGrantConfig" field \c periodicity.
/// \remark Sub-slot periodicities are not yet supported.
/// \remark For 12-symbol slots, \ref sl1024 and sl5120 are not supported.
enum class cg_periodicity {
  /// Normal CP (14 symbols/slot).
  sl1    = 1,
  sl2    = 2,
  sl4    = 4,
  sl5    = 5,
  sl8    = 8,
  sl10   = 10,
  sl16   = 16,
  sl20   = 20,
  sl32   = 32,
  sl40   = 40,
  sl64   = 64,
  sl80   = 80,
  sl128  = 128,
  sl160  = 160,
  sl256  = 256,
  sl320  = 320,
  sl512  = 512,
  sl640  = 640,
  sl1024 = 1024,
  sl1280 = 1280,
  sl2560 = 2560,
  sl5120 = 5120,
};

/// \brief Duration of the configured grant timer, in multiples of the periodicity. See TS 38.331,
/// "ConfiguredGrantConfig" field \c configuredGrantTimer.
/// \remark [Implementation-defined] The value is not configurable.
constexpr uint8_t CG_TIMER = 4U;

/// \brief Additional DMRS positions of the configured grant PUSCH.
/// \remark [Implementation-defined] The value is not configurable.
constexpr dmrs_additional_positions CG_DMRS_ADD_POS = dmrs_additional_positions::pos2;
/// \brief Maximum number of front-loaded DMRS symbols of the CG PUSCH.
/// \remark [Implementation-defined] The value is not configurable.
constexpr dmrs_max_length CG_DMRS_MAX_LEN = dmrs_max_length::len1;

/// \brief MCS table of the configured grant PUSCH, which uses CP-OFDM.
/// \remark [Implementation-defined] The value is not configurable.
constexpr pusch_mcs_table CG_MCS_TABLE = pusch_mcs_table::qam64;

} // namespace ocudu

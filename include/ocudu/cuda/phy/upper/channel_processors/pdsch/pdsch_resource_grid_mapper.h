// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// \brief Layer mapping and antenna port mapping of the downlink shared channel on the GPU, as per
/// TS 38.211, Sections 7.3.1.3 and 7.3.1.4.
///
/// The host decides which resource element of the grid each modulation symbol belongs to, as
/// Sections 7.3.1.5 and 7.3.1.6 prescribe, and gives the offset of each one. The device combines
/// the layers of a resource element through the precoding matrix and writes the result at those
/// offsets, so the grid never crosses the bus.
///
/// The entry points take and return device memory and queue their work on a stream. None of them
/// synchronises, so a caller reads the output only after the stream has run.

#pragma once

#include "ocudu/cuda/adt/cuda_error.h"
#include "ocudu/cuda/adt/cuda_stream.h"
#include "ocudu/ran/precoding/precoding_weight_matrix.h"
#include <cstdint>

namespace ocudu {
namespace cuda {

/// \brief Precodes modulation symbols and writes them into a resource grid the device holds.
///
/// The symbols of a resource element are combined into one value per port, each the sum over the
/// layers of the symbol times its weight. Every layer after the first is fused into the running
/// sum and the result is rounded half to even, which is how the channel precoder of an x86 host
/// combines and rounds them. A host that fuses a different product of the complex multiplication
/// reaches the same value, and can round the last bit of it the other way.
///
/// A resource element whose offset falls outside a port of the grid is not written. The offsets
/// come from the mapping the host computed, and dropping the element keeps a mapping that
/// disagrees with the grid from writing over whatever follows it.
///
/// \param[out] d_grid               Resource grid in device memory. Each resource element is a pair
///                                  of BF16 words, the real part first, in the layout
///                                  \c resource_grid_reader::get_buffer() describes. Holds the
///                                  ports of the matrix, each of \c nof_grid_re_per_port resource
///                                  elements.
/// \param[in]  d_symbols            Modulation symbols in device memory, 2 bytes each, the real
///                                  part first. They are resource element major and layer
///                                  interleaved, so the symbol of layer \c l of resource element
///                                  \c i sits at index <tt>i * nof_layers + l</tt>.
/// \param[in]  d_re_offsets         Offset of each resource element within 1 port of the grid, in
///                                  device memory. Holds \c nof_re entries.
/// \param[in]  nof_re               Number of resource elements to map.
/// \param[in]  nof_grid_re_per_port Number of resource elements 1 port of the grid holds.
/// \param[in]  precoding            Precoding matrix, carrying the modulation scaling and the power
///                                  scaling, as the host channel precoder receives it.
/// \param[in]  stream               Stream the work is queued on.
/// \return A successful result, or a description of the error.
cuda_result map_pdsch_resource_elements(uint16_t*                      d_grid,
                                        const int8_t*                  d_symbols,
                                        const uint32_t*                d_re_offsets,
                                        unsigned                       nof_re,
                                        unsigned                       nof_grid_re_per_port,
                                        const precoding_weight_matrix& precoding,
                                        const cuda_stream&             stream);

} // namespace cuda
} // namespace ocudu

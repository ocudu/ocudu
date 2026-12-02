// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ul_bsr.h"
#include "ocudu/ocudulog/ocudulog.h"
#include "ocudu/ran/logical_channel/bsr_buffer_size.h"
#include <algorithm>

using namespace ocudu;

expected<long_bsr_report> ocudu::decode_lbsr(bsr_format format, byte_buffer_view payload)
{
  long_bsr_report lbsr = {};

  // Represents a Long BSR report with buffer size set to 0 for all LCGs.
  static const long_bsr_report empty_lbsr_report = {.list = {
                                                        {uint_to_lcg_id(0), 0},
                                                        {uint_to_lcg_id(1), 0},
                                                        {uint_to_lcg_id(2), 0},
                                                        {uint_to_lcg_id(3), 0},
                                                        {uint_to_lcg_id(4), 0},
                                                        {uint_to_lcg_id(5), 0},
                                                        {uint_to_lcg_id(6), 0},
                                                        {uint_to_lcg_id(7), 0},
                                                    }};

  // A zero-length CE carries no LCG bitmap, and reading it would access memory outside the payload.
  if (payload.empty()) {
    ocudulog::fetch_basic_logger("MAC").warning("Discarding LongBSR CE. Cause: Empty payload.");
    return make_unexpected(default_error_t{});
  }

  byte_buffer_reader reader = payload;

  // read LCG bitmap
  const uint8_t bitmap = *reader;
  ++reader;

  // early stop if LBSR is empty
  if (bitmap == 0) {
    // See TS 38.321, clause 5.4.5. Padding BSR: "UL resources are allocated and number of padding bits is equal to or
    // larger than the size of the Buffer Status Report MAC CE plus its subheader".
    // For Padding BSR, "if the number of padding bits is equal to or larger than the size of the Long BSR plus its
    // subheader, report Long BSR for all LCGs which have data available for transmission".

    // NOTE: This is a loophole in specification where UL resources allocated are big enough that the number of padding
    // bits is larger than size of Long BSR plus its subheader and there is no data available for transmission.

    // [Implementation-defined] If all LCG(i) bits are zero, we assume buffer status to be zero since some basebands
    // send LBSR with all zero to indicate buffer status of zero.
    return empty_lbsr_report;
  }

  for (uint8_t i = 0; i != MAX_NOF_LCGS; i++) {
    // If LCGi bit is enabled, it means the next 8-bit BSR value corresponds to it
    if ((bitmap & (0x1U << i)) != 0) {
      lcg_bsr_report bsr = {};
      bsr.lcg_id         = uint_to_lcg_id(i);
      if (reader.length() > 0) {
        bsr.buffer_size = *reader;
        ++reader;

        if (bsr.buffer_size == 255) {
          ocudulog::fetch_basic_logger("MAC").warning("lcg={}: Discarding BSR. Cause: BSR=255 is invalid.", i);
          return make_unexpected(default_error_t{});
        }
      } else if (format == bsr_format::LONG_TRUNC_BSR) {
        // In the case of Long truncated BSR, some LCG buffer sizes may not be present. Assume BSR > 0 in that case.
        // Assume that the LCG has 64 bytes pending (implementation-defined).
        bsr.buffer_size = 64;
      } else {
        ocudulog::fetch_basic_logger("MAC").error(
            "Error parsing LongBSR CE: sdu_length={} but there are {} active bsr\n",
            payload.length(),
            lbsr.list.size());
        return make_unexpected(default_error_t{});
      }
      lbsr.list.push_back(bsr);
    } else if (format == bsr_format::LONG_TRUNC_BSR) {
      // As per TS 38.321, clause 6.1.3, "For the Long BSR format, this field indicates the presence of the Buffer Size
      // field for the logical channel group i. The LCGi field set to "1" indicates that the Buffer Size field for the
      // logical channel group i is reported. The LCGi field set to "0" indicates that the Buffer Size field for the
      // logical channel group i is not reported.
      // For the Long Truncated BSR format, this field indicates whether logical channel group i has data available.The
      // LCGi field set to "1" indicates that logical channel group i has data available. The LCGi field set to "0"
      // indicates that logical channel group i does not have data available".
      lbsr.list.push_back({uint_to_lcg_id(i), 0});
    }
  }

  return lbsr;
}

/// Converts the buffer size field of a BSR (5 or 8-bit Buffer Size field) into Bytes.
/// \param buff_size_index The buffer size field contained in the MAC PDU.
/// \param format The BSR format that determines the buffer size field length.
/// \return The actual buffer size level in Bytes.
uint32_t ocudu::buff_size_field_to_bytes(size_t buff_size_index, bsr_format format)
{
  // [Implementation-defined] Difference between the 2nd largest and the largest UL buffer size in bytes.
  // The resulting value of largest UL buffer (700kB) is approx. the amount of UL data that can be transmitted during 1
  // frame, assuming (i) 1 UE; (ii) 2 layers-UL MIMO; (iii) 2D1S7U TDD pattern. This value is enough to guarantee that
  // the scheduler UL pending data never reach 0 in between 2 consecutive BSRs, which we observed to be reported every
  // frame during UL-UDP full buffer (this value depends on the configuration).
  static constexpr uint32_t max_offset = 550000;

  const span<const uint32_t> levels = get_buffer_size_levels(format);
  const size_t               idx    = std::min(buff_size_index, levels.size() - 1);
  const uint32_t             offset = buff_size_index >= levels.size() - 1 ? max_offset : 0;
  return levels[idx] + offset;
}

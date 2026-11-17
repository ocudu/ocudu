// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/phy/upper/channel_processors/prach/prach_detector.h"
#include "ocudu/ran/prach/prach_constants.h"
#include <vector>

namespace ocudu {

class prach_detector_spy : public prach_detector
{
  bool                  detect_method_been_called = false;
  std::vector<unsigned> td_occasions;

public:
  // The detector runs in a real-time task, so recording a slot of calls must not allocate.
  prach_detector_spy() { td_occasions.reserve(prach_constants::MAX_NOF_PRACH_TD_OCCASIONS); }

  prach_detection_result detect(const prach_buffer& input, const configuration& config) override
  {
    detect_method_been_called = true;
    td_occasions.push_back(config.td_occasion);

    // One preamble per call, numbered after the occasion, so that each result can be traced to its occasion.
    prach_detection_result result;
    result.preambles.emplace_back().preamble_index = preamble_index_offset + config.td_occasion;
    return result;
  }

  bool has_detect_method_been_called() const { return detect_method_been_called; }

  /// Preamble index reported for occasion 0. Occasion \c n reports this value plus \c n.
  static constexpr unsigned preamble_index_offset = 10;

  /// Returns the time-domain occasions the detector has been asked to process, in call order.
  const std::vector<unsigned>& get_td_occasions() const { return td_occasions; }
};

} // namespace ocudu

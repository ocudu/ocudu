// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/ran/logical_channel/bsr_buffer_size.h"
#include <gtest/gtest.h>

using namespace ocudu;

TEST(bsr_buffer_size_test, zero_bytes_map_to_the_first_index)
{
  ASSERT_EQ(bytes_to_buff_size_field(0, bsr_format::SHORT_BSR), 0);
  ASSERT_EQ(bytes_to_buff_size_field(0, bsr_format::LONG_BSR), 0);
}

TEST(bsr_buffer_size_test, each_level_maps_to_its_index_and_bytes_above_it_to_the_next)
{
  for (bsr_format format :
       {bsr_format::SHORT_BSR, bsr_format::SHORT_TRUNC_BSR, bsr_format::LONG_BSR, bsr_format::LONG_TRUNC_BSR}) {
    const span<const uint32_t> levels = get_buffer_size_levels(format);
    for (unsigned i = 0, e = levels.size() - 1; i != e; ++i) {
      ASSERT_EQ(bytes_to_buff_size_field(levels[i], format), i);
      ASSERT_EQ(bytes_to_buff_size_field(levels[i] + 1, format), i + 1);
    }
  }
}

TEST(bsr_buffer_size_test, bytes_above_the_highest_level_map_to_the_last_index)
{
  ASSERT_EQ(bytes_to_buff_size_field(UINT32_MAX, bsr_format::SHORT_BSR), 31);
  ASSERT_EQ(bytes_to_buff_size_field(UINT32_MAX, bsr_format::LONG_BSR), 254);
}

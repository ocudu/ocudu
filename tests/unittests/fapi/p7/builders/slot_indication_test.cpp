// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/fapi/p7/builders/slot_indication_builder.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace fapi;

TEST(slot_indication_builder_test, build_stores_the_slot_and_the_time_point)
{
  slot_point_extended                                slot(slot_point(subcarrier_spacing::kHz30, 419, 12));
  std::chrono::time_point<std::chrono::system_clock> time_point(std::chrono::seconds(1700000000));

  slot_indication msg = build_slot_indication(slot, time_point);

  EXPECT_EQ(slot, msg.slot);
  EXPECT_EQ(time_point, msg.time_point);
}

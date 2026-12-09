// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "context_repository_helpers.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace ofh;

namespace {
/// Test fixture for tests involving a single array of bytes.
class context_repository_helpers_param_test : public ::testing::TestWithParam<std::tuple<subcarrier_spacing, unsigned>>
{
protected:
  subcarrier_spacing scs           = std::get<0>(GetParam());
  unsigned           min_repo_size = std::get<1>(GetParam());
};

} // namespace

TEST_P(context_repository_helpers_param_test, first_and_last_repo_size_slot_index_share_same_index)
{
  unsigned repo_size = calculate_repository_size(scs, min_repo_size);

  for (unsigned i = 0, b = repo_size; i != repo_size; i++, --b) {
    slot_point initial_wrap = slot_point(scs, 0, 0) + i;
    slot_point end_wrap     = slot_point(scs, 0, 0) - b;
    ASSERT_EQ(calculate_repository_index(initial_wrap, repo_size), calculate_repository_index(end_wrap, repo_size));
  }
}

TEST_P(context_repository_helpers_param_test, next_repo_size_position_of_the_repo_do_not_share_index)
{
  unsigned repo_size = calculate_repository_size(scs, min_repo_size);

  for (unsigned b = repo_size; b; --b) {
    slot_point end_wrap = slot_point(scs, 0, 0) - b;
    // Check that in the next repo_size slots, there is no repeated index.
    for (unsigned i = 1; i != repo_size; i++) {
      slot_point initial_wrap = end_wrap + i;
      ASSERT_NE(calculate_repository_index(initial_wrap, repo_size), calculate_repository_index(end_wrap, repo_size));
    }
  }
}

TEST_P(context_repository_helpers_param_test, repositories_sizes_not_being_multiple_of_total_number_of_slots_fails)
{
  unsigned repo_size = min_repo_size;

  bool result = true;
  for (unsigned b = repo_size; b; --b) {
    slot_point end_wrap = slot_point(scs, 0, 0) - b;
    // Check that in the next repo_size slots, there is no repeated index.
    for (unsigned i = 1; i != repo_size && result; i++) {
      slot_point initial_wrap = end_wrap + i;
      result = calculate_repository_index(initial_wrap, repo_size) != calculate_repository_index(end_wrap, repo_size);
      if (!result) {
        break;
      }
    }
  }

  // If the total number of slots is not multiple of the repository size, result should be false.
  if (SFN_MAX_VALUE * get_nof_slots_per_subframe(scs) * NOF_SUBFRAMES_PER_FRAME % min_repo_size) {
    ASSERT_FALSE(result);
  } else {
    ASSERT_TRUE(result);
  }
}

INSTANTIATE_TEST_SUITE_P(context_repository_helpers_param_test_suite,
                         context_repository_helpers_param_test,
                         ::testing::Combine(::testing::Values(subcarrier_spacing::kHz15,
                                                              subcarrier_spacing::kHz30,
                                                              subcarrier_spacing::kHz60,
                                                              subcarrier_spacing::kHz120,
                                                              subcarrier_spacing::kHz240),
                                            ::testing::Range(4U, 124U, 4U)));

TEST(context_repository_minimum_size_test, short_prach_reception_window_keeps_the_default_size)
{
  ASSERT_EQ(20, calculate_minimum_repository_size(5, 18, 14));
}

TEST(context_repository_minimum_size_test, prach_context_is_not_overwritten_before_the_prach_window_ends)
{
  static constexpr unsigned nof_symbols = 14;

  for (unsigned max_proc_delay = 1; max_proc_delay != 11; ++max_proc_delay) {
    for (unsigned prach_window_end = 0; prach_window_end != 150; ++prach_window_end) {
      unsigned repo_size = calculate_repository_size(
          subcarrier_spacing::kHz15, calculate_minimum_repository_size(max_proc_delay, prach_window_end, nof_symbols));

      // The PRACH context of slot 0 is closed in slot 1, after the PRACH reception window.
      unsigned close_symbol = nof_symbols + prach_window_end + 1;
      // The context of slot repo_size uses the same index and can be added max_proc_delay slots before its slot.
      unsigned overwrite_symbol = (repo_size - max_proc_delay) * nof_symbols;

      ASSERT_GE(overwrite_symbol, close_symbol)
          << "max_proc_delay=" << max_proc_delay << " prach_window_end=" << prach_window_end;
    }
  }
}

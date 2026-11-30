// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "../receiver/helpers.h"
#include "ocudu/phy/support/support_factories.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace ofh;
using namespace ofh::testing;

namespace {

/// Pool holding one short preamble PRACH buffer with up to six time-domain occasions.
class prach_short_buffer_pool
{
  std::unique_ptr<prach_buffer_pool> pool;

public:
  prach_short_buffer_pool()
  {
    std::vector<std::unique_ptr<prach_buffer>> buffers;
    buffers.push_back(create_prach_buffer_short(1, 6, 1));
    pool = std::make_unique<prach_buffer_pool>(buffers);
  }

  shared_prach_buffer get() { return pool->get(); }
};

prach_buffer_context make_buffer_context(prach_format_type format, unsigned nof_td_occasions)
{
  return prach_buffer_context{.ports                 = {0},
                              .slot                  = slot_point(0, 0, 0),
                              .nof_prb_ul_grid       = 52,
                              .root_sequence_index   = 0,
                              .rb_offset             = 0,
                              .sector                = 0,
                              .start_symbol          = 0,
                              .format                = format,
                              .nof_td_occasions      = static_cast<uint8_t>(nof_td_occasions),
                              .nof_fd_occasions      = 1,
                              .pusch_scs             = subcarrier_spacing::kHz15,
                              .restricted_set        = restricted_set_config::UNRESTRICTED,
                              .zero_correlation_zone = 0,
                              .start_preamble_index  = 0,
                              .nof_preamble_indices  = 64};
}

/// Returns true if every RE of the given PRACH buffer symbol of the first port holds the given value.
bool symbol_holds(const prach_buffer& buffer, unsigned i_td_occasion, unsigned i_symbol, cbf16_t value)
{
  span<const cbf16_t> symbol = buffer.get_symbol(0, i_td_occasion, 0, i_symbol);
  return std::all_of(symbol.begin(), symbol.end(), [value](cbf16_t re) { return re == value; });
}

} // namespace

TEST(prach_context_test, symbol_is_written_to_the_occasion_it_belongs_to)
{
  prach_short_buffer_pool pool;
  shared_prach_buffer     buffer_ptr = pool.get();
  prach_buffer&           buffer     = *buffer_ptr;
  prach_slot_context      context(
      make_prach_occasion_mappings(0, 2, 2, 3), make_buffer_context(prach_format_type::A1, 3), std::move(buffer_ptr));

  std::vector<cbf16_t> samples(buffer.get_sequence_length(), cbf16_t(1, 0));

  // Format A1 occupies two symbols per occasion, so symbol 4 is symbol 0 of occasion 2.
  bool written = context.write_iq(0, 4, 0, samples);

  EXPECT_TRUE(written);
  EXPECT_TRUE(symbol_holds(buffer, 2, 0, cbf16_t(1, 0)));
  EXPECT_TRUE(symbol_holds(buffer, 0, 0, cbf16_t(0, 0)));
}

TEST(prach_context_test, buffer_is_complete_only_when_every_occasion_is_written)
{
  prach_short_buffer_pool pool;
  shared_prach_buffer     buffer_ptr = pool.get();
  std::vector<cbf16_t>    samples(buffer_ptr->get_sequence_length(), cbf16_t(1, 0));
  prach_slot_context      context(
      make_prach_occasion_mappings(0, 2, 2, 3), make_buffer_context(prach_format_type::A1, 3), std::move(buffer_ptr));

  for (unsigned symbol = 0; symbol != 4; ++symbol) {
    ASSERT_TRUE(context.write_iq(0, symbol, 0, samples));
  }
  EXPECT_FALSE(context.try_getting_complete_prach_buffer().has_value());

  for (unsigned symbol = 4; symbol != 6; ++symbol) {
    ASSERT_TRUE(context.write_iq(0, symbol, 0, samples));
  }
  EXPECT_TRUE(context.try_getting_complete_prach_buffer().has_value());
}

TEST(prach_context_test, symbol_between_two_occasions_is_dropped)
{
  prach_short_buffer_pool pool;
  shared_prach_buffer     buffer_ptr = pool.get();
  prach_buffer&           buffer     = *buffer_ptr;
  std::vector<cbf16_t>    samples(buffer_ptr->get_sequence_length(), cbf16_t(1, 0));
  prach_slot_context      context(
      make_prach_occasion_mappings(0, 4, 6, 2), make_buffer_context(prach_format_type::C2, 2), std::move(buffer_ptr));

  // Format C2 has four PRACH Symbols in an occasion of six symbols, so symbol 4 lies in the gap after occasion 0.
  EXPECT_FALSE(context.write_iq(0, 4, 0, samples));
  // Symbol 6 is symbol 0 of occasion 1.
  EXPECT_TRUE(context.write_iq(0, 6, 0, samples));
  EXPECT_TRUE(symbol_holds(buffer, 1, 0, cbf16_t(1, 0)));
}

TEST(prach_context_test, buffer_with_gaps_is_complete_only_when_every_occasion_is_written)
{
  prach_short_buffer_pool pool;
  shared_prach_buffer     buffer_ptr = pool.get();
  prach_buffer&           buffer     = *buffer_ptr;
  std::vector<cbf16_t>    samples(buffer_ptr->get_sequence_length(), cbf16_t(1, 0));
  // Two C2 occasions: PRACH Symbols 0-3 and 6-9.
  prach_slot_context context(
      make_prach_occasion_mappings(0, 4, 6, 2), make_buffer_context(prach_format_type::C2, 2), std::move(buffer_ptr));

  for (unsigned symbol : {0U, 1U, 2U, 3U, 6U, 7U, 8U}) {
    ASSERT_TRUE(context.write_iq(0, symbol, 0, samples));
  }
  EXPECT_FALSE(context.try_getting_complete_prach_buffer().has_value());

  ASSERT_TRUE(context.write_iq(0, 9, 0, samples));
  EXPECT_TRUE(symbol_holds(buffer, 1, 3, cbf16_t(1, 0)));
  EXPECT_TRUE(context.try_getting_complete_prach_buffer().has_value());
}

TEST(prach_context_test, symbol_past_the_last_occasion_is_dropped)
{
  prach_short_buffer_pool pool;
  shared_prach_buffer     buffer_ptr = pool.get();
  std::vector<cbf16_t>    samples(buffer_ptr->get_sequence_length(), cbf16_t(1, 0));
  prach_slot_context      context(
      make_prach_occasion_mappings(0, 2, 2, 3), make_buffer_context(prach_format_type::A1, 3), std::move(buffer_ptr));

  EXPECT_FALSE(context.write_iq(0, 6, 0, samples));
}

TEST(prach_context_test, occasions_are_counted_from_a_non_zero_start_symbol)
{
  prach_short_buffer_pool pool;
  shared_prach_buffer     buffer_ptr = pool.get();
  prach_buffer&           buffer     = *buffer_ptr;
  std::vector<cbf16_t>    samples(buffer.get_sequence_length(), cbf16_t(1, 0));
  prach_buffer_context    buffer_context = make_buffer_context(prach_format_type::A1, 3);
  buffer_context.start_symbol            = 2;
  prach_slot_context context(make_prach_occasion_mappings(2, 2, 2, 3), buffer_context, std::move(buffer_ptr));

  // The three occasions span symbols 2 to 7, so symbol 6 is symbol 0 of occasion 2.
  EXPECT_TRUE(context.write_iq(0, 6, 0, samples));
  EXPECT_TRUE(symbol_holds(buffer, 2, 0, cbf16_t(1, 0)));
  // Symbol 1 precedes the first occasion and symbol 8 follows the last one.
  EXPECT_FALSE(context.write_iq(0, 1, 0, samples));
  EXPECT_FALSE(context.write_iq(0, 8, 0, samples));
}

TEST(prach_context_test, unwritten_occasions_hold_zeros_when_the_context_is_popped)
{
  prach_short_buffer_pool pool;
  shared_prach_buffer     buffer_ptr            = pool.get();
  const unsigned          nof_td_occasions      = 3;
  const unsigned          symbols_per_occasions = 2;

  // Stale data from a previous use of the buffer.
  for (unsigned i_occasion = 0; i_occasion != nof_td_occasions; ++i_occasion) {
    for (unsigned i_symbol = 0; i_symbol != symbols_per_occasions; ++i_symbol) {
      span<cbf16_t> symbol = buffer_ptr->get_symbol(0, i_occasion, 0, i_symbol);
      std::fill(symbol.begin(), symbol.end(), cbf16_t(5, 5));
    }
  }

  std::vector<cbf16_t> samples(buffer_ptr->get_sequence_length(), cbf16_t(1, 0));
  prach_slot_context   context(make_prach_occasion_mappings(0, 2, 2, 3),
                             make_buffer_context(prach_format_type::A1, nof_td_occasions),
                             std::move(buffer_ptr));

  ASSERT_TRUE(context.write_iq(0, 0, 0, samples));
  ASSERT_TRUE(context.write_iq(0, 1, 0, samples));

  prach_slot_context::prach_context_information info = context.pop_context_information();
  ASSERT_TRUE(info.buffer != nullptr);

  // The written occasion keeps its samples.
  for (unsigned i_symbol = 0; i_symbol != symbols_per_occasions; ++i_symbol) {
    span<const cbf16_t> symbol = info.buffer->get_symbol(0, 0, 0, i_symbol);
    EXPECT_TRUE(std::equal(symbol.begin(), symbol.end(), samples.begin(), samples.end())) << "symbol=" << i_symbol;
  }

  for (unsigned i_occasion = 1; i_occasion != nof_td_occasions; ++i_occasion) {
    for (unsigned i_symbol = 0; i_symbol != symbols_per_occasions; ++i_symbol) {
      span<const cbf16_t> symbol = info.buffer->get_symbol(0, i_occasion, 0, i_symbol);
      EXPECT_TRUE(std::all_of(symbol.begin(), symbol.end(), [](cbf16_t value) { return value == cbf16_t(0, 0); }))
          << "occasion=" << i_occasion << " symbol=" << i_symbol;
    }
  }
}

TEST(prach_context_test, symbols_are_written_where_their_mapping_points)
{
  prach_short_buffer_pool pool;
  shared_prach_buffer     buffer_ptr = pool.get();
  prach_buffer&           buffer     = *buffer_ptr;
  std::vector<cbf16_t>    samples(buffer.get_sequence_length(), cbf16_t(1, 0));

  // Two C0 occasions of one PRACH Symbol, requested in symbols 2 and 4, filling occasions 1 and 0.
  prach_occasion_mappings occasions = {{.metadata = {.td_occasion = 1, .fd_occasion = 0}, .ofh_symbols = {2, 3}},
                                       {.metadata = {.td_occasion = 0, .fd_occasion = 0}, .ofh_symbols = {4, 5}}};
  prach_slot_context      context(occasions, make_buffer_context(prach_format_type::C0, 2), std::move(buffer_ptr));

  EXPECT_FALSE(context.write_iq(0, 3, 0, samples));
  ASSERT_TRUE(context.write_iq(0, 2, 0, samples));
  EXPECT_EQ(buffer.get_symbol(0, 1, 0, 0)[0], cbf16_t(1, 0));
  EXPECT_EQ(buffer.get_symbol(0, 0, 0, 0)[0], cbf16_t(0, 0));
  EXPECT_FALSE(context.try_getting_complete_prach_buffer().has_value());

  ASSERT_TRUE(context.write_iq(0, 4, 0, samples));
  EXPECT_EQ(buffer.get_symbol(0, 0, 0, 0)[0], cbf16_t(1, 0));
  EXPECT_TRUE(context.try_getting_complete_prach_buffer().has_value());
}

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "../../../../lib/ofh/receiver/ofh_closed_rx_window_handler.h"
#include "../ofh_uplane_rx_symbol_notifier_test_doubles.h"
#include "helpers.h"
#include "ocudu/ocudulog/ocudulog.h"
#include "ocudu/support/executors/inline_task_executor.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace ofh;
using namespace ofh::testing;

static constexpr unsigned nof_symbols = 14;

namespace {

class ofh_closed_rx_window_handler_fixture : public ::testing::Test
{
protected:
  slot_point                                     prach_slot{0, 0, 1};
  inline_task_executor                           executor;
  std::unique_ptr<prach_buffer_pool>             prach_pool = create_prach_buffer_pool(prach_format_type::zero);
  std::shared_ptr<prach_context_repository>      prach_repo = std::make_shared<prach_context_repository>(20);
  std::shared_ptr<uplane_rx_symbol_notifier_spy> notifier   = std::make_shared<uplane_rx_symbol_notifier_spy>();

  closed_rx_window_handler create_handler(const rx_window_timing_parameters& rx_timing_params,
                                          const rx_window_timing_parameters& prach_rx_timing_params)
  {
    closed_rx_window_handler_config config;
    config.sector                 = 0;
    config.rx_timing_params       = rx_timing_params;
    config.prach_rx_timing_params = prach_rx_timing_params;

    return closed_rx_window_handler(config,
                                    {&ocudulog::fetch_basic_logger("TEST"),
                                     &executor,
                                     prach_repo,
                                     std::make_shared<uplink_context_repository>(20),
                                     notifier});
  }

  void add_prach_context()
  {
    prach_buffer_context context = {.ports                 = {0},
                                    .slot                  = prach_slot,
                                    .nof_prb_ul_grid       = 12,
                                    .root_sequence_index   = 0,
                                    .rb_offset             = 0,
                                    .sector                = 0,
                                    .start_symbol          = 0,
                                    .format                = prach_format_type::zero,
                                    .nof_td_occasions      = 1,
                                    .nof_fd_occasions      = 1,
                                    .pusch_scs             = subcarrier_spacing::kHz15,
                                    .restricted_set        = restricted_set_config::UNRESTRICTED,
                                    .zero_correlation_zone = 0,
                                    .start_preamble_index  = 0,
                                    .nof_preamble_indices  = 1};
    prach_repo->add(
        context, prach_pool->get(), ocudulog::fetch_basic_logger("TEST"), make_prach_occasion_mappings(0, 1));
  }

  /// Notifies the OTA symbols of the slot after the PRACH slot, up to the given symbol index.
  static void notify_next_slot_symbols(closed_rx_window_handler& handler, slot_point slot, unsigned last_symbol)
  {
    for (unsigned symbol = 0; symbol <= last_symbol; ++symbol) {
      handler.on_new_symbol({slot_symbol_point(slot + 1, symbol, nof_symbols), 0, {}});
    }
  }
};

} // namespace

TEST_F(ofh_closed_rx_window_handler_fixture, prach_is_closed_with_the_prach_window)
{
  closed_rx_window_handler handler = create_handler({0, 2}, {0, 10});
  handler.start();
  add_prach_context();

  // The uplink data window closes at symbol 3 of the next slot, the PRACH one is still open.
  notify_next_slot_symbols(handler, prach_slot, 3);
  ASSERT_FALSE(notifier->has_new_prach_function_been_called());

  // The PRACH window closes at symbol 11 of the next slot.
  notify_next_slot_symbols(handler, prach_slot, 11);
  ASSERT_TRUE(notifier->has_new_prach_function_been_called());

  closed_rx_window_metrics metrics;
  handler.collect_metrics(metrics);
  ASSERT_EQ(1, metrics.nof_missing_prach_contexts);
  ASSERT_EQ(0, metrics.nof_missing_uplink_symbols);
}

TEST_F(ofh_closed_rx_window_handler_fixture, prach_with_the_uplink_window_is_closed_with_the_uplink_data)
{
  closed_rx_window_handler handler = create_handler({0, 2}, {0, 2});
  handler.start();
  add_prach_context();

  notify_next_slot_symbols(handler, prach_slot, 2);
  ASSERT_FALSE(notifier->has_new_prach_function_been_called());

  notify_next_slot_symbols(handler, prach_slot, 3);
  ASSERT_TRUE(notifier->has_new_prach_function_been_called());
}

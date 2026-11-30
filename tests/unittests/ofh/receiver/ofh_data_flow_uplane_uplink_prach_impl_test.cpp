// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "../../../../lib/ofh/receiver/ofh_data_flow_uplane_uplink_prach_impl.h"
#include "../ofh_uplane_rx_symbol_notifier_test_doubles.h"
#include "helpers.h"
#include "ocudu/ocudulog/ocudulog.h"
#include "ocudu/ofh/serdes/ofh_message_decoder_properties.h"
#include "ocudu/ofh/serdes/ofh_uplane_message_decoder.h"
#include "ocudu/phy/support/support_factories.h"
#include "ocudu/ran/prach/prach_preamble_information.h"
#include <gtest/gtest.h>
#include <tuple>

using namespace ocudu;
using namespace ofh;
using namespace ofh::testing;

namespace {
class uplane_message_decoder_spy : public uplane_message_decoder
{
  uplane_message_decoder_results spy_results;

public:
  bool decode(uplane_message_decoder_results& results, span<const uint8_t> message) override
  {
    results = spy_results;

    return true;
  }

  void set_results(const uplane_message_decoder_results& results) { spy_results = results; }
};

} // namespace

class data_flow_uplane_uplink_prach_impl_fixture
  : public ::testing::TestWithParam<std::tuple<prach_format_type, bool, bool>>
{
protected:
  const static_vector<unsigned, MAX_NOF_SUPPORTED_EAXC> ul_eaxc = {5, 1, 2, 3};
  std::tuple<prach_format_type, bool, bool>             params  = GetParam();
  slot_point                                            slot;
  unsigned                                              symbol                    = 0;
  unsigned                                              sector                    = 0;
  unsigned                                              eaxc                      = 5;
  bool                                                  is_cplane_enabled         = std::get<1>(params);
  bool                                                  ignore_prach_start_symbol = std::get<2>(params);
  prach_format_type                                     format                    = std::get<0>(params);

  std::unique_ptr<prach_buffer_pool>                prach_pool;
  shared_prach_buffer                               buffer;
  prach_buffer_context                              buffer_context;
  unsigned                                          preamble_length;
  unsigned                                          nof_symbols;
  message_decoder_results                           results;
  std::shared_ptr<prach_context_repository>         repo = std::make_shared<prach_context_repository>(1);
  uplane_rx_symbol_notifier_spy*                    notifier;
  std::shared_ptr<uplink_cplane_context_repository> ul_cplane_context_repo_ptr =
      std::make_shared<uplink_cplane_context_repository>(1);
  std::shared_ptr<prach_context_repository> prach_context_repo = std::make_shared<prach_context_repository>(1);
  uplane_message_decoder_spy*               uplane_decoder;
  data_flow_uplane_uplink_prach_impl        data_flow;

public:
  data_flow_uplane_uplink_prach_impl_fixture() :
    slot(0, 0, 1),
    prach_pool(create_prach_buffer_pool(format)),
    preamble_length(is_long_preamble(format) ? 839 : 139),
    nof_symbols(is_long_preamble(format)
                    ? get_prach_preamble_long_info(format).nof_symbols
                    : get_prach_preamble_short_info(format, to_ra_subcarrier_spacing(subcarrier_spacing::kHz30), true)
                          .nof_symbols),
    data_flow(get_config(), get_dependencies())
  {
    buffer_context = prach_buffer_context{.ports            = {0},
                                          .slot             = slot,
                                          .start_symbol     = 0,
                                          .format           = format,
                                          .nof_td_occasions = 1,
                                          .nof_fd_occasions = 1,
                                          .pusch_scs        = ocudu::subcarrier_spacing::kHz30};

    buffer = prach_pool->get();

    repo->add(buffer_context,
              buffer.clone(),
              ocudulog::fetch_basic_logger("TEST"),
              make_prach_occasion_mappings(0, nof_symbols));
    repo->process_pending_contexts();

    results.uplane_results.params.slot      = slot;
    results.uplane_results.params.symbol_id = 0;
    results.eaxc                            = 4;
    auto& section                           = results.uplane_results.sections.emplace_back();
    section.iq_samples.resize(MAX_NOF_SUBCARRIERS);

    ul_cplane_context context = {.filter_index = ocudu::ofh::filter_index_type::ul_prach_preamble_1p25khz,
                                 .start_symbol = 0,
                                 .prb_start    = 0,
                                 .nof_prb      = 273,
                                 .nof_symbols  = static_cast<uint8_t>(nof_symbols)};

    // Fill the contexts
    ul_cplane_context_repo_ptr->add(slot, eaxc, context);
    prach_context_repo->add(buffer_context,
                            buffer.clone(),
                            ocudulog::fetch_basic_logger("TEST"),
                            make_prach_occasion_mappings(0, nof_symbols));
    prach_context_repo->process_pending_contexts();
  }

  data_flow_uplane_uplink_prach_impl_config get_config()
  {
    return data_flow_uplane_uplink_prach_impl_config{.sector                    = 0,
                                                     .is_prach_cplane_enabled   = is_cplane_enabled,
                                                     .ignore_prach_start_symbol = ignore_prach_start_symbol,
                                                     .are_metrics_enabled       = false,
                                                     .prach_eaxcs               = ul_eaxc};
  }

  data_flow_uplane_uplink_prach_impl_dependencies get_dependencies()
  {
    data_flow_uplane_uplink_prach_impl_dependencies dependencies;

    dependencies.logger                    = &ocudulog::fetch_basic_logger("TEST");
    dependencies.prach_cplane_context_repo = ul_cplane_context_repo_ptr;
    dependencies.prach_context_repo        = prach_context_repo;

    {
      auto temp             = std::make_shared<uplane_rx_symbol_notifier_spy>();
      notifier              = temp.get();
      dependencies.notifier = std::move(temp);
    }
    {
      auto temp                   = std::make_unique<uplane_message_decoder_spy>();
      uplane_decoder              = temp.get();
      dependencies.uplane_decoder = std::move(temp);
    }

    return dependencies;
  }

  uplane_message_decoder_results build_valid_decoder_results()
  {
    uplane_message_decoder_results deco_results = {
        .params   = {.direction    = data_direction::uplink,
                     .slot         = slot,
                     .filter_index = filter_index_type::ul_prach_preamble_1p25khz,
                     .symbol_id    = 0},
        .sections = {{.is_every_rb_used = true, .use_current_symbol_number = true, .start_prb = 0, .nof_prbs = 273}}};
    deco_results.sections.back().iq_samples.resize(MAX_NOF_SUBCARRIERS);

    return deco_results;
  }
};

INSTANTIATE_TEST_SUITE_P(prach_format,
                         data_flow_uplane_uplink_prach_impl_fixture,
                         ::testing::Combine(::testing::Values(prach_format_type::zero, prach_format_type::B4),
                                            ::testing::Values(true, false),
                                            ::testing::Values(true, false)));

TEST_P(data_flow_uplane_uplink_prach_impl_fixture, valid_message_containing_all_symbols_must_be_notified)
{
  for (unsigned i = 0, e = nof_symbols; i != e; ++i) {
    uplane_message_decoder_results deco_results = build_valid_decoder_results();
    deco_results.params.symbol_id               = i;
    uplane_decoder->set_results(deco_results);

    data_flow.decode_type1_message(eaxc, {}, true);
  }

  ASSERT_FALSE(notifier->has_new_uplink_symbol_function_been_called());
  ASSERT_TRUE(notifier->has_new_prach_function_been_called());
}

TEST_P(data_flow_uplane_uplink_prach_impl_fixture, invalid_filter_index_does_not_write_buffer)
{
  uplane_message_decoder_results deco_results = build_valid_decoder_results();
  deco_results.params.filter_index            = ocudu::ofh::filter_index_type::standard_channel_filter;
  uplane_decoder->set_results(deco_results);
  data_flow.decode_type1_message(eaxc, {}, true);

  ASSERT_FALSE(notifier->has_new_uplink_symbol_function_been_called());
  ASSERT_FALSE(notifier->has_new_prach_function_been_called());
}

TEST_P(data_flow_uplane_uplink_prach_impl_fixture, prbs_outside_prach_range_does_not_notify)
{
  for (unsigned i = 0, e = nof_symbols; i != e; ++i) {
    uplane_message_decoder_results deco_results = build_valid_decoder_results();
    deco_results.params.symbol_id               = i;
    deco_results.sections.front().start_prb     = 272;
    deco_results.sections.front().nof_prbs      = 1;
    uplane_decoder->set_results(deco_results);

    data_flow.decode_type1_message(eaxc, {}, true);
  }

  ASSERT_FALSE(notifier->has_new_uplink_symbol_function_been_called());
  ASSERT_FALSE(notifier->has_new_prach_function_been_called());
}

namespace {

/// Fixture with a PRACH slot holding three time-domain occasions of format A1.
class data_flow_uplane_uplink_prach_multiple_occasions_fixture : public ::testing::Test
{
protected:
  static constexpr unsigned nof_td_occasions  = 3;
  static constexpr unsigned nof_burst_symbols = 6;
  static constexpr unsigned eaxc              = 5;
  // PRBs scheduled for format A1 when PRACH and PUSCH use 15 kHz.
  static constexpr unsigned nof_prach_prbs = 12;

  const static_vector<unsigned, MAX_NOF_SUPPORTED_EAXC> ul_eaxc = {5, 1, 2, 3};
  slot_point                                            slot{0, 0, 1};
  std::unique_ptr<prach_buffer_pool>                    prach_pool;
  shared_prach_buffer                                   buffer;
  std::shared_ptr<uplink_cplane_context_repository> cplane_repo = std::make_shared<uplink_cplane_context_repository>(1);
  std::shared_ptr<prach_context_repository>         prach_repo  = std::make_shared<prach_context_repository>(1);
  uplane_rx_symbol_notifier_spy*                    notifier;
  uplane_message_decoder_spy*                       uplane_decoder;
  std::unique_ptr<data_flow_uplane_uplink_prach_impl> data_flow;

  data_flow_uplane_uplink_prach_multiple_occasions_fixture()
  {
    std::vector<std::unique_ptr<prach_buffer>> buffers;
    buffers.push_back(create_prach_buffer_short(1, nof_td_occasions, 1));
    prach_pool = std::make_unique<prach_buffer_pool>(buffers);
    buffer     = prach_pool->get();

    prach_buffer_context buffer_context{.ports            = {0},
                                        .slot             = slot,
                                        .start_symbol     = 0,
                                        .format           = prach_format_type::A1,
                                        .nof_td_occasions = nof_td_occasions,
                                        .nof_fd_occasions = 1,
                                        .pusch_scs        = subcarrier_spacing::kHz15};
    prach_repo->add(
        buffer_context, buffer.clone(), ocudulog::fetch_basic_logger("TEST"), make_prach_occasion_mappings(0, 2, 2, 3));
    prach_repo->process_pending_contexts();

    // The C-Plane entry spans the whole burst: (3 - 1) * 2 + 2 symbols.
    ul_cplane_context context = {.filter_index = filter_index_type::ul_prach_preamble_short,
                                 .start_symbol = 0,
                                 .prb_start    = 0,
                                 .nof_prb      = nof_prach_prbs,
                                 .nof_symbols  = nof_burst_symbols};
    cplane_repo->add(slot, eaxc, context);

    data_flow_uplane_uplink_prach_impl_dependencies dependencies;
    dependencies.logger                    = &ocudulog::fetch_basic_logger("TEST");
    dependencies.prach_cplane_context_repo = cplane_repo;
    dependencies.prach_context_repo        = prach_repo;
    auto notifier_ptr                      = std::make_shared<uplane_rx_symbol_notifier_spy>();
    notifier                               = notifier_ptr.get();
    dependencies.notifier                  = std::move(notifier_ptr);
    auto decoder_ptr                       = std::make_unique<uplane_message_decoder_spy>();
    uplane_decoder                         = decoder_ptr.get();
    dependencies.uplane_decoder            = std::move(decoder_ptr);

    data_flow = std::make_unique<data_flow_uplane_uplink_prach_impl>(
        data_flow_uplane_uplink_prach_impl_config{.sector                    = 0,
                                                  .is_prach_cplane_enabled   = true,
                                                  .ignore_prach_start_symbol = false,
                                                  .are_metrics_enabled       = false,
                                                  .prach_eaxcs               = ul_eaxc},
        std::move(dependencies));
  }

  /// Feeds the data flow with a U-Plane message of the given symbol carrying unit samples.
  void receive_symbol(unsigned symbol_id)
  {
    uplane_message_decoder_results results = {
        .params   = {.direction    = data_direction::uplink,
                     .slot         = slot,
                     .filter_index = filter_index_type::ul_prach_preamble_short,
                     .symbol_id    = static_cast<uint8_t>(symbol_id)},
        .sections = {
            {.is_every_rb_used = true, .use_current_symbol_number = true, .start_prb = 0, .nof_prbs = nof_prach_prbs}}};
    results.sections.back().iq_samples.resize(nof_prach_prbs * NOF_SUBCARRIERS_PER_RB, cbf16_t(1, 0));
    uplane_decoder->set_results(results);

    data_flow->decode_type1_message(eaxc, {}, true);
  }

  unsigned nof_dropped_messages()
  {
    rx_data_flow_perf_metrics metrics;
    data_flow->get_metrics_collector().collect_metrics(metrics);
    return metrics.nof_dropped_messages;
  }
};

} // namespace

TEST_F(data_flow_uplane_uplink_prach_multiple_occasions_fixture, uplane_symbol_of_a_later_occasion_is_accepted)
{
  // Format A1 occupies two symbols per occasion, so symbol 4 is symbol 0 of occasion 2.
  receive_symbol(4);

  ASSERT_EQ(nof_dropped_messages(), 0U);
  ASSERT_EQ(buffer->get_symbol(0, 2, 0, 0)[0], cbf16_t(1, 0));
  ASSERT_EQ(buffer->get_symbol(0, 0, 0, 0)[0], cbf16_t(0, 0));
  ASSERT_FALSE(notifier->has_new_prach_function_been_called());
}

TEST_F(data_flow_uplane_uplink_prach_multiple_occasions_fixture, uplane_symbol_past_the_cplane_window_is_dropped)
{
  // A C-Plane window one symbol shorter than the burst. Symbol 5 still belongs to occasion 2 of the PRACH context, so
  // only the C-Plane check can drop it.
  ul_cplane_context shorter_window = {.filter_index = filter_index_type::ul_prach_preamble_short,
                                      .start_symbol = 0,
                                      .prb_start    = 0,
                                      .nof_prb      = nof_prach_prbs,
                                      .nof_symbols  = nof_burst_symbols - 1};
  cplane_repo->add(slot, eaxc, shorter_window);

  receive_symbol(nof_burst_symbols - 1);

  ASSERT_EQ(nof_dropped_messages(), 1U);
  ASSERT_EQ(buffer->get_symbol(0, 2, 0, 1)[0], cbf16_t(0, 0));
  ASSERT_FALSE(notifier->has_new_prach_function_been_called());
}

TEST_F(data_flow_uplane_uplink_prach_multiple_occasions_fixture, prach_is_notified_after_the_last_symbol_of_the_burst)
{
  for (unsigned symbol = 0; symbol != nof_burst_symbols - 1; ++symbol) {
    receive_symbol(symbol);
    ASSERT_FALSE(notifier->has_new_prach_function_been_called());
  }

  receive_symbol(nof_burst_symbols - 1);

  ASSERT_EQ(nof_dropped_messages(), 0U);
  ASSERT_TRUE(notifier->has_new_prach_function_been_called());
}

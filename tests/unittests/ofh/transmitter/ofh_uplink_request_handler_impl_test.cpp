// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "../../../../lib/ofh/transmitter/helpers.h"
#include "../../../../lib/ofh/transmitter/ofh_uplink_request_handler_impl.h"
#include "../../phy/support/resource_grid_test_doubles.h"
#include "../receiver/helpers.h"
#include "ofh_data_flow_cplane_scheduling_commands_test_doubles.h"
#include "ocudu/adt/format.h"
#include "ocudu/ofh/ofh_error_notifier.h"
#include "ocudu/ofh/ofh_uplane_rx_symbol_notifier.h"
#include "ocudu/ofh/transmitter/ofh_transmitter_timing_parameters.h"
#include "ocudu/phy/support/resource_grid.h"
#include "ocudu/phy/support/resource_grid_mapper.h"
#include "ocudu/phy/support/resource_grid_reader.h"
#include "ocudu/phy/support/resource_grid_writer.h"
#include "ocudu/phy/support/support_factories.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace ofh;
using namespace ocudu::ofh::testing;

static const static_vector<unsigned, MAX_NOF_SUPPORTED_EAXC> eaxc            = {2};
static const static_vector<unsigned, MAX_NOF_SUPPORTED_EAXC> prach_eaxc      = {4};
static constexpr unsigned                                    REPOSITORY_SIZE = 20U;
static constexpr units::bytes                                mtu_size{9000};

namespace {

/// Spy User-Plane received symbol notifier
class uplane_rx_symbol_notifier_spy : public uplane_rx_symbol_notifier
{
  const resource_grid_reader* rg_reader = nullptr;

public:
  void on_new_uplink_symbol(const uplane_rx_symbol_context& context, shared_resource_grid grid, bool is_valid) override
  {
    rg_reader = &(grid.get_reader());
  }

  void on_new_prach_window_data(const prach_buffer_context& context, shared_prach_buffer buffer) override {}

  const resource_grid_reader* get_reasource_grid_reader() const { return rg_reader; }
};

/// Error notifier spy implementation.
class error_notifier_spy : public error_notifier
{
  bool dl_late    = false;
  bool ul_late    = false;
  bool prach_late = false;

public:
  // See interface for documentation.
  void on_late_downlink_message(const error_context& context) override { dl_late = true; }

  // See interface for documentation.
  void on_late_uplink_message(const error_context& context) override { ul_late = true; }

  // See interface for documentation.
  void on_late_prach_message(const error_context& context) override { prach_late = true; }

  bool is_downlink_late() const { return dl_late; }
  bool is_uplink_late() const { return ul_late; }
  bool is_prach_late() const { return prach_late; }
};

/// Creates a pool holding one short preamble PRACH buffer with every time-domain occasion of a slot.
static std::unique_ptr<prach_buffer_pool> create_short_prach_buffer_pool()
{
  // Two buffers, so that a test can request a second PRACH window while the first is still stored.
  std::vector<std::unique_ptr<prach_buffer>> buffers;
  buffers.push_back(create_prach_buffer_short(1, prach_constants::MAX_NOF_PRACH_TD_OCCASIONS, 1));
  buffers.push_back(create_prach_buffer_short(1, prach_constants::MAX_NOF_PRACH_TD_OCCASIONS, 1));
  return std::make_unique<prach_buffer_pool>(buffers);
}

class ofh_uplink_request_handler_impl_fixture : public ::testing::Test
{
protected:
  const cyclic_prefix                        cp               = {cyclic_prefix::NORMAL};
  subcarrier_spacing                         scs              = subcarrier_spacing::kHz30;
  const tdd_ul_dl_config_common              ttd_pattern      = {subcarrier_spacing::kHz30, {10, 6, 6, 3, 3}, {}};
  tx_window_timing_parameters                tx_timing_params = {0, 0, 8, 5, 0, 0};
  unsigned                                   nof_symbols      = get_nsymb_per_slot(cp);
  std::unique_ptr<prach_buffer_pool>         prach_pool;
  std::unique_ptr<prach_buffer_pool>         short_prach_pool;
  error_notifier_spy                         notifier_spy;
  uplink_request_handler_impl_config         cfg;
  resource_grid_reader_spy                   reader_spy;
  resource_grid_writer_spy                   writer_spy;
  resource_grid_spy                          grid;
  shared_resource_grid_spy                   shared_grid;
  std::shared_ptr<uplink_context_repository> ul_slot_repo;
  std::shared_ptr<prach_context_repository>  ul_prach_repo;
  std::shared_ptr<uplink_notified_grid_symbol_repository> notified_symbol_repo;
  data_flow_cplane_scheduling_commands_spy*               data_flow;
  data_flow_cplane_scheduling_commands_spy*               data_flow_prach;
  uplink_request_handler_impl                             handler;
  uplink_request_handler_impl                             handler_prach_cp_en;
  std::unique_ptr<uplink_request_handler_impl>            td_occasions_handler;

  explicit ofh_uplink_request_handler_impl_fixture() :
    prach_pool(create_prach_buffer_pool(1)),
    short_prach_pool(create_short_prach_buffer_pool()),
    reader_spy(1, 14, 1),
    writer_spy(1, 14, 1),
    grid(reader_spy, writer_spy),
    shared_grid(grid),
    ul_slot_repo(std::make_shared<uplink_context_repository>(REPOSITORY_SIZE)),
    ul_prach_repo(std::make_shared<prach_context_repository>(REPOSITORY_SIZE)),
    notified_symbol_repo(std::make_unique<uplink_notified_grid_symbol_repository>(REPOSITORY_SIZE)),
    handler(get_config_prach_cp_disabled(), get_dependencies_prach_cp_disabled()),
    handler_prach_cp_en(get_config_prach_cp_enabled(), get_dependencies_prach_cp_enabled())
  {
  }

  /// \brief Handles the given PRACH request in time with a new handler.
  ///
  /// The C-Plane messages of the new handler are recorded by \c data_flow_prach.
  void handle_prach_request(const prach_buffer_context&                            context,
                            bool                                                   is_prach_cp_enabled,
                            bool                                                   is_multiple_td_occasions_enabled,
                            const static_vector<unsigned, MAX_NOF_SUPPORTED_EAXC>& eaxcs = prach_eaxc)
  {
    uplink_request_handler_impl_config config     = get_config_prach_cp_enabled();
    config.scs                                    = context.pusch_scs;
    config.prach_eaxc                             = eaxcs;
    config.is_prach_cp_enabled                    = is_prach_cp_enabled;
    config.is_prach_multiple_td_occasions_enabled = is_multiple_td_occasions_enabled;
    td_occasions_handler = std::make_unique<uplink_request_handler_impl>(config, get_dependencies_prach_cp_enabled());

    slot_symbol_point ota_time(context.slot, 0, nof_symbols);
    ota_time -= get_biggest_min_tx_parameter(tx_timing_params) + 1;
    td_occasions_handler->get_ota_symbol_boundary_notifier().on_new_symbol({ota_time, {}});

    td_occasions_handler->handle_prach_occasion(context, short_prach_pool->get());
    ul_prach_repo->process_pending_contexts();
  }

  /// Returns a format A1 PRACH context at 30 kHz with the given number of time-domain occasions from symbol 0.
  static prach_buffer_context make_a1_context(unsigned nof_td_occasions)
  {
    prach_buffer_context context{};
    context.nof_fd_occasions = 1;
    context.nof_td_occasions = nof_td_occasions;
    context.format           = prach_format_type::A1;
    context.slot             = slot_point(1, 20, 1);
    context.pusch_scs        = subcarrier_spacing::kHz30;
    context.start_symbol     = 0;
    return context;
  }

  uplink_request_handler_impl_dependencies get_dependencies_prach_cp_disabled()
  {
    auto temp = std::make_unique<data_flow_cplane_scheduling_commands_spy>();
    data_flow = temp.get();

    return {ocudulog::fetch_basic_logger("TEST"),
            notifier_spy,
            ul_slot_repo,
            ul_prach_repo,
            notified_symbol_repo,
            std::move(temp),
            std::make_shared<ether::eth_frame_pool>(ocudulog::fetch_basic_logger("TEST"),
                                                    mtu_size,
                                                    2,
                                                    ofh::message_type::control_plane,
                                                    ofh::data_direction::uplink)};
  }

  uplink_request_handler_impl_dependencies get_dependencies_prach_cp_enabled()
  {
    auto temp       = std::make_unique<data_flow_cplane_scheduling_commands_spy>();
    data_flow_prach = temp.get();

    return {ocudulog::fetch_basic_logger("TEST"),
            notifier_spy,
            ul_slot_repo,
            ul_prach_repo,
            notified_symbol_repo,
            std::move(temp),
            std::make_shared<ether::eth_frame_pool>(ocudulog::fetch_basic_logger("TEST"),
                                                    mtu_size,
                                                    2,
                                                    ofh::message_type::control_plane,
                                                    ofh::data_direction::uplink)};
  }

  uplink_request_handler_impl_config get_config_prach_cp_disabled()
  {
    uplink_request_handler_impl_config config;
    config.sector              = 0;
    config.prach_eaxc          = {};
    config.ul_data_eaxc        = eaxc;
    config.is_prach_cp_enabled = false;
    config.cp                  = cyclic_prefix::NORMAL;
    config.scs                 = subcarrier_spacing::kHz30;
    config.tdd_config.emplace(ttd_pattern);
    config.tx_timing_params              = tx_timing_params;
    config.enable_log_warnings_for_lates = true;

    return config;
  }

  uplink_request_handler_impl_config get_config_prach_cp_enabled()
  {
    uplink_request_handler_impl_config config;
    config.sector                        = 0;
    config.prach_eaxc                    = prach_eaxc;
    config.ul_data_eaxc                  = {};
    config.is_prach_cp_enabled           = true;
    config.cp                            = cyclic_prefix::NORMAL;
    config.scs                           = subcarrier_spacing::kHz30;
    config.tx_timing_params              = tx_timing_params;
    config.enable_log_warnings_for_lates = true;

    return config;
  }
};

struct prach_time_offset_test_params {
  prach_format_type  format;
  subcarrier_spacing scs;
  unsigned           slot_index;
  uint8_t            start_symbol;
  phy_time_unit      expected_time_offset;
};

static const prach_time_offset_test_params prach_time_offset_test_cases[] = {
    // B4 at 30 kHz: symbol 2 starts at 2208 Ts and the unextended PRACH CP is 468 Ts.
    {prach_format_type::B4, subcarrier_spacing::kHz30, 0, 2, phy_time_unit::from_units_of_kappa(2676)},
    {prach_format_type::B4, subcarrier_spacing::kHz30, 1, 2, phy_time_unit::from_units_of_kappa(2676)},
    // At symbol zero, the PRACH CP overlaps a half-millisecond boundary.
    {prach_format_type::B4, subcarrier_spacing::kHz30, 0, 0, phy_time_unit::from_units_of_kappa(484)},
    {prach_format_type::B4, subcarrier_spacing::kHz30, 1, 0, phy_time_unit::from_units_of_kappa(484)},
    // At 15 kHz, symbol 7 starts at 0.5 ms. Cover occasions before, ending at, across and after it.
    {prach_format_type::A1, subcarrier_spacing::kHz15, 0, 2, phy_time_unit::from_units_of_kappa(4688)},
    {prach_format_type::A1, subcarrier_spacing::kHz15, 0, 5, phy_time_unit::from_units_of_kappa(11264)},
    {prach_format_type::A1, subcarrier_spacing::kHz15, 0, 6, phy_time_unit::from_units_of_kappa(13472)},
    {prach_format_type::A1, subcarrier_spacing::kHz15, 0, 7, phy_time_unit::from_units_of_kappa(15664)},
    {prach_format_type::A1, subcarrier_spacing::kHz15, 0, 8, phy_time_unit::from_units_of_kappa(17856)},
    // A B4 occasion at 15 kHz starting at zero overlaps both extension boundaries.
    {prach_format_type::B4, subcarrier_spacing::kHz15, 0, 0, phy_time_unit::from_units_of_kappa(968)},
    // At higher numerologies, only some slots contain a longer OFDM CP or a PRACH CP extension.
    {prach_format_type::A1, subcarrier_spacing::kHz60, 0, 0, phy_time_unit::from_units_of_kappa(88)},
    {prach_format_type::A1, subcarrier_spacing::kHz60, 1, 0, phy_time_unit::from_units_of_kappa(72)},
    {prach_format_type::A1, subcarrier_spacing::kHz60, 2, 0, phy_time_unit::from_units_of_kappa(88)},
    {prach_format_type::A1, subcarrier_spacing::kHz60, 0, 2, phy_time_unit::from_units_of_kappa(1184)},
    {prach_format_type::A1, subcarrier_spacing::kHz60, 1, 2, phy_time_unit::from_units_of_kappa(1168)},
    {prach_format_type::A1, subcarrier_spacing::kHz60, 2, 2, phy_time_unit::from_units_of_kappa(1184)},
    // An occasion ending exactly at the 0.5 ms slot boundary is not extended.
    {prach_format_type::A1, subcarrier_spacing::kHz60, 1, 12, phy_time_unit::from_units_of_kappa(6648)},
    {prach_format_type::B4, subcarrier_spacing::kHz120, 0, 2, phy_time_unit::from_units_of_kappa(681)},
    {prach_format_type::B4, subcarrier_spacing::kHz120, 1, 2, phy_time_unit::from_units_of_kappa(665)},
    {prach_format_type::B4, subcarrier_spacing::kHz120, 4, 2, phy_time_unit::from_units_of_kappa(681)},
    // Long preambles use 15 kHz reference symbol timing and never extend the PRACH CP.
    {prach_format_type::zero, subcarrier_spacing::kHz15, 0, 0, phy_time_unit::from_units_of_kappa(3168)},
    {prach_format_type::zero, subcarrier_spacing::kHz15, 0, 2, phy_time_unit::from_units_of_kappa(7568)},
    {prach_format_type::one, subcarrier_spacing::kHz15, 0, 0, phy_time_unit::from_units_of_kappa(21024)},
    {prach_format_type::three, subcarrier_spacing::kHz30, 0, 2, phy_time_unit::from_units_of_kappa(7568)}};

class ofh_prach_time_offset_test : public ofh_uplink_request_handler_impl_fixture,
                                   public ::testing::WithParamInterface<prach_time_offset_test_params>
{};

} // namespace

TEST_P(ofh_prach_time_offset_test, time_offset_is_slot_relative_and_includes_prach_cp)
{
  const auto& params = GetParam();

  prach_buffer_context context{};
  context.nof_fd_occasions = 1;
  context.nof_td_occasions = 1;
  context.format           = params.format;
  context.slot             = slot_point(to_numerology_value(params.scs), 20, params.slot_index);
  context.pusch_scs        = params.scs;
  context.start_symbol     = params.start_symbol;

  auto config = get_config_prach_cp_enabled();
  config.scs  = params.scs;
  uplink_request_handler_impl prach_handler(config, get_dependencies_prach_cp_enabled());

  slot_symbol_point ota_time(context.slot, 0, nof_symbols);
  ota_time -= get_biggest_min_tx_parameter(tx_timing_params) + 1;
  prach_handler.get_ota_symbol_boundary_notifier().on_new_symbol({ota_time, {}});

  prach_handler.handle_prach_occasion(context, prach_pool->get());
  ul_prach_repo->process_pending_contexts();

  ASSERT_TRUE(data_flow_prach->has_enqueue_section_type_3_method_been_called());
  const auto info = data_flow_prach->get_spy_info();
  ASSERT_EQ(info.time_offset, params.expected_time_offset.to_samples(30.72e6));
  if (is_short_preamble(context.format)) {
    ASSERT_EQ(info.start_symbol, context.start_symbol);
  }
}

INSTANTIATE_TEST_SUITE_P(prach_timing,
                         ofh_prach_time_offset_test,
                         ::testing::ValuesIn(prach_time_offset_test_cases),
                         [](const ::testing::TestParamInfo<prach_time_offset_test_params>& param_info) {
                           return fmt::format("format{}_{}kHz_slot{}_symbol{}",
                                              to_string(param_info.param.format),
                                              scs_to_khz(param_info.param.scs),
                                              param_info.param.slot_index,
                                              param_info.param.start_symbol);
                         });

TEST_F(ofh_uplink_request_handler_impl_fixture,
       handle_prach_request_when_cplane_message_is_disable_for_prach_does_not_generate_cplane_message)
{
  prach_buffer_context context;
  context.nof_fd_occasions = 1;
  context.nof_td_occasions = 1;
  context.format           = prach_format_type::B4;
  context.slot             = slot_point(1, 20, 1);
  context.pusch_scs        = subcarrier_spacing::kHz30;
  context.start_symbol     = 0;

  // Set the OTA to the same slot as the buffer context.
  slot_symbol_point ota_time(context.slot, 0, nof_symbols);

  // Delay the OTA 3 times the minimum delay requirements.
  ota_time -= (3 * get_biggest_min_tx_parameter(tx_timing_params));
  handler.get_ota_symbol_boundary_notifier().on_new_symbol({ota_time, {}});

  handler.handle_prach_occasion(context, prach_pool->get());
  ul_prach_repo->process_pending_contexts();

  // Assert data flow.
  ASSERT_FALSE(data_flow->has_enqueue_section_type_1_method_been_called());
  ASSERT_FALSE(data_flow->has_enqueue_section_type_3_method_been_called());
  ASSERT_FALSE(notifier_spy.is_downlink_late());
  ASSERT_FALSE(notifier_spy.is_uplink_late());
  ASSERT_FALSE(notifier_spy.is_prach_late());
}

TEST_F(ofh_uplink_request_handler_impl_fixture, handle_prach_request_generates_cplane_message)
{
  prach_buffer_context context;
  context.nof_fd_occasions = 1;
  context.nof_td_occasions = 1;
  context.format           = prach_format_type::B4;
  context.slot             = slot_point(1, 20, 1);
  context.pusch_scs        = subcarrier_spacing::kHz30;
  context.start_symbol     = 0;

  // Set the OTA to the same slot as the buffer context.
  slot_symbol_point ota_time(context.slot, 0, nof_symbols);

  // Delay the OTA 1 slot + the minimum delay requirements.
  ota_time -= (get_biggest_min_tx_parameter(tx_timing_params) + 1);
  handler_prach_cp_en.get_ota_symbol_boundary_notifier().on_new_symbol({ota_time, {}});

  handler_prach_cp_en.handle_prach_occasion(context, prach_pool->get());
  ul_prach_repo->process_pending_contexts();

  // Assert data flow.
  ASSERT_FALSE(data_flow_prach->has_enqueue_section_type_1_method_been_called());
  ASSERT_TRUE(data_flow_prach->has_enqueue_section_type_3_method_been_called());

  const data_flow_cplane_scheduling_commands_spy::spy_info& info = data_flow_prach->get_spy_info();
  ASSERT_EQ(context.slot, info.slot);
  ASSERT_EQ(prach_eaxc[0], info.eaxc);
  ASSERT_EQ(data_direction::uplink, info.direction);
  ASSERT_EQ(filter_index_type::ul_prach_preamble_short, info.filter_type);
  ASSERT_FALSE(notifier_spy.is_downlink_late());
  ASSERT_FALSE(notifier_spy.is_uplink_late());
  ASSERT_FALSE(notifier_spy.is_prach_late());
}

TEST_F(ofh_uplink_request_handler_impl_fixture, short_preamble_context_is_stored_with_a_single_time_domain_occasion)
{
  prach_buffer_context context = make_a1_context(3);

  // Set the OTA to the same slot as the buffer context.
  slot_symbol_point ota_time(context.slot, 0, nof_symbols);

  // Delay the OTA 3 times the minimum delay requirements.
  ota_time -= (3 * get_biggest_min_tx_parameter(tx_timing_params));
  handler.get_ota_symbol_boundary_notifier().on_new_symbol({ota_time, {}});

  handler.handle_prach_occasion(context, prach_pool->get());
  ul_prach_repo->process_pending_contexts();

  auto stored_entry = ul_prach_repo->pop_prach_buffer(context.slot);
  ASSERT_TRUE(stored_entry.has_value());
  ASSERT_EQ(stored_entry->context.nof_td_occasions, 1U);
}

TEST_F(ofh_uplink_request_handler_impl_fixture, handle_late_prach_request_does_not_generate_cplane_message)
{
  prach_buffer_context context;
  context.nof_fd_occasions = 1;
  context.nof_td_occasions = 1;
  context.format           = prach_format_type::B4;
  context.slot             = slot_point(1, 20, 1);
  context.pusch_scs        = subcarrier_spacing::kHz30;
  context.start_symbol     = 0;

  // Set the OTA to the same slot as the buffer context.
  slot_symbol_point ota_time(context.slot, 0, nof_symbols);

  // Delay the OTA exactly by the minimum delay requirements.
  ota_time -= get_biggest_min_tx_parameter(tx_timing_params);
  handler_prach_cp_en.get_ota_symbol_boundary_notifier().on_new_symbol({ota_time, {}});

  handler_prach_cp_en.handle_prach_occasion(context, prach_pool->get());
  ul_prach_repo->process_pending_contexts();

  // Assert data flow.
  ASSERT_FALSE(data_flow_prach->has_enqueue_section_type_1_method_been_called());
  ASSERT_FALSE(data_flow_prach->has_enqueue_section_type_3_method_been_called());
  ASSERT_FALSE(ul_prach_repo->pop_prach_buffer(context.slot).has_value());
  ASSERT_FALSE(notifier_spy.is_downlink_late());
  ASSERT_FALSE(notifier_spy.is_downlink_late());
  ASSERT_FALSE(notifier_spy.is_uplink_late());
  ASSERT_TRUE(notifier_spy.is_prach_late());
}

TEST_F(ofh_uplink_request_handler_impl_fixture, handle_uplink_slot_generates_cplane_message)
{
  resource_grid_context rg_context;
  rg_context.slot   = slot_point(1, 1, 7);
  rg_context.sector = 1;

  // Set the OTA to the same slot as the resource grid context.
  slot_symbol_point ota_time(rg_context.slot, 0, nof_symbols);

  // Delay the OTA three times the minimum delay requirements.
  ota_time -= (3 * get_biggest_min_tx_parameter(tx_timing_params));
  handler.get_ota_symbol_boundary_notifier().on_new_symbol({ota_time, {}});

  handler.handle_new_uplink_slot(rg_context, shared_grid.get_grid());
  ul_slot_repo->process_pending_contexts();

  // Assert data flow.
  ASSERT_TRUE(data_flow->has_enqueue_section_type_1_method_been_called());
  const data_flow_cplane_scheduling_commands_spy::spy_info& info = data_flow->get_spy_info();
  ASSERT_EQ(rg_context.slot, info.slot);
  ASSERT_EQ(eaxc[0], info.eaxc);
  ASSERT_EQ(data_direction::uplink, info.direction);

  const ofdm_symbol_range symbol_range = get_active_tdd_ul_symbols(ttd_pattern, rg_context.slot.slot_index(), cp);
  for (unsigned i = 0, e = writer_spy.get_nof_symbols(); i != e; ++i) {
    ASSERT_FALSE(ul_slot_repo->get(rg_context.slot, i).empty());
  }

  // Assert that the symbol range equals the number of symbols of the grid.
  ASSERT_EQ(0, symbol_range.start());
  ASSERT_EQ(writer_spy.get_nof_symbols(), symbol_range.stop());
  ASSERT_FALSE(notifier_spy.is_downlink_late());
  ASSERT_FALSE(notifier_spy.is_uplink_late());
  ASSERT_FALSE(notifier_spy.is_prach_late());
}

TEST_F(ofh_uplink_request_handler_impl_fixture, handle_late_uplink_request_does_not_generates_cplane_message)
{
  resource_grid_context rg_context;
  rg_context.slot   = slot_point(1, 1, 7);
  rg_context.sector = 1;

  // Set the OTA to the same slot as the resource grid context.
  slot_symbol_point ota_time(rg_context.slot, 0, nof_symbols);
  handler.get_ota_symbol_boundary_notifier().on_new_symbol({ota_time, {}});

  handler.handle_new_uplink_slot(rg_context, shared_grid.get_grid());
  ul_slot_repo->process_pending_contexts();

  // Assert data flow.
  ASSERT_FALSE(data_flow->has_enqueue_section_type_1_method_been_called());
  ASSERT_FALSE(notifier_spy.is_downlink_late());
  ASSERT_TRUE(notifier_spy.is_uplink_late());
  ASSERT_FALSE(notifier_spy.is_prach_late());
}

TEST_F(ofh_uplink_request_handler_impl_fixture,
       handle_uplink_in_special_slot_generates_cplane_message_with_valid_symbols)
{
  resource_grid_context rg_context;
  // Use special slot.
  rg_context.slot   = slot_point(1, 1, 6);
  rg_context.sector = 1;

  // Set the OTA to the same slot as the resource grid context.
  slot_symbol_point ota_time(rg_context.slot, 0, nof_symbols);

  // Delay the OTA 3 slots.
  ota_time -= (3 * get_biggest_min_tx_parameter(tx_timing_params));
  handler.get_ota_symbol_boundary_notifier().on_new_symbol({ota_time, {}});

  handler.handle_new_uplink_slot(rg_context, shared_grid.get_grid());
  ul_slot_repo->process_pending_contexts();

  // Assert data flow.
  ASSERT_TRUE(data_flow->has_enqueue_section_type_1_method_been_called());
  const data_flow_cplane_scheduling_commands_spy::spy_info& info = data_flow->get_spy_info();
  ASSERT_EQ(rg_context.slot, info.slot);
  ASSERT_EQ(eaxc[0], info.eaxc);
  ASSERT_EQ(data_direction::uplink, info.direction);

  const ofdm_symbol_range symbol_range = get_active_tdd_ul_symbols(ttd_pattern, rg_context.slot.slot_index(), cp);
  for (unsigned i = 0, e = writer_spy.get_nof_symbols(); i != e; ++i) {
    if (i >= symbol_range.start() && i < symbol_range.stop()) {
      ASSERT_FALSE(ul_slot_repo->get(rg_context.slot, i).empty());
    } else {
      ASSERT_TRUE(ul_slot_repo->get(rg_context.slot, i).empty());
    }
  }
}

TEST_F(ofh_uplink_request_handler_impl_fixture, one_cplane_message_is_sent_per_time_domain_occasion)
{
  prach_buffer_context context = make_a1_context(3);
  context.rb_offset            = 3;
  handle_prach_request(context, true, true);

  // Format A1 with 30 kHz PRACH and PUSCH occupies 12 PRBs (TS 38.211 Table 6.3.3.2-1), from RE 3 * 12.
  static constexpr unsigned expected_nof_rb   = 12;
  static constexpr unsigned expected_start_re = 3 * NOF_SUBCARRIERS_PER_RB;

  span<const data_flow_cplane_scheduling_prach_context> messages = data_flow_prach->get_prach_contexts();
  ASSERT_EQ(messages.size(), 3U);
  for (unsigned i_occasion = 0; i_occasion != 3; ++i_occasion) {
    const data_flow_cplane_scheduling_prach_context& message = messages[i_occasion];
    EXPECT_EQ(message.slot, context.slot);
    EXPECT_EQ(message.eaxc, prach_eaxc[0]);
    EXPECT_EQ(message.filter_type, filter_index_type::ul_prach_preamble_short);
    EXPECT_EQ(message.start_symbol, 2U * i_occasion);
    EXPECT_EQ(message.nof_repetitions, 2U);
    EXPECT_EQ(message.prach_nof_rb, expected_nof_rb);
    EXPECT_EQ(message.prach_start_re, expected_start_re);
    // Every message carries the same U-Plane symbols, spanning every occasion.
    EXPECT_EQ(message.uplane_symbols, ofdm_symbol_range(0, 6));
    // Every occasion has its own section identifier.
    EXPECT_EQ(message.section_id, i_occasion);
  }
  // Time offsets increase strictly with the occasion.
  EXPECT_LT(messages[0].time_offset, messages[1].time_offset);
  EXPECT_LT(messages[1].time_offset, messages[2].time_offset);
}

TEST_F(ofh_uplink_request_handler_impl_fixture, one_cplane_message_is_sent_per_time_domain_occasion_and_eaxc)
{
  static const static_vector<unsigned, MAX_NOF_SUPPORTED_EAXC> two_prach_eaxc = {4, 5};

  handle_prach_request(make_a1_context(prach_constants::MAX_NOF_PRACH_TD_OCCASIONS), true, true, two_prach_eaxc);

  span<const data_flow_cplane_scheduling_prach_context> messages = data_flow_prach->get_prach_contexts();
  ASSERT_EQ(messages.size(), 2U * prach_constants::MAX_NOF_PRACH_TD_OCCASIONS);

  // Every eAxC gets one message per occasion, in occasion order, whatever the interleaving between eAxCs.
  for (unsigned prach_eaxc_id : two_prach_eaxc) {
    std::vector<unsigned> start_symbols;
    for (const data_flow_cplane_scheduling_prach_context& message : messages) {
      if (message.eaxc == prach_eaxc_id) {
        start_symbols.push_back(message.start_symbol);
        EXPECT_EQ(message.uplane_symbols.length(), 14U);
      }
    }
    ASSERT_EQ(start_symbols, (std::vector<unsigned>{0, 2, 4, 6, 8, 10, 12})) << "eaxc=" << prach_eaxc_id;
  }
}

TEST_F(ofh_uplink_request_handler_impl_fixture, stored_context_keeps_every_occasion_when_enabled)
{
  prach_buffer_context context = make_a1_context(3);
  handle_prach_request(context, true, true);

  auto stored_entry = ul_prach_repo->pop_prach_buffer(context.slot);
  ASSERT_TRUE(stored_entry.has_value());
  EXPECT_EQ(stored_entry->context.nof_td_occasions, 3U);
}

TEST_F(ofh_uplink_request_handler_impl_fixture, stored_occasions_match_the_requested_prach_symbols)
{
  // Format A1 has back-to-back occasions, while format C2 has four PRACH Symbols every six symbols, leaving a gap of
  // two symbols between occasions.
  prach_buffer_context c2_context = make_a1_context(2);
  c2_context.format               = prach_format_type::C2;

  // PRACH Symbols of every occasion, from symbol 0.
  const std::vector<std::pair<prach_buffer_context, std::vector<ofdm_symbol_range>>> test_cases = {
      {make_a1_context(6), {{0, 2}, {2, 4}, {4, 6}, {6, 8}, {8, 10}, {10, 12}}}, {c2_context, {{0, 4}, {6, 10}}}};

  for (const auto& [context, expected] : test_cases) {
    handle_prach_request(context, true, true);

    span<const data_flow_cplane_scheduling_prach_context> messages = data_flow_prach->get_prach_contexts();
    ASSERT_EQ(messages.size(), expected.size()) << "format=" << to_string(context.format);

    // The repository accepts exactly the requested symbols, each one written with its own value.
    std::vector<cbf16_t> samples(ul_prach_repo->get_reception_info(context.slot).nof_re);
    for (unsigned symbol = 0; symbol != MAX_NSYMB_PER_SLOT; ++symbol) {
      bool requested = std::any_of(expected.begin(), expected.end(), [symbol](const ofdm_symbol_range& range) {
        return range.contains(symbol);
      });
      std::fill(samples.begin(), samples.end(), cbf16_t(symbol + 1, 0));
      EXPECT_EQ(ul_prach_repo->write_iq(context.slot, 0, symbol, 0, samples), requested)
          << "format=" << to_string(context.format) << " symbol=" << symbol;
    }

    auto stored_entry = ul_prach_repo->pop_prach_buffer(context.slot);
    ASSERT_TRUE(stored_entry.has_value());
    const prach_buffer& buffer = *stored_entry->buffer;

    for (unsigned i_occasion = 0; i_occasion != expected.size(); ++i_occasion) {
      // Each requested symbol lands in the PRACH buffer occasion with the same index as its C-Plane message.
      for (unsigned i_symbol = 0, e = expected[i_occasion].length(); i_symbol != e; ++i_symbol) {
        EXPECT_EQ(buffer.get_symbol(0, i_occasion, 0, i_symbol)[0],
                  cbf16_t(expected[i_occasion].start() + i_symbol + 1, 0))
            << "format=" << to_string(context.format) << " occasion=" << i_occasion << " symbol=" << i_symbol;
      }
      EXPECT_EQ(messages[i_occasion].start_symbol, expected[i_occasion].start())
          << "format=" << to_string(context.format) << " occasion=" << i_occasion;
      EXPECT_EQ(messages[i_occasion].nof_repetitions, expected[i_occasion].length())
          << "format=" << to_string(context.format) << " occasion=" << i_occasion;
    }

    // The U-Plane symbols span from the first PRACH Symbol of the first occasion to the last one of the last occasion.
    EXPECT_EQ(messages.front().uplane_symbols, ofdm_symbol_range(expected.front().start(), expected.back().stop()))
        << "format=" << to_string(context.format);
  }
}

TEST_F(ofh_uplink_request_handler_impl_fixture, single_message_and_single_occasion_when_disabled)
{
  prach_buffer_context context = make_a1_context(3);
  handle_prach_request(context, true, false);

  span<const data_flow_cplane_scheduling_prach_context> messages = data_flow_prach->get_prach_contexts();
  ASSERT_EQ(messages.size(), 1U);
  EXPECT_EQ(messages[0].start_symbol, 0U);
  EXPECT_EQ(messages[0].nof_repetitions, 2U);
  EXPECT_EQ(messages[0].uplane_symbols, ofdm_symbol_range(0, 2));

  auto stored_entry = ul_prach_repo->pop_prach_buffer(context.slot);
  ASSERT_TRUE(stored_entry.has_value());
  EXPECT_EQ(stored_entry->context.nof_td_occasions, 1U);
}

TEST_F(ofh_uplink_request_handler_impl_fixture, single_occasion_is_requested_when_enabled_without_prach_cplane)
{
  prach_buffer_context context = make_a1_context(3);
  handle_prach_request(context, false, true);

  EXPECT_FALSE(data_flow_prach->has_enqueue_section_type_3_method_been_called());
  EXPECT_TRUE(data_flow_prach->get_prach_contexts().empty());

  auto stored_entry = ul_prach_repo->pop_prach_buffer(context.slot);
  ASSERT_TRUE(stored_entry.has_value());
  EXPECT_EQ(stored_entry->context.nof_td_occasions, 1U);
}

TEST_F(ofh_uplink_request_handler_impl_fixture, single_occasion_message_is_unchanged_when_enabled)
{
  prach_buffer_context context = make_a1_context(1);
  context.start_symbol         = 4;
  handle_prach_request(context, true, true);

  span<const data_flow_cplane_scheduling_prach_context> messages = data_flow_prach->get_prach_contexts();
  ASSERT_EQ(messages.size(), 1U);
  EXPECT_EQ(messages[0].start_symbol, 4U);
  EXPECT_EQ(messages[0].nof_repetitions, 2U);
  EXPECT_EQ(messages[0].uplane_symbols, ofdm_symbol_range(4, 6));
}

TEST_F(ofh_uplink_request_handler_impl_fixture,
       cyclic_prefix_extension_applies_to_the_occasion_crossing_half_a_subframe)
{
  // 15 kHz, format A1, six occasions from symbol 0. Occasion 0 starts at 0 ms and occasion 3 (symbols 6 and 7) holds
  // 0.5 ms, so both get the 16 kappa cyclic prefix extension (TS 38.211 Section 5.3.2).
  prach_buffer_context context = make_a1_context(6);
  context.slot                 = slot_point(0, 20, 0);
  context.pusch_scs            = subcarrier_spacing::kHz15;
  handle_prach_request(context, true, true);

  span<const data_flow_cplane_scheduling_prach_context> messages = data_flow_prach->get_prach_contexts();
  ASSERT_EQ(messages.size(), 6U);

  // At 30.72 MHz, one sample is one kappa unit. Symbols 0 and 7 last 2208 kappa, the others 2192 kappa.
  static constexpr std::array<unsigned, 6> expected_time_offsets = {304, 4688, 9072, 13472, 17856, 22240};
  for (unsigned i_occasion = 0; i_occasion != 6; ++i_occasion) {
    EXPECT_EQ(messages[i_occasion].start_symbol, 2U * i_occasion);
    EXPECT_EQ(messages[i_occasion].time_offset, expected_time_offsets[i_occasion]);
  }

  // The step between consecutive occasions is larger by 16 kappa exactly where the extension applies.
  static constexpr unsigned two_symbols = 2 * 2192;
  EXPECT_EQ(messages[1].time_offset - messages[0].time_offset, two_symbols);
  EXPECT_EQ(messages[2].time_offset - messages[1].time_offset, two_symbols);
  EXPECT_EQ(messages[3].time_offset - messages[2].time_offset, two_symbols + 16);
  EXPECT_EQ(messages[4].time_offset - messages[3].time_offset, two_symbols);
  EXPECT_EQ(messages[5].time_offset - messages[4].time_offset, two_symbols);
}

TEST_F(ofh_uplink_request_handler_impl_fixture, mixed_format_uses_the_b_cyclic_prefix_only_in_the_last_occasion)
{
  // Format A1/B1 transmits A1 in every occasion but the last of the slot, which transmits B1 (TS 38.211 Section
  // 5.3.2). The occasions start at the same symbols, so only the cyclic prefix of the last one changes.
  static constexpr unsigned nof_td_occasions = 3;

  prach_buffer_context a1_context = make_a1_context(nof_td_occasions);
  handle_prach_request(a1_context, true, true);
  const std::vector<data_flow_cplane_scheduling_prach_context> a1_messages(
      data_flow_prach->get_prach_contexts().begin(), data_flow_prach->get_prach_contexts().end());

  prach_buffer_context mixed_context = make_a1_context(nof_td_occasions);
  mixed_context.format               = prach_format_type::A1_B1;
  handle_prach_request(mixed_context, true, true);
  span<const data_flow_cplane_scheduling_prach_context> mixed_messages = data_flow_prach->get_prach_contexts();

  ASSERT_EQ(a1_messages.size(), nof_td_occasions);
  ASSERT_EQ(mixed_messages.size(), nof_td_occasions);

  // TS 38.211 Table 6.3.3.1-2 at 30 kHz: A1 has a 144 kappa cyclic prefix and B1 108 kappa. At 30.72 MHz one sample is
  // one kappa unit.
  static constexpr unsigned cp_difference_samples = 36;

  for (unsigned i_occasion = 0; i_occasion != nof_td_occasions; ++i_occasion) {
    EXPECT_EQ(mixed_messages[i_occasion].start_symbol, a1_messages[i_occasion].start_symbol);
    const unsigned expected_time_offset = (i_occasion + 1 == nof_td_occasions)
                                              ? a1_messages[i_occasion].time_offset - cp_difference_samples
                                              : a1_messages[i_occasion].time_offset;
    EXPECT_EQ(mixed_messages[i_occasion].time_offset, expected_time_offset) << "occasion=" << i_occasion;
  }
}

TEST_F(ofh_uplink_request_handler_impl_fixture, mixed_format_first_occasion_keeps_the_a_cyclic_prefix_when_disabled)
{
  // Only occasion 0 is requested, but it is not the last of the slot, so it is still A1 (TS 38.211 Section 5.3.2).
  prach_buffer_context mixed_context = make_a1_context(3);
  mixed_context.format               = prach_format_type::A1_B1;
  handle_prach_request(mixed_context, true, false);

  span<const data_flow_cplane_scheduling_prach_context> messages = data_flow_prach->get_prach_contexts();
  ASSERT_EQ(messages.size(), 1U);

  // At 30 kHz, slot 1 starts at 0.5 ms, so the A1 cyclic prefix of 144 kappa gets the 16 kappa extension. B1 would give
  // 124. At 30.72 MHz one sample is one kappa unit.
  static constexpr unsigned expected_a1_time_offset = 160;
  EXPECT_EQ(messages[0].time_offset, expected_a1_time_offset);
}

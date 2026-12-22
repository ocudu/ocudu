// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "../../../phy/support/resource_grid_test_doubles.h"
#include "../../../phy/upper/downlink_processor_test_doubles.h"
#include "fapi_to_phy_fastpath_translator.h"
#include "message_builder_helpers.h"
#include "phy_to_fapi_time_event_fastpath_translator.h"
#include "ocudu/adt/format.h"
#include "ocudu/fapi/common/error_indication.h"
#include "ocudu/fapi/p7/builders/slot_indication_builder.h"
#include "ocudu/fapi/p7/builders/tx_data_request_builder.h"
#include "ocudu/fapi/p7/p7_slot_indication_notifier.h"
#include "ocudu/fapi_adaptor/precoding_codebook_generator.h"
#include "ocudu/fapi_adaptor/uci_part2_correspondence_generator.h"
#include "ocudu/ocudulog/ocudulog.h"
#include "ocudu/phy/support/resource_grid_pool.h"
#include "ocudu/phy/upper/downlink_processor.h"
#include "ocudu/phy/upper/uplink_pdu_slot_repository.h"
#include "ocudu/phy/upper/uplink_pdu_validator.h"
#include "ocudu/phy/upper/uplink_request_processor.h"
#include "ocudu/phy/upper/upper_phy_timing_context.h"
#include "ocudu/support/executors/manual_task_worker.h"
#include <gtest/gtest.h>
#include <pthread.h>

using namespace ocudu;
using namespace fapi_adaptor;
using namespace unittest;

namespace {

/// Error indication notifier spy implementation.
class error_indication_notifier_spy : public fapi::error_indication_notifier
{
  fapi::error_indication message;
  bool                   error_indication_detected = false;

public:
  void on_error_indication(const fapi::error_indication& msg) override
  {
    message                   = msg;
    error_indication_detected = true;
  }

  bool has_on_error_indication_been_called() const { return error_indication_detected; }

  const fapi::error_indication& get_message() const { return message; }
};

class downlink_pdu_validator_dummy : public downlink_pdu_validator
{
public:
  error_type<std::string> is_valid(const ssb_processor::pdu_t& pdu, unsigned bandwidth_nof_prbs) const override
  {
    return default_success_t();
  }
  error_type<std::string> is_valid(const pdcch_processor::pdu_t& pdu) const override { return default_success_t(); }
  error_type<std::string> is_valid(const pdsch_processor::pdu_t& pdu, unsigned cell_bandwidth_prbs) const override
  {
    return default_success_t();
  }
  error_type<std::string> is_valid(const nzp_csi_rs_generator::config_t& config) const override
  {
    return default_success_t();
  }
  error_type<std::string> is_valid(const prs_generator_configuration& config) const override
  {
    return default_success_t();
  }
};

class uplink_pdu_validator_dummy : public uplink_pdu_validator
{
public:
  error_type<std::string> is_valid(const prach_detector::configuration& config) const override
  {
    validated_prach_td_occasions.push_back(config.td_occasion);
    return default_success_t();
  }

  /// Time-domain occasions of the PRACH detector configurations validated so far.
  mutable std::vector<unsigned> validated_prach_td_occasions;

  error_type<std::string> is_valid(const pucch_processor::format0_configuration& config) const override
  {
    return default_success_t();
  }
  error_type<std::string> is_valid(const pucch_processor::format1_configuration& config) const override
  {
    return default_success_t();
  }
  error_type<std::string> is_valid(const pucch_processor::format2_configuration& config) const override
  {
    return default_success_t();
  }
  error_type<std::string> is_valid(const pucch_processor::format3_configuration& config) const override
  {
    return default_success_t();
  }
  error_type<std::string> is_valid(const pucch_processor::format4_configuration& config) const override
  {
    return default_success_t();
  }
  error_type<std::string> is_valid(const pusch_processor::common_parameters&           common,
                                   span<const pusch_processor::ue_specific_parameters> ues) const override
  {
    return default_success_t();
  }
  error_type<std::string> is_valid(const srs_estimator_configuration& config) const override
  {
    return default_success_t();
  }
};

class resource_grid_pool_dummy : public resource_grid_pool, private shared_resource_grid::pool_interface
{
public:
  explicit resource_grid_pool_dummy() {}

  shared_resource_grid allocate_resource_grid(slot_point slot) override
  {
    unsigned expected_available_ref_count = 0;
    bool     available                    = ref_count.compare_exchange_strong(expected_available_ref_count, 1);
    ocudu_assert(available, "The grid must NOT be reserved.");
    return {*this, ref_count};
  }

  unsigned get_getter_count() const { return getter_count; }

  bool is_available() const { return ref_count == 0; }

private:
  resource_grid& get() override
  {
    ocudu_assert(ref_count != 0, "Reference counter must NOT be zero.");
    ++getter_count;
    return grid;
  }

  void notify_release_scope() override { ocudu_assert(ref_count == 0, "Reference counter must be zero."); }

  std::atomic<unsigned> ref_count    = {};
  unsigned              getter_count = 0;

  resource_grid_dummy grid;
};

class downlink_processor_pool_dummy : public downlink_processor_pool
{
  static_vector<downlink_processor_spy, 2> dl_processor;

public:
  downlink_processor_pool_dummy()
  {
    dl_processor.emplace_back(0);
    dl_processor.emplace_back(1);
  }

  void stop() override
  {
    // Do nothing.
  }

  downlink_processor_controller& get_processor_controller(slot_point slot) override
  {
    return dl_processor[slot.slot_index()];
  }

  const downlink_processor_spy& processor(slot_point slot) const { return dl_processor[slot.slot_index()]; }
};

/// Spy implementation of an uplink request processor.
class uplink_request_processor_spy : public uplink_request_processor
{
  bool is_prach_requested  = false;
  bool is_uplink_requested = false;

public:
  void process_prach_request(const prach_buffer_context& context) override { is_prach_requested = true; }
  void process_uplink_slot_request(const resource_grid_context& context, const shared_resource_grid& grid) override
  {
    is_uplink_requested = true;
  }

  /// Returns true if PRACH capture has been requested, otherwise false.
  bool has_prach_been_requested() const { return is_prach_requested; }

  /// Returns true if uplink has been requested, otherwise false.
  bool has_uplink_been_requested() const { return is_uplink_requested; }
};

class uplink_pdu_slot_repository_spy : public uplink_pdu_slot_repository_pool,
                                       private unique_uplink_pdu_slot_repository::uplink_pdu_slot_repository_callback,
                                       private shared_resource_grid::pool_interface
{
public:
  uplink_pdu_slot_repository_spy() : grid_spy(rg_reader, rg_writer) {}

  unique_uplink_pdu_slot_repository get_pdu_slot_repository(slot_point slot) override
  {
    ocudu_assert(pusch_pdus.empty(), "PUSCH PDU list is not empty.");
    ocudu_assert(pucch_pdus.empty(), "PUCCH PDU list is not empty.");
    ocudu_assert(srs_pdus.empty(), "SRS PDU list is not empty.");
    current_slot = slot;
    return unique_uplink_pdu_slot_repository(*this);
  }

  const std::vector<pusch_pdu>& get_pusch_pdus() const { return pusch_pdus; }

  const std::vector<pucch_pdu>& get_pucch_pdus() const { return pucch_pdus; }

  void clear_pdus()
  {
    pusch_pdus.clear();
    pucch_pdus.clear();
    srs_pdus.clear();
  }

private:
  shared_resource_grid finish_adding_pdus() override { return {*this, grid_ref_count}; }

  void add_pusch_pdu(const pusch_pdu& pdu) override { pusch_pdus.emplace_back(pdu); }

  void add_pucch_pdu(const pucch_pdu& pdu) override { pucch_pdus.emplace_back(pdu); }

  void add_srs_pdu(const srs_pdu& pdu) override { srs_pdus.emplace_back(pdu); }

  resource_grid& get() override { return grid_spy; }

  void notify_release_scope() override {}

  slot_point               current_slot;
  std::vector<pusch_pdu>   pusch_pdus;
  std::vector<pucch_pdu>   pucch_pdus;
  std::vector<srs_pdu>     srs_pdus;
  resource_grid_reader_spy rg_reader;
  resource_grid_writer_spy rg_writer;
  resource_grid_spy        grid_spy;
  std::atomic<unsigned>    grid_ref_count = 0;
};

} // namespace

class fapi_to_phy_translator_fixture : public ::testing::Test
{
protected:
  downlink_processor_pool_dummy          dl_processor_pool;
  resource_grid_pool_dummy               rg_pool;
  uplink_request_processor_spy           ul_request_processor;
  uplink_pdu_slot_repository_spy         pdu_repo;
  const unsigned                         sector_id         = 0;
  const unsigned                         headroom_in_slots = 2;
  const subcarrier_spacing               scs               = subcarrier_spacing::kHz15;
  const slot_point                       slot              = {scs, 1, 0};
  rach_config_common                     prach_cfg;
  fapi::carrier_config                   carrier_cfg = {0, 0, 11, 0, 0, 0, 0, 0};
  downlink_pdu_validator_dummy           dl_pdu_validator;
  uplink_pdu_validator_dummy             ul_pdu_validator;
  error_indication_notifier_spy          error_notifier_spy;
  manual_task_worker                     worker;
  fapi_to_phy_fastpath_translator_config config =
      {sector_id, headroom_in_slots, false, scs, prach_cfg, carrier_cfg, {0}};
  fapi_to_phy_fastpath_translator_dependencies dependencies = {
      ocudulog::fetch_basic_logger("FAPI"),
      dl_processor_pool,
      rg_pool,
      dl_pdu_validator,
      ul_request_processor,
      pdu_repo,
      ul_pdu_validator,
      std::move(std::get<std::unique_ptr<precoding_codebook_repository>>(
          generate_precoding_codebooks(pmi_codebook_one_port{}, antenna_topology::one_port, 0))),
      std::move(std::get<std::unique_ptr<uci_part2_correspondence_repository>>(generate_uci_part2_correspondence(1)))};
  fapi_to_phy_fastpath_translator translator;

public:
  fapi_to_phy_translator_fixture() : worker(1), translator(config, std::move(dependencies))
  {
    translator.set_error_indication_notifier(error_notifier_spy);
    translator.handle_new_slot(slot);
  }
};

TEST_F(fapi_to_phy_translator_fixture, downlink_processor_is_not_configured_on_new_slot)
{
  ASSERT_FALSE(dl_processor_pool.processor(slot).has_configure_resource_grid_method_been_called());
  ASSERT_TRUE(rg_pool.is_available());
  ASSERT_FALSE(error_notifier_spy.has_on_error_indication_been_called());
}

TEST_F(fapi_to_phy_translator_fixture, downlink_processor_is_configured_on_new_dl_tti_request)
{
  ASSERT_FALSE(dl_processor_pool.processor(slot).has_configure_resource_grid_method_been_called());
  ASSERT_EQ(rg_pool.get_getter_count(), 0);

  fapi::dl_tti_request msg;
  msg.slot = slot;
  // Add a PDU to the message.
  msg.pdcch_pdus.push_back(unittest::build_valid_dl_pdcch_pdu());

  translator.send_dl_tti_request(msg);

  // Assert that the downlink processor is configured.
  ASSERT_TRUE(dl_processor_pool.processor(slot).has_configure_resource_grid_method_been_called());

  ASSERT_FALSE(error_notifier_spy.has_on_error_indication_been_called());
}

TEST_F(fapi_to_phy_translator_fixture, dl_ssb_pdu_is_processed)
{
  fapi::dl_tti_request msg = build_valid_dl_tti_request();
  slot_point           msg_slot(msg.slot);

  ASSERT_FALSE(dl_processor_pool.processor(msg_slot).has_configure_resource_grid_method_been_called());
  ASSERT_EQ(rg_pool.get_getter_count(), 0);

  translator.handle_new_slot(msg_slot);
  // Process SSB PDU.
  translator.send_dl_tti_request(msg);

  // Assert that the downlink processor is configured.
  ASSERT_TRUE(dl_processor_pool.processor(msg_slot).has_configure_resource_grid_method_been_called());
  ASSERT_TRUE(dl_processor_pool.processor(msg_slot).has_process_ssb_method_been_called());
  // Assert that the resource grid has NOT been set to zero.
  ASSERT_EQ(rg_pool.get_getter_count(), 0);

  translator.handle_new_slot(msg_slot + 1);
  ++msg.slot;
  translator.send_dl_tti_request(msg);

  // Assert that the finish processing PDUs method of the previous slot downlink_processor has been called.
  ASSERT_TRUE(dl_processor_pool.processor(msg_slot).has_finish_processing_pdus_method_been_called());
  ASSERT_FALSE(error_notifier_spy.has_on_error_indication_been_called());
}

TEST_F(fapi_to_phy_translator_fixture, tti_requests_are_processed_within_a_small_thread_stack)
{
  // The translated PDU lists scale with MAX_NOF_PRBS and must stay off the stack. A 1 MiB stack catches it with the
  // default MAX_NOF_PRBS, without requiring a MAX_NPRB=1100 build.
  static constexpr size_t thread_stack_size_bytes = 1024 * 1024;

  const fapi::dl_tti_request& dl_msg = build_valid_dl_tti_request();
  fapi::ul_tti_request        ul_msg;
  ul_msg.slot = dl_msg.slot;
  ul_msg.pusch_pdus.push_back(unittest::build_valid_ul_pusch_pdu());
  ul_msg.pucch_pdus.push_back(unittest::build_valid_ul_pucch_f1_pdu());
  slot_point msg_slot(dl_msg.slot);
  translator.handle_new_slot(msg_slot);

  auto process = [&]() {
    translator.send_dl_tti_request(dl_msg);
    translator.send_ul_tti_request(ul_msg);
  };
  auto thread_entry = [](void* arg) -> void* {
    (*static_cast<decltype(process)*>(arg))();
    return nullptr;
  };

  pthread_attr_t attr;
  ASSERT_EQ(0, pthread_attr_init(&attr));
  ASSERT_EQ(0, pthread_attr_setstacksize(&attr, thread_stack_size_bytes));
  pthread_t thread;
  ASSERT_EQ(0, pthread_create(&thread, &attr, thread_entry, &process));
  ASSERT_EQ(0, pthread_join(thread, nullptr));
  pthread_attr_destroy(&attr);

  EXPECT_TRUE(dl_processor_pool.processor(msg_slot).has_process_ssb_method_been_called());
  EXPECT_EQ(1, pdu_repo.get_pusch_pdus().size());
  EXPECT_EQ(1, pdu_repo.get_pucch_pdus().size());
  EXPECT_TRUE(ul_request_processor.has_uplink_been_requested());
  EXPECT_FALSE(error_notifier_spy.has_on_error_indication_been_called());
}

TEST_F(fapi_to_phy_translator_fixture, dl_ssb_pdu_within_allowed_delay_is_processed)
{
  const fapi::dl_tti_request& msg = build_valid_dl_tti_request();
  slot_point                  msg_slot(msg.slot);

  ASSERT_FALSE(dl_processor_pool.processor(msg_slot).has_configure_resource_grid_method_been_called());
  ASSERT_EQ(rg_pool.get_getter_count(), 0);

  translator.handle_new_slot(msg_slot);

  // Increase the slots.
  for (unsigned i = 1; i != headroom_in_slots; ++i) {
    translator.handle_new_slot(msg_slot + i);
  }

  // Send a DL_TTI.request.
  translator.send_dl_tti_request(msg);

  // Assert that the downlink processor is configured.
  ASSERT_TRUE(dl_processor_pool.processor(msg_slot).has_configure_resource_grid_method_been_called());
  ASSERT_TRUE(dl_processor_pool.processor(msg_slot).has_process_ssb_method_been_called());
  // Assert that the resource grid has NOT been set to zero.
  ASSERT_EQ(rg_pool.get_getter_count(), 0);
  ASSERT_FALSE(error_notifier_spy.has_on_error_indication_been_called());
}

TEST_F(fapi_to_phy_translator_fixture, receiving_a_dl_tti_request_sends_previous_slot)
{
  ASSERT_FALSE(dl_processor_pool.processor(slot).has_configure_resource_grid_method_been_called());
  ASSERT_EQ(rg_pool.get_getter_count(), 0);

  fapi::dl_tti_request msg;
  msg.slot = slot;
  // Add a pdu to the message.
  msg.pdcch_pdus.push_back(unittest::build_valid_dl_pdcch_pdu());

  // Increase the slots.
  for (unsigned i = 1; i != headroom_in_slots; ++i) {
    translator.handle_new_slot(slot + i);
  }

  // Send a DL_TTI.request.
  translator.send_dl_tti_request(msg);

  // Assert that the downlink processor is configured.
  ASSERT_TRUE(dl_processor_pool.processor(slot).has_configure_resource_grid_method_been_called());
  // Assert that the resource grid has NOT been set to zero.
  ASSERT_EQ(rg_pool.get_getter_count(), 0);

  // Send another DL_TTI.request and check that the previous one has been sent.
  ++msg.slot;
  translator.send_dl_tti_request(msg);

  // Assert that the finish processing PDUs method of the previous slot downlink_processor has been called.
  ASSERT_TRUE(dl_processor_pool.processor(slot).has_finish_processing_pdus_method_been_called());
  ASSERT_FALSE(error_notifier_spy.has_on_error_indication_been_called());
}

TEST_F(fapi_to_phy_translator_fixture, receiving_a_dl_tti_request_from_a_slot_delayed_more_that_allowed_triggers_error)
{
  slot_point current_slot = slot;

  translator.handle_new_slot(current_slot);

  fapi::dl_tti_request msg;
  msg.slot = current_slot;

  // Increase the slots.
  for (unsigned i = 0, e = headroom_in_slots + 1; i != e; ++i) {
    current_slot += 1;
    translator.handle_new_slot(current_slot);
  }

  // Send a DL_TTI.request.
  translator.send_dl_tti_request(msg);

  // Assert the error contents
  ASSERT_TRUE(error_notifier_spy.has_on_error_indication_been_called());
  const fapi::error_indication& error_msg = error_notifier_spy.get_message();
  ASSERT_EQ(error_msg.message_id, fapi::message_type_id::dl_tti_request);
  ASSERT_EQ(error_msg.error_code, fapi::error_code_id::out_of_sync);
  ASSERT_EQ(error_msg.slot, slot);
  ASSERT_EQ(error_msg.expected_slot, current_slot);
}

TEST_F(fapi_to_phy_translator_fixture, message_received_is_sended_when_a_message_for_the_next_slot_is_received)
{
  ASSERT_FALSE(dl_processor_pool.processor(slot).has_configure_resource_grid_method_been_called());
  ASSERT_EQ(rg_pool.get_getter_count(), 0);

  fapi::dl_tti_request msg;
  msg.slot = slot;
  // Add a PDU to the message.
  msg.pdcch_pdus.push_back(unittest::build_valid_dl_pdcch_pdu());

  // Send a DL_TTI.request.
  translator.send_dl_tti_request(msg);

  // Assert that the downlink processor is configured.
  ASSERT_TRUE(dl_processor_pool.processor(slot).has_configure_resource_grid_method_been_called());
  // Assert that the resource grid has NOT been set to zero.
  ASSERT_EQ(rg_pool.get_getter_count(), 0);

  // Increase the slots.
  ASSERT_FALSE(dl_processor_pool.processor(slot).has_finish_processing_pdus_method_been_called());

  translator.handle_new_slot(slot + headroom_in_slots);

  ASSERT_FALSE(dl_processor_pool.processor(slot).has_finish_processing_pdus_method_been_called());

  ++msg.slot;
  translator.send_dl_tti_request(msg);

  // Assert that the finish processing PDUs method of the previous slot downlink_processor has been called.
  ASSERT_TRUE(dl_processor_pool.processor(slot).has_finish_processing_pdus_method_been_called());
  ASSERT_FALSE(error_notifier_spy.has_on_error_indication_been_called());
}

TEST_F(fapi_to_phy_translator_fixture,
       empty_ul_tti_does_not_generate_request_when_allow_request_on_empty_slot_is_disabled)
{
  fapi::ul_tti_request msg;
  msg.slot = slot;

  translator.handle_new_slot(slot);
  translator.send_ul_tti_request(msg);

  ASSERT_FALSE(ul_request_processor.has_uplink_been_requested());
}

TEST_F(fapi_to_phy_translator_fixture, empty_ul_tti_generates_request_when_allow_request_on_empty_slot_is_enabled)
{
  // The translator is too large for the stack, so it is allocated on the heap.
  auto translator_allow = std::make_unique<fapi_to_phy_fastpath_translator>(
      fapi_to_phy_fastpath_translator_config{sector_id, headroom_in_slots, true, scs, prach_cfg, carrier_cfg, {0}},
      fapi_to_phy_fastpath_translator_dependencies{
          ocudulog::fetch_basic_logger("FAPI"),
          dl_processor_pool,
          rg_pool,
          dl_pdu_validator,
          ul_request_processor,
          pdu_repo,
          ul_pdu_validator,
          std::move(std::get<std::unique_ptr<precoding_codebook_repository>>(
              generate_precoding_codebooks(pmi_codebook_one_port{}, antenna_topology::one_port, 0))),
          std::move(
              std::get<std::unique_ptr<uci_part2_correspondence_repository>>(generate_uci_part2_correspondence(1)))});

  fapi::ul_tti_request msg;
  msg.slot = slot;

  translator_allow->handle_new_slot(slot);
  translator_allow->send_ul_tti_request(msg);

  ASSERT_TRUE(ul_request_processor.has_uplink_been_requested());
}

TEST_F(fapi_to_phy_translator_fixture, prach_pdu_is_validated_at_its_last_time_domain_occasion)
{
  fapi::ul_tti_request msg;
  msg.slot                      = slot;
  fapi::ul_prach_pdu& prach_pdu = msg.prach_pdus.emplace_back();
  prach_pdu                     = unittest::build_valid_ul_prach_pdu();
  prach_pdu.index_fd_ra         = 0;
  prach_pdu.prach_format        = prach_format_type::A1;
  prach_pdu.prach_start_symbol  = 0;
  prach_pdu.num_prach_ocas      = 3;

  translator.handle_new_slot(slot);
  translator.send_ul_tti_request(msg);

  ASSERT_EQ(ul_pdu_validator.validated_prach_td_occasions, (std::vector<unsigned>{2}));
  ASSERT_FALSE(error_notifier_spy.has_on_error_indication_been_called());
  ASSERT_TRUE(ul_request_processor.has_prach_been_requested());
}

TEST_F(fapi_to_phy_translator_fixture, prach_pdu_without_time_domain_occasions_is_dropped)
{
  fapi::ul_tti_request msg;
  msg.slot                      = slot;
  fapi::ul_prach_pdu& prach_pdu = msg.prach_pdus.emplace_back();
  prach_pdu                     = unittest::build_valid_ul_prach_pdu();
  prach_pdu.index_fd_ra         = 0;
  prach_pdu.num_prach_ocas      = 0;

  translator.handle_new_slot(slot);
  translator.send_ul_tti_request(msg);

  ASSERT_TRUE(ul_pdu_validator.validated_prach_td_occasions.empty());
  ASSERT_TRUE(error_notifier_spy.has_on_error_indication_been_called());
  ASSERT_FALSE(ul_request_processor.has_prach_been_requested());
}

TEST_F(fapi_to_phy_translator_fixture, long_preamble_prach_pdu_with_several_occasions_is_dropped)
{
  // Long preambles have a single time-domain occasion per PRACH slot.
  fapi::ul_tti_request msg;
  msg.slot                      = slot;
  fapi::ul_prach_pdu& prach_pdu = msg.prach_pdus.emplace_back();
  prach_pdu                     = unittest::build_valid_ul_prach_pdu();
  prach_pdu.index_fd_ra         = 0;
  prach_pdu.prach_format        = prach_format_type::zero;
  prach_pdu.prach_start_symbol  = 0;
  prach_pdu.num_prach_ocas      = 2;

  translator.handle_new_slot(slot);
  translator.send_ul_tti_request(msg);

  ASSERT_TRUE(ul_pdu_validator.validated_prach_td_occasions.empty());
  ASSERT_TRUE(error_notifier_spy.has_on_error_indication_been_called());
  ASSERT_FALSE(ul_request_processor.has_prach_been_requested());
}

TEST_F(fapi_to_phy_translator_fixture, prach_pdu_with_occasions_beyond_the_slot_is_dropped)
{
  // Six format A1 occasions from symbol 4 would end at symbol 16.
  fapi::ul_tti_request msg;
  msg.slot                      = slot;
  fapi::ul_prach_pdu& prach_pdu = msg.prach_pdus.emplace_back();
  prach_pdu                     = unittest::build_valid_ul_prach_pdu();
  prach_pdu.index_fd_ra         = 0;
  prach_pdu.prach_format        = prach_format_type::A1;
  prach_pdu.prach_start_symbol  = 4;
  prach_pdu.num_prach_ocas      = 6;

  translator.handle_new_slot(slot);
  translator.send_ul_tti_request(msg);

  ASSERT_TRUE(ul_pdu_validator.validated_prach_td_occasions.empty());
  ASSERT_TRUE(error_notifier_spy.has_on_error_indication_been_called());
  ASSERT_FALSE(ul_request_processor.has_prach_been_requested());
}

TEST_F(fapi_to_phy_translator_fixture, prach_pdu_with_occasions_ending_at_the_slot_end_is_accepted)
{
  // Six format A1 occasions from symbol 2 end at the last symbol of the slot.
  fapi::ul_tti_request msg;
  msg.slot                      = slot;
  fapi::ul_prach_pdu& prach_pdu = msg.prach_pdus.emplace_back();
  prach_pdu                     = unittest::build_valid_ul_prach_pdu();
  prach_pdu.index_fd_ra         = 0;
  prach_pdu.prach_format        = prach_format_type::A1;
  prach_pdu.prach_start_symbol  = 2;
  prach_pdu.num_prach_ocas      = 6;

  translator.handle_new_slot(slot);
  translator.send_ul_tti_request(msg);

  ASSERT_EQ(ul_pdu_validator.validated_prach_td_occasions, (std::vector<unsigned>{5}));
  ASSERT_FALSE(error_notifier_spy.has_on_error_indication_been_called());
  ASSERT_TRUE(ul_request_processor.has_prach_been_requested());
}

// ---- NTN k_mac uplink slot tests -----------------------------------------------------

/// Verify that with ntn_k_mac_slots != 0 the FAPI translator sets the PUSCH PDU slot offset to k_mac, so that the PHY
/// seeds the DMRS PN sequence with the UE uplink slot. The PDU slot stays on the gNB downlink clock.
TEST_F(fapi_to_phy_translator_fixture, ntn_k_mac_pusch_pdu_carries_the_uplink_slot_offset)
{
  static constexpr unsigned k_mac = 12;

  // Build a translator with ntn_k_mac_slots = k_mac using the same shared infrastructure.
  fapi_to_phy_fastpath_translator_config ntn_cfg = config;
  ntn_cfg.ntn_k_mac_slots                        = k_mac;

  auto ntn_translator = std::make_unique<fapi_to_phy_fastpath_translator>(
      ntn_cfg,
      fapi_to_phy_fastpath_translator_dependencies{
          ocudulog::fetch_basic_logger("FAPI"),
          dl_processor_pool,
          rg_pool,
          dl_pdu_validator,
          ul_request_processor,
          pdu_repo,
          ul_pdu_validator,
          std::move(std::get<std::unique_ptr<precoding_codebook_repository>>(
              generate_precoding_codebooks(pmi_codebook_one_port{}, antenna_topology::one_port, 0))),
          std::move(
              std::get<std::unique_ptr<uci_part2_correspondence_repository>>(generate_uci_part2_correspondence(1)))});
  ntn_translator->set_error_indication_notifier(error_notifier_spy);

  // DL slot at which the FAPI message arrives (= DL clock time when samples reach gNB).
  const slot_point dl_slot{scs, 1, 0};
  ntn_translator->handle_new_slot(dl_slot);

  // Build a minimal UL_TTI.request carrying one PUSCH PDU at the DL slot.
  fapi::ul_tti_request msg;
  msg.slot = dl_slot;
  msg.pusch_pdus.push_back(unittest::build_valid_ul_pusch_pdu());
  ntn_translator->send_ul_tti_request(msg);

  // The translator must have stored exactly one PUSCH PDU.
  const auto& pdus = pdu_repo.get_pusch_pdus();
  ASSERT_EQ(pdus.size(), 1U);

  const auto& stored = pdus[0];

  ASSERT_EQ(stored.common.slot, dl_slot) << "pdu.slot must carry the slot the gNB receives in";
  ASSERT_EQ(stored.common.slot_offset, k_mac) << "pdu.slot_offset must carry k_mac for DMRS PN init";

  ASSERT_FALSE(error_notifier_spy.has_on_error_indication_been_called());
}

/// Verify that with ntn_k_mac_slots == 0 (terrestrial) the PUSCH PDU slot offset is zero.
TEST_F(fapi_to_phy_translator_fixture, terrestrial_pusch_pdu_slot_offset_is_zero)
{
  // Terrestrial: translator already has k_mac == 0 (default config).
  // The fixture translator was constructed first and consumed the move-only deps, so build inline.
  auto terr_translator = std::make_unique<fapi_to_phy_fastpath_translator>(
      config,
      fapi_to_phy_fastpath_translator_dependencies{
          ocudulog::fetch_basic_logger("FAPI"),
          dl_processor_pool,
          rg_pool,
          dl_pdu_validator,
          ul_request_processor,
          pdu_repo,
          ul_pdu_validator,
          std::move(std::get<std::unique_ptr<precoding_codebook_repository>>(
              generate_precoding_codebooks(pmi_codebook_one_port{}, antenna_topology::one_port, 0))),
          std::move(
              std::get<std::unique_ptr<uci_part2_correspondence_repository>>(generate_uci_part2_correspondence(1)))});
  terr_translator->set_error_indication_notifier(error_notifier_spy);

  const slot_point msg_slot{scs, 2, 0};
  terr_translator->handle_new_slot(msg_slot);

  fapi::ul_tti_request msg;
  msg.slot = msg_slot;
  msg.pusch_pdus.push_back(unittest::build_valid_ul_pusch_pdu());
  terr_translator->send_ul_tti_request(msg);

  const auto& pdus = pdu_repo.get_pusch_pdus();
  ASSERT_EQ(pdus.size(), 1U);

  const auto& stored = pdus[0];

  ASSERT_EQ(stored.common.slot, msg_slot) << "pdu.slot must equal the message slot";
  ASSERT_EQ(stored.common.slot_offset, 0U) << "pdu.slot_offset must be zero for terrestrial";

  ASSERT_FALSE(error_notifier_spy.has_on_error_indication_been_called());
}

/// Verify that a PUSCH PDU whose number of layers does not match the number of DM-RS ports is rejected.
TEST_F(fapi_to_phy_translator_fixture, pusch_pdu_with_nof_layers_not_matching_dmrs_ports_is_rejected)
{
  translator.handle_new_slot(slot);

  fapi::ul_tti_request msg;
  msg.slot = slot;
  {
    auto& pusch      = msg.pusch_pdus.emplace_back(unittest::build_valid_ul_pusch_pdu());
    pusch.num_layers = 2;
    pusch.dmrs_ports = fapi::dmrs_ports_mask(fapi::dmrs_ports_mask::max_size());
    pusch.dmrs_ports.set(0);
  }
  translator.send_ul_tti_request(msg);

  // The PDU must not reach the PHY.
  ASSERT_TRUE(pdu_repo.get_pusch_pdus().empty());

  // The UL_TTI.request must be reported as invalid.
  ASSERT_TRUE(error_notifier_spy.has_on_error_indication_been_called());
  const fapi::error_indication& error_msg = error_notifier_spy.get_message();
  ASSERT_EQ(error_msg.message_id, fapi::message_type_id::ul_tti_request);
  ASSERT_EQ(error_msg.error_code, fapi::error_code_id::msg_slot_err);
  ASSERT_EQ(error_msg.slot, slot);
}

/// Verify that a PUSCH PDU whose UCI Part2 size map index is out of the repository range is rejected.
TEST_F(fapi_to_phy_translator_fixture, pusch_pdu_with_part2_size_map_index_out_of_range_is_rejected)
{
  translator.handle_new_slot(slot);

  fapi::ul_tti_request msg;
  msg.slot = slot;
  {
    auto& pusch = msg.pusch_pdus.emplace_back(unittest::build_valid_ul_pusch_pdu());
    ASSERT_TRUE(pusch.uci_correspondence.has_value());
    pusch.uci_correspondence->part2.front().part2_size_map_index = std::numeric_limits<uint16_t>::max();
  }
  translator.send_ul_tti_request(msg);

  // The PDU must not reach the PHY.
  ASSERT_TRUE(pdu_repo.get_pusch_pdus().empty());

  // The UL_TTI.request must be reported as invalid.
  ASSERT_TRUE(error_notifier_spy.has_on_error_indication_been_called());
  const fapi::error_indication& error_msg = error_notifier_spy.get_message();
  ASSERT_EQ(error_msg.message_id, fapi::message_type_id::ul_tti_request);
  ASSERT_EQ(error_msg.error_code, fapi::error_code_id::msg_slot_err);
  ASSERT_EQ(error_msg.slot, slot);
}

// ---- NTN k_mac PUCCH slot tests -------------------------------------------------------

/// Verify that with ntn_k_mac_slots != 0 the FAPI translator sets the PUCCH format configuration slot offset to
/// k_mac, so the PHY uses the UE's UL slot for sequence generation
/// (TS 38.211 Section 6.3.2 - PUCCH cyclic shift and DMRS c_init use slot_index from the UE's UL frame).
/// The PUCCH context slot (used for HARQ-ACK reporting) must remain at the DL-time slot.
TEST_F(fapi_to_phy_translator_fixture, ntn_k_mac_pucch_config_slot_is_shifted_to_ue_ul_slot)
{
  static constexpr unsigned k_mac = 12;

  fapi_to_phy_fastpath_translator_config ntn_cfg = config;
  ntn_cfg.ntn_k_mac_slots                        = k_mac;

  auto ntn_translator = std::make_unique<fapi_to_phy_fastpath_translator>(
      ntn_cfg,
      fapi_to_phy_fastpath_translator_dependencies{
          ocudulog::fetch_basic_logger("FAPI"),
          dl_processor_pool,
          rg_pool,
          dl_pdu_validator,
          ul_request_processor,
          pdu_repo,
          ul_pdu_validator,
          std::move(std::get<std::unique_ptr<precoding_codebook_repository>>(
              generate_precoding_codebooks(pmi_codebook_one_port{}, antenna_topology::one_port, 0))),
          std::move(
              std::get<std::unique_ptr<uci_part2_correspondence_repository>>(generate_uci_part2_correspondence(1)))});
  ntn_translator->set_error_indication_notifier(error_notifier_spy);

  const slot_point dl_slot{scs, 3, 0};
  ntn_translator->handle_new_slot(dl_slot);

  fapi::ul_tti_request msg;
  msg.slot = dl_slot;
  msg.pucch_pdus.push_back(unittest::build_valid_ul_pucch_f1_pdu());
  ntn_translator->send_ul_tti_request(msg);

  const auto& pdus = pdu_repo.get_pucch_pdus();
  ASSERT_EQ(pdus.size(), 1U);

  const auto& stored = pdus[0];

  // context.slot holds the DL-time slot for HARQ-ACK reporting - must be unchanged.
  ASSERT_EQ(stored.context.slot, dl_slot) << "PUCCH context.slot must carry DL-time slot for HARQ-ACK reporting";

  // config.slot_offset holds k_mac, so that the PHY generates the sequences with the UE's UL slot.
  const slot_point config_slot        = std::visit([](const auto& cfg) { return cfg.slot; }, stored.config);
  const unsigned   config_slot_offset = std::visit([](const auto& cfg) { return cfg.slot_offset; }, stored.config);
  ASSERT_EQ(config_slot, dl_slot) << "PUCCH config.slot must carry the slot the gNB receives in";
  ASSERT_EQ(config_slot_offset, k_mac) << "PUCCH config.slot_offset must carry k_mac for sequence generation";

  ASSERT_FALSE(error_notifier_spy.has_on_error_indication_been_called());
}

/// Verify that with ntn_k_mac_slots == 0 (terrestrial) the PUCCH format configuration slot offset is zero and both
/// context.slot and config.slot equal the message slot.
TEST_F(fapi_to_phy_translator_fixture, terrestrial_pucch_config_slot_offset_is_zero)
{
  auto terr_translator = std::make_unique<fapi_to_phy_fastpath_translator>(
      config,
      fapi_to_phy_fastpath_translator_dependencies{
          ocudulog::fetch_basic_logger("FAPI"),
          dl_processor_pool,
          rg_pool,
          dl_pdu_validator,
          ul_request_processor,
          pdu_repo,
          ul_pdu_validator,
          std::move(std::get<std::unique_ptr<precoding_codebook_repository>>(
              generate_precoding_codebooks(pmi_codebook_one_port{}, antenna_topology::one_port, 0))),
          std::move(
              std::get<std::unique_ptr<uci_part2_correspondence_repository>>(generate_uci_part2_correspondence(1)))});
  terr_translator->set_error_indication_notifier(error_notifier_spy);

  const slot_point msg_slot{scs, 4, 0};
  terr_translator->handle_new_slot(msg_slot);

  fapi::ul_tti_request msg;
  msg.slot = msg_slot;
  msg.pucch_pdus.push_back(unittest::build_valid_ul_pucch_f1_pdu());
  terr_translator->send_ul_tti_request(msg);

  const auto& pdus = pdu_repo.get_pucch_pdus();
  ASSERT_EQ(pdus.size(), 1U);

  const auto&      stored             = pdus[0];
  const slot_point config_slot        = std::visit([](const auto& cfg) { return cfg.slot; }, stored.config);
  const unsigned   config_slot_offset = std::visit([](const auto& cfg) { return cfg.slot_offset; }, stored.config);

  ASSERT_EQ(stored.context.slot, msg_slot) << "PUCCH context.slot must equal message slot for terrestrial";
  ASSERT_EQ(config_slot, msg_slot) << "PUCCH config.slot must equal message slot for terrestrial";
  ASSERT_EQ(config_slot_offset, 0U) << "PUCCH config.slot_offset must be zero for terrestrial";

  ASSERT_FALSE(error_notifier_spy.has_on_error_indication_been_called());
}

// phy_to_fapi_time_event_fastpath_translator slot-jump tests.
//
// Under the FAPI cell lifecycle, the upper PHY operation controller suppresses timing
// notifications towards the FAPI adaptor while a cell is stopped, so on restart the time
// translator observes a slot jump of arbitrary size. These tests pin the translator's tolerance
// of that gap: indications resume at the new slot and requests for the new slot are accepted.

namespace {

/// Spy implementation of fapi::p7_slot_indication_notifier that records every invocation.
class p7_slot_indication_notifier_spy : public fapi::p7_slot_indication_notifier
{
  unsigned call_count = 0;

public:
  void     on_slot_indication(const fapi::slot_indication& msg) override { ++call_count; }
  unsigned get_call_count() const { return call_count; }
};

} // namespace

class phy_to_fapi_time_event_translator_fixture : public fapi_to_phy_translator_fixture
{
protected:
  p7_slot_indication_notifier_spy            slot_notifier_spy;
  phy_to_fapi_time_event_fastpath_translator time_translator;

public:
  phy_to_fapi_time_event_translator_fixture() : time_translator(translator)
  {
    time_translator.set_p7_slot_indication_notifier(slot_notifier_spy);
  }

  upper_phy_timing_context make_context(slot_point context_slot) const
  {
    upper_phy_timing_context context;
    context.slot       = slot_point_extended{context_slot};
    context.time_point = {};
    return context;
  }
};

TEST_F(phy_to_fapi_time_event_translator_fixture, slot_indication_is_delivered_on_every_boundary)
{
  ASSERT_EQ(slot_notifier_spy.get_call_count(), 0u);
  time_translator.on_tti_boundary(make_context(slot));
  time_translator.on_tti_boundary(make_context(slot + 1));
  ASSERT_EQ(slot_notifier_spy.get_call_count(), 2u);
}

TEST_F(phy_to_fapi_time_event_translator_fixture, slot_jump_after_stopped_period_is_tolerated)
{
  // Last boundary before the cell was stopped.
  time_translator.on_tti_boundary(make_context(slot));
  ASSERT_EQ(slot_notifier_spy.get_call_count(), 1u);

  // The cell restarts 300 slots later: the first boundary after the stopped period carries the
  // jump. The indication is delivered and no error indication is raised.
  const slot_point jumped_slot = slot + 300;
  time_translator.on_tti_boundary(make_context(jumped_slot));
  ASSERT_EQ(slot_notifier_spy.get_call_count(), 2u);
  ASSERT_FALSE(error_notifier_spy.has_on_error_indication_been_called());
}

TEST_F(phy_to_fapi_time_event_translator_fixture, requests_at_the_new_slot_are_accepted_after_a_jump)
{
  time_translator.on_tti_boundary(make_context(slot));

  // Restart after a stopped period: the translator's current slot must follow the jump so that
  // requests for the new slot validate as in-time.
  const slot_point jumped_slot = slot + 300;
  time_translator.on_tti_boundary(make_context(jumped_slot));

  fapi::dl_tti_request msg;
  msg.slot = jumped_slot;
  msg.pdcch_pdus.push_back(unittest::build_valid_dl_pdcch_pdu());

  translator.send_dl_tti_request(msg);

  ASSERT_TRUE(dl_processor_pool.processor(jumped_slot).has_configure_resource_grid_method_been_called());
  ASSERT_FALSE(error_notifier_spy.has_on_error_indication_been_called());
}

// ---- TX_DATA.request codeword handling tests ------------------------------------------

/// Builds a valid DL PDSCH PDU with the given RNTI and number of codewords.
static fapi::dl_pdsch_pdu build_pdsch_pdu(rnti_t rnti, unsigned nof_codewords)
{
  fapi::dl_pdsch_pdu pdu = unittest::build_valid_dl_pdsch_pdu();
  pdu.rnti               = rnti;
  pdu.cws.clear();
  for (unsigned cw = 0; cw != nof_codewords; ++cw) {
    pdu.cws.push_back(fapi::dl_pdsch_codeword{.qam_mod_order = modulation_scheme::QPSK,
                                              .mcs_index     = sch_mcs_index(3),
                                              .mcs_table     = pdsch_mcs_table(1),
                                              .rv_index      = 0,
                                              .tb_size       = units::bytes{12}});
  }
  return pdu;
}

TEST_F(fapi_to_phy_translator_fixture, tx_data_request_single_codeword_pdsch_is_processed)
{
  const rnti_t rnti = to_rnti(0x4601);

  fapi::dl_tti_request dl_tti;
  dl_tti.slot = slot;
  dl_tti.pdsch_pdus.push_back(build_pdsch_pdu(rnti, 1));
  translator.send_dl_tti_request(dl_tti);

  std::array<uint8_t, 4>        tb0 = {1, 2, 3, 4};
  fapi::tx_data_request         tx_data;
  fapi::tx_data_request_builder builder(tx_data);
  builder.set_slot(slot).add_pdu(0, shared_transport_block(tb0));

  translator.send_tx_data_request(tx_data);

  ASSERT_FALSE(error_notifier_spy.has_on_error_indication_been_called());
  const auto calls = dl_processor_pool.processor(slot).get_pdsch_calls();
  ASSERT_EQ(calls.size(), 1U);
  EXPECT_EQ(calls[0].rnti, rnti);
  ASSERT_EQ(calls[0].tbs.size(), 1U);
  EXPECT_EQ(calls[0].tbs[0].get_buffer().data(), tb0.data());
  EXPECT_EQ(calls[0].tbs[0].get_buffer().size(), tb0.size());
}

TEST_F(fapi_to_phy_translator_fixture, tx_data_request_two_codeword_pdsch_is_processed)
{
  const rnti_t rnti = to_rnti(0x4602);

  fapi::dl_tti_request dl_tti;
  dl_tti.slot = slot;
  dl_tti.pdsch_pdus.push_back(build_pdsch_pdu(rnti, 2));
  translator.send_dl_tti_request(dl_tti);

  std::array<uint8_t, 4>        tb0 = {1, 2, 3, 4};
  std::array<uint8_t, 3>        tb1 = {5, 6, 7};
  fapi::tx_data_request         tx_data;
  fapi::tx_data_request_builder builder(tx_data);
  builder.set_slot(slot).add_pdu(0, shared_transport_block(tb0)).add_pdu(1, shared_transport_block(tb1));

  translator.send_tx_data_request(tx_data);

  ASSERT_FALSE(error_notifier_spy.has_on_error_indication_been_called());
  const auto calls = dl_processor_pool.processor(slot).get_pdsch_calls();
  ASSERT_EQ(calls.size(), 1U);
  EXPECT_EQ(calls[0].rnti, rnti);
  ASSERT_EQ(calls[0].tbs.size(), 2U);
  EXPECT_EQ(calls[0].tbs[0].get_buffer().data(), tb0.data());
  EXPECT_EQ(calls[0].tbs[0].get_buffer().size(), tb0.size());
  EXPECT_EQ(calls[0].tbs[1].get_buffer().data(), tb1.data());
  EXPECT_EQ(calls[0].tbs[1].get_buffer().size(), tb1.size());
}

TEST_F(fapi_to_phy_translator_fixture, tx_data_request_mixed_one_and_two_codeword_pdsch_is_processed)
{
  const rnti_t rnti_1cw = to_rnti(0x4601);
  const rnti_t rnti_2cw = to_rnti(0x4602);

  fapi::dl_tti_request dl_tti;
  dl_tti.slot = slot;
  dl_tti.pdsch_pdus.push_back(build_pdsch_pdu(rnti_1cw, 1));
  dl_tti.pdsch_pdus.push_back(build_pdsch_pdu(rnti_2cw, 2));
  translator.send_dl_tti_request(dl_tti);

  std::array<uint8_t, 2>        tb0 = {10, 11};
  std::array<uint8_t, 3>        tb1 = {20, 21, 22};
  std::array<uint8_t, 4>        tb2 = {30, 31, 32, 33};
  fapi::tx_data_request         tx_data;
  fapi::tx_data_request_builder builder(tx_data);
  builder.set_slot(slot)
      .add_pdu(0, shared_transport_block(tb0))
      .add_pdu(0, shared_transport_block(tb1))
      .add_pdu(1, shared_transport_block(tb2));

  translator.send_tx_data_request(tx_data);

  ASSERT_FALSE(error_notifier_spy.has_on_error_indication_been_called());
  const auto calls = dl_processor_pool.processor(slot).get_pdsch_calls();
  ASSERT_EQ(calls.size(), 2U);

  EXPECT_EQ(calls[0].rnti, rnti_1cw);
  ASSERT_EQ(calls[0].tbs.size(), 1U);
  EXPECT_EQ(calls[0].tbs[0].get_buffer().data(), tb0.data());

  EXPECT_EQ(calls[1].rnti, rnti_2cw);
  ASSERT_EQ(calls[1].tbs.size(), 2U);
  EXPECT_EQ(calls[1].tbs[0].get_buffer().data(), tb1.data());
  EXPECT_EQ(calls[1].tbs[1].get_buffer().data(), tb2.data());
}

TEST_F(fapi_to_phy_translator_fixture, tx_data_request_with_too_few_pdus_is_rejected)
{
  fapi::dl_tti_request dl_tti;
  dl_tti.slot = slot;
  dl_tti.pdsch_pdus.push_back(build_pdsch_pdu(to_rnti(0x4601), 2));
  translator.send_dl_tti_request(dl_tti);

  std::array<uint8_t, 4>        tb0 = {1, 2, 3, 4};
  fapi::tx_data_request         tx_data;
  fapi::tx_data_request_builder builder(tx_data);
  builder.set_slot(slot).add_pdu(0, shared_transport_block(tb0));

  translator.send_tx_data_request(tx_data);

  EXPECT_TRUE(dl_processor_pool.processor(slot).get_pdsch_calls().empty());
  ASSERT_TRUE(error_notifier_spy.has_on_error_indication_been_called());
  const fapi::error_indication& error_msg = error_notifier_spy.get_message();
  EXPECT_EQ(error_msg.message_id, fapi::message_type_id::tx_data_request);
  EXPECT_EQ(error_msg.error_code, fapi::error_code_id::msg_tx_err);
  EXPECT_EQ(error_msg.slot, slot);
}

TEST_F(fapi_to_phy_translator_fixture, tx_data_request_with_too_many_pdus_is_rejected)
{
  fapi::dl_tti_request dl_tti;
  dl_tti.slot = slot;
  dl_tti.pdsch_pdus.push_back(build_pdsch_pdu(to_rnti(0x4601), 1));
  translator.send_dl_tti_request(dl_tti);

  std::array<uint8_t, 4>        tb0 = {1, 2, 3, 4};
  std::array<uint8_t, 4>        tb1 = {5, 6, 7, 8};
  fapi::tx_data_request         tx_data;
  fapi::tx_data_request_builder builder(tx_data);
  builder.set_slot(slot).add_pdu(0, shared_transport_block(tb0)).add_pdu(1, shared_transport_block(tb1));

  translator.send_tx_data_request(tx_data);

  EXPECT_TRUE(dl_processor_pool.processor(slot).get_pdsch_calls().empty());
  ASSERT_TRUE(error_notifier_spy.has_on_error_indication_been_called());
  const fapi::error_indication& error_msg = error_notifier_spy.get_message();
  EXPECT_EQ(error_msg.message_id, fapi::message_type_id::tx_data_request);
  EXPECT_EQ(error_msg.error_code, fapi::error_code_id::msg_tx_err);
  EXPECT_EQ(error_msg.slot, slot);
}

TEST_F(fapi_to_phy_translator_fixture, tx_data_request_with_swapped_codeword_indices_is_rejected)
{
  fapi::dl_tti_request dl_tti;
  dl_tti.slot = slot;
  dl_tti.pdsch_pdus.push_back(build_pdsch_pdu(to_rnti(0x4601), 1));
  dl_tti.pdsch_pdus.push_back(build_pdsch_pdu(to_rnti(0x4602), 2));
  translator.send_dl_tti_request(dl_tti);

  std::array<uint8_t, 2>        tb0 = {10, 11};
  std::array<uint8_t, 3>        tb1 = {20, 21, 22};
  std::array<uint8_t, 4>        tb2 = {30, 31, 32, 33};
  fapi::tx_data_request         tx_data;
  fapi::tx_data_request_builder builder(tx_data);
  builder.set_slot(slot)
      .add_pdu(0, shared_transport_block(tb0))
      .add_pdu(1, shared_transport_block(tb1))
      .add_pdu(0, shared_transport_block(tb2));

  translator.send_tx_data_request(tx_data);

  // No PDSCH PDU is dispatched when a later PDU has swapped codeword indices.
  EXPECT_TRUE(dl_processor_pool.processor(slot).get_pdsch_calls().empty());
  ASSERT_TRUE(error_notifier_spy.has_on_error_indication_been_called());
  const fapi::error_indication& error_msg = error_notifier_spy.get_message();
  EXPECT_EQ(error_msg.message_id, fapi::message_type_id::tx_data_request);
  EXPECT_EQ(error_msg.error_code, fapi::error_code_id::msg_tx_err);
  EXPECT_EQ(error_msg.slot, slot);
}

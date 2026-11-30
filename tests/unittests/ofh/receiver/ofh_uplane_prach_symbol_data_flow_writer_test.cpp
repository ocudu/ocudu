// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "../../../../lib/ofh/receiver/ofh_uplane_prach_symbol_data_flow_writer.h"
#include "helpers.h"
#include "ocudu/adt/format.h"
#include "ocudu/ocudulog/ocudulog.h"
#include "ocudu/ofh/serdes/ofh_uplane_message_decoder_properties.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace ofh;
using namespace ofh::testing;

namespace {

/// PRACH buffer with several time-domain occasions that records the occasions of the last writable symbol requested.
class prach_buffer_occasion_spy : public prach_buffer
{
  static_vector<cbf16_t, prach_constants::SHORT_SEQUENCE_LENGTH> buffer;

public:
  static constexpr unsigned nof_td_occasions = 2;

  unsigned last_td_occasion = std::numeric_limits<unsigned>::max();
  unsigned last_fd_occasion = std::numeric_limits<unsigned>::max();

  prach_buffer_occasion_spy() : buffer(prach_constants::SHORT_SEQUENCE_LENGTH) {}

  unsigned get_max_nof_ports() const override { return 1; }

  unsigned get_max_nof_td_occasions() const override { return nof_td_occasions; }

  unsigned get_max_nof_fd_occasions() const override { return 1; }

  unsigned get_max_nof_symbols() const override { return prach_constants::SHORT_SEQUENCE_MAX_NOF_SYMBOLS; }

  unsigned get_sequence_length() const override { return buffer.size(); }

  span<const cbf16_t> get_buffer() const override { return buffer; }

  unsigned get_symbol_offset(unsigned, unsigned, unsigned, unsigned) const override { return 0; }

  span<cbf16_t> get_symbol(unsigned, unsigned i_td_occasion, unsigned i_fd_occasion, unsigned) override
  {
    last_td_occasion = i_td_occasion;
    last_fd_occasion = i_fd_occasion;
    return buffer;
  }

  span<const cbf16_t> get_symbol(unsigned, unsigned, unsigned, unsigned) const override { return buffer; }
};

} // namespace

class ofh_uplane_prach_symbol_data_flow_writer_fixture : public ::testing::TestWithParam<prach_format_type>
{
protected:
  const static_vector<unsigned, MAX_NOF_SUPPORTED_EAXC> prach_eaxc = {4, 5, 6, 7};
  const slot_point                                      slot;
  prach_format_type                                     format = GetParam();
  prach_buffer_context                                  buffer_context;
  std::unique_ptr<prach_buffer_pool>                    prach_pool;
  std::unique_ptr<prach_buffer_pool>                    custom_prach_pool;
  unsigned                                              preamble_length;
  unsigned                                              nof_symbols;
  uplane_message_decoder_results                        results;
  std::shared_ptr<prach_context_repository>             repo = std::make_shared<prach_context_repository>(1);
  uplane_prach_symbol_data_flow_writer                  writer;

public:
  ofh_uplane_prach_symbol_data_flow_writer_fixture() :
    slot(0, 0, 1),
    prach_pool(create_prach_buffer_pool(format)),
    preamble_length(is_long_preamble(format) ? 839 : 139),
    nof_symbols(get_preamble_duration(format) == 0 ? 1U : get_preamble_duration(format)),
    writer(prach_eaxc, 0, ocudulog::fetch_basic_logger("TEST"), repo)
  {
    buffer_context = prach_buffer_context{.ports            = {0},
                                          .slot             = slot,
                                          .start_symbol     = 0,
                                          .format           = format,
                                          .nof_td_occasions = 1,
                                          .nof_fd_occasions = 1,
                                          .pusch_scs        = ocudu::subcarrier_spacing::kHz30};

    repo->add(buffer_context,
              prach_pool->get(),
              ocudulog::fetch_basic_logger("TEST"),
              make_prach_occasion_mappings(0, nof_symbols));
    repo->process_pending_contexts();

    results.params.slot      = slot;
    results.params.symbol_id = 0;
    auto& section            = results.sections.emplace_back();
    section.iq_samples.resize(MAX_NOF_SUBCARRIERS);
  }
};

INSTANTIATE_TEST_SUITE_P(prach_format,
                         ofh_uplane_prach_symbol_data_flow_writer_fixture,
                         ::testing::Values(prach_format_type::zero, prach_format_type::B4));

TEST_P(ofh_uplane_prach_symbol_data_flow_writer_fixture, empty_context_does_not_write)
{
  repo->clear(slot);

  writer.write_to_prach_buffer(prach_eaxc[0], results);

  ASSERT_TRUE(repo->get(slot).empty());
}

TEST_P(ofh_uplane_prach_symbol_data_flow_writer_fixture, no_eaxc_found_does_not_write)
{
  unsigned eaxc = 0;

  const prach_slot_context& context = repo->get(slot);

  writer.write_to_prach_buffer(eaxc, results);

  ASSERT_FALSE(context.empty());
  for (unsigned i = 0; i != nof_symbols; ++i) {
    const auto& sym_data = context.get_symbol_re_written(i);
    ASSERT_TRUE(std::all_of(sym_data.begin(), sym_data.end(), [](const auto& port) { return port.none(); }));
  }
}

TEST_P(ofh_uplane_prach_symbol_data_flow_writer_fixture, decoded_prbs_outside_prach_prbs_do_not_write)
{
  auto& section     = results.sections.back();
  section.nof_prbs  = 50;
  section.start_prb = 100;

  writer.write_to_prach_buffer(prach_eaxc[0], results);

  const prach_slot_context& context = repo->get(slot);
  ASSERT_FALSE(context.empty());

  for (unsigned i = 0; i != nof_symbols; ++i) {
    const auto& sym_data = context.get_symbol_re_written(i);
    ASSERT_TRUE(std::all_of(sym_data.begin(), sym_data.end(), [](const auto& port) { return port.none(); }));
  }
}

TEST_P(ofh_uplane_prach_symbol_data_flow_writer_fixture, decoded_prbs_before_prach_prbs_do_not_write)
{
  repo->clear(slot);
  buffer_context.pusch_scs = subcarrier_spacing::kHz60;
  buffer_context.format    = prach_format_type::zero;
  unsigned nof_symbols_    = 1U;
  repo->add(
      buffer_context, prach_pool->get(), ocudulog::fetch_basic_logger("TEST"), make_prach_occasion_mappings(0, 1));
  repo->process_pending_contexts();

  auto& section     = results.sections.back();
  section.nof_prbs  = 11;
  section.start_prb = 0;

  writer.write_to_prach_buffer(prach_eaxc[0], results);

  const prach_slot_context& context = repo->get(slot);
  ASSERT_FALSE(context.empty());

  for (unsigned i = 0; i != nof_symbols_; ++i) {
    const auto& sym_data = context.get_symbol_re_written(i);
    ASSERT_TRUE(std::all_of(sym_data.begin(), sym_data.end(), [](const auto& port) { return port.none(); }));
  }
}

TEST_P(ofh_uplane_prach_symbol_data_flow_writer_fixture, prbs_at_the_beginning_write_the_expected_re)
{
  repo->clear(slot);
  buffer_context.pusch_scs = subcarrier_spacing::kHz60;
  buffer_context.format    = prach_format_type::zero;
  unsigned nof_symbols_    = 1U;
  repo->add(
      buffer_context, prach_pool->get(), ocudulog::fetch_basic_logger("TEST"), make_prach_occasion_mappings(0, 1));
  repo->process_pending_contexts();

  auto& section     = results.sections.back();
  section.nof_prbs  = 1;
  section.start_prb = 11;

  writer.write_to_prach_buffer(prach_eaxc[0], results);

  const prach_slot_context& context = repo->get(slot);
  ASSERT_FALSE(context.empty());

  for (unsigned i = 0; i != nof_symbols_; ++i) {
    const auto& sym_data = context.get_symbol_re_written(i);
    ASSERT_TRUE(std::all_of(sym_data.begin(), sym_data.end(), [](const auto& port) { return port.all(0, 10); }));
  }
}

TEST_P(ofh_uplane_prach_symbol_data_flow_writer_fixture, 60kHz_long_format_one_message)
{
  repo->clear(slot);
  buffer_context.pusch_scs = subcarrier_spacing::kHz60;
  buffer_context.format    = prach_format_type::zero;
  preamble_length          = 839;
  nof_symbols              = 1U;

  custom_prach_pool = create_prach_buffer_pool(nof_symbols, buffer_context.format);
  auto buffer       = custom_prach_pool->get();

  repo->add(buffer_context, buffer.clone(), ocudulog::fetch_basic_logger("TEST"), make_prach_occasion_mappings(0, 1));
  repo->process_pending_contexts();

  auto& section     = results.sections.back();
  section.nof_prbs  = 81;
  section.start_prb = 0;

  writer.write_to_prach_buffer(prach_eaxc[0], results);

  const prach_slot_context& context = repo->get(slot);
  ASSERT_FALSE(context.empty());
  for (unsigned i = 0; i != nof_symbols; ++i) {
    const auto& sym_data = context.get_symbol_re_written(i);
    ASSERT_TRUE(std::all_of(sym_data.begin(), sym_data.end(), [](const auto& port) { return port.all(); }));
  }
}

TEST_P(ofh_uplane_prach_symbol_data_flow_writer_fixture, 60kHz_long_format_one_message_all_prbs)
{
  repo->clear(slot);
  buffer_context.pusch_scs = subcarrier_spacing::kHz60;
  buffer_context.format    = prach_format_type::zero;
  preamble_length          = 839;
  nof_symbols              = 1U;

  custom_prach_pool = create_prach_buffer_pool(nof_symbols, buffer_context.format);

  repo->add(buffer_context,
            custom_prach_pool->get(),
            ocudulog::fetch_basic_logger("TEST"),
            make_prach_occasion_mappings(0, 1));
  repo->process_pending_contexts();

  auto& section     = results.sections.back();
  section.nof_prbs  = 96;
  section.start_prb = 0;

  writer.write_to_prach_buffer(prach_eaxc[0], results);

  const prach_slot_context& context = repo->get(slot);
  ASSERT_FALSE(context.empty());

  for (unsigned i = 0; i != nof_symbols; ++i) {
    const auto& sym_data = context.get_symbol_re_written(i);
    ASSERT_TRUE(std::all_of(sym_data.begin(), sym_data.end(), [](const auto& port) { return port.all(); }));
  }
}

TEST_P(ofh_uplane_prach_symbol_data_flow_writer_fixture, decoded_prbs_in_one_packet_passes)
{
  auto& section     = results.sections.back();
  section.nof_prbs  = (format == prach_format_type::zero) ? 72 : 12;
  section.start_prb = 0;

  for (unsigned symbol_id = 0; symbol_id != nof_symbols; ++symbol_id) {
    results.params.symbol_id = symbol_id;
    writer.write_to_prach_buffer(prach_eaxc[0], results);
  }

  const prach_slot_context& context = repo->get(slot);
  ASSERT_FALSE(context.empty());

  for (unsigned i = 0; i != nof_symbols; ++i) {
    const auto& sym_data = context.get_symbol_re_written(i);
    ASSERT_TRUE(std::all_of(sym_data.begin(), sym_data.end(), [](const auto& port) { return port.all(); }));
  }
}

TEST_P(ofh_uplane_prach_symbol_data_flow_writer_fixture, decoded_prbs_with_start_symbol_offset_passes)
{
  repo->clear(slot);

  custom_prach_pool = create_prach_buffer_pool(nof_symbols, format);
  auto buffer       = custom_prach_pool->get();

  // Offset the start symbol.
  buffer_context.start_symbol = 2;
  repo->add(buffer_context,
            buffer.clone(),
            ocudulog::fetch_basic_logger("TEST"),
            make_prach_occasion_mappings(buffer_context.start_symbol, nof_symbols));
  repo->process_pending_contexts();

  auto& section     = results.sections.back();
  section.nof_prbs  = (format == prach_format_type::zero) ? 72 : 12;
  section.start_prb = 0;

  for (unsigned symbol_id = 0; symbol_id != nof_symbols; ++symbol_id) {
    results.params.symbol_id = symbol_id + buffer_context.start_symbol;
    writer.write_to_prach_buffer(prach_eaxc[0], results);
  }
  ASSERT_TRUE(static_cast<prach_buffer_dummy&>(*buffer).correct_symbols_requested());

  const prach_slot_context& context = repo->get(slot);
  ASSERT_FALSE(context.empty());

  for (unsigned i = 0; i != nof_symbols; ++i) {
    const auto& sym_data = context.get_symbol_re_written(buffer_context.start_symbol + i);
    ASSERT_TRUE(std::all_of(sym_data.begin(), sym_data.end(), [](const auto& port) { return port.all(); }));
  }
}

TEST_P(ofh_uplane_prach_symbol_data_flow_writer_fixture, prach_in_three_message_first_message)
{
  auto           results_cp   = results;
  const unsigned nof_symbols_ = nof_symbols;

  auto& section     = results_cp.sections.back();
  section.nof_prbs  = (format == prach_format_type::zero) ? 72 / 3 : 12 / 3;
  section.start_prb = 0;

  for (unsigned symbol_id = 0, symbol_end = nof_symbols; symbol_id != symbol_end; ++symbol_id) {
    results_cp.params.symbol_id = symbol_id;
    writer.write_to_prach_buffer(prach_eaxc[0], results_cp);
  }

  const prach_slot_context& context = repo->get(slot);
  ASSERT_FALSE(context.empty());

  for (unsigned i = 0; i != nof_symbols_; ++i) {
    const auto& sym_data = context.get_symbol_re_written(i);
    ASSERT_TRUE(std::all_of(sym_data.begin(), sym_data.end(), [&](const auto& port) {
      return port.all(0, (format == prach_format_type::zero) ? 286U : 45U);
    }));
  }
}

TEST_P(ofh_uplane_prach_symbol_data_flow_writer_fixture, prach_in_three_message_second_message)
{
  auto           results_cp   = results;
  const unsigned nof_symbols_ = nof_symbols;

  auto& section     = results_cp.sections.back();
  section.nof_prbs  = (format == prach_format_type::zero) ? 72 / 3 : 12 / 3;
  section.start_prb = (format == prach_format_type::zero) ? 72 / 3 : 12 / 3;

  for (unsigned symbol_id = 0, symbol_end = nof_symbols; symbol_id != symbol_end; ++symbol_id) {
    results_cp.params.symbol_id = symbol_id;
    writer.write_to_prach_buffer(prach_eaxc[0], results_cp);
  }

  const prach_slot_context& context = repo->get(slot);
  ASSERT_FALSE(context.empty());

  for (unsigned i = 0; i != nof_symbols_; ++i) {
    const auto& sym_data = context.get_symbol_re_written(i);
    ASSERT_TRUE(std::all_of(sym_data.begin(), sym_data.end(), [&](const auto& port) {
      return port.all((format == prach_format_type::zero) ? 287U : 46U,
                      (format == prach_format_type::zero) ? 574U : 93U);
    }));
  }
}

TEST_P(ofh_uplane_prach_symbol_data_flow_writer_fixture, prach_in_three_message_third_message)
{
  auto           results_cp   = results;
  const unsigned nof_symbols_ = nof_symbols;

  auto& section     = results_cp.sections.back();
  section.nof_prbs  = (format == prach_format_type::zero) ? 72 / 3 : 12 / 3;
  section.start_prb = (format == prach_format_type::zero) ? 72 / 3 * 2 : 12 / 3 * 2;

  for (unsigned symbol_id = 0, symbol_end = nof_symbols; symbol_id != symbol_end; ++symbol_id) {
    results_cp.params.symbol_id = symbol_id;
    writer.write_to_prach_buffer(prach_eaxc[0], results_cp);
  }

  const prach_slot_context& context = repo->get(slot);
  ASSERT_FALSE(context.empty());

  for (unsigned i = 0; i != nof_symbols_; ++i) {
    const auto& sym_data = context.get_symbol_re_written(i);
    ASSERT_TRUE(std::all_of(sym_data.begin(), sym_data.end(), [&](const auto& port) {
      return port.all((format == prach_format_type::zero) ? 575U : 94U,
                      (format == prach_format_type::zero) ? 838U : 138U);
    }));
  }
}

TEST_P(ofh_uplane_prach_symbol_data_flow_writer_fixture, symbol_outside_of_prach_occasion_does_not_write)
{
  repo->clear(slot);

  custom_prach_pool = create_prach_buffer_pool(nof_symbols, format);

  // Start the PRACH occasion after the first symbol of the slot, so that symbols on both sides of it are valid
  // User-Plane symbol indices.
  buffer_context.start_symbol = 1;
  repo->add(buffer_context,
            custom_prach_pool->get(),
            ocudulog::fetch_basic_logger("TEST"),
            make_prach_occasion_mappings(buffer_context.start_symbol, nof_symbols));
  repo->process_pending_contexts();

  auto& section     = results.sections.back();
  section.nof_prbs  = (format == prach_format_type::zero) ? 72 : 12;
  section.start_prb = 0;

  // The symbol right after the PRACH occasion is outside of it for every format.
  std::vector<unsigned> invalid_symbols = {buffer_context.start_symbol + nof_symbols};
  // For short preambles, so is the symbol before the occasion. For long preambles, some RUs always set the symbol index
  // to zero, so that symbol is accepted.
  if (!is_long_preamble(format)) {
    invalid_symbols.push_back(buffer_context.start_symbol - 1);
  }

  for (unsigned symbol_id : invalid_symbols) {
    results.params.symbol_id = symbol_id;
    ASSERT_FALSE(writer.write_to_prach_buffer(prach_eaxc[0], results)) << "symbol=" << symbol_id;
  }

  const prach_slot_context& context = repo->get(slot);
  ASSERT_FALSE(context.empty());
  for (unsigned i = 0; i != nof_symbols; ++i) {
    const auto& sym_data = context.get_symbol_re_written(buffer_context.start_symbol + i);
    ASSERT_TRUE(std::none_of(sym_data.begin(), sym_data.end(), [](const auto& port) { return port.any(); }));
  }
}

TEST_P(ofh_uplane_prach_symbol_data_flow_writer_fixture, long_preamble_symbol_zero_is_written_to_first_symbol)
{
  if (!is_long_preamble(format)) {
    GTEST_SKIP() << "Only RUs sending long preambles set the symbol index to zero";
  }

  repo->clear(slot);

  custom_prach_pool = create_prach_buffer_pool(nof_symbols, format);

  buffer_context.start_symbol = 1;
  repo->add(buffer_context,
            custom_prach_pool->get(),
            ocudulog::fetch_basic_logger("TEST"),
            make_prach_occasion_mappings(buffer_context.start_symbol, nof_symbols));
  repo->process_pending_contexts();

  auto& section            = results.sections.back();
  section.nof_prbs         = 72;
  section.start_prb        = 0;
  results.params.symbol_id = 0;
  ASSERT_TRUE(writer.write_to_prach_buffer(prach_eaxc[0], results));

  const prach_slot_context& context  = repo->get(slot);
  const auto&               sym_data = context.get_symbol_re_written(buffer_context.start_symbol);
  ASSERT_TRUE(std::all_of(sym_data.begin(), sym_data.end(), [](const auto& port) { return port.all(); }));
}

TEST_P(ofh_uplane_prach_symbol_data_flow_writer_fixture, write_not_fitting_the_stored_context_does_not_write)
{
  static_vector<cbf16_t, prach_constants::LONG_SEQUENCE_LENGTH> samples(preamble_length);

  // The PRACH buffer of the slot is popped, as the closed reception window handler does, before the write.
  repo->clear(slot);
  ASSERT_FALSE(repo->write_iq(slot, 0, 0, 0, samples));

  repo->add(buffer_context,
            prach_pool->get(),
            ocudulog::fetch_basic_logger("TEST"),
            make_prach_occasion_mappings(0, nof_symbols));
  repo->process_pending_contexts();
  const unsigned nof_ports = repo->get_reception_info(slot).nof_ports;

  // Port that does not fit in the PRACH buffer.
  ASSERT_FALSE(repo->write_iq(slot, nof_ports, 0, 0, samples));

  // IQ data that does not fit in the PRACH symbol from the given start RE.
  ASSERT_FALSE(repo->write_iq(slot, 0, 0, 1, samples));

  const prach_slot_context& context = repo->get(slot);
  for (unsigned i = 0; i != nof_symbols; ++i) {
    const auto& sym_data = context.get_symbol_re_written(i);
    ASSERT_TRUE(std::none_of(sym_data.begin(), sym_data.end(), [](const auto& port) { return port.any(); }));
  }
}

TEST(ofh_uplane_prach_symbol_data_flow_writer, short_preamble_symbol_is_written_to_its_td_occasion)
{
  std::vector<std::unique_ptr<prach_buffer>> buffers;
  auto                                       spy_ptr = std::make_unique<prach_buffer_occasion_spy>();
  prach_buffer_occasion_spy&                 spy     = *spy_ptr;
  buffers.push_back(std::move(spy_ptr));
  // The pool outlives the repository, which holds one of its buffers.
  prach_buffer_pool pool(buffers);

  const static_vector<unsigned, MAX_NOF_SUPPORTED_EAXC> prach_eaxc = {4};
  const slot_point                                      slot(0, 0, 1);
  auto                                                  repo = std::make_shared<prach_context_repository>(1);
  uplane_prach_symbol_data_flow_writer writer(prach_eaxc, 0, ocudulog::fetch_basic_logger("TEST"), repo);

  const prach_buffer_context buffer_context{.ports            = {0},
                                            .slot             = slot,
                                            .start_symbol     = 0,
                                            .format           = prach_format_type::A1,
                                            .nof_td_occasions = prach_buffer_occasion_spy::nof_td_occasions,
                                            .nof_fd_occasions = 1,
                                            .pusch_scs        = subcarrier_spacing::kHz30};
  repo->add(buffer_context, pool.get(), ocudulog::fetch_basic_logger("TEST"), make_prach_occasion_mappings(0, 2, 2, 2));
  repo->process_pending_contexts();

  uplane_message_decoder_results results;
  results.params.slot      = slot;
  results.params.symbol_id = 0;
  auto& section            = results.sections.emplace_back();
  section.iq_samples.resize(MAX_NOF_SUBCARRIERS);
  section.nof_prbs  = 12;
  section.start_prb = 0;

  ASSERT_TRUE(writer.write_to_prach_buffer(prach_eaxc[0], results));
  ASSERT_EQ(spy.last_td_occasion, 0);
  ASSERT_EQ(spy.last_fd_occasion, 0);

  // Format A1 occupies two symbols per occasion, so symbol 2 is the first symbol of occasion 1.
  results.params.symbol_id = 2;
  ASSERT_TRUE(writer.write_to_prach_buffer(prach_eaxc[0], results));
  ASSERT_EQ(spy.last_td_occasion, 1);
  ASSERT_EQ(spy.last_fd_occasion, 0);
}

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "lib/rlc/rlc_um_entity.h"
#include "tests/test_doubles/pdcp/pdcp_pdu_generator.h"
#include "ocudu/adt/byte_buffer_recycler.h"
#include "ocudu/ran/pdsch/pdsch_constants.h"
#include "ocudu/rlc/rlc_resource_defaults.h"
#include "ocudu/rlc/rlc_window_seg_pool_factory.h"
#include "ocudu/support/executors/inline_task_executor.h"
#include "ocudu/support/executors/manual_task_worker.h"
#include "ocudu/support/test_utils.h"
#include "fmt/ostream.h"
#include <gtest/gtest.h>
#include <limits>
#include <list>
#include <queue>

using namespace ocudu;

/// Mocking class of the surrounding layers invoked by the RLC.
class rlc_test_frame : public rlc_rx_upper_layer_data_notifier,
                       public rlc_tx_upper_layer_data_notifier,
                       public rlc_tx_upper_layer_control_notifier,
                       public rlc_tx_lower_layer_notifier
{
public:
  std::queue<byte_buffer_chain> sdu_queue;
  uint32_t                      sdu_counter = 0;
  std::list<uint32_t>           transmitted_pdcp_sn_list;
  std::list<uint32_t>           desired_buf_size_list;
  rlc_buffer_state              bsr       = {};
  uint32_t                      bsr_count = 0;

  // rlc_rx_upper_layer_data_notifier interface
  void on_new_sdu(byte_buffer_chain sdu) override
  {
    sdu_queue.push(std::move(sdu));
    sdu_counter++;
  }

  // rlc_tx_upper_layer_data_notifier interface
  void on_transmitted_sdu(uint32_t max_tx_pdcp_sn, uint32_t desired_buf_size) override
  {
    // store in list
    transmitted_pdcp_sn_list.push_back(max_tx_pdcp_sn);
    desired_buf_size_list.push_back(desired_buf_size);
  }
  void on_delivered_sdu(uint32_t max_deliv_pdcp_sn) override {}
  void on_retransmitted_sdu(uint32_t max_retx_pdcp_sn) override {}
  void on_delivered_retransmitted_sdu(uint32_t max_deliv_retx_pdcp_sn) override {}

  // rlc_tx_upper_layer_control_notifier interface
  void on_protocol_failure(rb_id_t rb_id) override {}
  void on_max_retx(rb_id_t rb_id) override {}

  // rlc_tx_buffer_state_update_notifier interface
  void on_buffer_state_update(const rlc_buffer_state& bs) override
  {
    this->bsr = bs;
    this->bsr_count++;
  }
};

ocudu::log_sink_spy& test_spy = []() -> ocudu::log_sink_spy& {
  if (!ocudulog::install_custom_sink(
          ocudu::log_sink_spy::name(),
          std::unique_ptr<ocudu::log_sink_spy>(new ocudu::log_sink_spy(ocudulog::get_default_log_formatter())))) {
    report_fatal_error("Unable to create logger spy");
  }
  auto* spy = static_cast<ocudu::log_sink_spy*>(ocudulog::find_sink(ocudu::log_sink_spy::name()));
  if (spy == nullptr) {
    report_fatal_error("Unable to create logger spy");
  }

  ocudulog::fetch_basic_logger("RLC", *spy, true);
  return *spy;
}();

/// Fixture class for RLC UM tests
/// It requires TEST_P() and INSTANTIATE_TEST_SUITE_P() to create/spawn tests for each supported SN size
class rlc_um_test : public ::testing::Test, public ::testing::WithParamInterface<rlc_um_sn_size>
{
protected:
  void SetUp() override
  {
    // init test's logger
    ocudulog::init();
    logger.set_level(ocudulog::basic_levels::debug);

    // reset log spy
    test_spy.reset_counters();

    // init RLC logger
    ocudulog::fetch_basic_logger("RLC", false).set_level(ocudulog::basic_levels::debug);
    ocudulog::fetch_basic_logger("RLC", false).set_hex_dump_max_size(100);

    logger.info("Creating RLC UM ({} bit)", to_number(sn_size));

    // Set Rx config
    config.rx.sn_field_length = sn_size;
    config.rx.t_reassembly    = 5;

    // Set Tx config
    config.tx.sn_field_length  = sn_size;
    config.tx.pdcp_sn_len      = pdcp_sn_size::size12bits;
    config.tx.queue_size       = 4096;
    config.tx.queue_size_bytes = 4096 * 1500;

    // Create RLC entities
    rlc1 = std::make_unique<rlc_um_entity>(gnb_du_id_t::min,
                                           du_ue_index_t::MIN_DU_UE_INDEX,
                                           srb_id_t::srb0,
                                           config,
                                           std::chrono::milliseconds(1000),
                                           nullptr,
                                           tester1,
                                           tester1,
                                           tester1,
                                           tester1,
                                           pcap1,
                                           pcell_worker,
                                           ue_worker,
                                           timers,
                                           get_window_pool(),
                                           recycler);
    rlc2 = std::make_unique<rlc_um_entity>(gnb_du_id_t::min,
                                           du_ue_index_t::MIN_DU_UE_INDEX,
                                           srb_id_t::srb0,
                                           config,
                                           std::chrono::milliseconds(1000),
                                           nullptr,
                                           tester2,
                                           tester2,
                                           tester2,
                                           tester2,
                                           pcap2,
                                           pcell_worker,
                                           ue_worker,
                                           timers,
                                           get_window_pool(),
                                           recycler);

    // Bind interfaces
    rlc1_rx_lower = rlc1->get_rx_lower_layer_interface();
    rlc1_tx_upper = rlc1->get_tx_upper_layer_data_interface();
    rlc1_tx_lower = rlc1->get_tx_lower_layer_interface();
    rlc2_rx_lower = rlc2->get_rx_lower_layer_interface();
    rlc2_tx_upper = rlc2->get_tx_upper_layer_data_interface();
    rlc2_tx_lower = rlc2->get_tx_lower_layer_interface();
  }

  void TearDown() override
  {
    // flush logger after each test
    ocudulog::flush();
  }

  /// Creates a UMD PDU with a fixed-pattern payload.
  byte_buffer_slice
  make_data_pdu(uint16_t sn, rlc_si_field si, uint16_t so, size_t payload_len, uint8_t payload_fill = 0xab) const
  {
    rlc_um_pdu_header hdr = {};
    hdr.si                = si;
    hdr.sn_size           = sn_size;
    hdr.sn                = sn;
    hdr.so                = so;

    std::vector<uint8_t> buf(rlc_um_pdu_header_size_with_so(sn_size) + payload_len, payload_fill);
    size_t               hdr_len = rlc_um_write_data_pdu_header(buf, hdr);
    return byte_buffer_slice::create(span<const uint8_t>(buf).first(hdr_len + payload_len)).value();
  }

  /// \brief Constructs a SDU with deterministic content.
  ///
  /// The constructed SDU contains a contiguous sequence of @length bytes starting with the value of @first_byte.
  ///
  /// \param first_byte Value of the first byte in the sequence.
  /// \param length Total length of the sequence in bytes.
  /// \return The constructed byte_buffer object
  byte_buffer construct_sdu(uint8_t first_byte, uint32_t length)
  {
    byte_buffer sdu = {};
    for (uint32_t k = 0; k < length; ++k) {
      report_error_if_not(sdu.append(first_byte + k), "Failed to allocate byte buffer");
    }
    return sdu;
  }

  void tx_with_pdu_duplicates(uint32_t hold_back_pdu)
  {
    uint32_t buffer_state = 0;

    const uint32_t num_sdus = 1;
    const uint32_t sdu_size = 100;

    // Push SDUs into RLC1
    byte_buffer sdu_bufs[num_sdus];
    for (uint32_t i = 0; i < num_sdus; i++) {
      sdu_bufs[i] = byte_buffer();
      // Write the index into the buffer
      for (uint32_t k = 0; k < sdu_size; ++k) {
        ASSERT_TRUE(sdu_bufs[i].append(i + k));
      }

      // write SDU into upper end
      rlc1_tx_upper->handle_sdu(sdu_bufs[i].deep_copy().value(), false); // keep local copy for later comparison
    }
    buffer_state = rlc1_tx_lower->get_buffer_state().pending_bytes;
    EXPECT_EQ(num_sdus * (sdu_size + 1), buffer_state);

    // Read PDUs from RLC1 with grant of 25 Bytes each
    const uint32_t    payload_len            = 25;
    const uint32_t    max_num_pdus           = 10;
    uint32_t          num_pdus               = 0;
    byte_buffer_chain pdu_bufs[max_num_pdus] = {byte_buffer_chain::create().value(),
                                                byte_buffer_chain::create().value(),
                                                byte_buffer_chain::create().value(),
                                                byte_buffer_chain::create().value(),
                                                byte_buffer_chain::create().value(),
                                                byte_buffer_chain::create().value(),
                                                byte_buffer_chain::create().value(),
                                                byte_buffer_chain::create().value(),
                                                byte_buffer_chain::create().value(),
                                                byte_buffer_chain::create().value()};

    buffer_state = rlc1_tx_lower->get_buffer_state().pending_bytes;
    std::vector<uint8_t> tx_pdu(payload_len);
    while (buffer_state > 0 && num_pdus < max_num_pdus) {
      unsigned n = rlc1_tx_lower->pull_pdu(tx_pdu);
      ue_worker.run_pending_tasks();
      pdu_bufs[num_pdus] =
          byte_buffer_chain::create(byte_buffer_slice::create(span<uint8_t>{tx_pdu.data(), n}).value()).value();

      if (pdu_bufs[num_pdus].empty()) {
        break;
      }
      // TODO: write PCAP
      num_pdus++;
      buffer_state = rlc1_tx_lower->get_buffer_state().pending_bytes;
    }
    EXPECT_EQ(0, buffer_state);

    // Write all PDUs twice into RLC2 (except for hold_back_pdu)
    for (uint32_t k = 0; k < 2; k++) {
      for (uint32_t i = 0; i < num_pdus; i++) {
        if (i != hold_back_pdu) {
          byte_buffer pdu;
          for (const byte_buffer_slice& slice : pdu_bufs[i].slices()) {
            EXPECT_TRUE(pdu.append(slice));
          }
          rlc2_rx_lower->handle_pdu(std::move(pdu));
        }
      }
    }
    buffer_state = rlc2_tx_lower->get_buffer_state().pending_bytes;
    EXPECT_EQ(0, buffer_state);

    // Write the skipped PDU into RLC2
    {
      byte_buffer pdu;
      for (const byte_buffer_slice& slice : pdu_bufs[hold_back_pdu].slices()) {
        EXPECT_TRUE(pdu.append(slice));
      }
      rlc2_rx_lower->handle_pdu(std::move(pdu));
    }

    // Read SDUs from RLC2's upper layer
    EXPECT_EQ(num_sdus, tester2.sdu_counter);
    for (uint32_t i = 0; i < num_sdus; i++) {
      EXPECT_TRUE(tester2.sdu_queue.empty() == false);
      byte_buffer_chain& rx_sdu = tester2.sdu_queue.front();
      EXPECT_EQ(sdu_size, rx_sdu.length());
      EXPECT_TRUE(sdu_bufs[i] == rx_sdu);
      tester2.sdu_queue.pop();
    }
  }

  /// Creates an SDU with the given size and a content that depends on the SN.
  std::vector<uint8_t> create_sdu(uint32_t sn, uint32_t sdu_size)
  {
    byte_buffer sdu = test_helpers::create_pdcp_pdu(config.tx.pdcp_sn_len, /* is_srb = */ false, sn, sdu_size, sn);
    return std::vector<uint8_t>(sdu.begin(), sdu.end());
  }

  /// Writes a UMD PDU with an SDU segment into RLC2.
  void rx_segment_pdu(rlc_si_field si, uint16_t sn, uint16_t so, span<const uint8_t> payload)
  {
    rlc_um_pdu_header hdr = {};
    hdr.si                = si;
    hdr.sn_size           = sn_size;
    hdr.sn                = sn;
    hdr.so                = so;
    std::vector<uint8_t> pdu_buf(payload.size() + 4);
    size_t               pdu_len = rlc_um_write_data_pdu_header(span<uint8_t>(pdu_buf), hdr);
    std::copy(payload.begin(), payload.end(), pdu_buf.begin() + pdu_len);
    pdu_buf.resize(pdu_len + payload.size());
    rlc2_rx_lower->handle_pdu(byte_buffer_slice::create(pdu_buf).value());
  }

  void tick(uint32_t ticks)
  {
    for (uint32_t i = 0; i < ticks; ++i) {
      tick();
    }
  }

  void tick()
  {
    timers.tick();
    ue_worker.run_pending_tasks();
  }

  virtual rlc_drb_um_rx_window_seg_pool& get_window_pool() { return pool->get_pool_of_type<rlc_rx_um_sdu_info>(); }

  std::unique_ptr<rlc_drb_rx_window_seg_pool, rlc_pool_deleter> pool =
      make_rlc_drb_rx_window_seg_pool(rlc_drb_rx_window_seg_pool_size, rlc_drb_rx_window_seg_size);

  ocudulog::basic_logger& logger  = ocudulog::fetch_basic_logger("TEST", false);
  rlc_um_sn_size          sn_size = GetParam();
  rlc_um_config           config;
  timer_manager           timers;
  manual_task_worker      ue_worker{128};
  manual_task_worker      pcell_worker{128};
  inline_task_executor    inline_exec;
  byte_buffer_recycler    recycler{inline_exec, rlc_pdu_recycler_size, ocudulog::fetch_basic_logger("RLC", false)};
  rlc_test_frame          tester1, tester2;
  null_rlc_pcap           pcap1, pcap2;
  std::unique_ptr<rlc_um_entity>     rlc1, rlc2;
  rlc_rx_lower_layer_interface*      rlc1_rx_lower = nullptr;
  rlc_tx_upper_layer_data_interface* rlc1_tx_upper = nullptr;
  rlc_tx_lower_layer_interface*      rlc1_tx_lower = nullptr;
  rlc_rx_lower_layer_interface*      rlc2_rx_lower = nullptr;
  rlc_tx_upper_layer_data_interface* rlc2_tx_upper = nullptr;
  rlc_tx_lower_layer_interface*      rlc2_tx_lower = nullptr;
};

class rlc_um_test_no_window_segments : public rlc_um_test
{
protected:
  rlc_drb_um_rx_window_seg_pool& get_window_pool() override { return dummy_pool; }

private:
  class rlc_rx_um_window_seg_pool_dummy : public rlc_drb_um_rx_window_seg_pool
  {
  public:
    ocudu::span<std::optional<detail::kv_obj<uint32_t, rlc_rx_um_sdu_info>>> get_segment() override { return {}; }
    void   return_segment(ocudu::span<std::optional<detail::kv_obj<uint32_t, rlc_rx_um_sdu_info>>>) override {}
    size_t segment_size() const override { return rlc_drb_rx_window_seg_size; }
  };

  rlc_rx_um_window_seg_pool_dummy dummy_pool = {};
};

TEST_P(rlc_um_test, create_new_entity)
{
  EXPECT_NE(rlc1_rx_lower, nullptr);
  EXPECT_NE(rlc1_tx_upper, nullptr);
  ASSERT_NE(rlc1_tx_lower, nullptr);
  EXPECT_NE(rlc2_rx_lower, nullptr);
  EXPECT_NE(rlc2_tx_upper, nullptr);
  ASSERT_NE(rlc2_tx_lower, nullptr);

  rlc_buffer_state bs1 = rlc1_tx_lower->get_buffer_state();
  EXPECT_EQ(bs1.pending_bytes, 0);
  EXPECT_FALSE(bs1.hol_toa.has_value());
  EXPECT_EQ(tester1.bsr.pending_bytes, 0);
  EXPECT_FALSE(tester1.bsr.hol_toa.has_value());
  EXPECT_EQ(tester1.bsr_count, 0);

  rlc_buffer_state bs2 = rlc2_tx_lower->get_buffer_state();
  EXPECT_EQ(bs2.pending_bytes, 0);
  EXPECT_FALSE(bs2.hol_toa.has_value());
  EXPECT_EQ(tester2.bsr.pending_bytes, 0);
  EXPECT_FALSE(tester2.bsr.hol_toa.has_value());
  EXPECT_EQ(tester2.bsr_count, 0);
}

TEST_P(rlc_um_test, rx_empty_pdu)
{
  // Create empty PDU
  byte_buffer pdu_buf = {};

  // Push into RLC
  byte_buffer_slice pdu = {std::move(pdu_buf)};
  rlc2_rx_lower->handle_pdu(std::move(pdu));

  // Read SDUs from RLC2's upper layer
  EXPECT_EQ(tester2.sdu_counter, 0);
}

TEST_P(rlc_um_test, rx_pdu_with_short_header)
{
  // Create a short header of a PDU segment
  byte_buffer pdu_buf = {};
  ASSERT_TRUE(pdu_buf.append(0b11000000)); // SI = 0b11

  // Push into RLC
  byte_buffer_slice pdu = {std::move(pdu_buf)};
  rlc2_rx_lower->handle_pdu(std::move(pdu));

  // Read SDUs from RLC2's upper layer
  EXPECT_EQ(tester2.sdu_counter, 0);
}

TEST_P(rlc_um_test, rx_pdu_without_payload)
{
  // Create a complete header of a PDU segment
  byte_buffer pdu_buf = {};
  ASSERT_TRUE(pdu_buf.append(0b11000000)); // SI = 0b11
  ASSERT_TRUE(pdu_buf.append({0x11, 0x22}));
  if (sn_size == rlc_um_sn_size::size12bits) {
    ASSERT_TRUE(pdu_buf.append(0x33));
  }

  // Push into RLC
  byte_buffer_slice pdu = {std::move(pdu_buf)};
  rlc2_rx_lower->handle_pdu(std::move(pdu));

  // Read SDUs from RLC2's upper layer
  EXPECT_EQ(tester2.sdu_counter, 0);
}

/// Checks segment rejection and valid reassembly at the 16-bit offset limit.
TEST_P(rlc_um_test, rx_segment_offset_bounds)
{
  constexpr uint16_t max_so = std::numeric_limits<uint16_t>::max();

  // The final segment exceeds the offset limit by one byte.
  rlc2_rx_lower->handle_pdu(make_data_pdu(0, rlc_si_field::last_segment, max_so, 2));
  EXPECT_EQ(rlc2->get_metrics().rx.num_malformed_pdus, 1);

  // Only a final segment may occupy byte 65535.
  rlc2_rx_lower->handle_pdu(make_data_pdu(1, rlc_si_field::middle_segment, max_so, 1));
  EXPECT_EQ(rlc2->get_metrics().rx.num_malformed_pdus, 2);

  rlc2_rx_lower->handle_pdu(make_data_pdu(2, rlc_si_field::first_segment, 0, static_cast<size_t>(max_so) + 1));
  EXPECT_EQ(rlc2->get_metrics().rx.num_malformed_pdus, 3);

  // The final byte completes a 65536-byte SDU.
  rlc2_rx_lower->handle_pdu(make_data_pdu(3, rlc_si_field::first_segment, 0, max_so));
  rlc2_rx_lower->handle_pdu(make_data_pdu(3, rlc_si_field::last_segment, max_so, 1));
  EXPECT_EQ(rlc2->get_metrics().rx.num_malformed_pdus, 3);
  ASSERT_EQ(tester2.sdu_counter, 1);
  EXPECT_EQ(tester2.sdu_queue.front().length(), static_cast<size_t>(max_so) + 1);
}

/// Checks byte-exact reassembly after invalid overlapping segments are dropped.
TEST_P(rlc_um_test, rx_overlapping_segments_past_max_so_are_dropped)
{
  rlc2_rx_lower->handle_pdu(make_data_pdu(0, rlc_si_field::first_segment, 0, 200, 0x11));

  // The 0xee payload distinguishes discarded bytes from valid data.
  rlc2_rx_lower->handle_pdu(make_data_pdu(0, rlc_si_field::middle_segment, 65000, 600, 0xee));
  rlc2_rx_lower->handle_pdu(make_data_pdu(0, rlc_si_field::middle_segment, 65500, 200, 0xee));
  EXPECT_EQ(rlc2->get_metrics().rx.num_malformed_pdus, 2);

  // The valid segments fill the rest of the same SDU.
  rlc2_rx_lower->handle_pdu(make_data_pdu(0, rlc_si_field::middle_segment, 200, 64800, 0x22));
  rlc2_rx_lower->handle_pdu(make_data_pdu(0, rlc_si_field::last_segment, 65000, 536, 0x33));
  EXPECT_EQ(rlc2->get_metrics().rx.num_malformed_pdus, 2);

  ASSERT_EQ(tester2.sdu_counter, 1);
  byte_buffer expected;
  ASSERT_TRUE(expected.append(std::vector<uint8_t>(200, 0x11)));
  ASSERT_TRUE(expected.append(std::vector<uint8_t>(64800, 0x22)));
  ASSERT_TRUE(expected.append(std::vector<uint8_t>(536, 0x33)));
  EXPECT_EQ(tester2.sdu_queue.front(), expected);
}

TEST_P(rlc_um_test, tx_without_segmentation)
{
  const uint32_t num_sdus = 5;
  const uint32_t num_pdus = 5;
  const uint32_t sdu_size = 3;

  // Push SDUs into RLC1
  byte_buffer sdu_bufs[num_sdus];
  auto        t_start = std::chrono::steady_clock::now();
  for (uint32_t i = 0; i < num_sdus; i++) {
    sdu_bufs[i] = test_helpers::create_pdcp_pdu(config.tx.pdcp_sn_len, /* is_srb = */ false, i + 13, sdu_size, i);

    // write SDU into upper end
    rlc1_tx_upper->handle_sdu(sdu_bufs[i].deep_copy().value(), false); // keep local copy for later comparison
  }
  auto t_end = std::chrono::steady_clock::now();
  pcell_worker.run_pending_tasks();
  rlc_buffer_state bs1 = rlc1_tx_lower->get_buffer_state();
  EXPECT_TRUE(bs1.hol_toa.has_value());
  EXPECT_GT(bs1.hol_toa.value(), t_start);
  EXPECT_LT(bs1.hol_toa.value(), t_end);
  EXPECT_EQ(bs1.pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_EQ(tester1.bsr.pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_TRUE(tester1.bsr.hol_toa.has_value());
  EXPECT_GT(tester1.bsr.hol_toa.value(), t_start);
  EXPECT_LT(tester1.bsr.hol_toa.value(), t_end);
  EXPECT_EQ(tester1.bsr_count, 1);

  // Read PDUs from RLC1
  byte_buffer_chain    pdu_bufs[num_pdus] = {byte_buffer_chain::create().value(),
                                             byte_buffer_chain::create().value(),
                                             byte_buffer_chain::create().value(),
                                             byte_buffer_chain::create().value(),
                                             byte_buffer_chain::create().value()};
  const int            payload_len        = 1 + sdu_size; // 1 bytes for header + payload
  std::vector<uint8_t> tx_pdu(payload_len);
  for (uint32_t i = 0; i < num_pdus; i++) {
    unsigned nwritten = rlc1_tx_lower->pull_pdu(tx_pdu);
    ue_worker.run_pending_tasks();
    pdu_bufs[i] =
        byte_buffer_chain::create(byte_buffer_slice::create(span<uint8_t>{tx_pdu.data(), nwritten}).value()).value();
    EXPECT_EQ(payload_len, pdu_bufs[i].length());
    EXPECT_EQ(i, pdu_bufs[i][payload_len - 1]); // check if last payload item corresponds with index

    // Verify transmit notification
    EXPECT_EQ(1, tester1.transmitted_pdcp_sn_list.size());
    EXPECT_EQ(1, tester1.desired_buf_size_list.size());
    EXPECT_EQ(i + 13, tester1.transmitted_pdcp_sn_list.front());
    EXPECT_EQ(config.tx.queue_size_bytes, tester1.desired_buf_size_list.front());
    tester1.transmitted_pdcp_sn_list.pop_front();
    tester1.desired_buf_size_list.pop_front();

    // TODO: write PCAP
  }
  pcell_worker.run_pending_tasks();
  bs1 = rlc1_tx_lower->get_buffer_state();
  EXPECT_FALSE(bs1.hol_toa.has_value());
  EXPECT_EQ(bs1.pending_bytes, 0);
  EXPECT_EQ(tester1.bsr.pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_EQ(tester1.bsr_count, 1);

  // Write PDUs into RLC2
  for (uint32_t i = 0; i < num_pdus; i++) {
    byte_buffer pdu;
    for (const byte_buffer_slice& slice : pdu_bufs[i].slices()) {
      EXPECT_TRUE(pdu.append(slice));
    }
    rlc2_rx_lower->handle_pdu(std::move(pdu));
  }
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc2_tx_lower->get_buffer_state().pending_bytes, 0);
  EXPECT_EQ(tester2.bsr.pending_bytes, 0);
  EXPECT_EQ(tester2.bsr_count, 0);

  // Read SDUs from RLC2's upper layer
  EXPECT_EQ(num_sdus, tester2.sdu_counter);
  for (uint32_t i = 0; i < num_sdus; i++) {
    EXPECT_TRUE(tester2.sdu_queue.empty() == false);
    byte_buffer_chain& rx_sdu = tester2.sdu_queue.front();
    EXPECT_EQ(sdu_size, rx_sdu.length());
    EXPECT_TRUE(sdu_bufs[i] == rx_sdu);
    tester2.sdu_queue.pop();
  }
}

TEST_P(rlc_um_test, tx_with_segmentation)
{
  const uint32_t num_sdus = 1;
  const uint32_t sdu_size = 100;

  // Push SDUs into RLC1
  byte_buffer sdu_bufs[num_sdus];
  auto        t_start = std::chrono::steady_clock::now();
  for (uint32_t i = 0; i < num_sdus; i++) {
    sdu_bufs[i] = test_helpers::create_pdcp_pdu(config.tx.pdcp_sn_len, /* is_srb = */ false, i, sdu_size, i);

    // write SDU into upper end
    rlc1_tx_upper->handle_sdu(sdu_bufs[i].deep_copy().value(), false); // keep local copy for later comparison
  }
  auto t_end = std::chrono::steady_clock::now();
  pcell_worker.run_pending_tasks();
  rlc_buffer_state bs1 = rlc1_tx_lower->get_buffer_state();
  EXPECT_TRUE(bs1.hol_toa.has_value());
  EXPECT_GT(bs1.hol_toa.value(), t_start);
  EXPECT_LT(bs1.hol_toa.value(), t_end);
  EXPECT_EQ(bs1.pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_EQ(tester1.bsr.pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_TRUE(tester1.bsr.hol_toa.has_value());
  EXPECT_GT(tester1.bsr.hol_toa.value(), t_start);
  EXPECT_LT(tester1.bsr.hol_toa.value(), t_end);
  EXPECT_EQ(tester1.bsr_count, 1);

  // Read PDUs from RLC1 with grant of 25 Bytes each
  const uint32_t    payload_len            = 25;
  const uint32_t    max_num_pdus           = 10;
  uint32_t          num_pdus               = 0;
  byte_buffer_chain pdu_bufs[max_num_pdus] = {byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value()};

  std::vector<uint8_t> tx_pdu(payload_len);
  while (rlc1_tx_lower->get_buffer_state().pending_bytes > 0 && num_pdus < max_num_pdus) {
    unsigned nwritten = rlc1_tx_lower->pull_pdu(tx_pdu);
    ue_worker.run_pending_tasks();
    pdu_bufs[num_pdus] =
        byte_buffer_chain::create(byte_buffer_slice::create(span<uint8_t>{tx_pdu.data(), nwritten}).value()).value();

    if (num_pdus % ((sdu_size / payload_len) + 1) == 0) {
      // Verify transmit notification
      EXPECT_EQ(1, tester1.transmitted_pdcp_sn_list.size());
      EXPECT_EQ(1, tester1.desired_buf_size_list.size());
      EXPECT_EQ(num_pdus, tester1.transmitted_pdcp_sn_list.front());
      EXPECT_EQ(config.tx.queue_size_bytes, tester1.desired_buf_size_list.front());
      tester1.transmitted_pdcp_sn_list.pop_front();
      tester1.desired_buf_size_list.pop_front();
    }

    if (pdu_bufs[num_pdus].empty()) {
      break;
    }
    // TODO: write PCAP
    num_pdus++;
  }
  pcell_worker.run_pending_tasks();
  bs1 = rlc1_tx_lower->get_buffer_state();
  EXPECT_FALSE(bs1.hol_toa.has_value());
  EXPECT_EQ(bs1.pending_bytes, 0);
  EXPECT_EQ(tester1.bsr.pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_EQ(tester1.bsr_count, 1);

  // Verify there are no multiple transmit notifications
  EXPECT_EQ(0, tester1.transmitted_pdcp_sn_list.size());
  EXPECT_EQ(0, tester1.desired_buf_size_list.size());

  // Write PDUs into RLC2
  // receive PDUs in order
  for (uint32_t i = 0; i < num_pdus; i++) {
    byte_buffer pdu;
    for (const byte_buffer_slice& slice : pdu_bufs[i].slices()) {
      EXPECT_TRUE(pdu.append(slice));
    }
    rlc2_rx_lower->handle_pdu(std::move(pdu));
  }
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc2_tx_lower->get_buffer_state().pending_bytes, 0);
  EXPECT_EQ(tester2.bsr.pending_bytes, 0);
  EXPECT_EQ(tester2.bsr_count, 0);

  // Read SDUs from RLC2's upper layer
  EXPECT_EQ(num_sdus, tester2.sdu_counter);
  for (uint32_t i = 0; i < num_sdus; i++) {
    EXPECT_TRUE(tester2.sdu_queue.empty() == false);
    byte_buffer_chain& rx_sdu = tester2.sdu_queue.front();
    EXPECT_EQ(sdu_size, rx_sdu.length());
    EXPECT_TRUE(sdu_bufs[i] == rx_sdu);
    tester2.sdu_queue.pop();
  }
}

TEST_P(rlc_um_test, sdu_discard)
{
  const uint32_t num_sdus = 6;
  const uint32_t sdu_size = 3;

  // Push SDUs into RLC1
  byte_buffer sdu_bufs[num_sdus];
  auto        t_start = std::chrono::steady_clock::now();
  for (uint32_t i = 0; i < num_sdus; i++) {
    sdu_bufs[i] = test_helpers::create_pdcp_pdu(config.tx.pdcp_sn_len, /* is_srb = */ false, i, sdu_size, i);

    // write SDU into upper end
    rlc1_tx_upper->handle_sdu(sdu_bufs[i].deep_copy().value(), false); // keep local copy for later comparison
  }
  auto t_end        = std::chrono::steady_clock::now();
  tester1.bsr_count = 0; // reset

  // Discard valid SDUs
  rlc1_tx_upper->discard_sdu(0, 1);
  rlc1_tx_upper->discard_sdu(4, 1); // out-of-order discard
  rlc1_tx_upper->discard_sdu(3, 1);

  // Compute expected buffer state
  uint32_t header_size         = 1;
  uint32_t data_pdu_size       = header_size + sdu_size;
  uint32_t expect_buffer_state = (num_sdus - 3) * data_pdu_size;

  pcell_worker.run_pending_tasks();
  rlc_buffer_state bs1 = rlc1_tx_lower->get_buffer_state();
  EXPECT_TRUE(bs1.hol_toa.has_value());
  EXPECT_GT(bs1.hol_toa.value(), t_start);
  EXPECT_LT(bs1.hol_toa.value(), t_end);
  EXPECT_EQ(bs1.pending_bytes, expect_buffer_state);
  EXPECT_EQ(tester1.bsr.pending_bytes, expect_buffer_state);
  EXPECT_TRUE(tester1.bsr.hol_toa.has_value());
  EXPECT_GT(tester1.bsr.hol_toa.value(), t_start);
  EXPECT_LT(tester1.bsr.hol_toa.value(), t_end);
  EXPECT_EQ(tester1.bsr_count, 1);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discarded_sdus, 3);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discard_failures, 0);

  // Try discard of invalid SDU
  rlc1_tx_upper->discard_sdu(999, 1);
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(tester1.bsr.pending_bytes, expect_buffer_state);
  EXPECT_EQ(tester1.bsr_count, 1);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discarded_sdus, 3);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discard_failures, 1);

  // Try discard of already discarded SDU
  rlc1_tx_upper->discard_sdu(0, 1);
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(tester1.bsr.pending_bytes, expect_buffer_state);
  EXPECT_EQ(tester1.bsr_count, 1);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discarded_sdus, 3);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discard_failures, 2);

  // Transmit full PDU
  std::vector<uint8_t> tx_pdu(data_pdu_size);
  unsigned             nwritten = rlc1_tx_lower->pull_pdu(tx_pdu);
  ue_worker.run_pending_tasks();
  byte_buffer_chain pdu =
      byte_buffer_chain::create(byte_buffer_slice::create(span<uint8_t>{tx_pdu.data(), nwritten}).value()).value();
  EXPECT_FALSE(pdu.empty());
  EXPECT_TRUE(std::equal(pdu.begin() + header_size, pdu.end(), sdu_bufs[1].begin()));
  expect_buffer_state = (num_sdus - 4) * data_pdu_size;

  pcell_worker.run_pending_tasks();
  bs1 = rlc1_tx_lower->get_buffer_state();
  EXPECT_TRUE(bs1.hol_toa.has_value());
  EXPECT_GT(bs1.hol_toa.value(), t_start);
  EXPECT_LT(bs1.hol_toa.value(), t_end);
  EXPECT_EQ(bs1.pending_bytes, expect_buffer_state);
  EXPECT_TRUE(tester1.bsr.hol_toa.has_value());
  EXPECT_GT(tester1.bsr.hol_toa.value(), t_start);
  EXPECT_LT(tester1.bsr.hol_toa.value(), t_end);
  EXPECT_EQ(tester1.bsr_count, 1);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discarded_sdus, 3);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discard_failures, 2);

  // Try discard of already transmitted SDU
  rlc1_tx_upper->discard_sdu(1, 1);
  pcell_worker.run_pending_tasks();
  bs1 = rlc1_tx_lower->get_buffer_state();
  EXPECT_TRUE(bs1.hol_toa.has_value());
  EXPECT_GT(bs1.hol_toa.value(), t_start);
  EXPECT_LT(bs1.hol_toa.value(), t_end);
  EXPECT_EQ(bs1.pending_bytes, expect_buffer_state);
  EXPECT_TRUE(tester1.bsr.hol_toa.has_value());
  EXPECT_GT(tester1.bsr.hol_toa.value(), t_start);
  EXPECT_LT(tester1.bsr.hol_toa.value(), t_end);
  EXPECT_EQ(tester1.bsr_count, 1);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discarded_sdus, 3);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discard_failures, 3);

  // Transmit full PDU
  tx_pdu.resize(data_pdu_size);
  nwritten = rlc1_tx_lower->pull_pdu(tx_pdu);
  ue_worker.run_pending_tasks();
  pdu = byte_buffer_chain::create(byte_buffer_slice::create(span<uint8_t>{tx_pdu.data(), nwritten}).value()).value();
  EXPECT_FALSE(pdu.empty());
  EXPECT_TRUE(std::equal(pdu.begin() + header_size, pdu.end(), sdu_bufs[2].begin()));
  expect_buffer_state = (num_sdus - 5) * data_pdu_size;

  pcell_worker.run_pending_tasks();
  bs1 = rlc1_tx_lower->get_buffer_state();
  EXPECT_TRUE(bs1.hol_toa.has_value());
  EXPECT_GT(bs1.hol_toa.value(), t_start);
  EXPECT_LT(bs1.hol_toa.value(), t_end);
  EXPECT_EQ(bs1.pending_bytes, expect_buffer_state);
  EXPECT_TRUE(tester1.bsr.hol_toa.has_value());
  EXPECT_GT(tester1.bsr.hol_toa.value(), t_start);
  EXPECT_LT(tester1.bsr.hol_toa.value(), t_end);
  EXPECT_EQ(tester1.bsr_count, 1);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discarded_sdus, 3);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discard_failures, 3);

  // Discard remaining SDU

  rlc1_tx_upper->discard_sdu(5, 1);
  expect_buffer_state = 0;

  pcell_worker.run_pending_tasks();
  bs1 = rlc1_tx_lower->get_buffer_state();
  EXPECT_FALSE(bs1.hol_toa.has_value());
  EXPECT_EQ(bs1.pending_bytes, expect_buffer_state);
  EXPECT_EQ(tester1.bsr.pending_bytes, expect_buffer_state);
  EXPECT_FALSE(tester1.bsr.hol_toa.has_value());
  EXPECT_EQ(tester1.bsr_count, 2);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discarded_sdus, 4);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discard_failures, 3);
}

TEST_P(rlc_um_test, sdu_discard_with_pdcp_sn_wraparound)
{
  const uint32_t num_sdus = 6;
  const uint32_t sdu_size = 3;

  const uint32_t pdcp_sn_mod   = 4096;
  const uint32_t pdcp_sn_start = pdcp_sn_mod - 4;

  // Push SDUs into RLC1
  byte_buffer sdu_bufs[num_sdus];
  for (uint32_t i = 0; i < num_sdus; i++) {
    sdu_bufs[i] = test_helpers::create_pdcp_pdu(
        config.tx.pdcp_sn_len, /* is_srb = */ false, (pdcp_sn_start + i) % pdcp_sn_mod, sdu_size, i);

    // write SDU into upper end
    rlc1_tx_upper->handle_sdu(sdu_bufs[i].deep_copy().value(), false); // keep local copy for later comparison
  }

  tester1.bsr_count = 0; // reset

  // Discard valid SDUs
  rlc1_tx_upper->discard_sdu((pdcp_sn_start + 0) % pdcp_sn_mod, 1);
  rlc1_tx_upper->discard_sdu((pdcp_sn_start + 4) % pdcp_sn_mod, 1); // post-wraparound discard
  rlc1_tx_upper->discard_sdu((pdcp_sn_start + 3) % pdcp_sn_mod, 1); // out-of-order discard (pre-wraparound)

  // Compute expected buffer state
  uint32_t header_size         = 1;
  uint32_t data_pdu_size       = header_size + sdu_size;
  uint32_t expect_buffer_state = (num_sdus - 3) * data_pdu_size;

  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc1_tx_lower->get_buffer_state().pending_bytes, expect_buffer_state);
  EXPECT_EQ(tester1.bsr.pending_bytes, expect_buffer_state);
  EXPECT_EQ(tester1.bsr_count, 1);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discarded_sdus, 3);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discard_failures, 0);

  // Try discard of invalid SDU
  rlc1_tx_upper->discard_sdu((pdcp_sn_start + 999) % pdcp_sn_mod, 1);
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(tester1.bsr.pending_bytes, expect_buffer_state);
  EXPECT_EQ(tester1.bsr_count, 1);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discarded_sdus, 3);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discard_failures, 1);

  // Try discard of already discarded SDU
  rlc1_tx_upper->discard_sdu((pdcp_sn_start + 0) % pdcp_sn_mod, 1);
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(tester1.bsr.pending_bytes, expect_buffer_state);
  EXPECT_EQ(tester1.bsr_count, 1);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discarded_sdus, 3);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discard_failures, 2);

  // Transmit full PDU
  std::vector<uint8_t> tx_pdu(data_pdu_size);
  unsigned             nwritten = rlc1_tx_lower->pull_pdu(tx_pdu);
  ue_worker.run_pending_tasks();
  byte_buffer_chain pdu =
      byte_buffer_chain::create(byte_buffer_slice::create(span<uint8_t>{tx_pdu.data(), nwritten}).value()).value();
  EXPECT_FALSE(pdu.empty());
  EXPECT_TRUE(std::equal(pdu.begin() + header_size, pdu.end(), sdu_bufs[1].begin()));
  expect_buffer_state = (num_sdus - 4) * data_pdu_size;

  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc1_tx_lower->get_buffer_state().pending_bytes, expect_buffer_state);
  EXPECT_EQ(tester1.bsr_count, 1);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discarded_sdus, 3);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discard_failures, 2);

  // Try discard of already transmitted SDU
  rlc1_tx_upper->discard_sdu((pdcp_sn_start + 1) % pdcp_sn_mod, 1);
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc1_tx_lower->get_buffer_state().pending_bytes, expect_buffer_state);
  EXPECT_EQ(tester1.bsr_count, 1);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discarded_sdus, 3);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discard_failures, 3);

  // Transmit full PDU
  nwritten = rlc1_tx_lower->pull_pdu(tx_pdu);
  ue_worker.run_pending_tasks();
  pdu = byte_buffer_chain::create(byte_buffer_slice::create(span<uint8_t>{tx_pdu.data(), nwritten}).value()).value();
  EXPECT_FALSE(pdu.empty());
  EXPECT_TRUE(std::equal(pdu.begin() + header_size, pdu.end(), sdu_bufs[2].begin()));
  expect_buffer_state = (num_sdus - 5) * data_pdu_size;

  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc1_tx_lower->get_buffer_state().pending_bytes, expect_buffer_state);
  EXPECT_EQ(tester1.bsr_count, 1);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discarded_sdus, 3);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discard_failures, 3);

  // Discard remaining SDU
  rlc1_tx_upper->discard_sdu((pdcp_sn_start + 5) % pdcp_sn_mod, 1);
  expect_buffer_state = 0;

  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc1_tx_lower->get_buffer_state().pending_bytes, expect_buffer_state);
  EXPECT_EQ(tester1.bsr_count, 2);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discarded_sdus, 4);
  EXPECT_EQ(rlc1->get_metrics().tx.tx_high.num_discard_failures, 3);
}

TEST_P(rlc_um_test, tx_with_segmentation_reverse_rx)
{
  const uint32_t num_sdus = 1;
  const uint32_t sdu_size = 100;

  // Push SDUs into RLC1
  byte_buffer sdu_bufs[num_sdus];
  for (uint32_t i = 0; i < num_sdus; i++) {
    sdu_bufs[i] = test_helpers::create_pdcp_pdu(config.tx.pdcp_sn_len, /* is_srb = */ false, i, sdu_size, i);

    // write SDU into upper end
    rlc1_tx_upper->handle_sdu(sdu_bufs[i].deep_copy().value(), false); // keep local copy for later comparison
  }
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc1_tx_lower->get_buffer_state().pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_EQ(tester1.bsr.pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_EQ(tester1.bsr_count, 1);

  // Read PDUs from RLC1 with grant of 25 Bytes each
  const uint32_t    payload_len            = 25;
  const uint32_t    max_num_pdus           = 10;
  uint32_t          num_pdus               = 0;
  byte_buffer_chain pdu_bufs[max_num_pdus] = {byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value()};

  std::vector<uint8_t> tx_pdu(payload_len);
  while (rlc1_tx_lower->get_buffer_state().pending_bytes > 0 && num_pdus < max_num_pdus) {
    unsigned nwritten = rlc1_tx_lower->pull_pdu(tx_pdu);
    ue_worker.run_pending_tasks();
    pdu_bufs[num_pdus] =
        byte_buffer_chain::create(byte_buffer_slice::create(span<uint8_t>{tx_pdu.data(), nwritten}).value()).value();

    if (num_pdus % ((sdu_size / payload_len) + 1) == 0) {
      // Verify transmit notification
      EXPECT_EQ(1, tester1.transmitted_pdcp_sn_list.size());
      EXPECT_EQ(1, tester1.desired_buf_size_list.size());
      EXPECT_EQ(num_pdus, tester1.transmitted_pdcp_sn_list.front());
      EXPECT_EQ(config.tx.queue_size_bytes, tester1.desired_buf_size_list.front());
      tester1.transmitted_pdcp_sn_list.pop_front();
      tester1.desired_buf_size_list.pop_front();
    }

    if (pdu_bufs[num_pdus].empty()) {
      break;
    }
    // TODO: write PCAP
    num_pdus++;
  }
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc1_tx_lower->get_buffer_state().pending_bytes, 0);
  EXPECT_EQ(tester1.bsr.pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_EQ(tester1.bsr_count, 1);

  // Verify there are no multiple transmit notifications
  EXPECT_EQ(0, tester1.transmitted_pdcp_sn_list.size());
  EXPECT_EQ(0, tester1.desired_buf_size_list.size());

  // Write PDUs into RLC2
  // receive PDUs in reverse order
  for (uint32_t i = 0; i < num_pdus; i++) {
    byte_buffer pdu;
    for (const byte_buffer_slice& slice : pdu_bufs[num_pdus - i - 1].slices()) {
      EXPECT_TRUE(pdu.append(slice));
    }
    rlc2_rx_lower->handle_pdu(std::move(pdu));
  }
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc2_tx_lower->get_buffer_state().pending_bytes, 0);
  EXPECT_EQ(tester2.bsr.pending_bytes, 0);
  EXPECT_EQ(tester2.bsr_count, 0);

  // Read SDUs from RLC2's upper layer
  ASSERT_EQ(num_sdus, tester2.sdu_counter);
  for (uint32_t i = 0; i < num_sdus; i++) {
    EXPECT_TRUE(tester2.sdu_queue.empty() == false);
    byte_buffer_chain& rx_sdu = tester2.sdu_queue.front();
    EXPECT_EQ(sdu_size, rx_sdu.length());
    EXPECT_TRUE(sdu_bufs[i] == rx_sdu);
    tester2.sdu_queue.pop();
  }
}

TEST_P(rlc_um_test, tx_multiple_SDUs_with_segmentation)
{
  const uint32_t num_sdus = 2;
  const uint32_t sdu_size = 100;

  // Push SDUs into RLC1
  byte_buffer sdu_bufs[num_sdus];
  for (uint32_t i = 0; i < num_sdus; i++) {
    sdu_bufs[i] = test_helpers::create_pdcp_pdu(config.tx.pdcp_sn_len, /* is_srb = */ false, i, sdu_size, i);

    // write SDU into upper end
    rlc1_tx_upper->handle_sdu(sdu_bufs[i].deep_copy().value(), false); // keep local copy for later comparison
  }
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc1_tx_lower->get_buffer_state().pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_EQ(tester1.bsr.pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_EQ(tester1.bsr_count, 1);

  // Read PDUs from RLC1 with grant of 25 Bytes each
  const uint32_t    payload_len            = 25;
  const uint32_t    max_num_pdus           = 20;
  uint32_t          num_pdus               = 0;
  byte_buffer_chain pdu_bufs[max_num_pdus] = {
      byte_buffer_chain::create().value(), byte_buffer_chain::create().value(), byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(), byte_buffer_chain::create().value(), byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(), byte_buffer_chain::create().value(), byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(), byte_buffer_chain::create().value(), byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(), byte_buffer_chain::create().value(), byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(), byte_buffer_chain::create().value(), byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(), byte_buffer_chain::create().value(),
  };

  std::vector<uint8_t> tx_pdu(payload_len);
  while (rlc1_tx_lower->get_buffer_state().pending_bytes > 0 && num_pdus < max_num_pdus) {
    unsigned nwritten = rlc1_tx_lower->pull_pdu(tx_pdu);
    ue_worker.run_pending_tasks();
    pdu_bufs[num_pdus] =
        byte_buffer_chain::create(byte_buffer_slice::create(span<uint8_t>{tx_pdu.data(), nwritten}).value()).value();

    if (pdu_bufs[num_pdus].empty()) {
      break;
    }
    // TODO: write PCAP
    num_pdus++;
  }
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc1_tx_lower->get_buffer_state().pending_bytes, 0);
  EXPECT_EQ(tester1.bsr.pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_EQ(tester1.bsr_count, 1);

  // Write PDUs into RLC2 (except 1 and 6)
  for (uint32_t i = 0; i < num_pdus; i++) {
    if (i != 1 && i != 6) {
      byte_buffer pdu;
      for (const byte_buffer_slice& slice : pdu_bufs[i].slices()) {
        EXPECT_TRUE(pdu.append(slice));
      }
      rlc2_rx_lower->handle_pdu(std::move(pdu));
    }
  }

  // write remaining two PDUs in reverse-order (so SN=1 is received first)
  {
    byte_buffer pdu;
    for (const byte_buffer_slice& slice : pdu_bufs[6].slices()) {
      EXPECT_TRUE(pdu.append(slice));
    }
    rlc2_rx_lower->handle_pdu(std::move(pdu));
  }
  {
    byte_buffer pdu;
    for (const byte_buffer_slice& slice : pdu_bufs[1].slices()) {
      EXPECT_TRUE(pdu.append(slice));
    }
    rlc2_rx_lower->handle_pdu(std::move(pdu));
  }
  pcell_worker.run_pending_tasks();

  EXPECT_EQ(rlc2_tx_lower->get_buffer_state().pending_bytes, 0);
  EXPECT_EQ(tester2.bsr.pending_bytes, 0);
  EXPECT_EQ(tester2.bsr_count, 0);

  // Read SDUs from RLC2's upper layer
  // Upper layer receives SDUs in order of completion (i.e. here in reverse order)
  // Therefore compare with initial testvectors in reverse order
  ASSERT_EQ(num_sdus, tester2.sdu_counter);
  for (uint32_t i = 0; i < num_sdus; i++) {
    EXPECT_TRUE(tester2.sdu_queue.empty() == false);
    byte_buffer_chain& rx_sdu = tester2.sdu_queue.front();
    EXPECT_EQ(sdu_size, rx_sdu.length());
    EXPECT_TRUE(sdu_bufs[num_sdus - 1 - i] == rx_sdu);
    tester2.sdu_queue.pop();
  }
}

TEST_P(rlc_um_test, tx_with_PDU_duplicates_hold_0)
{
  tx_with_pdu_duplicates(0);
}

TEST_P(rlc_um_test, tx_with_PDU_duplicates_hold_1)
{
  tx_with_pdu_duplicates(1);
}

TEST_P(rlc_um_test, tx_with_PDU_duplicates_hold_2)
{
  tx_with_pdu_duplicates(2);
}

TEST_P(rlc_um_test, tx_with_PDU_duplicates_hold_3)
{
  tx_with_pdu_duplicates(3);
}

TEST_P(rlc_um_test, tx_with_PDU_duplicates_hold_4)
{
  tx_with_pdu_duplicates(4);
}

TEST_P(rlc_um_test, reassembly_window_wrap_around)
{
  const uint32_t num_sdus = cardinality(to_number(sn_size)); // 2 * UM_Window_Size
  const uint32_t sdu_size = 10;

  const uint32_t payload_len  = 8;
  const uint32_t max_num_pdus = num_sdus * 2; // we need 2 PDUs for each SDU
  uint32_t       num_pdus     = 0;

  // Push SDUs into RLC1 and read PDUs from RLC1 with grant of 8 Bytes each
  uint32_t rx_sdu_idx = 0;
  for (uint32_t i = 0; i < num_sdus; i++) {
    // create and write SDU into upper end
    rlc1_tx_upper->handle_sdu(
        test_helpers::create_pdcp_pdu(config.tx.pdcp_sn_len, /* is_srb = */ false, i, sdu_size, i), false);
    pcell_worker.run_pending_tasks();

    // check buffer state
    EXPECT_EQ(rlc1_tx_lower->get_buffer_state().pending_bytes, sdu_size + 1);
    EXPECT_EQ(tester1.bsr.pending_bytes, sdu_size + 1);
    EXPECT_EQ(tester1.bsr_count, i + 1);

    // read PDUs from lower end of RLC1 and write into lower end of RLC2
    std::vector<uint8_t> pdu_tmp(payload_len);
    while (rlc1_tx_lower->get_buffer_state().pending_bytes > 0 && num_pdus < max_num_pdus) {
      unsigned nwritten = rlc1_tx_lower->pull_pdu(pdu_tmp);
      ue_worker.run_pending_tasks();
      byte_buffer_chain tx_pdu =
          byte_buffer_chain::create(byte_buffer_slice::create(span<uint8_t>{pdu_tmp.data(), nwritten}).value()).value();
      if (tx_pdu.empty()) {
        break;
      }

      byte_buffer rx_pdu;
      for (const byte_buffer_slice& slice : tx_pdu.slices()) {
        EXPECT_TRUE(rx_pdu.append(slice));
      }
      rlc2_rx_lower->handle_pdu(std::move(rx_pdu));

      // TODO: write PCAP
      num_pdus++;

      // Check upper layer of RLC2 for new SDUs and validate the content
      while (!tester2.sdu_queue.empty() && rx_sdu_idx < num_sdus) {
        byte_buffer_chain& rx_sdu = tester2.sdu_queue.front();
        EXPECT_EQ(sdu_size, rx_sdu.length());
        EXPECT_TRUE(rx_sdu ==
                    test_helpers::create_pdcp_pdu(config.tx.pdcp_sn_len, /* is_srb = */ false, i, sdu_size, i));
        tester2.sdu_queue.pop();
        rx_sdu_idx++;
      }
    }
  }
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc1_tx_lower->get_buffer_state().pending_bytes, 0);
  EXPECT_EQ(tester1.bsr.pending_bytes, sdu_size + 1);
  EXPECT_EQ(tester1.bsr_count, num_sdus);

  // Check number of received SDUs
  EXPECT_EQ(num_sdus, tester2.sdu_counter);

  EXPECT_EQ(rlc2_tx_lower->get_buffer_state().pending_bytes, 0);
  EXPECT_EQ(tester2.bsr.pending_bytes, 0);
  EXPECT_EQ(tester2.bsr_count, 0);
}

TEST_P(rlc_um_test, lost_PDU_outside_reassembly_window)
{
  const uint32_t num_sdus = cardinality(to_number(sn_size)); // 2 * UM_Window_Size
  const uint32_t sdu_size = 10;

  const uint32_t payload_len  = 8;
  const uint32_t max_num_pdus = num_sdus * 2; // we need 2 PDUs for each SDU
  uint32_t       num_pdus     = 0;

  // Push SDUs into RLC1 and read PDUs from RLC1 with grant of 8 Bytes each
  uint32_t rx_sdu_idx = 0;
  for (uint32_t i = 0; i < num_sdus; i++) {
    // create and write SDU into upper end
    rlc1_tx_upper->handle_sdu(
        test_helpers::create_pdcp_pdu(config.tx.pdcp_sn_len, /* is_srb = */ false, i, sdu_size, i), false);
    pcell_worker.run_pending_tasks();

    // check buffer state
    EXPECT_EQ(rlc1_tx_lower->get_buffer_state().pending_bytes, sdu_size + 1);
    EXPECT_EQ(tester1.bsr.pending_bytes, sdu_size + 1);
    EXPECT_EQ(tester1.bsr_count, i + 1);

    // read PDUs from lower end of RLC1 and write into lower end of RLC2 (except 11th and 22th)
    std::vector<uint8_t> pdu_tmp(payload_len);
    while (rlc1_tx_lower->get_buffer_state().pending_bytes > 0 && num_pdus < max_num_pdus) {
      unsigned nwritten = rlc1_tx_lower->pull_pdu(pdu_tmp);
      ue_worker.run_pending_tasks();
      byte_buffer_chain tx_pdu =
          byte_buffer_chain::create(byte_buffer_slice::create(span<uint8_t>{pdu_tmp.data(), nwritten}).value()).value();
      if (tx_pdu.empty()) {
        break;
      }

      if (num_pdus != 10 && num_pdus != 21) {
        byte_buffer rx_pdu;
        for (const byte_buffer_slice& slice : tx_pdu.slices()) {
          EXPECT_TRUE(rx_pdu.append(slice));
        }
        rlc2_rx_lower->handle_pdu(std::move(rx_pdu));
      } else {
        // increment rx_sdu_idx to skip content check of the SDU that will be lost
        rx_sdu_idx++;
      }

      // TODO: write PCAP
      num_pdus++;

      // Check upper layer of RLC2 for new SDUs and validate the content
      while (!tester2.sdu_queue.empty() && rx_sdu_idx < num_sdus) {
        byte_buffer_chain& rx_sdu = tester2.sdu_queue.front();
        EXPECT_EQ(sdu_size, rx_sdu.length());
        EXPECT_TRUE(rx_sdu ==
                    test_helpers::create_pdcp_pdu(config.tx.pdcp_sn_len, /* is_srb = */ false, i, sdu_size, i));
        tester2.sdu_queue.pop();
        rx_sdu_idx++;
      }
    }
  }
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc1_tx_lower->get_buffer_state().pending_bytes, 0);
  EXPECT_EQ(tester1.bsr.pending_bytes, sdu_size + 1);
  EXPECT_EQ(tester1.bsr_count, num_sdus);

  // Check number of received SDUs
  EXPECT_EQ(num_sdus - 2, tester2.sdu_counter);

  EXPECT_EQ(rlc2_tx_lower->get_buffer_state().pending_bytes, 0);
  EXPECT_EQ(tester2.bsr.pending_bytes, 0);
  EXPECT_EQ(tester2.bsr_count, 0);

  // let t-reassembly expire
  tick(config.rx.t_reassembly);

  rlc_metrics rlc2_metrics = rlc2->get_metrics();
  EXPECT_TRUE(rlc2_metrics.rx.num_lost_pdus == 2);
}

TEST_P(rlc_um_test, lost_segment_outside_reassembly_window)
{
  const uint32_t num_sdus = 10;
  const uint32_t sdu_size = 10;

  // Push SDUs into RLC1
  byte_buffer sdu_bufs[num_sdus];
  for (uint32_t i = 0; i < num_sdus; i++) {
    sdu_bufs[i] = test_helpers::create_pdcp_pdu(config.tx.pdcp_sn_len, /* is_srb = */ false, i, sdu_size, i);

    // write SDU into upper end
    rlc1_tx_upper->handle_sdu(sdu_bufs[i].deep_copy().value(), false); // keep local copy for later comparison
  }
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc1_tx_lower->get_buffer_state().pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_EQ(tester1.bsr.pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_EQ(tester1.bsr_count, 1);

  // Read PDUs from RLC1 with grant of 8 Bytes each
  const uint32_t    payload_len            = 8;
  const uint32_t    max_num_pdus           = num_sdus * 2; // we need 2 PDUs for each SDU
  uint32_t          num_pdus               = 0;
  byte_buffer_chain pdu_bufs[max_num_pdus] = {
      byte_buffer_chain::create().value(), byte_buffer_chain::create().value(), byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(), byte_buffer_chain::create().value(), byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(), byte_buffer_chain::create().value(), byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(), byte_buffer_chain::create().value(), byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(), byte_buffer_chain::create().value(), byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(), byte_buffer_chain::create().value(), byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(), byte_buffer_chain::create().value(),
  };

  std::vector<uint8_t> pdu_tmp(payload_len);
  while (rlc1_tx_lower->get_buffer_state().pending_bytes > 0 && num_pdus < max_num_pdus) {
    unsigned nwritten = rlc1_tx_lower->pull_pdu(pdu_tmp);
    ue_worker.run_pending_tasks();
    pdu_bufs[num_pdus] =
        byte_buffer_chain::create(byte_buffer_slice::create(span<uint8_t>{pdu_tmp.data(), nwritten}).value()).value();

    if (pdu_bufs[num_pdus].empty()) {
      break;
    }
    // TODO: write PCAP
    num_pdus++;
  }
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc1_tx_lower->get_buffer_state().pending_bytes, 0);
  EXPECT_EQ(tester1.bsr.pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_EQ(tester1.bsr_count, 1);

  // Write PDUs into RLC2 (except 2nd)
  for (uint32_t i = 0; i < num_pdus; i++) {
    if (i != 2) {
      byte_buffer pdu;
      for (const byte_buffer_slice& slice : pdu_bufs[i].slices()) {
        EXPECT_TRUE(pdu.append(slice));
      }
      rlc2_rx_lower->handle_pdu(std::move(pdu));
    }
  }
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc2_tx_lower->get_buffer_state().pending_bytes, 0);
  EXPECT_EQ(tester2.bsr.pending_bytes, 0);
  EXPECT_EQ(tester2.bsr_count, 0);

  // let t-reassembly expire
  tick(config.rx.t_reassembly);

  // Read SDUs from RLC2's upper layer
  EXPECT_EQ(num_sdus - 1, tester2.sdu_counter);
  for (uint32_t i = 0; i < num_sdus; i++) {
    if (i != 1) {
      EXPECT_TRUE(tester2.sdu_queue.empty() == false);
      byte_buffer_chain& rx_sdu = tester2.sdu_queue.front();
      EXPECT_EQ(sdu_size, rx_sdu.length());
      EXPECT_TRUE(sdu_bufs[i] == rx_sdu);
      tester2.sdu_queue.pop();
    }
  }

  rlc_metrics rlc2_metrics = rlc2->get_metrics();
  EXPECT_TRUE(rlc2_metrics.rx.num_lost_pdus == 1);
}

/// When RX_Next_Highest = RX_Next_Reassembly + 1 and the SDU at RX_Next_Reassembly has a gap,
/// t-Reassembly shall start so the incomplete SDU is eventually discarded.
TEST_P(rlc_um_test, reassembly_timer_starts_when_only_received_sdu_has_gap)
{
  const uint32_t       sdu_size = 10;
  std::vector<uint8_t> sdu0(sdu_size, 0xab);

  // Receive only the last byte of SN=0 → gap at SO=0..8, RX_Next_Highest=1
  // RX_Next_Highest=1 == RX_Next_Reassembly+1=1, SN=0 has gap → t-Reassembly must start
  rx_segment_pdu(rlc_si_field::last_segment, 0, sdu_size - 1, {&sdu0[sdu_size - 1], 1});
  EXPECT_EQ(tester2.sdu_counter, 0);

  // t-Reassembly is running: tick to just before expiry, no loss yet
  tick(config.rx.t_reassembly - 1);
  EXPECT_EQ(rlc2->get_metrics().rx.num_lost_pdus, 0);

  // Final tick: timer expires, incomplete SN=0 is discarded as lost
  tick(1);
  EXPECT_GE(rlc2->get_metrics().rx.num_lost_pdus, 1);
}

/// When RX_Next_Highest = RX_Next_Reassembly + 1 and the gap in the SDU at RX_Next_Reassembly
/// is closed by a newly received segment, t-Reassembly shall stop.
TEST_P(rlc_um_test, reassembly_timer_stops_when_gap_at_rx_next_reassembly_is_filled)
{
  const uint32_t       sdu_size = 10;
  std::vector<uint8_t> sdu0(sdu_size, 0xab);
  std::vector<uint8_t> sdu1(sdu_size, 0xcd);

  // Receive first segment of SN=0: RX_Next_Highest=1, no gap in SN=0 --> t-Reassembly does not start
  rx_segment_pdu(rlc_si_field::first_segment, 0, 0, {sdu0.data(), sdu_size / 2});

  // Receive middle segment of SN=1: RX_Next_Highest=2 > RX_Next_Reassembly+1=1 --> t-Reassembly starts
  rx_segment_pdu(rlc_si_field::middle_segment, 1, sdu_size / 2, {&sdu1[sdu_size / 2], sdu_size / 2 - 1});

  // Complete SN=0: RX_Next_Reassembly advances to 1; SN=1 still has gap --> timer must not stop
  rx_segment_pdu(rlc_si_field::last_segment, 0, sdu_size / 2, {&sdu0[sdu_size / 2], sdu_size / 2});
  EXPECT_EQ(tester2.sdu_counter, 1); // SN=0 delivered

  // Tick to just before the timer expires
  tick(config.rx.t_reassembly - 1);
  EXPECT_EQ(rlc2->get_metrics().rx.num_lost_pdus, 0);

  // Receive first segment of SN=1: fills the gap --> has_gap becomes false
  // RX_Next_Highest=2 == RX_Next_Reassembly+1=2, no gap --> t-Reassembly must stop
  rx_segment_pdu(rlc_si_field::first_segment, 1, 0, {sdu1.data(), sdu_size / 2});

  // Tick past the original expiry: timer shall not fire since it was stopped
  tick(2);
  EXPECT_EQ(rlc2->get_metrics().rx.num_lost_pdus, 0);
  EXPECT_EQ(tester2.sdu_counter, 1); // only SN=0 delivered; SN=1 still incomplete but not lost
}

TEST_P(rlc_um_test, out_of_order_segments_across_SDUs)
{
  const uint32_t num_sdus = 2;
  const uint32_t sdu_size = 20;

  // Push SDUs into RLC1
  byte_buffer sdu_bufs[num_sdus];
  for (uint32_t i = 0; i < num_sdus; i++) {
    sdu_bufs[i] = test_helpers::create_pdcp_pdu(config.tx.pdcp_sn_len, /* is_srb = */ false, i, sdu_size, i);

    // write SDU into upper end
    rlc1_tx_upper->handle_sdu(sdu_bufs[i].deep_copy().value(), false); // keep local copy for later comparison
  }
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc1_tx_lower->get_buffer_state().pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_EQ(tester1.bsr.pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_EQ(tester1.bsr_count, 1);

  // Read PDUs from RLC1 with grant smaller than SDU size
  const uint32_t    payload_len            = 10;
  const uint32_t    max_num_pdus           = 10;
  uint32_t          num_pdus               = 0;
  byte_buffer_chain pdu_bufs[max_num_pdus] = {
      byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(),
      byte_buffer_chain::create().value(),
  };

  std::vector<uint8_t> pdu_tmp(payload_len);
  while (rlc1_tx_lower->get_buffer_state().pending_bytes > 0 && num_pdus < max_num_pdus) {
    unsigned nwritten = rlc1_tx_lower->pull_pdu(pdu_tmp);
    ue_worker.run_pending_tasks();
    pdu_bufs[num_pdus] =
        byte_buffer_chain::create(byte_buffer_slice::create(span<uint8_t>{pdu_tmp.data(), nwritten}).value()).value();

    if (pdu_bufs[num_pdus].empty()) {
      break;
    }
    // TODO: write PCAP
    num_pdus++;
  }
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(6, num_pdus);
  EXPECT_EQ(rlc1_tx_lower->get_buffer_state().pending_bytes, 0);
  EXPECT_EQ(tester1.bsr.pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_EQ(tester1.bsr_count, 1);

  // Write all PDUs such that the middle section of SN=0 is received after the start section of SN=1
  //                    +------------------- skip 2nd PDU which is the middle section of SN=0
  //                    |      +------------ now feed the middle part of SN=0
  //                    |      |  +--------- and the rest of SN=1
  //                    V      V  V
  const uint32_t order[] = {0, 2, 3, 1, 4, 5};

  // Write PDUs into RLC2 (except 2nd)
  for (uint32_t i = 0; i < num_pdus; i++) {
    byte_buffer pdu;
    for (const byte_buffer_slice& slice : pdu_bufs[order[i]].slices()) {
      EXPECT_TRUE(pdu.append(slice));
    }
    rlc2_rx_lower->handle_pdu(std::move(pdu));
  }
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc2_tx_lower->get_buffer_state().pending_bytes, 0);
  EXPECT_EQ(tester2.bsr.pending_bytes, 0);
  EXPECT_EQ(tester2.bsr_count, 0);

  // Read SDUs from RLC2's upper layer
  EXPECT_EQ(num_sdus, tester2.sdu_counter);
  for (uint32_t i = 0; i < num_sdus; i++) {
    EXPECT_TRUE(tester2.sdu_queue.empty() == false);
    byte_buffer_chain& rx_sdu = tester2.sdu_queue.front();
    EXPECT_EQ(sdu_size, rx_sdu.length());
    EXPECT_TRUE(sdu_bufs[i] == rx_sdu);
    tester2.sdu_queue.pop();
  }

  rlc_metrics rlc2_metrics = rlc2->get_metrics();
  EXPECT_TRUE(rlc2_metrics.rx.num_lost_pdus == 0);

  EXPECT_EQ(0, timers.nof_running_timers());
}

/// Verify that a buffered SDU segment does not keep the lower layer PDU that carried it alive.
/// This test receives a 20-byte SDU in three segments, each as a slice of a lower layer PDU that spans many segments
/// of the byte_buffer pool. While the SDU is incomplete, the pool shall only hold a copy of each SDU segment. The
/// content of the final SDU is checked against the original.
TEST_P(rlc_um_test, rx_sdu_segments_do_not_hold_lower_layer_pdus)
{
  const uint32_t sdu_size = 20;

  // Push SDU into RLC1
  byte_buffer sdu_buf = test_helpers::create_pdcp_pdu(config.tx.pdcp_sn_len, /* is_srb = */ false, 0, sdu_size, 0);
  rlc1_tx_upper->handle_sdu(sdu_buf.deep_copy().value(), false); // keep local copy for later comparison
  pcell_worker.run_pending_tasks();

  // Read PDUs from RLC1 with grant smaller than SDU size
  const uint32_t                    payload_len = 10;
  std::vector<std::vector<uint8_t>> pdu_bufs;
  while (rlc1_tx_lower->get_buffer_state().pending_bytes > 0) {
    std::vector<uint8_t> pdu_tmp(payload_len);
    unsigned             nwritten = rlc1_tx_lower->pull_pdu(pdu_tmp);
    ue_worker.run_pending_tasks();
    ASSERT_GT(nwritten, 0);
    pdu_tmp.resize(nwritten);
    pdu_bufs.push_back(std::move(pdu_tmp));
  }
  ASSERT_EQ(pdu_bufs.size(), 3);

  const size_t pool_size_before = get_byte_buffer_segment_pool_current_size_approx();

  // Write all PDUs except the last one into RLC2, each one as a slice of a large lower layer PDU
  const std::vector<uint8_t> padding(16 * byte_buffer_segment_pool_default_segment_size(), 0xff);
  for (auto pdu_it = pdu_bufs.begin(); pdu_it != std::prev(pdu_bufs.end()); ++pdu_it) {
    byte_buffer lower_layer_pdu = byte_buffer::create(*pdu_it).value();
    ASSERT_TRUE(lower_layer_pdu.append(padding));
    rlc2_rx_lower->handle_pdu(byte_buffer_slice{std::move(lower_layer_pdu), 0, pdu_it->size()});
  }
  EXPECT_EQ(tester2.sdu_counter, 0);

  // Check that the pool only holds a copy of each SDU segment (one pool segment each), not the lower layer PDUs
  EXPECT_EQ(pool_size_before - get_byte_buffer_segment_pool_current_size_approx(), pdu_bufs.size() - 1);

  // Write the last PDU into RLC2; check that the SDU has been assembled correctly
  rlc2_rx_lower->handle_pdu(byte_buffer_slice::create(pdu_bufs.back()).value());
  ASSERT_EQ(tester2.sdu_counter, 1);
  EXPECT_EQ(tester2.sdu_queue.front().length(), sdu_size);
  EXPECT_TRUE(sdu_buf == tester2.sdu_queue.front());
  tester2.sdu_queue.pop();

  // Check that all pool segments are released
  EXPECT_EQ(get_byte_buffer_segment_pool_current_size_approx(), pool_size_before);
}

/// Verify that the number of buffered SDU segments is limited:
///   - Incomplete SDUs may hold up to max_nof_stored_segments segments in total
///   - Further segments of any SDU shall be discarded while the limit is reached
///   - Buffered segments are released when incomplete SDUs are discarded upon expiry of t-Reassembly
TEST_P(rlc_um_test, rx_sdu_segments_beyond_limit_are_discarded)
{
  const uint32_t limit            = rlc_rx_um_entity::max_nof_stored_segments;
  const uint32_t segments_per_sdu = 32; // middle segments of each SDU
  const uint32_t sdu_size         = segments_per_sdu + 2;
  const uint32_t other_sdu_size   = 4;
  ASSERT_EQ(limit % segments_per_sdu, 0);
  const uint32_t n_sdus   = limit / segments_per_sdu;
  const uint32_t other_sn = n_sdus;

  // Receive the middle segments of as many SDUs as needed to reach the limit, one byte per segment
  std::vector<std::vector<uint8_t>> sdus(n_sdus);
  for (uint32_t sn = 0; sn < n_sdus; sn++) {
    sdus[sn] = create_sdu(sn, sdu_size);
    for (uint32_t so = 1; so + 1 < sdu_size; so++) {
      rx_segment_pdu(rlc_si_field::middle_segment, sn, so, {&sdus[sn][so], 1});
    }
  }
  EXPECT_EQ(tester2.sdu_counter, 0);
  EXPECT_EQ(rlc2->get_metrics().rx.num_lost_pdus, 0);

  // Further segments of these SDUs shall be discarded
  rx_segment_pdu(rlc_si_field::first_segment, 0, 0, {&sdus[0][0], 1});
  EXPECT_EQ(rlc2->get_metrics().rx.num_lost_pdus, 1);
  rx_segment_pdu(rlc_si_field::last_segment, 0, sdu_size - 1, {&sdus[0][sdu_size - 1], 1});
  EXPECT_EQ(rlc2->get_metrics().rx.num_lost_pdus, 2);
  EXPECT_EQ(tester2.sdu_counter, 0);

  // Segments of another SDU shall be discarded as well
  std::vector<uint8_t> other_sdu = create_sdu(other_sn, other_sdu_size);
  rx_segment_pdu(rlc_si_field::first_segment, other_sn, 0, {&other_sdu[0], 1});
  EXPECT_EQ(rlc2->get_metrics().rx.num_lost_pdus, 3);
  EXPECT_EQ(tester2.sdu_counter, 0);

  // Let t-Reassembly expire. Incomplete SDUs are discarded and their segments are released.
  tick(config.rx.t_reassembly);
  EXPECT_GT(rlc2->get_metrics().rx.num_lost_pdus, 3);

  // The segments of the other SDU shall be accepted now
  rx_segment_pdu(rlc_si_field::first_segment, other_sn, 0, {&other_sdu[0], 1});
  rx_segment_pdu(rlc_si_field::middle_segment, other_sn, 1, {&other_sdu[1], 2});
  rx_segment_pdu(rlc_si_field::last_segment, other_sn, 3, {&other_sdu[3], 1});
  ASSERT_EQ(tester2.sdu_counter, 1);
  EXPECT_EQ(tester2.sdu_queue.front().length(), other_sdu_size);
  EXPECT_TRUE(tester2.sdu_queue.front() == other_sdu);
  tester2.sdu_queue.pop();
}

TEST_P(rlc_um_test, tx_huge_bursts_report_buffer_state_correctly)
{
  const uint32_t sdu_size = 1500;
  const uint32_t num_sdus = 2 * (MAX_DL_PDU_LENGTH / sdu_size);
  const uint32_t num_pdus = num_sdus;

  // Push many SDUs into RLC1 above MAX_DL_PDU_LENGTH to limit excessive buffer state reports
  for (uint32_t i = 0; i < num_sdus; i++) {
    byte_buffer sdu = test_helpers::create_pdcp_pdu(config.tx.pdcp_sn_len, /* is_srb = */ false, i + 13, sdu_size, i);

    // write SDU into upper end
    rlc1_tx_upper->handle_sdu(std::move(sdu), false);
  }
  pcell_worker.run_pending_tasks();
  // Queried buffer state should be up to date
  rlc_buffer_state bs1 = rlc1_tx_lower->get_buffer_state();
  EXPECT_EQ(bs1.pending_bytes, num_sdus * (sdu_size + 1));
  // Notified buffer state should be up to date
  EXPECT_EQ(tester1.bsr.pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_EQ(tester1.bsr_count, 1);

  // Read all PDUs from RLC1 (so that buffer state is below MAX_DL_PDU_LENGTH)
  const int            payload_len = 1 + sdu_size; // 1 bytes for header + payload
  std::vector<uint8_t> tx_pdu(payload_len);
  for (uint32_t i = 0; i < num_pdus; i++) {
    unsigned nwritten = rlc1_tx_lower->pull_pdu(tx_pdu);
    ue_worker.run_pending_tasks();
    EXPECT_EQ(payload_len, nwritten);

    // Verify transmit notification
    EXPECT_EQ(1, tester1.transmitted_pdcp_sn_list.size());
    EXPECT_EQ(1, tester1.desired_buf_size_list.size());
    EXPECT_EQ(i + 13, tester1.transmitted_pdcp_sn_list.front());
    EXPECT_EQ(config.tx.queue_size_bytes, tester1.desired_buf_size_list.front());
    tester1.transmitted_pdcp_sn_list.pop_front();
    tester1.desired_buf_size_list.pop_front();
  }
  pcell_worker.run_pending_tasks();
  // Queried buffer state should be up to date
  bs1 = rlc1_tx_lower->get_buffer_state();
  EXPECT_EQ(bs1.pending_bytes, 0);
  // No buffer state notifications expected on pull
  EXPECT_EQ(tester1.bsr.pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_EQ(tester1.bsr_count, 1);

  // Push again many SDUs into RLC1 above MAX_DL_PDU_LENGTH; expect one new buffer status report
  for (uint32_t i = 0; i < num_sdus; i++) {
    byte_buffer sdu = test_helpers::create_pdcp_pdu(config.tx.pdcp_sn_len, /* is_srb = */ false, i + 13, sdu_size, i);

    // write SDU into upper end
    rlc1_tx_upper->handle_sdu(std::move(sdu), false);
  }
  pcell_worker.run_pending_tasks();
  // Queried buffer state should be up to date
  bs1 = rlc1_tx_lower->get_buffer_state();
  EXPECT_EQ(bs1.pending_bytes, num_sdus * (sdu_size + 1));
  // Notified buffer state should be up to date
  EXPECT_EQ(tester1.bsr.pending_bytes, num_sdus * (sdu_size + 1));
  EXPECT_EQ(tester1.bsr_count, 2);
}

/// Test reception of full PDUs while no window segments are available. Normal reception of SDUs is expected, because
/// full PDUs are not added to the RX window.
TEST_P(rlc_um_test_no_window_segments, rx_without_segmentation)
{
  const uint32_t num_sdus = 2;
  const uint32_t num_pdus = 2;
  const uint32_t sdu_size = 3;

  // Push SDUs into RLC1.
  byte_buffer sdu_bufs[num_sdus];
  for (uint32_t i = 0; i < num_sdus; i++) {
    sdu_bufs[i] = test_helpers::create_pdcp_pdu(config.tx.pdcp_sn_len, /* is_srb = */ false, i + 13, sdu_size, i);

    // Write SDU into upper end.
    rlc1_tx_upper->handle_sdu(sdu_bufs[i].deep_copy().value(), false); // Keep local copy for later comparison.
  }
  pcell_worker.run_pending_tasks();

  // Read PDUs from RLC1.
  byte_buffer_chain    pdu_bufs[num_pdus] = {byte_buffer_chain::create().value(), byte_buffer_chain::create().value()};
  const int            payload_len        = 1 + sdu_size; // 1 bytes for header + payload.
  std::vector<uint8_t> tx_pdu(payload_len);
  for (uint32_t i = 0; i < num_pdus; i++) {
    unsigned nwritten = rlc1_tx_lower->pull_pdu(tx_pdu);
    ue_worker.run_pending_tasks();
    pdu_bufs[i] =
        byte_buffer_chain::create(byte_buffer_slice::create(span<uint8_t>{tx_pdu.data(), nwritten}).value()).value();
    EXPECT_EQ(payload_len, pdu_bufs[i].length());
    EXPECT_EQ(i, pdu_bufs[i][payload_len - 1]); // Check if last payload item corresponds with index.
  }
  pcell_worker.run_pending_tasks();

  // Write PDUs into RLC2.
  for (uint32_t i = 0; i < num_pdus; i++) {
    byte_buffer pdu;
    for (const byte_buffer_slice& slice : pdu_bufs[i].slices()) {
      EXPECT_TRUE(pdu.append(slice));
    }
    rlc2_rx_lower->handle_pdu(std::move(pdu));
  }
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc2_tx_lower->get_buffer_state().pending_bytes, 0);
  EXPECT_EQ(tester2.bsr.pending_bytes, 0);
  EXPECT_EQ(tester2.bsr_count, 0);

  // Read SDUs from RLC2's upper layer.
  EXPECT_EQ(num_sdus, tester2.sdu_counter);
  for (uint32_t i = 0; i < num_sdus; i++) {
    EXPECT_TRUE(tester2.sdu_queue.empty() == false);
    byte_buffer_chain& rx_sdu = tester2.sdu_queue.front();
    EXPECT_EQ(sdu_size, rx_sdu.length());
    EXPECT_TRUE(sdu_bufs[i] == rx_sdu);
    tester2.sdu_queue.pop();
  }

  // No error or warnings shall be logged.
  EXPECT_EQ(test_spy.get_warning_counter(), 0);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

/// Test reception of segmented PDUs while no window segments are available. No reception of SDUs is expected. The
/// segmented PDUs are dropped because they cannot be added to RX window for later reassembly.
TEST_P(rlc_um_test_no_window_segments, rx_with_segmentation)
{
  const uint32_t num_sdus = 1;
  const uint32_t sdu_size = 100;

  // Push SDUs into RLC1.
  byte_buffer sdu_bufs[num_sdus];
  for (uint32_t i = 0; i < num_sdus; i++) {
    sdu_bufs[i] = test_helpers::create_pdcp_pdu(config.tx.pdcp_sn_len, /* is_srb = */ false, i, sdu_size, i);

    // Write SDU into upper end.
    rlc1_tx_upper->handle_sdu(std::move(sdu_bufs[i]), false);
  }
  pcell_worker.run_pending_tasks();

  // Read PDUs from RLC1 with grant of 25 Bytes each.
  const uint32_t    payload_len            = 25;
  const uint32_t    max_num_pdus           = 10;
  uint32_t          num_pdus               = 0;
  byte_buffer_chain pdu_bufs[max_num_pdus] = {byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value(),
                                              byte_buffer_chain::create().value()};

  std::vector<uint8_t> tx_pdu(payload_len);
  while (rlc1_tx_lower->get_buffer_state().pending_bytes > 0 && num_pdus < max_num_pdus) {
    unsigned nwritten = rlc1_tx_lower->pull_pdu(tx_pdu);
    ue_worker.run_pending_tasks();
    pdu_bufs[num_pdus] =
        byte_buffer_chain::create(byte_buffer_slice::create(span<uint8_t>{tx_pdu.data(), nwritten}).value()).value();
    if (pdu_bufs[num_pdus].empty()) {
      break;
    }
    num_pdus++;
  }
  EXPECT_GT(num_pdus, 0);
  pcell_worker.run_pending_tasks();

  // Write PDUs into RLC2, receive PDUs in order.
  for (uint32_t i = 0; i < num_pdus; i++) {
    byte_buffer pdu;
    for (const byte_buffer_slice& slice : pdu_bufs[i].slices()) {
      EXPECT_TRUE(pdu.append(slice));
    }
    rlc2_rx_lower->handle_pdu(std::move(pdu));
  }
  pcell_worker.run_pending_tasks();
  EXPECT_EQ(rlc2_tx_lower->get_buffer_state().pending_bytes, 0);
  EXPECT_EQ(tester2.bsr.pending_bytes, 0);
  EXPECT_EQ(tester2.bsr_count, 0);

  // No SDUs are expected at RLC2's upper layer.
  ASSERT_EQ(tester2.sdu_counter, 0);

  // Warnings shall be logged.
  EXPECT_EQ(test_spy.get_warning_counter(), 5);
  EXPECT_EQ(test_spy.get_error_counter(), 0);
}

///////////////////////////////////////////////////////////////////////////////
// Finally, instantiate all testcases for each supported SN size
///////////////////////////////////////////////////////////////////////////////

std::string test_param_info_to_string(const ::testing::TestParamInfo<rlc_um_sn_size>& info)
{
  fmt::memory_buffer buffer;
  fmt::format_to(std::back_inserter(buffer), "{}bit", to_number(info.param));
  return fmt::to_string(buffer);
}

INSTANTIATE_TEST_SUITE_P(rlc_um_test_each_sn_size,
                         rlc_um_test,
                         ::testing::Values(rlc_um_sn_size::size6bits, rlc_um_sn_size::size12bits),
                         test_param_info_to_string);

INSTANTIATE_TEST_SUITE_P(rlc_um_test_each_sn_size_no_window_segments,
                         rlc_um_test_no_window_segments,
                         ::testing::Values(rlc_um_sn_size::size6bits, rlc_um_sn_size::size12bits),
                         test_param_info_to_string);

int main(int argc, char** argv)
{
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

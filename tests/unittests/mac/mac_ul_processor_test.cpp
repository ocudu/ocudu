// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "lib/mac/mac_ul/mac_scheduler_ce_info_handler.h"
#include "lib/mac/mac_ul/mac_ul_processor.h"
#include "lib/mac/rnti_manager.h"
#include "mac_ctrl_test_dummies.h"
#include "mac_test_helpers.h"
#include "tests/ocudu_test_requirements.h"
#include "ocudu/scheduler/scheduler_feedback_handler.h"
#include "ocudu/support/async/async_test_utils.h"
#include "ocudu/support/executors/manual_task_worker.h"
#include "ocudu/support/test_utils.h"
#include <gtest/gtest.h>
#include <vector>

using namespace ocudu;
using namespace test_helpers;

class dummy_sched_ce_info_handler : public mac_scheduler_ce_info_handler
{
public:
  std::optional<mac_phr_ce_info>             last_phr_msg;
  std::optional<mac_ta_report_ce_info>       last_ta_report_msg;
  std::optional<mac_cg_confirmation_ce_info> last_cg_conf_msg;
  std::optional<mac_bsr_ce_info>             last_bsr_msg;
  std::optional<mac_ul_scheduling_command>   last_sched_cmd;
  std::optional<mac_ce_scheduling_command>   last_ce_cmd;
  std::optional<du_ue_index_t>               last_crnti_ce;

  /// \brief Forward to scheduler any decoded UL BSRs for a given UE.
  void handle_ul_bsr_indication(const mac_bsr_ce_info& bsr) override { last_bsr_msg = bsr; }

  /// \brief Force the UL grant scheduling for a given UE.
  void handle_ul_sched_command(const mac_ul_scheduling_command& sched_cmd) override { last_sched_cmd = sched_cmd; }

  void handle_dl_mac_ce_indication(const mac_ce_scheduling_command& mac_ce) override { last_ce_cmd = mac_ce; }

  /// Verify a SR indication was added for a given UE.
  bool verify_sched_req_msg(du_ue_index_t ue_index)
  {
    if (last_sched_cmd.has_value()) {
      return last_sched_cmd->ue_index == ue_index;
    }
    return false;
  }

  /// Compare last_bsr_msg with a test message passed to the function.
  void verify_bsr_msg(const mac_bsr_ce_info& bsr)
  {
    EXPECT_EQ(last_bsr_msg->cell_index, bsr.cell_index);
    EXPECT_EQ(last_bsr_msg->ue_index, bsr.ue_index);
    EXPECT_EQ(last_bsr_msg->rnti, bsr.rnti);
    EXPECT_EQ(last_bsr_msg->bsr_fmt, bsr.bsr_fmt);
    EXPECT_EQ(last_bsr_msg->lcg_reports.size(), bsr.lcg_reports.size());
    for (size_t n = 0; n < bsr.lcg_reports.size(); ++n) {
      EXPECT_EQ(last_bsr_msg->lcg_reports[n].lcg_id, bsr.lcg_reports[n].lcg_id);
      EXPECT_EQ(last_bsr_msg->lcg_reports[n].buffer_size, bsr.lcg_reports[n].buffer_size);
    }
    if (bsr.bsr_fmt == bsr_format::SHORT_BSR or bsr.bsr_fmt == bsr_format::SHORT_TRUNC_BSR) {
      EXPECT_EQ(last_bsr_msg->lcg_reports.size(), 1);
    }
  }

  /// \brief Forward to scheduler any decoded UL PHRs for a given UE.
  void handle_ul_phr_indication(const mac_phr_ce_info& phr) override { last_phr_msg = phr; }
  void handle_ul_ta_report_indication(const mac_ta_report_ce_info& ta_report) override
  {
    last_ta_report_msg = ta_report;
  }

  void handle_crnti_ce_indication(du_ue_index_t old_ue_index, du_cell_index_t cell_index) override
  {
    last_crnti_ce = old_ue_index;
  }

  void handle_cg_confirmation_indication(const mac_cg_confirmation_ce_info& cg_conf) override
  {
    last_cg_conf_msg = cg_conf;
  }

  std::optional<rnti_t> handle_msga_ccch_sdu(du_cell_index_t        cell_index,
                                             rnti_t                 ra_rnti,
                                             uint8_t                rapid,
                                             slot_point             sl_rx,
                                             const ue_con_res_id_t& con_res_id) override
  {
    return std::nullopt;
  }

  /// Compare verify_phr_msg with a test message passed to the function.
  // TODO: Handle verification of Multiple Entry PHR.
  void verify_phr_msg(const mac_phr_ce_info& phr_info)
  {
    EXPECT_EQ(last_phr_msg->cell_index, phr_info.cell_index);
    EXPECT_EQ(last_phr_msg->ue_index, phr_info.ue_index);
    EXPECT_EQ(last_phr_msg->rnti, phr_info.rnti);
    EXPECT_EQ(last_phr_msg->phr.get_se_phr().ph, phr_info.phr.get_se_phr().ph);
    EXPECT_EQ(last_phr_msg->phr.get_se_phr().p_cmax, phr_info.phr.get_se_phr().p_cmax);
    EXPECT_EQ(last_phr_msg->phr.get_se_phr().serv_cell_id, phr_info.phr.get_se_phr().serv_cell_id);
    EXPECT_EQ(last_phr_msg->phr.get_se_phr().ph_type, phr_info.phr.get_se_phr().ph_type);
  }
};

// Helper struct that creates a MAC UL to test the correct processing of RX indication messages.
struct test_bench {
  static constexpr unsigned DEFAULT_ACTIVITY_TIMEOUT = 100;

  test_bench(du_cell_index_t cell_idx_) : cell_idx(cell_idx_)
  {
    rx_msg_sbsr.cell_index = cell_idx;
    rx_msg_sbsr.sl_rx      = slot_point(0, 1);

    logger.set_level(ocudulog::basic_levels::debug);
    ocudulog::init();
  }

  test_bench(rnti_t rnti, du_ue_index_t du_ue_idx, du_cell_index_t cell_idx_) : test_bench(cell_idx_)
  {
    add_ue(rnti, du_ue_idx);
  }

  // Allocate new TC-RNTI.
  rnti_t allocate_tc_rnti() { return rnti_mng.allocate(); }

  // Add a UE to the RNTI table and UE context repository.
  void add_ue(rnti_t rnti, du_ue_index_t du_ue_idx, std::optional<unsigned> cfra_preamble_index = std::nullopt)
  {
    ocudu_assert(not rnti_mng.has_rnti(rnti), "rnti={} already exists", rnti);
    ocudu_assert(not test_ues.contains(du_ue_idx), "ueId={} already exists", rnti);
    rnti_mng.add_ue(rnti, du_ue_idx);
    test_ues.emplace(du_ue_idx);
    test_ues[du_ue_idx].rnti     = rnti;
    test_ues[du_ue_idx].ue_index = du_ue_idx;
    test_ues[du_ue_idx].add_bearer(LCID_SRB1);
    mac_ue_create_request req  = test_ues[du_ue_idx].make_ue_create_request();
    req.cfra_preamble_index    = cfra_preamble_index;
    async_task<bool>         t = mac_ul.add_ue(req);
    lazy_task_launcher<bool> launcher(t);
    ocudu_assert(t.ready(), "UE addition should have completed");
  }

  // Add a PDU to the list of PDUs that will be included in the RX indication message.
  void enqueue_pdu(rnti_t rnti, byte_buffer& pdu_payload)
  {
    // Create PDU content.
    mac_rx_pdu pdu{.rnti = rnti, .harq_id = 0};
    ASSERT_TRUE(pdu.pdu.append(pdu_payload));

    // Add PDU to the list in the RX indication message.
    rx_msg_sbsr.pdus.push_back(pdu);
  }

  // Send a RX indication message to the MAC UL and call the manual task executor.
  void send_rx_indication_msg(rnti_t rnti, byte_buffer& pdu_payload)
  {
    // Add PDU to the list of PDUs to be included in the RX indication message.
    enqueue_pdu(rnti, pdu_payload);

    // Send RX data indication to MAC UL.
    send_rx_indication_msg(rx_msg_sbsr);
  }

  void send_rx_indication_msg(mac_rx_data_indication rx_ind)
  {
    // Send RX data indication to MAC UL.
    mac_ul.handle_rx_data_indication(rx_ind);

    // Call task executor manually.
    while (task_exec.has_pending_tasks()) {
      task_exec.try_run_next();
    }
  }

  // Call the dummy scheduler to compare the SR indication with a benchmark message.
  bool verify_sched_req_notification(du_ue_index_t ue_index) { return sched_ce_handler.verify_sched_req_msg(ue_index); }

  // Call the dummy scheduler to compare the BSR indication with a benchmark message.
  void verify_sched_bsr_notification(const mac_bsr_ce_info& bsr) { sched_ce_handler.verify_bsr_msg(bsr); }

  // Call the dummy scheduler to compare the PHR indication with a benchmark message.
  void verify_sched_phr_notification(const mac_phr_ce_info& phr) { sched_ce_handler.verify_phr_msg(phr); }

  // Call the dummy DU notifier to compare the UL CCCH indication with a benchmark message.
  bool verify_du_ul_ccch_msg(const ul_ccch_indication_message& test_msg)
  {
    return du_mng_notifier.verify_ul_ccch_msg(test_msg);
  }

  // Call the dummy DU notifier to ensure no UL CCCH indication was forwarded.
  bool verify_no_ul_ccch_msg() { return du_mng_notifier.verify_no_ul_ccch_msg(); }

  // Last C-RNTI CE and CFRA access indications forwarded to the DU.
  std::optional<ul_crnti_ce_indication_message>&    last_crnti_ce_ind() { return du_mng_notifier.last_crnti_ce_ind; }
  std::optional<ul_cfra_access_indication_message>& last_cfra_access_ind()
  {
    return du_mng_notifier.last_cfra_access_ind;
  }

  // Last UL CCCH indication forwarded to the DU, including any decoded MAC CEs deferred until UE creation.
  const std::optional<ul_ccch_indication_message>& last_ul_ccch_msg() const { return du_mng_notifier.last_ccch_ind; }

  // Hand decoded Msg3 MAC CEs back to MAC once the UE has been created.
  bool flush_msg3_ces(du_ue_index_t ue_index, du_cell_index_t cell_index, slot_point slot_rx, msg3_mac_ce_list mac_ces)
  {
    const bool ret = mac_ul.flush_ul_ccch_msg(ue_index, cell_index, slot_rx, byte_buffer{}, std::move(mac_ces));
    while (task_exec.has_pending_tasks()) {
      task_exec.try_run_next();
    }
    return ret;
  }

  const slotted_array<mac_test_ue, MAX_NOF_DU_UES, false>& get_test_ues() const { return test_ues; }

  void run_slot()
  {
    logger.set_level(ocudulog::basic_levels::debug);
    task_exec.run_pending_tasks();
  }

  bool verify_no_bsr_notification() const { return not sched_ce_handler.last_bsr_msg.has_value(); }

  bool verify_no_bsr_notification(rnti_t rnti) const
  {
    return verify_no_bsr_notification() or sched_ce_handler.last_bsr_msg->rnti != rnti;
  }

  bool verify_no_sr_notification() const { return not sched_ce_handler.last_sched_cmd.has_value(); }
  bool verify_no_sr_notification(rnti_t rnti) const
  {
    return verify_no_sr_notification() or sched_ce_handler.last_sched_cmd->rnti != rnti;
  }

  const dummy_sched_ce_info_handler& sched_ce_notifier() { return sched_ce_handler; }

private:
  ocudulog::basic_logger&     logger = ocudulog::fetch_basic_logger("MAC", true);
  manual_task_worker          task_exec{128};
  dummy_ue_executor_mapper    ul_exec_mapper{task_exec};
  dummy_mac_event_indicator   du_mng_notifier;
  rnti_manager                rnti_mng;
  dummy_sched_ce_info_handler sched_ce_handler;
  null_mac_pcap               pcap;
  timer_manager               timers;
  mac_ul_config               cfg{task_exec, ul_exec_mapper, du_mng_notifier, sched_ce_handler, rnti_mng, pcap, timers};
  // This is the RNTI of the UE that appears in the mac_rx_pdu created by send_rx_indication_msg()
  du_cell_index_t        cell_idx;
  mac_ul_processor       mac_ul{cfg};
  mac_rx_data_indication rx_msg_sbsr;

  slotted_array<mac_test_ue, MAX_NOF_DU_UES, false> test_ues;
};

mac_rx_data_indication create_rx_data_indication(du_cell_index_t cell_idx, rnti_t rnti, byte_buffer pdu_payload)
{
  mac_rx_data_indication rx_ind{slot_point{subcarrier_spacing::kHz15, 0}, cell_idx, {}};
  rx_ind.pdus.push_back(mac_rx_pdu{.rnti = rnti, .harq_id = 0});
  rx_ind.pdus.back().pdu = std::move(pdu_payload);
  return rx_ind;
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Test UL MAC processing of RX indication message with MAC PDU for UL CCCH 48 bits.
TEST(mac_ul_processor, decode_ul_ccch_48bit)
{
  // Define UE and create test_bench.
  du_cell_index_t cell_idx = to_du_cell_index(0U);
  test_bench      t_bench(cell_idx);
  rnti_t          tc_rnti = t_bench.allocate_tc_rnti();

  // Create PDU content.
  // R/LCID MAC subheader | MAC SDU (UL CCCH 48 bits)
  // { 0x34  | 0x1e, 0x4f, 0xc0, 0x04, 0xa6, 0x06}  (Random 6B sequence)
  byte_buffer payload = byte_buffer::create({0x34, 0x1e, 0x4f, 0xc0, 0x04, 0xa6, 0x06}).value();

  // Send RX data indication to MAC UL.
  t_bench.send_rx_indication_msg(tc_rnti, payload);

  // Create UL CCCH indication msg to verify MAC processing of PDU.
  struct ul_ccch_indication_message ul_ccch_msg{};
  ul_ccch_msg.cell_index = cell_idx;
  ul_ccch_msg.slot_rx    = slot_point{0, 1};
  ul_ccch_msg.tc_rnti    = tc_rnti;
  // Remove R/R/LCID header (0x34) from PDU
  ASSERT_TRUE(ul_ccch_msg.subpdu.append({0x1e, 0x4f, 0xc0, 0x04, 0xa6, 0x06}));

  // Test if notification sent to DU manager has been received and it is correct.
  ASSERT_TRUE(t_bench.verify_du_ul_ccch_msg(ul_ccch_msg));
}

// Test UL MAC processing of RX indication message with MAC PDU for UL CCCH 64 bits.
TEST(mac_ul_processor, decode_ul_ccch_64bit)
{
  // Define UE and create test_bench.
  du_cell_index_t cell_idx = to_du_cell_index(0U);
  test_bench      t_bench(cell_idx);
  rnti_t          tc_rnti = t_bench.allocate_tc_rnti();

  // Create PDU content.
  // R/LCID MAC subheader | MAC SDU (UL CCCH 64 bits)
  // { 0x00  | 0x1e, 0x4f, 0xc0, 0x04, 0xa6, 0x06, 0x13, 0x54}  (Random 8B sequence)
  byte_buffer payload = byte_buffer::create({0x00, 0x1e, 0x4f, 0xc0, 0x04, 0xa6, 0x06, 0x13, 0x54}).value();

  // Send RX data indication to MAC UL.
  t_bench.send_rx_indication_msg(tc_rnti, payload);

  // Create UL CCCH indication msg to verify MAC processing of PDU.
  struct ul_ccch_indication_message ul_ccch_msg{};
  ul_ccch_msg.cell_index = cell_idx;
  ul_ccch_msg.slot_rx    = slot_point{0, 1};
  ul_ccch_msg.tc_rnti    = tc_rnti;
  // Remove R/R/LCID header (0x00) from PDU
  ASSERT_TRUE(ul_ccch_msg.subpdu.append({0x1e, 0x4f, 0xc0, 0x04, 0xa6, 0x06, 0x13, 0x54}));

  // Test if notification sent to DU manager has been received and it is correct.
  ASSERT_TRUE(t_bench.verify_du_ul_ccch_msg(ul_ccch_msg));
}

// Test UL MAC processing of RX indication message with MAC PDU for MAC CE Short BSR.
TEST(mac_ul_processor, decode_short_bsr)
{
  // Define UE and create test_bench.
  rnti_t          ue1_rnti = to_rnti(0x4601);
  du_ue_index_t   ue1_idx  = to_du_ue_index(1U);
  du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench      t_bench(ue1_rnti, ue1_idx, cell_idx);

  // Create PDU content.
  // R/LCID MAC subheader | MAC CE Short BSR
  // { 0x3d | 0x59}
  byte_buffer pdu = byte_buffer::create({0x3d, 0x59}).value();

  // Send RX data indication to MAC UL
  t_bench.send_rx_indication_msg(ue1_rnti, pdu);

  // Create UL BSR indication  message to compare with one passed to the scheduler.
  mac_bsr_ce_info bsr;
  bsr.cell_index  = cell_idx;
  bsr.ue_index    = ue1_idx;
  bsr.rnti        = ue1_rnti;
  bsr.bsr_fmt     = bsr_format::SHORT_BSR;
  bsr.lcg_reports = {lcg_bsr_report{.lcg_id = uint_to_lcg_id(2U), .buffer_size = 25}};

  // Test if notification sent to Scheduler has been received and it is correct.
  ASSERT_NO_FATAL_FAILURE(t_bench.verify_sched_bsr_notification(bsr));
}

TEST(mac_ul_processor, when_sdu_is_empty_then_it_is_discarded_and_the_rest_of_the_pdu_is_processed)
{
  // Define UE and create test_bench.
  rnti_t          ue1_rnti = to_rnti(0x4601);
  du_ue_index_t   ue1_idx  = to_du_ue_index(1U);
  du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench      t_bench(ue1_rnti, ue1_idx, cell_idx);

  // Create PDU content. An empty SDU precedes the Short BSR, so that the BSR shows the rest of the PDU is processed,
  // and another one ends the PDU, where its payload would start past the end of the PDU. R/F/LCID/L MAC subheader of an
  // empty SRB1 SDU | R/LCID MAC subheader | MAC CE Short BSR | R/F/LCID/L MAC subheader of an empty SRB1 SDU { 0x01,
  // 0x00 | 0x3d | 0x59 | 0x01, 0x00 }
  byte_buffer pdu = byte_buffer::create({0x01, 0x00, 0x3d, 0x59, 0x01, 0x00}).value();

  // Send RX data indication to MAC UL
  t_bench.send_rx_indication_msg(ue1_rnti, pdu);

  // The empty SDUs are not forwarded to RLC.
  ASSERT_EQ(t_bench.get_test_ues()[ue1_idx].bearers[LCID_SRB1].ul_notifier.nof_sdus, 0U);

  // The Short BSR is still processed.
  mac_bsr_ce_info bsr;
  bsr.cell_index  = cell_idx;
  bsr.ue_index    = ue1_idx;
  bsr.rnti        = ue1_rnti;
  bsr.bsr_fmt     = bsr_format::SHORT_BSR;
  bsr.lcg_reports = {lcg_bsr_report{.lcg_id = uint_to_lcg_id(2U), .buffer_size = 25}};
  ASSERT_NO_FATAL_FAILURE(t_bench.verify_sched_bsr_notification(bsr));
}

// Test UL MAC processing of RX indication message with MAC PDU for MAC CE Short Truncated BSR.
TEST(mac_ul_processor, decode_short_trunc_bsr)
{
  // Define UE and create test_bench.
  rnti_t          ue1_rnti = to_rnti(0x4601);
  du_ue_index_t   ue1_idx  = to_du_ue_index(1U);
  du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench      t_bench(ue1_rnti, ue1_idx, cell_idx);

  // Create PDU content.
  // R/LCID MAC subheader | MAC CE Short Truncated BSR
  // { 0x3b | 0xae}
  byte_buffer pdu = byte_buffer::create({0x3b, 0xae}).value();

  // Send RX data indication to MAC UL
  t_bench.send_rx_indication_msg(ue1_rnti, pdu);

  // Create UL BSR indication  message to compare with one passed to the scheduler.
  mac_bsr_ce_info bsr;
  bsr.cell_index  = cell_idx;
  bsr.ue_index    = ue1_idx;
  bsr.rnti        = ue1_rnti;
  bsr.bsr_fmt     = bsr_format::SHORT_TRUNC_BSR;
  bsr.lcg_reports = {lcg_bsr_report{.lcg_id = uint_to_lcg_id(5U), .buffer_size = 14}};

  // Test if notification sent to Scheduler has been received and it is correct.
  ASSERT_NO_FATAL_FAILURE(t_bench.verify_sched_bsr_notification(bsr));
}

// Test UL MAC processing of RX indication message with MAC PDU for MAC CE Long BSR.
TEST(mac_ul_processor, decode_long_bsr)
{
  // Define UE and create test_bench.
  rnti_t          ue1_rnti = to_rnti(0x4601);
  du_ue_index_t   ue1_idx  = to_du_ue_index(1U);
  du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench      t_bench(ue1_rnti, ue1_idx, cell_idx);

  // Create PDU content.
  // R/F/LCID/L MAC subheader | MAC CE Short BSR
  // { 0x3e, 0x03 | 0x81, 0xd9, 0xab }
  byte_buffer pdu = byte_buffer::create({0x3e, 0x03, 0x81, 0xd9, 0xab}).value();

  // Send RX data indication to MAC UL.
  t_bench.send_rx_indication_msg(ue1_rnti, pdu);

  // Create UL BSR indication message to compare with one passed to the scheduler.
  mac_bsr_ce_info bsr;
  bsr.cell_index  = cell_idx;
  bsr.ue_index    = ue1_idx;
  bsr.rnti        = ue1_rnti;
  bsr.bsr_fmt     = bsr_format::LONG_BSR;
  bsr.lcg_reports = {lcg_bsr_report{.lcg_id = uint_to_lcg_id(0U), .buffer_size = 217},
                     lcg_bsr_report{.lcg_id = uint_to_lcg_id(7U), .buffer_size = 171}};
  ASSERT_NO_FATAL_FAILURE(t_bench.verify_sched_bsr_notification(bsr));
}

// Test UL MAC processing of RX indication message with MAC PDU and invalid MAC CE Long BSR.
TEST(mac_ul_processor, decode_invalid_long_bsr)
{
  // Define UE and create test_bench.
  rnti_t          ue1_rnti = to_rnti(0x4601);
  du_ue_index_t   ue1_idx  = to_du_ue_index(1U);
  du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench      t_bench(ue1_rnti, ue1_idx, cell_idx);

  // Create PDU content.
  // R/F/LCID/L MAC subheader | MAC CE Long BSR
  // { 0x3e, 0x03 | 0x81, 0xd9, 0xab }
  byte_buffer pdu = byte_buffer::create({0x3e, 0x02, 0x1, 0xff}).value();

  // Send RX data indication to MAC UL.
  t_bench.send_rx_indication_msg(ue1_rnti, pdu);

  // Create UL BSR indication message to compare with one passed to the scheduler.
  mac_bsr_ce_info bsr;
  bsr.cell_index  = cell_idx;
  bsr.ue_index    = ue1_idx;
  bsr.rnti        = ue1_rnti;
  bsr.bsr_fmt     = bsr_format::LONG_BSR;
  bsr.lcg_reports = {lcg_bsr_report{.lcg_id = uint_to_lcg_id(0U), .buffer_size = 255}};
  ASSERT_TRUE(t_bench.verify_no_bsr_notification(ue1_rnti));
}

// Test UL MAC processing of RX indication message with MAC PDU for MAC CE C-RNTI.
TEST(mac_ul_processor, decode_crnti_ce)
{
  // Define UE and create test_bench.
  du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench      t_bench(cell_idx);
  // Add a UE. This RNTI (0x4601) is the one carried by the MAC CE C-RNTI and should be used in the sr_ind{} below.
  t_bench.add_ue(to_rnti(0x4601), to_du_ue_index(1U));
  // Add a TC-RNTI, which will be used to send the C-RNTI CE in Msg3.
  rnti_t tc_rnti = t_bench.allocate_tc_rnti();

  // Create PDU content.
  // R/LCID MAC subheader | MAC CE C-RNTI
  // { 0x3a | 0x46, 0x01 }
  byte_buffer pdu = byte_buffer::create({0x3a, 0x46, 0x01}).value();

  // Send RX data indication to MAC UL.
  t_bench.send_rx_indication_msg(tc_rnti, pdu);

  // Test that C-RNTI CE was notified to the scheduler.
  ASSERT_EQ(t_bench.sched_ce_notifier().last_crnti_ce, to_du_ue_index(1U));

  // Test if notification sent to Scheduler has been received and it is correct.
  ASSERT_TRUE(t_bench.verify_sched_req_notification(to_du_ue_index(1)));
}

TEST(mac_ul_processor, when_cfra_ue_sends_its_first_pdu_then_its_access_is_notified_once)
{
  const rnti_t          ue_rnti  = to_rnti(0x4601);
  const du_ue_index_t   ue_idx   = to_du_ue_index(1U);
  const du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench            t_bench(cell_idx);
  t_bench.add_ue(ue_rnti, ue_idx, 63);

  // R/LCID MAC subheader | MAC CE Short BSR.
  t_bench.send_rx_indication_msg(
      create_rx_data_indication(cell_idx, ue_rnti, byte_buffer::create({0x3d, 0x59}).value()));
  ASSERT_TRUE(t_bench.last_cfra_access_ind().has_value());
  ASSERT_EQ(t_bench.last_cfra_access_ind()->ue_index, ue_idx);
  ASSERT_EQ(t_bench.last_cfra_access_ind()->cell_index, cell_idx);

  t_bench.last_cfra_access_ind().reset();
  t_bench.send_rx_indication_msg(
      create_rx_data_indication(cell_idx, ue_rnti, byte_buffer::create({0x3d, 0x59}).value()));
  ASSERT_FALSE(t_bench.last_cfra_access_ind().has_value());
}

TEST(mac_ul_processor, when_first_pdu_of_cfra_ue_has_an_unknown_lcid_then_its_access_is_notified)
{
  const rnti_t          ue_rnti  = to_rnti(0x4601);
  const du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench            t_bench(cell_idx);
  t_bench.add_ue(ue_rnti, to_du_ue_index(1U), 63);

  // R/F/LCID/L MAC subheader for LCID 4, which the UE does not have | 2-byte SDU.
  t_bench.send_rx_indication_msg(
      create_rx_data_indication(cell_idx, ue_rnti, byte_buffer::create({0x04, 0x02, 0xaa, 0xbb}).value()));
  ASSERT_TRUE(t_bench.last_cfra_access_ind().has_value());
}

TEST(mac_ul_processor, when_ue_without_cfra_sends_a_pdu_then_no_cfra_access_is_notified)
{
  const rnti_t          ue_rnti  = to_rnti(0x4601);
  const du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench            t_bench(ue_rnti, to_du_ue_index(1U), cell_idx);

  // R/LCID MAC subheader | MAC CE Short BSR.
  t_bench.send_rx_indication_msg(
      create_rx_data_indication(cell_idx, ue_rnti, byte_buffer::create({0x3d, 0x59}).value()));
  ASSERT_FALSE(t_bench.last_cfra_access_ind().has_value());
}

TEST(mac_ul_processor, when_cfra_ue_sends_a_crnti_ce_then_no_cfra_access_is_notified)
{
  const rnti_t          ue_rnti  = to_rnti(0x4601);
  const du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench            t_bench(cell_idx);
  t_bench.add_ue(ue_rnti, to_du_ue_index(1U), 63);
  const rnti_t tc_rnti = t_bench.allocate_tc_rnti();

  // R/LCID MAC subheader | MAC CE C-RNTI.
  t_bench.send_rx_indication_msg(
      create_rx_data_indication(cell_idx, tc_rnti, byte_buffer::create({0x3a, 0x46, 0x01}).value()));
  ASSERT_TRUE(t_bench.last_crnti_ce_ind().has_value());
  ASSERT_FALSE(t_bench.last_cfra_access_ind().has_value());

  // R/LCID MAC subheader | MAC CE Short BSR.
  t_bench.send_rx_indication_msg(
      create_rx_data_indication(cell_idx, ue_rnti, byte_buffer::create({0x3d, 0x59}).value()));
  ASSERT_FALSE(t_bench.last_cfra_access_ind().has_value());
}

TEST(mac_ul_processor, when_crnti_ce_pdu_of_cfra_ue_has_an_unknown_lcid_then_its_access_is_notified_once)
{
  const rnti_t          ue_rnti  = to_rnti(0x4601);
  const du_ue_index_t   ue_idx   = to_du_ue_index(1U);
  const du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench            t_bench(cell_idx);
  t_bench.add_ue(ue_rnti, ue_idx, 63);
  const rnti_t tc_rnti = t_bench.allocate_tc_rnti();

  // R/LCID MAC subheader | MAC CE C-RNTI | R/F/LCID/L MAC subheader for LCID 4, which the UE does not have | SDU.
  t_bench.send_rx_indication_msg(create_rx_data_indication(
      cell_idx, tc_rnti, byte_buffer::create({0x3a, 0x46, 0x01, 0x04, 0x02, 0xaa, 0xbb}).value()));
  ASSERT_TRUE(t_bench.last_crnti_ce_ind().has_value());
  ASSERT_EQ(t_bench.last_crnti_ce_ind()->ue_index, ue_idx);
  ASSERT_EQ(t_bench.last_crnti_ce_ind()->cell_index, cell_idx);
  ASSERT_FALSE(t_bench.last_cfra_access_ind().has_value());

  // R/LCID MAC subheader | MAC CE Short BSR.
  t_bench.send_rx_indication_msg(
      create_rx_data_indication(cell_idx, ue_rnti, byte_buffer::create({0x3d, 0x59}).value()));
  ASSERT_FALSE(t_bench.last_cfra_access_ind().has_value());
}

TEST(mac_ul_processor, when_crnti_ce_pdu_is_discarded_then_contention_resolution_is_still_completed)
{
  const du_ue_index_t   ue_idx   = to_du_ue_index(1U);
  const du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench            t_bench(to_rnti(0x4601), ue_idx, cell_idx);
  const rnti_t          tc_rnti = t_bench.allocate_tc_rnti();

  // R/LCID MAC subheader | MAC CE C-RNTI | R/F/LCID/L MAC subheader for LCID 4, which the UE does not have | SDU |
  // R/LCID MAC subheader | MAC CE Short BSR with a positive buffer size, which is never handled.
  t_bench.send_rx_indication_msg(create_rx_data_indication(
      cell_idx, tc_rnti, byte_buffer::create({0x3a, 0x46, 0x01, 0x04, 0x02, 0xaa, 0xbb, 0x3d, 0x59}).value()));
  ASSERT_TRUE(t_bench.last_crnti_ce_ind().has_value());
  ASSERT_EQ(t_bench.sched_ce_notifier().last_crnti_ce, ue_idx);
  ASSERT_TRUE(t_bench.verify_no_bsr_notification());
  ASSERT_TRUE(t_bench.verify_sched_req_notification(ue_idx));
}

// Test UL MAC processing of RX indication message with MAC PDU for multiple subPDUs (MAC CE C-RNTI, MAC CE Short BSR).
// The BSR should be directed at the old C-RNTI rather than the TC-RNTI.
TEST(mac_ul_processor, decode_crnti_ce_and_sbsr)
{
  // Define UE and create test_bench.
  du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench      t_bench(to_rnti(0x4601), to_du_ue_index(0U), cell_idx);
  // Allocate TC-RNTI which will be used to transfer MAC CE C-RNTI and MAC CE Short BSR.
  rnti_t tc_rnti = t_bench.allocate_tc_rnti();

  // Create PDU content.
  byte_buffer payload;
  // > Create MAC CE C-RNTI subPDU.
  // R/LCID MAC subheader | MAC CE C-RNTI
  // { 0x3a | 0x46, 0x01 }
  ASSERT_TRUE(payload.append(byte_buffer::create({0x3a, 0x46, 0x01}).value()));
  // > Create MAC CE Short BSR subPDU.
  // R/LCID MAC subheader | MAC CE Short BSR
  // { 0x3d | 0x59}
  ASSERT_TRUE(payload.append(byte_buffer::create({0x3d, 0x59}).value()));
  // Send RX data indication to MAC UL
  t_bench.send_rx_indication_msg(create_rx_data_indication(cell_idx, tc_rnti, std::move(payload)));

  // Given that a BSR was included in the Msg3, there is no need to schedule a SR notification to complete the RA
  // procedure.
  ASSERT_TRUE(t_bench.verify_no_sr_notification());

  // Create UL BSR indication message to compare with one passed to the scheduler.
  // Note: The C-RNTI should correspond to the old C-RNTI.
  mac_bsr_ce_info bsr;
  bsr.cell_index  = cell_idx;
  bsr.ue_index    = to_du_ue_index(0);
  bsr.rnti        = to_rnti(0x4601);
  bsr.bsr_fmt     = bsr_format::SHORT_BSR;
  bsr.lcg_reports = {lcg_bsr_report{.lcg_id = uint_to_lcg_id(2U), .buffer_size = 25}};
  ASSERT_NO_FATAL_FAILURE(t_bench.verify_sched_bsr_notification(bsr));
  ASSERT_TRUE(t_bench.verify_no_bsr_notification(tc_rnti));
}

// Test UL MAC processing of RX indication message with MAC PDU for multiple subPDUs (MAC CE C-RNTI, MAC CE Short BSR),
// when old C-RNTI does not exist.
TEST(mac_ul_processor, handle_crnti_ce_with_inexistent_old_crnti)
{
  // Define UE and create test_bench.
  du_cell_index_t cell_idx = to_du_cell_index(0U);
  test_bench      t_bench(cell_idx);
  rnti_t          tc_rnti = t_bench.allocate_tc_rnti();

  // Create PDU content.
  byte_buffer payload;
  // > Create subPDU content.
  // R/LCID MAC subheader | MAC CE C-RNTI
  // { 0x3a | 0x46, 0x01 }
  byte_buffer ce_crnti = byte_buffer::create({0x3a, 0x46, 0x01}).value();
  ASSERT_TRUE(payload.append(ce_crnti));
  // > Create subPDU content.
  // R/LCID MAC subheader | MAC CE Short BSR
  // { 0x3d | 0x59}
  byte_buffer sbsr = byte_buffer::create({0x3d, 0x59}).value();
  ASSERT_TRUE(payload.append(sbsr));

  // Send RX data indication to MAC UL
  t_bench.send_rx_indication_msg(create_rx_data_indication(cell_idx, tc_rnti, std::move(payload)));

  // Ensure Scheduler did not get notified of any BSR.
  ASSERT_TRUE(t_bench.verify_no_bsr_notification());
  ASSERT_TRUE(t_bench.verify_no_bsr_notification());
  ASSERT_TRUE(t_bench.verify_no_sr_notification());
}

// Test UL MAC processing of RX indication message with MAC PDU for MAC CE Single Entry PHR.
TEST(mac_ul_processor, verify_single_entry_phr)
{
  // Define UE and create test_bench.
  const rnti_t          ue1_rnti = to_rnti(0x4601);
  const du_ue_index_t   ue1_idx  = to_du_ue_index(1U);
  const du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench            t_bench(ue1_rnti, ue1_idx, cell_idx);

  // Create PDU content.
  // MAC subPDU with:
  // - 8-bit R/LCID MAC subheader.
  // - MAC CE with Single Entry PHR.
  //
  // |   |   |   |   |   |   |   |   |
  // | R | R |         LCID          |  Octet 1
  // | R | R |          PH           |  Octet 2
  // | R | R |        P_CMAX         |  Octet 3

  // R/LCID MAC subheader = R|R|LCID = 0x39 or LCID=57
  // MAC CE SE PHR = {0x27, 0x2f}
  byte_buffer pdu = byte_buffer::create({0x39, 0x27, 0x2f}).value();

  // Send RX data indication to MAC UL
  t_bench.send_rx_indication_msg(ue1_rnti, pdu);

  // Create UL PHR indication message to compare with one passed to the scheduler.
  mac_phr_ce_info phr_ind{};
  phr_ind.cell_index = cell_idx;
  phr_ind.ue_index   = ue1_idx;
  phr_ind.rnti       = ue1_rnti;
  phr_ind.phr.set_se_phr({.serv_cell_id = SERVING_PCELL_IDX,
                          .ph_type      = ocudu::ph_field_type_t::type1,
                          .ph           = ph_db_range(6, 7),
                          .p_cmax       = p_cmax_dbm_range(17, 18)});

  // Test if notification sent to Scheduler has been received and it is correct.
  ASSERT_NO_FATAL_FAILURE(t_bench.verify_sched_phr_notification(phr_ind));
}

TEST(mac_ul_processor, verify_timing_advance_report)
{
  OCUDU_TEST_REQUIREMENTS("DU-NTN-TIM-2");

  // Define UE and create test_bench.
  const rnti_t          ue1_rnti = to_rnti(0x4601);
  const du_ue_index_t   ue1_idx  = to_du_ue_index(1U);
  const du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench            t_bench(ue1_rnti, ue1_idx, cell_idx);

  // Create PDU content.
  // MAC subPDU with:
  // - 8-bit R/LCID MAC subheader, LCID=44.
  // - MAC CE with the Timing Advance Report: 2 reserved bits and a 14-bit field of 15kHz slots.
  //
  // R/LCID MAC subheader = R|R|LCID = 0x2c
  // MAC CE TA report = {0x00, 0x07}  ->  7 slots, i.e. 7ms
  byte_buffer pdu = byte_buffer::create({0x2c, 0x00, 0x07}).value();

  // Send RX data indication to MAC UL
  t_bench.send_rx_indication_msg(ue1_rnti, pdu);

  // Test if the notification sent to the scheduler has been received and it is correct.
  const std::optional<mac_ta_report_ce_info>& ta_report = t_bench.sched_ce_notifier().last_ta_report_msg;
  ASSERT_TRUE(ta_report.has_value());
  ASSERT_EQ(cell_idx, ta_report->cell_index);
  ASSERT_EQ(ue1_idx, ta_report->ue_index);
  ASSERT_EQ(ue1_rnti, ta_report->rnti);
  ASSERT_EQ(std::chrono::microseconds{7000}, ta_report->ul_ta);
}

TEST(mac_ul_processor, verify_cg_confirmation)
{
  // Define UE and create test_bench.
  const rnti_t          ue1_rnti = to_rnti(0x4601);
  const du_ue_index_t   ue1_idx  = to_du_ue_index(1U);
  const du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench            t_bench(ue1_rnti, ue1_idx, cell_idx);

  // Create PDU content.
  // MAC subPDU with:
  // - 8-bit R/LCID MAC subheader, LCID=55.
  // - Configured Grant Confirmation MAC CE, which has zero size.
  //
  // R/LCID MAC subheader = R|R|LCID = 0x37
  byte_buffer pdu = byte_buffer::create({0x37}).value();

  // Send RX data indication to MAC UL
  t_bench.send_rx_indication_msg(ue1_rnti, pdu);

  // Test if the notification sent to the scheduler has been received and it is correct.
  const std::optional<mac_cg_confirmation_ce_info>& cg_conf = t_bench.sched_ce_notifier().last_cg_conf_msg;
  ASSERT_TRUE(cg_conf.has_value());
  ASSERT_EQ(cell_idx, cg_conf->cell_index);
  ASSERT_EQ(ue1_idx, cg_conf->ue_index);
  ASSERT_EQ(ue1_rnti, cg_conf->rnti);
}

// Test UL MAC processing of RX indication message with MAC PDU with UL-CCCH CE and Single Entry PHR CE.
TEST(mac_ul_processor, when_ul_ccch_and_phr_are_received_then_phr_is_deferred)
{
  // Define UE and create test_bench.
  const du_ue_index_t   ue1_idx  = to_du_ue_index(1U);
  const du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench            t_bench(cell_idx);
  const rnti_t          tc_rnti = t_bench.allocate_tc_rnti();

  // Create PDU content.
  byte_buffer payload;
  // > MAC subPDU with UL-CCCH:
  // R/LCID MAC subheader | MAC SDU (UL CCCH 48 bits)
  // { 0x34  | 0x1e, 0x4f, 0xc0, 0x04, 0xa6, 0x06}  (Random 6B sequence)
  ASSERT_TRUE(payload.append(byte_buffer::create({0x34, 0x1e, 0x4f, 0xc0, 0x04, 0xa6, 0x06}).value()));
  // > MAC subPDU with PHR:
  // R/LCID MAC subheader = R|R|LCID = 0x39 or LCID=57
  // MAC CE SE PHR = {0x27, 0x2f}
  ASSERT_TRUE(payload.append(byte_buffer::create({0x39, 0x27, 0x2f}).value()));

  // Send RX data indication to MAC UL
  t_bench.send_rx_indication_msg(create_rx_data_indication(cell_idx, tc_rnti, payload.copy()));

  // The PHR is per-UE, so it is deferred rather than processed while only a TC-RNTI exists, and nothing about it
  // reaches the scheduler yet - in particular it raises no SR.
  ASSERT_TRUE(t_bench.verify_no_sr_notification(tc_rnti));
  ASSERT_FALSE(t_bench.sched_ce_notifier().last_phr_msg.has_value());
  ASSERT_TRUE(t_bench.last_ul_ccch_msg().has_value());
  ASSERT_EQ(1U, t_bench.last_ul_ccch_msg()->msg3_mac_ces.size());
  ASSERT_TRUE(std::holds_alternative<cell_ph_report>(t_bench.last_ul_ccch_msg()->msg3_mac_ces.front()));

  // The DU creates the UE and returns the decoded CE to MAC.
  msg3_mac_ce_list msg3_mac_ces = t_bench.last_ul_ccch_msg()->msg3_mac_ces;
  t_bench.add_ue(tc_rnti, ue1_idx);
  ASSERT_TRUE(
      t_bench.flush_msg3_ces(ue1_idx, cell_idx, slot_point{subcarrier_spacing::kHz15, 0}, std::move(msg3_mac_ces)));

  const std::optional<mac_phr_ce_info>& phr = t_bench.sched_ce_notifier().last_phr_msg;
  ASSERT_TRUE(phr.has_value());
  ASSERT_EQ(ue1_idx, phr->ue_index);
  ASSERT_EQ(tc_rnti, phr->rnti);
  ASSERT_EQ(ph_to_db_range(0x27U & 0x3fU), phr->phr.get_se_phr().ph);
  ASSERT_EQ(p_cmax_to_dbm_range(0x2fU & 0x3fU), phr->phr.get_se_phr().p_cmax.value());
}

// Test UL MAC processing of RX indication message with MAC PDU with only a UL-CCCH SDU.
TEST(mac_ul_processor, when_msg3_carries_only_the_ul_ccch_sdu_then_no_pdu_is_kept_for_later)
{
  const du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench            t_bench(cell_idx);
  const rnti_t          tc_rnti = t_bench.allocate_tc_rnti();

  // > MAC subPDU with UL-CCCH:
  // R/LCID MAC subheader | MAC SDU (UL CCCH 48 bits)
  // { 0x34  | 0x1e, 0x4f, 0xc0, 0x04, 0xa6, 0x06}  (Random 6B sequence)
  byte_buffer payload = byte_buffer::create({0x34, 0x1e, 0x4f, 0xc0, 0x04, 0xa6, 0x06}).value();

  t_bench.send_rx_indication_msg(create_rx_data_indication(cell_idx, tc_rnti, std::move(payload)));

  // There is nothing to process once the UE exists.
  ASSERT_TRUE(t_bench.last_ul_ccch_msg().has_value());
  ASSERT_TRUE(t_bench.last_ul_ccch_msg()->msg3_mac_ces.empty());
}

// Test UL MAC processing of RX indication message with MAC PDU with UL-CCCH SDU and a Timing Advance Report CE.
TEST(mac_ul_processor, when_msg3_carries_a_mac_ce_then_it_is_processed_once_the_ue_exists)
{
  const du_ue_index_t   ue1_idx  = to_du_ue_index(1U);
  const du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench            t_bench(cell_idx);
  const rnti_t          tc_rnti = t_bench.allocate_tc_rnti();

  // Create PDU content.
  byte_buffer payload;
  // > MAC subPDU with UL-CCCH:
  // R/LCID MAC subheader | MAC SDU (UL CCCH 48 bits)
  // { 0x34  | 0x1e, 0x4f, 0xc0, 0x04, 0xa6, 0x06}  (Random 6B sequence)
  ASSERT_TRUE(payload.append(byte_buffer::create({0x34, 0x1e, 0x4f, 0xc0, 0x04, 0xa6, 0x06}).value()));
  // > MAC subPDU with the Timing Advance Report:
  // R/LCID MAC subheader = R|R|LCID = 0x2c or LCID=44
  // MAC CE TA report = {0x00, 0x07}  ->  7 slots, i.e. 7ms
  ASSERT_TRUE(payload.append(byte_buffer::create({0x2c, 0x00, 0x07}).value()));

  const slot_point slot_rx{subcarrier_spacing::kHz15, 0};
  t_bench.send_rx_indication_msg(create_rx_data_indication(cell_idx, tc_rnti, payload.copy()));

  // The CE is per-UE, so it cannot be processed while only a TC-RNTI exists.
  ASSERT_FALSE(t_bench.sched_ce_notifier().last_ta_report_msg.has_value());
  // Only the decoded TA Report is retained; the UL-CCCH SDU is not part of the deferred data.
  ASSERT_TRUE(t_bench.last_ul_ccch_msg().has_value());
  ASSERT_EQ(1U, t_bench.last_ul_ccch_msg()->msg3_mac_ces.size());
  ASSERT_EQ(std::chrono::microseconds{7000},
            std::get<std::chrono::microseconds>(t_bench.last_ul_ccch_msg()->msg3_mac_ces.front()));

  // The DU creates the UE and returns the decoded CE to MAC.
  msg3_mac_ce_list msg3_mac_ces = t_bench.last_ul_ccch_msg()->msg3_mac_ces;
  t_bench.add_ue(tc_rnti, ue1_idx);
  ASSERT_TRUE(t_bench.flush_msg3_ces(ue1_idx, cell_idx, slot_rx, std::move(msg3_mac_ces)));

  // Now the CE reaches the scheduler, attributed to the created UE.
  const std::optional<mac_ta_report_ce_info>& ta_report = t_bench.sched_ce_notifier().last_ta_report_msg;
  ASSERT_TRUE(ta_report.has_value());
  ASSERT_EQ(ue1_idx, ta_report->ue_index);
  ASSERT_EQ(tc_rnti, ta_report->rnti);
  ASSERT_EQ(std::chrono::microseconds{7000}, ta_report->ul_ta);
}

// Test that a Msg3 handed back for a UE that no longer exists is discarded instead of crashing.
TEST(mac_ul_processor, when_msg3_mac_ces_are_flushed_for_inexistent_ue_then_they_are_discarded)
{
  const du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench            t_bench(cell_idx);

  msg3_mac_ce_list msg3_mac_ces;
  msg3_mac_ces.emplace_back(std::chrono::microseconds{7000});
  // The executor accepts the task, but the handler finds no UE context.
  ASSERT_TRUE(t_bench.flush_msg3_ces(
      to_du_ue_index(1U), cell_idx, slot_point{subcarrier_spacing::kHz15, 0}, std::move(msg3_mac_ces)));
  ASSERT_FALSE(t_bench.sched_ce_notifier().last_ta_report_msg.has_value());
}

TEST(mac_ul_processor, when_pdu_is_filled_with_zerosfor_existing_ue_then_the_mac_pdu_is_discarded)
{
  rnti_t          ue1_rnti = to_rnti(0x4601);
  du_ue_index_t   ue1_idx  = to_du_ue_index(1U);
  du_cell_index_t cell_idx = to_du_cell_index(1U);
  test_bench      t_bench(ue1_rnti, ue1_idx, cell_idx);

  // Create PDU content. The PDU is made of several SDUs with size equal to UL-CCCH CE to be decodeable.
  byte_buffer pdu;
  // R/F/LCID MAC subheader | MAC CE UL-CCCH 64
  byte_buffer ul_ccch = byte_buffer::create({0x0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}).value();
  ASSERT_TRUE(pdu.append(ul_ccch));
  ASSERT_TRUE(pdu.append(ul_ccch));
  ASSERT_TRUE(pdu.append(ul_ccch));

  // Send RX data indication to MAC UL.
  t_bench.send_rx_indication_msg(ue1_rnti, pdu);

  // Test if notification sent to DU manager has been received and it is correct.
  ASSERT_TRUE(t_bench.verify_no_ul_ccch_msg());
}

TEST(mac_ul_processor, redcap_ccch_retains_identity_when_dispatched)
{
  for (uint8_t lcid : {uint8_t{35}, uint8_t{36}}) {
    SCOPED_TRACE(unsigned(lcid));
    test_bench           t_bench(to_du_cell_index(0U));
    rnti_t               tc_rnti = t_bench.allocate_tc_rnti();
    std::vector<uint8_t> bytes(lcid == 35 ? 7 : 9, 0xa5);
    bytes[0]            = lcid;
    byte_buffer payload = byte_buffer::create(bytes).value();

    t_bench.send_rx_indication_msg(tc_rnti, payload);

    ASSERT_TRUE(t_bench.last_ul_ccch_msg().has_value());
    EXPECT_TRUE(t_bench.last_ul_ccch_msg()->is_redcap);
  }
}

TEST(mac_ul_processor, mixed_redcap_and_ordinary_ccch_is_rejected_before_dispatch)
{
  for (uint8_t lcid : {uint8_t{35}, uint8_t{36}}) {
    for (bool redcap_first : {false, true}) {
      SCOPED_TRACE(unsigned(lcid));
      SCOPED_TRACE(redcap_first);
      test_bench           t_bench(to_du_cell_index(0U));
      rnti_t               tc_rnti = t_bench.allocate_tc_rnti();
      std::vector<uint8_t> bytes(lcid == 35 ? 7 : 9, 0xa5);
      bytes[0]             = lcid;
      byte_buffer redcap   = byte_buffer::create(bytes).value();
      byte_buffer ordinary = byte_buffer::create({0x34, 1, 2, 3, 4, 5, 6}).value();
      byte_buffer payload  = redcap_first ? redcap.copy() : ordinary.copy();
      ASSERT_TRUE(payload.append(redcap_first ? ordinary : redcap));

      t_bench.send_rx_indication_msg(tc_rnti, payload);

      EXPECT_TRUE(t_bench.verify_no_ul_ccch_msg());
    }
  }
}

TEST(mac_ul_processor, redcap_ccch_rejection_precedes_bsr_dispatch_for_existing_ue)
{
  for (uint8_t lcid : {uint8_t{35}, uint8_t{36}}) {
    SCOPED_TRACE(unsigned(lcid));
    const rnti_t         rnti = to_rnti(0x4601);
    test_bench           t_bench(rnti, to_du_ue_index(0), to_du_cell_index(0));
    std::vector<uint8_t> bytes(lcid == 35 ? 7 : 9, 0xa5);
    bytes[0]            = lcid;
    byte_buffer payload = byte_buffer::create({0x3d, 0x59}).value();
    ASSERT_TRUE(payload.append(byte_buffer::create(bytes).value()));

    t_bench.send_rx_indication_msg(rnti, payload);

    EXPECT_TRUE(t_bench.verify_no_bsr_notification());
    EXPECT_TRUE(t_bench.verify_no_ul_ccch_msg());
  }
}

TEST(mac_ul_processor, redcap_ccch_rejection_precedes_crnti_dispatch)
{
  for (uint8_t lcid : {uint8_t{35}, uint8_t{36}}) {
    for (bool redcap_first : {false, true}) {
      SCOPED_TRACE(unsigned(lcid));
      SCOPED_TRACE(redcap_first);
      test_bench           t_bench(to_rnti(0x4601), to_du_ue_index(0), to_du_cell_index(0));
      rnti_t               tc_rnti = t_bench.allocate_tc_rnti();
      std::vector<uint8_t> bytes(lcid == 35 ? 7 : 9, 0xa5);
      bytes[0]           = lcid;
      byte_buffer redcap = byte_buffer::create(bytes).value();
      byte_buffer crnti  = byte_buffer::create({0x3a, 0x46, 0x01}).value();
      byte_buffer pdu    = byte_buffer::create({0x3d, 0x59}).value();
      ASSERT_TRUE(pdu.append(redcap_first ? redcap : crnti));
      ASSERT_TRUE(pdu.append(redcap_first ? crnti : redcap));

      t_bench.send_rx_indication_msg(tc_rnti, pdu);

      EXPECT_FALSE(t_bench.sched_ce_notifier().last_crnti_ce.has_value());
      EXPECT_TRUE(t_bench.verify_no_sr_notification());
      EXPECT_TRUE(t_bench.verify_no_bsr_notification());
      EXPECT_TRUE(t_bench.verify_no_ul_ccch_msg());
    }
  }
}

TEST(mac_ul_processor, ordinary_ccch_indication_does_not_claim_redcap_identity)
{
  test_bench bench(to_du_cell_index(0));
  auto       pdu = byte_buffer::create({52, 1, 2, 3, 4, 5, 6}).value();
  bench.send_rx_indication_msg(bench.allocate_tc_rnti(), pdu);
  ASSERT_TRUE(bench.last_ul_ccch_msg().has_value());
  EXPECT_FALSE(bench.last_ul_ccch_msg()->is_redcap);
}

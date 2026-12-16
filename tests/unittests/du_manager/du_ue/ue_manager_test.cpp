// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "lib/du/du_high/du_manager/du_cell_manager.h"
#include "lib/du/du_high/du_manager/du_manager_mem_resources_factory.h"
#include "lib/du/du_high/du_manager/du_ue/du_ue_manager.h"
#include "lib/du/du_high/du_manager/metrics/du_procedure_metrics_collector.h"
#include "tests/test_doubles/utils/test_rng.h"
#include "tests/unittests/du_manager/du_manager_test_helpers.h"
#include "ocudu/adt/format.h"
#include "ocudu/du/du_cell_config_helpers.h"
#include "ocudu/mac/mac_pdu_handler.h"
#include "ocudu/support/executors/manual_task_worker.h"
#include <gtest/gtest.h>

/// \file
/// \brief In this file, we unit test the interaction between DU UE procedures in the DU UE Manager. For unit tests
/// addressing the specific details of each DU UE manager procedure, please check procedures/ directory.

using namespace ocudu;
using namespace odu;

class du_ue_manager_tester : public ::testing::Test
{
protected:
  du_ue_manager_tester()
  {
    ocudulog::fetch_basic_logger("DU-MNG").set_level(ocudulog::basic_levels::debug);
    ocudulog::fetch_basic_logger("TEST").set_level(ocudulog::basic_levels::debug);
    ocudulog::init();

    // Add and start cells, so that they accept UEs.
    mac_dummy.mac_cell.wait_start.ready_ev.set();
    for (unsigned i = 0; i != cells.size(); ++i) {
      cell_mng.add_cell(cells[i], make_cell_rrm_config(cells[i].ran));
      async_task<bool>         t = cell_mng.start(to_du_cell_index(i));
      lazy_task_launcher<bool> launcher{t};
      report_fatal_error_if_not(t.ready() and t.get(), "Failed to start cell={}", i);
    }

    // By default F1AP creates two F1-C bearers.
    f1ap_dummy.next_ue_create_response.result            = true;
    f1ap_dummy.next_ue_create_response.f1c_bearers_added = {&f1c_srb0, &f1c_srb1};
  }
  ~du_ue_manager_tester() override { ocudulog::flush(); }

  ul_ccch_indication_message create_ul_ccch_message(rnti_t rnti)
  {
    ul_ccch_indication_message ccch_ind{};
    ccch_ind.cell_index = to_du_cell_index(0);
    ccch_ind.tc_rnti    = rnti;
    ccch_ind.subpdu     = byte_buffer::create({0, 1, 2, 3, 4, 5}).value();
    return ccch_ind;
  }

  void push_ul_ccch_message(ul_ccch_indication_message ccch_ind)
  {
    test_logger.info("TEST: Pushing UL CCCH indication for rnti={}...", ccch_ind.tc_rnti);
    ue_mng.handle_ue_create_request(ccch_ind);
  }

  void push_f1ap_ue_delete_request(du_ue_index_t ue_index)
  {
    f1ap_ue_delete_request ue_del_req{};
    ue_del_req.ue_index = ue_index;
    test_logger.info("TEST: Starting UE deletion with UE index={}...", ue_del_req.ue_index);
    ue_mng.schedule_async_task(ue_del_req.ue_index, ue_mng.handle_ue_delete_request(ue_del_req));
  }

  void mac_completes_ue_creation(bool result)
  {
    mac_dummy.wait_ue_create.result.ue_index   = get_last_ue_index();
    mac_dummy.wait_ue_create.result.cell_index = to_du_cell_index(0);
    mac_dummy.wait_ue_create.result.allocated_crnti =
        result ? mac_dummy.last_ue_create_msg->crnti : rnti_t::INVALID_RNTI;
    mac_dummy.wait_ue_create.ready_ev.set();
    worker.run_pending_tasks();
  }

  void mac_completes_ue_deletion()
  {
    mac_dummy.wait_ue_delete.result.result = true;
    mac_dummy.wait_ue_delete.ready_ev.set();
  }

  bool is_ue_creation_complete() const { return not mac_dummy.last_pushed_ul_ccch_msg.empty(); }

  du_ue_index_t get_last_ue_index() const
  {
    ocudu_assert(f1ap_dummy.last_ue_create.has_value(), "No UE creation request was provided");
    return f1ap_dummy.last_ue_create.value().ue_index;
  }

  ocudulog::basic_logger&    test_logger = ocudulog::fetch_basic_logger("TEST");
  timer_manager              timers;
  manual_task_worker         worker{128};
  dummy_ue_executor_mapper   ue_execs{worker};
  dummy_cell_executor_mapper cell_execs{worker};

  std::vector<du_cell_config> cells = {config_helpers::make_default_du_cell_config()};
  f1ap_test_dummy             f1ap_dummy;
  // F1-C bearers that F1AP returns for SRB0 and SRB1 of each UE.
  dummy_f1c_bearer    f1c_srb0;
  dummy_f1c_bearer    f1c_srb1;
  gtpu_teid_pool_impl f1u_teid_allocator{MAX_NOF_DU_UES * MAX_NOF_DRBS, GTPU_DEFAULT_TEID_RELEASE_LINGER_TIME, timers};
  f1u_gateway_dummy   f1u_dummy;
  mac_test_dummy      mac_dummy;
  null_rlc_pcap       rlc_pcap;
  dummy_ue_resource_configurator_factory cell_res_alloc;

  du_manager_params params{{"ocudu", (gnb_du_id_t)1, 1, cells},
                           {timers, worker, ue_execs, cell_execs},
                           {f1ap_dummy, f1ap_dummy, f1ap_dummy},
                           {f1u_teid_allocator, f1u_dummy},
                           {mac_dummy,
                            f1ap_dummy,
                            f1ap_dummy,
                            rlc_pcap,
                            nullptr,
                            rlc_drb_rx_window_seg_size,
                            rlc_drb_rx_window_seg_pool_size,
                            rlc_drb_tx_window_seg_size,
                            rlc_drb_tx_window_seg_pool_size,
                            rlc_srb_rx_window_seg_size,
                            rlc_srb_rx_window_seg_pool_size,
                            rlc_srb_tx_window_seg_size,
                            rlc_srb_tx_window_seg_pool_size},
                           {mac_dummy}};

  du_manager_mem_resources mem_resources{create_du_manager_mem_resources(params)};

  du_cell_manager                cell_mng{params};
  du_procedure_metrics_collector proc_metrics{false};
  du_ue_manager                  ue_mng{params, mem_resources, cell_res_alloc, cell_mng, proc_metrics};
};

TEST_F(du_ue_manager_tester, when_ue_create_request_is_received_du_manager_requests_f1ap_and_mac_to_create_ue)
{
  // Action: UL CCCH Message received.
  ul_ccch_indication_message ccch_ind = create_ul_ccch_message(to_rnti(0x4601));
  push_ul_ccch_message(ccch_ind);

  // TEST: F1AP received request to create UE.
  ASSERT_TRUE(f1ap_dummy.last_ue_create.has_value());
  du_ue_index_t ue_index = f1ap_dummy.last_ue_create.value().ue_index;
  ASSERT_TRUE(ue_index < MAX_NOF_DU_UES);

  // TEST: MAC received UE creation request.
  ASSERT_TRUE(mac_dummy.last_ue_create_msg.has_value());
  ASSERT_EQ(ccch_ind.tc_rnti, mac_dummy.last_ue_create_msg->crnti);

  // TEST: DU UE manager registers UE being created.
  ASSERT_TRUE(ue_mng.find_ue(ue_index) != nullptr);
  ASSERT_EQ(to_underlying(ue_mng.find_ue(ue_index)->rnti), 0x4601);
}

TEST_F(du_ue_manager_tester,
       when_ue_create_request_is_received_du_manager_requests_mac_to_create_ue_and_awaits_response)
{
  // Action 1: UL CCCH Message received.
  ul_ccch_indication_message ccch_ind = create_ul_ccch_message(to_rnti(0x4601));
  push_ul_ccch_message(ccch_ind);

  // TEST: While MAC does not respond, UE creation is not complete.
  ASSERT_FALSE(is_ue_creation_complete());

  // Action 2: MAC UE creation completed.
  mac_completes_ue_creation(true);

  // TEST: DU manager completes DU UE creation procedure with success.
  ASSERT_TRUE(is_ue_creation_complete());
}

TEST_F(du_ue_manager_tester, when_mac_fails_to_create_ue_then_no_ue_is_created_in_du)
{
  // Action: UL CCCH Message received and MAC UE creation fails.
  ul_ccch_indication_message ccch_ind = create_ul_ccch_message(to_rnti(0x4601));
  push_ul_ccch_message(ccch_ind);
  mac_completes_ue_creation(false);

  // TEST: DU manager completes DU UE creation procedure with failure.
  ASSERT_EQ(ue_mng.nof_ues(), 0);
  ASSERT_FALSE(is_ue_creation_complete());
}

TEST_F(du_ue_manager_tester, when_ue_create_request_is_received_for_stopped_cell_then_it_is_discarded)
{
  // Action: Cell is stopped.
  mac_dummy.mac_cell.wait_stop.ready_ev.set();
  async_task<void>         t = cell_mng.stop_all();
  lazy_task_launcher<void> launcher{t};
  ASSERT_TRUE(t.ready());

  // Action: UL CCCH Message received.
  push_ul_ccch_message(create_ul_ccch_message(to_rnti(0x4601)));

  // TEST: No UE creation is started.
  ASSERT_FALSE(f1ap_dummy.last_ue_create.has_value());
  ASSERT_FALSE(mac_dummy.last_ue_create_msg.has_value());
  ASSERT_EQ(ue_mng.nof_ues(), 0);
}

TEST_F(du_ue_manager_tester, inexistent_ue_index_removal_is_handled)
{
  // Action: Request UE deletion for inexistent UE Index.
  push_f1ap_ue_delete_request(to_du_ue_index(test_rng::uniform_int<unsigned>(0, MAX_NOF_DU_UES - 1)));

  // There should not be any reply from MAC and F1AP should receive failure signal
  ASSERT_EQ(ue_mng.nof_ues(), 0);
  ASSERT_FALSE(mac_dummy.last_ue_delete_msg.has_value());
  // TODO: F1AP check
}

TEST_F(du_ue_manager_tester,
       when_request_for_ue_creation_and_removal_are_received_concurrently_then_the_procedures_run_in_sequence)
{
  // Action 1: UL CCCH Message and UE deletion request received concurrently.
  push_ul_ccch_message(create_ul_ccch_message(to_rnti(0x4601)));
  push_f1ap_ue_delete_request(get_last_ue_index());
  worker.run_pending_tasks();

  // MAC and F1AP receive request to create UE.
  ASSERT_TRUE(mac_dummy.last_ue_create_msg.has_value());
  ASSERT_TRUE(f1ap_dummy.last_ue_create.has_value());

  // Until MAC completes UE creation, F1AP and MAC should not receive request to delete UE.
  ASSERT_FALSE(mac_dummy.last_ue_delete_msg.has_value());
  ASSERT_FALSE(f1ap_dummy.last_ue_release_req.has_value());
  mac_completes_ue_creation(true);
  worker.run_pending_tasks();
  ASSERT_TRUE(mac_dummy.last_ue_delete_msg.has_value());
  ASSERT_EQ(get_last_ue_index(), mac_dummy.last_ue_delete_msg->ue_index);

  // Action 2: MAC finishes UE deletion.
  ASSERT_NE(ue_mng.nof_ues(), 0);
  mac_completes_ue_deletion();

  // UE deleted from the DU.
  ASSERT_EQ(ue_mng.nof_ues(), 0);
}

TEST_F(du_ue_manager_tester,
       when_requests_for_ue_creation_are_received_sequentially_then_the_created_ues_have_different_indexes)
{
  // Action 1: UL CCCH Message received and UE creation completes.
  push_ul_ccch_message(create_ul_ccch_message(to_rnti(0x4601)));
  du_ue_index_t ue_index1 = get_last_ue_index();
  ASSERT_TRUE(mac_dummy.last_ue_create_msg.has_value());
  ASSERT_EQ(mac_dummy.last_ue_create_msg.value().ue_index, ue_index1);
  ASSERT_EQ(to_underlying(mac_dummy.last_ue_create_msg.value().crnti), 0x4601);
  mac_completes_ue_creation(true);

  // Action 2: UL CCCH Message received concurrently.
  push_ul_ccch_message(create_ul_ccch_message(to_rnti(0x4602)));
  du_ue_index_t ue_index2 = get_last_ue_index();
  ASSERT_TRUE(mac_dummy.last_ue_create_msg.has_value());
  ASSERT_EQ(mac_dummy.last_ue_create_msg.value().ue_index, ue_index2);
  ASSERT_EQ(to_underlying(mac_dummy.last_ue_create_msg.value().crnti), 0x4602);
  mac_completes_ue_creation(true);

  // TEST: UEs should have different UE indexes.
  ASSERT_NE(ue_index1, ue_index2);
  ASSERT_EQ(ue_mng.nof_ues(), 2);
}

TEST_F(du_ue_manager_tester,
       when_requests_for_ue_creation_are_received_concurrently_then_the_created_ues_have_different_indexes)
{
  // Action 1: UL CCCH Message received.
  push_ul_ccch_message(create_ul_ccch_message(to_rnti(0x4601)));
  du_ue_index_t ue_index1 = get_last_ue_index();
  ASSERT_TRUE(mac_dummy.last_ue_create_msg.has_value());
  ASSERT_EQ(mac_dummy.last_ue_create_msg.value().ue_index, ue_index1);
  ASSERT_EQ(to_underlying(mac_dummy.last_ue_create_msg.value().crnti), 0x4601);

  // Action 2: UL CCCH Message received concurrently.
  push_ul_ccch_message(create_ul_ccch_message(to_rnti(0x4602)));
  du_ue_index_t ue_index2 = get_last_ue_index();
  ASSERT_TRUE(mac_dummy.last_ue_create_msg.has_value());
  ASSERT_EQ(mac_dummy.last_ue_create_msg.value().ue_index, ue_index2);
  ASSERT_EQ(to_underlying(mac_dummy.last_ue_create_msg.value().crnti), 0x4602);

  // TEST: UEs should have different UE indexes.
  ASSERT_NE(ue_index1, ue_index2);
}

TEST_F(du_ue_manager_tester,
       when_requests_for_ue_creation_are_received_with_duplicate_crnti_then_only_one_request_is_handled)
{
  // Action: Two UL CCCH Messages with the same TC-RNTI received.
  push_ul_ccch_message(create_ul_ccch_message(to_rnti(0x4601)));
  du_ue_index_t ue_index1 = get_last_ue_index();
  push_ul_ccch_message(create_ul_ccch_message(to_rnti(0x4601)));
  mac_completes_ue_creation(true);

  // TEST: MAC only processes the first request.
  ASSERT_TRUE(mac_dummy.last_ue_create_msg.has_value());
  ASSERT_EQ(mac_dummy.last_ue_create_msg.value().ue_index, ue_index1);
  ASSERT_EQ(to_underlying(mac_dummy.last_ue_create_msg.value().crnti), 0x4601);
  ASSERT_TRUE(is_ue_creation_complete());
  ASSERT_EQ(ue_mng.nof_ues(), 1);
}

TEST_F(du_ue_manager_tester, when_ue_is_being_removed_then_ue_notifiers_get_disconnected)
{
  // Action: Create UE.
  ul_ccch_indication_message ccch_ind = create_ul_ccch_message(to_rnti(0x4601));
  push_ul_ccch_message(ccch_ind);
  mac_completes_ue_creation(true);

  // Test: Buffer State updates are forwarded to MAC.
  auto* test_ue = ue_mng.find_ue(get_last_ue_index());
  auto& srb1    = test_ue->bearers.srbs()[srb_id_t::srb1].connector.rlc_tx_buffer_state_notif;
  {
    rlc_buffer_state rlc_bs = {};
    rlc_bs.pending_bytes    = 10;
    srb1.on_buffer_state_update(rlc_bs);
  }
  ASSERT_TRUE(mac_dummy.last_dl_bs.has_value());
  ASSERT_EQ(mac_dummy.last_dl_bs->ue_index, test_ue->ue_index);
  ASSERT_EQ(mac_dummy.last_dl_bs->lcid, lcid_t::LCID_SRB1);
  ASSERT_EQ(mac_dummy.last_dl_bs->bs, 10);

  // Action: Start UE removal.
  push_f1ap_ue_delete_request(get_last_ue_index());

  // TEST: UE notifiers are disconnected.
  mac_dummy.last_dl_bs.reset();
  {
    rlc_buffer_state rlc_bs = {};
    rlc_bs.pending_bytes    = 10;
    srb1.on_buffer_state_update(rlc_bs);
  }
  worker.run_pending_tasks();
  ASSERT_TRUE(not mac_dummy.last_dl_bs.has_value() or mac_dummy.last_dl_bs.value().bs == 0);
}

static mac_rlf_cause to_mac_rlf_cause(rlf_cause cause)
{
  switch (cause) {
    case rlf_cause::max_crc_kos_reached:
      return mac_rlf_cause::max_consecutive_crc_kos;
    case rlf_cause::max_csi_dtx_reached:
      return mac_rlf_cause::max_consecutive_csi_dtx;
    case rlf_cause::max_harq_nacks_reached:
      return mac_rlf_cause::max_consecutive_harq_kos;
    default:
      break;
  }
  report_fatal_error("Non-MAC RLF cause cannot be converted");
}

class du_ue_manager_rlf_tester : public du_ue_manager_tester
{
public:
  du_ue_manager_rlf_tester() : du_ue_manager_tester()
  {
    // Creates UE.
    ul_ccch_indication_message ccch_ind = create_ul_ccch_message(to_rnti(0x4601));
    push_ul_ccch_message(ccch_ind);
    mac_completes_ue_creation(true);

    test_ue_index = get_last_ue_index();
  }

  void tick_until_rlf_timeout()
  {
    const auto&    ue_timers       = params.ran.cells[0].si.ue_timers_and_constants;
    const unsigned release_timeout = (ue_timers.t310 + ue_timers.t311).count();
    for (unsigned i = 0; i != release_timeout; ++i) {
      timers.tick();
      worker.run_pending_tasks();
    }
  }

  void rlf_detected(rlf_cause cause)
  {
    auto& mac_rlf_notifier    = *mac_dummy.last_ue_create_msg->rlf_notifier;
    auto& rlc_tx_rlf_notifier = ue_mng.find_ue(test_ue_index)->get_rlc_tx_rlf_notifier();

    if (is_mac_rlf_cause(cause)) {
      mac_rlf_notifier.on_rlf_detected(to_mac_rlf_cause(cause));
    } else if (cause == rlf_cause::max_rlc_retxs_reached) {
      rlc_tx_rlf_notifier.on_max_retx(drb_id_t::drb1);
    } else {
      rlc_tx_rlf_notifier.on_protocol_failure(drb_id_t::drb1);
    }
  }

  void crnti_ce_detected() { mac_dummy.last_ue_create_msg->rlf_notifier->on_crnti_ce_received(); }

  du_ue_index_t test_ue_index;
};

static f1ap_ue_context_release_request::cause_type rlf_cause_to_f1ap_cause(rlf_cause rlf_cause)
{
  using cause_type = f1ap_ue_context_release_request::cause_type;
  cause_type cause = is_mac_rlf_cause(rlf_cause) ? cause_type::rlf_mac : cause_type::rlf_rlc;
  return cause;
}

/// All RLF causes, used to exercise cause-independent RLF handling.
static constexpr std::array<rlf_cause, 5> all_rlf_causes = {rlf_cause::max_harq_nacks_reached,
                                                            rlf_cause::max_crc_kos_reached,
                                                            rlf_cause::max_csi_dtx_reached,
                                                            rlf_cause::max_rlc_retxs_reached,
                                                            rlf_cause::rlc_protocol_failure};

static rlf_cause random_rlf_cause()
{
  return all_rlf_causes[test_rng::uniform_int<unsigned>(0, all_rlf_causes.size() - 1)];
}

TEST_F(du_ue_manager_rlf_tester,
       when_rlf_is_triggered_then_timer_starts_and_on_timeout_f1ap_is_notified_of_ue_context_removal_request)
{
  // Action: RLF is triggered.
  const rlf_cause cause = random_rlf_cause();
  this->rlf_detected(cause);

  // TEST: On RLF timer timeout, F1AP is notified of UE context removal request.
  ASSERT_FALSE(f1ap_dummy.last_ue_release_req.has_value());
  tick_until_rlf_timeout();
  ASSERT_TRUE(f1ap_dummy.last_ue_release_req.has_value());
  ASSERT_EQ(f1ap_dummy.last_ue_release_req->ue_index, get_last_ue_index());
  ASSERT_EQ(f1ap_dummy.last_ue_release_req->cause, rlf_cause_to_f1ap_cause(cause));
}

TEST_F(du_ue_manager_rlf_tester, when_mac_rlf_is_triggered_and_then_crnti_ce_is_detected_then_rlf_is_aborted)
{
  // Action: MAC RLF is triggered.
  rlf_cause cause = rlf_cause::max_harq_nacks_reached;
  this->rlf_detected(cause);

  timers.tick();
  worker.run_pending_tasks();

  // Action: C-RNTI CE is detected.
  this->crnti_ce_detected();

  // Action: RLC RLF is triggered.
  tick_until_rlf_timeout();

  // TEST: RLF is NOT reported.
  ASSERT_FALSE(f1ap_dummy.last_ue_release_req.has_value());
}

TEST_F(du_ue_manager_rlf_tester,
       when_rlc_rlf_is_triggered_after_mac_rlf_then_rlc_rlf_is_reported_and_crnti_ce_detection_has_no_effect)
{
  // Action: MAC RLF is triggered.
  rlf_cause cause = rlf_cause::max_harq_nacks_reached;
  this->rlf_detected(cause);

  timers.tick();
  worker.run_pending_tasks();
  ASSERT_FALSE(f1ap_dummy.last_ue_release_req.has_value());

  // Action: RLC RLF is triggered.
  cause = rlf_cause::max_rlc_retxs_reached;
  this->rlf_detected(cause);

  // Action: C-RNTI CE is detected.
  this->crnti_ce_detected();

  tick_until_rlf_timeout();

  // TEST: RLC RLF is reported.
  ASSERT_TRUE(f1ap_dummy.last_ue_release_req.has_value());
  ASSERT_EQ(f1ap_dummy.last_ue_release_req->ue_index, get_last_ue_index());
  ASSERT_EQ(f1ap_dummy.last_ue_release_req->cause, rlf_cause_to_f1ap_cause(cause));
}

TEST_F(du_ue_manager_rlf_tester, when_rlf_is_triggered_then_following_rlfs_have_no_effect)
{
  // Action: RLF is triggered.
  rlf_cause cause = random_rlf_cause();
  this->rlf_detected(cause);

  // TEST: First RLF is reported.
  tick_until_rlf_timeout();
  ASSERT_TRUE(f1ap_dummy.last_ue_release_req.has_value());
  f1ap_dummy.last_ue_release_req.reset();

  // Action: RLF is triggered again.
  cause = random_rlf_cause();
  this->rlf_detected(cause);

  // TEST: Second RLF is not reported.
  tick_until_rlf_timeout();
  ASSERT_FALSE(f1ap_dummy.last_ue_release_req.has_value());
}

TEST_F(du_ue_manager_rlf_tester, when_ue_is_being_deleted_then_rlf_should_have_no_effect)
{
  // Action: Initiate UE removal.
  push_f1ap_ue_delete_request(get_last_ue_index());
  worker.run_pending_tasks();

  // Test: UE removal is under way.
  ASSERT_TRUE(mac_dummy.last_ue_delete_msg.has_value());
  ASSERT_EQ(get_last_ue_index(), mac_dummy.last_ue_delete_msg->ue_index);

  // Action: RLF is triggered.
  rlf_cause cause = random_rlf_cause();
  this->rlf_detected(cause);

  // Test: No RLF is reported.
  tick_until_rlf_timeout();
  ASSERT_FALSE(f1ap_dummy.last_ue_release_req.has_value());
}

TEST_F(du_ue_manager_rlf_tester, when_rlf_is_triggered_but_ue_removal_starts_then_rlf_should_have_no_effect)
{
  // Action: RLF is triggered.
  rlf_cause cause = random_rlf_cause();
  this->rlf_detected(cause);

  // Action: Initiate UE removal.
  push_f1ap_ue_delete_request(get_last_ue_index());
  worker.run_pending_tasks();

  // Test: UE removal is under way.
  ASSERT_TRUE(mac_dummy.last_ue_delete_msg.has_value());
  ASSERT_EQ(get_last_ue_index(), mac_dummy.last_ue_delete_msg->ue_index);

  // Test: No RLF is reported.
  tick_until_rlf_timeout();
  ASSERT_FALSE(f1ap_dummy.last_ue_release_req.has_value());
}

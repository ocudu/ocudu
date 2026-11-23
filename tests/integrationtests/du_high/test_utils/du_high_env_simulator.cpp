// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "du_high_env_simulator.h"
#include "tests/test_doubles/f1ap/f1ap_test_message_validators.h"
#include "tests/test_doubles/f1ap/f1ap_test_messages.h"
#include "tests/test_doubles/mac/mac_test_messages.h"
#include "tests/test_doubles/scheduler/scheduler_result_finder.h"
#include "tests/test_doubles/utils/test_rng.h"
#include "tests/unittests/f1ap/du/f1ap_du_test_helpers.h"
#include "ocudu/asn1/f1ap/f1ap_pdu_contents_ue.h"
#include "ocudu/du/du_cell_config_helpers.h"
#include "ocudu/du/du_high/du_high_clock_controller.h"
#include "ocudu/du/du_high/du_high_factory.h"
#include "ocudu/du/du_high/du_qos_config_helpers.h"
#include "ocudu/du/du_update_config_helpers.h"
#include "ocudu/mac/mac_cell_timing_context.h"
#include "ocudu/ran/prach/ra_helper.h"
#include "ocudu/scheduler/config/scheduler_expert_config_factory.h"
#include "ocudu/support/async/sync_wait.h"
#include "ocudu/support/error_handling.h"
#include "ocudu/support/io/io_broker_factory.h"

using namespace ocudu;
using namespace odu;

static void init_loggers()
{
  ocudulog::fetch_basic_logger("MAC", true).set_level(ocudulog::basic_levels::debug);
  ocudulog::fetch_basic_logger("SCHED", true).set_level(ocudulog::basic_levels::debug);
  ocudulog::fetch_basic_logger("RLC").set_level(ocudulog::basic_levels::info);
  ocudulog::fetch_basic_logger("DU-MNG").set_level(ocudulog::basic_levels::debug);
  ocudulog::fetch_basic_logger("DU-F1-U").set_level(ocudulog::basic_levels::warning);
  ocudulog::fetch_basic_logger("DU-F1").set_level(ocudulog::basic_levels::info);
  ocudulog::fetch_basic_logger("ASN1").set_level(ocudulog::basic_levels::debug);
  ocudulog::fetch_basic_logger("TEST").set_level(ocudulog::basic_levels::debug);
  ocudulog::init();
}

static byte_buffer make_dummy_payload()
{
  return byte_buffer::create({0x1, 0x2, 0x3}).value();
}

du_high_configuration odu::create_du_high_configuration(const du_high_env_sim_params& params)
{
  du_high_configuration cfg{};
  cfg.ran.sched_cfg.log_broadcast_messages = false;
  cfg.ran.cells.reserve(params.nof_cells);
  auto builder_params =
      params.builder_params.has_value() ? params.builder_params.value() : cell_config_builder_params{};
  if (params.pucch_cfg.has_value()) {
    builder_params.pucch_resources = params.pucch_cfg;
  }
  for (unsigned i = 0; i < params.nof_cells; ++i) {
    builder_params.pci = (pci_t)i;
    auto du_cell_cfg   = config_helpers::make_default_du_cell_config(builder_params);
    if (params.prach_frequency_start.has_value()) {
      du_cell_cfg.ran.ul_cfg_common.init_ul_bwp.rach_cfg_common.value().rach_cfg_generic.msg1_frequency_start =
          params.prach_frequency_start.value();
    }
    du_cell_cfg.ran.init_bwp.pdsch.mcs_table = pdsch_mcs_table::qam256;
    cfg.ran.cells.push_back(du_cell_cfg);
    cfg.ran.cells.back().nr_cgi.nci = nr_cell_identity::create(i).value();
    cfg.ran.mac_cfg.configs.push_back({10000, 10000, 10000});
    if (params.srs_period.has_value()) {
      auto& cell_ran_cfg                                       = cfg.ran.cells.back().ran;
      cell_ran_cfg.init_bwp.srs_cfg.emplace().srs_type_enabled = srs_type::periodic;
      cell_ran_cfg.init_bwp.srs_cfg->srs_period_prohib_time    = params.srs_period.value();
      pucch_helper::cap_pucch_symbols(
          cell_ran_cfg.init_bwp.pucch.resources,
          config_helpers::compute_max_nof_pucch_symbols(cell_ran_cfg.init_bwp.srs_cfg).value());
    }
  }

  cfg.ran.qos       = config_helpers::make_default_du_qos_config_list(/* warn_on_drop */ true, 0);
  cfg.ran.sched_cfg = config_helpers::make_default_scheduler_expert_config();
  if (params.sched_ue_expert_cfg.has_value()) {
    cfg.ran.sched_cfg.ue = params.sched_ue_expert_cfg.value();
  }

  cfg.f1ap.retry_tnl_connection = params.retry_f1c_connection;
  // Before cell activation, timers tick with the wall clock, which can catch up in bursts on slow runs (e.g. valgrind).
  cfg.f1ap.f1_setup_response_timeout = std::chrono::seconds{60};

  cfg.metrics.enable_f1ap    = true;
  cfg.metrics.enable_mac     = true;
  cfg.metrics.enable_rlc     = true;
  cfg.metrics.enable_sched   = true;
  cfg.metrics.enable_du_proc = true;

  return cfg;
}

du_high_env_simulator::du_high_env_simulator(du_high_env_sim_params params) :
  du_high_env_simulator(create_du_high_configuration(params), params.auto_start, params.active_cells_on_start)
{
}

du_high_env_simulator::du_high_env_simulator(const du_high_configuration& du_hi_cfg_,
                                             bool                         auto_start,
                                             bool                         active_cells_on_start) :
  broker(create_io_broker(io_broker_type::epoll)),
  timer_ctrl(odu::create_du_high_clock_controller(timers, *broker, *workers.time_exec)),
  cu_notifier(workers.test_worker, active_cells_on_start),
  du_metrics(workers.test_worker),
  du_high_cfg(du_hi_cfg_),
  phy_cell_op_ctrls(du_high_cfg.ran.cells.size()),
  du_hi_dependencies([this]() {
    init_loggers();
    du_high_dependencies dependencies;
    dependencies.exec_mapper        = workers.exec_mapper.get();
    dependencies.f1c_client         = &cu_notifier;
    dependencies.f1u_teid_allocator = &f1u_teid_allocator;
    dependencies.f1u_gw             = &cu_up_sim;
    dependencies.du_notifier        = &du_metrics;
    dependencies.phy_adapter        = &phy;
    dependencies.timer_ctrl         = timer_ctrl.get();
    dependencies.mac_p              = &mac_pcap;
    dependencies.rlc_p              = &rlc_pcap;
    for (auto& ctrl : phy_cell_op_ctrls) {
      dependencies.phy_cell_op_controllers.push_back(&ctrl);
    }
    return dependencies;
  }()),
  du_hi(make_du_high(du_high_cfg, du_hi_dependencies)),
  phy(du_high_cfg.ran.cells.size(), workers.test_worker),
  next_slot(du_high_cfg.ran.cells[0].ran.dl_cfg_common.init_dl_bwp.generic_params.scs,
            test_rng::uniform_int<unsigned>(
                0,
                NOF_SFNS * NOF_HYPER_SFNS * NOF_SUBFRAMES_PER_FRAME *
                        get_nof_slots_per_subframe(
                            du_high_cfg.ran.cells[0].ran.dl_cfg_common.init_dl_bwp.generic_params.scs) -
                    1))
{
  if (auto_start) {
    // Start DU and try to connect to CU.
    start_du();

    // Ensure the result is saved in the notifier.
    run_until([this]() { return not cu_notifier.f1ap_ul_msgs.empty(); });
  }
}

du_high_env_simulator::~du_high_env_simulator()
{
  stop_du();

  timer_ctrl.reset();

  // Stop workers before starting to take down other components.
  workers.stop();
}

void du_high_env_simulator::start_du()
{
  sync_wait([this](task_executor& exec) { return du_hi->start(exec); });
}

void du_high_env_simulator::stop_du()
{
  sync_wait([this](task_executor& exec) { return du_hi->stop(exec); });
}

bool du_high_env_simulator::run_until(unique_function<bool()> condition, std::optional<unsigned> max_slot_count)
{
  unsigned max_count = max_slot_count.has_value() ? max_slot_count.value() : 1000;
  for (unsigned count = 0; count != max_count; ++count) {
    if (condition()) {
      return true;
    }
    run_slot();
  }
  return false;
}

bool du_high_env_simulator::add_ue(rnti_t rnti, du_cell_index_t cell_index)
{
  if (ues.count(rnti) > 0) {
    return false;
  }

  // Create UE sim context.
  auto ret = ues.insert(std::make_pair(
      rnti,
      ue_sim_context{
          .rnti        = rnti,
          .du_ue_id    = std::nullopt,
          .cu_ue_id    = std::nullopt,
          .pcell_index = cell_index,
          .sim         = std::make_unique<du_high_ue_simulator>(
              du_high_ue_simulator_config{rnti, cell_index, du_high_cfg}, du_hi_dependencies, workers.test_worker)}));
  report_fatal_error_if_not(ret.second, "Unable to create UE sim context for rnti={}", rnti);
  ue_sim_context& ue_ctxt = ret.first->second;

  cu_notifier.f1ap_ul_msgs.clear();

  // Send UL-CCCH message.
  du_hi->get_pdu_handler().handle_rx_data_indication(
      test_helpers::create_ccch_message(next_slot.without_hyper_sfn(), rnti, cell_index));
  // Hold slots until Msg3 is decoded, so a stalled worker cannot expire ra-ContentionResolutionTimer.
  workers.flush_pending_msg3_pdus();

  // Wait for Init UL RRC Message to come out of the F1AP and ConRes CE to be scheduled.
  // Note: These events are concurrent.
  bool init_ul_rrc_msg_flag = false;
  auto init_ul_rrc_msg_sent = [this, rnti, &init_ul_rrc_msg_flag]() {
    if (not init_ul_rrc_msg_flag and not cu_notifier.f1ap_ul_msgs.empty()) {
      report_fatal_error_if_not(
          test_helpers::is_init_ul_rrc_msg_transfer_valid(cu_notifier.f1ap_ul_msgs.rbegin()->second, rnti),
          "Init UL RRC Message is not valid");
      init_ul_rrc_msg_flag = true;
    }
  };
  bool conres_sent     = false;
  auto con_res_ce_sent = [this, rnti, cell_index, &conres_sent]() {
    if (conres_sent) {
      return;
    }
    phy_cell_test_dummy& phy_cell = phy.cells[cell_index];
    if (phy_cell.last_dl_res.has_value()) {
      const auto ue_grants = phy_cell.last_dl_res->dl_res.ue_grants();
      if (find_ue_pdsch(rnti, ue_grants) != nullptr) {
        report_fatal_error_if_not(find_ue_pdsch_with_lcid(rnti, lcid_dl_sch_t::UE_CON_RES_ID, ue_grants) != nullptr,
                                  "UE ConRes not scheduled");
        conres_sent = true;
      }
    }
  };
  if (not run_until([&]() {
        init_ul_rrc_msg_sent();
        con_res_ce_sent();
        return conres_sent and init_ul_rrc_msg_flag;
      })) {
    test_logger.error("rnti={}: Unable to add UE. Timeout waiting for Init UL RRC Message or ConRes CE", rnti);
    return false;
  }

  // Store F1AP UE IDs in UE context.
  ue_ctxt.du_ue_id = int_to_gnb_du_ue_f1ap_id(
      cu_notifier.f1ap_ul_msgs.rbegin()->second.pdu.init_msg().value.init_ul_rrc_msg_transfer()->gnb_du_ue_f1ap_id);
  ue_ctxt.cu_ue_id = int_to_gnb_cu_ue_f1ap_id(next_cu_ue_id++);

  return true;
}

bool du_high_env_simulator::run_rrc_setup(rnti_t rnti)
{
  auto it = ues.find(rnti);
  if (it == ues.end()) {
    test_logger.error("rnti={}: Failed to run RRC Setup procedure. Cause: UE not found", rnti);
    return false;
  }
  const ue_sim_context& u = it->second;

  // Send DL RRC Message which contains RRC Setup and await UL RRC message (containing RRC Setup).
  f1ap_message msg = generate_dl_rrc_message_transfer(*u.du_ue_id, *u.cu_ue_id, srb_id_t::srb0, make_dummy_payload());
  return send_dl_rrc_msg_and_await_ul_rrc_msg(u, msg);
}

bool du_high_env_simulator::run_rrc_reject(rnti_t rnti)
{
  return run_ue_context_release(rnti, srb_id_t::srb0);
}

bool du_high_env_simulator::run_rrc_reestablishment(rnti_t rnti, rnti_t old_rnti, reestablishment_stage stop_at)
{
  auto it = ues.find(rnti);
  if (it == ues.end()) {
    test_logger.error("rnti={}: Failed to run RRC Reestablishment. Cause: UE not found", rnti);
    return false;
  }
  const ue_sim_context& u      = it->second;
  auto                  old_it = ues.find(old_rnti);
  if (old_it == ues.end()) {
    test_logger.error(
        "rnti={}: Failed to run RRC Reestablishment. Cause: Old UE with c-rnti={} not found", rnti, old_rnti);
    return false;
  }
  const ue_sim_context& old_u = old_it->second;

  // Generate DL RRC Message Transfer (containing RRC Reestablishment)
  f1ap_message msg = generate_dl_rrc_message_transfer(*u.du_ue_id, *u.cu_ue_id, srb_id_t::srb1, make_dummy_payload());
  msg.pdu.init_msg().value.dl_rrc_msg_transfer()->old_gnb_du_ue_f1ap_id_present = true;
  msg.pdu.init_msg().value.dl_rrc_msg_transfer()->old_gnb_du_ue_f1ap_id         = (uint64_t)old_u.du_ue_id.value();

  // Send RRC Reestablishment and await response.
  if (not send_dl_rrc_msg_and_await_ul_rrc_msg(u, msg)) {
    return false;
  }
  if (stop_at == reestablishment_stage::reest_complete) {
    return true;
  }

  // Run F1AP UE Context Modification procedure.
  msg = test_helpers::generate_ue_context_modification_request(*u.du_ue_id, *u.cu_ue_id, {}, {drb_id_t::drb1}, {});
  cu_notifier.f1ap_ul_msgs.clear();
  du_hi->get_f1ap_pdu_handler().handle_message(msg);
  bool ret = run_until([this]() { return not cu_notifier.f1ap_ul_msgs.empty(); });
  if (not ret) {
    test_logger.error("rnti={}: F1AP UE Context Modification Request not sent back to the CU-CP", u.rnti);
    return false;
  }
  if (not test_helpers::is_valid_ue_context_modification_response(
          cu_notifier.f1ap_ul_msgs.rbegin()->second, msg, test_helpers::ue_context_mod_context::reestablistment)) {
    test_logger.error("rnti={}: F1AP UE Context Modification Response sent back to the CU-CP is not valid", u.rnti);
    return false;
  }
  const asn1::f1ap::ue_context_mod_resp_s& resp =
      cu_notifier.f1ap_ul_msgs.rbegin()->second.pdu.successful_outcome().value.ue_context_mod_resp();
  EXPECT_FALSE(resp->drbs_failed_to_be_modified_list_present);

  // CU-CP sends RRC Reconfiguration and awaits RRC Reconfiguration Complete.
  msg = generate_dl_rrc_message_transfer(*u.du_ue_id, *u.cu_ue_id, srb_id_t::srb1, make_dummy_payload());
  if (not send_dl_rrc_msg_and_await_ul_rrc_msg(u, msg)) {
    return false;
  }

  return true;
}

bool du_high_env_simulator::await_dl_msg_sched(const ue_sim_context&   u,
                                               lcid_t                  lcid,
                                               std::optional<unsigned> max_slot_count)
{
  const auto& phy_cell = phy.cells[u.pcell_index];

  bool ret = run_until(
      [&]() {
        if (phy_cell.last_dl_res.has_value()) {
          return find_ue_pdsch_with_lcid(u.rnti, lcid, phy_cell.last_dl_res->dl_res.ue_grants()) != nullptr;
        }
        return false;
      },
      max_slot_count);
  if (not ret) {
    test_logger.error("rnti={}: Msg4 not sent to the PHY", u.rnti);
    return false;
  }
  return true;
}

bool du_high_env_simulator::send_dl_rrc_msg_and_await_ul_rrc_msg(const ue_sim_context& u, const f1ap_message& dl_msg)
{
  lcid_t dl_lcid = uint_to_lcid(dl_msg.pdu.init_msg().value.dl_rrc_msg_transfer()->srb_id);
  lcid_t ul_lcid = dl_lcid == LCID_SRB0 ? LCID_SRB1 : dl_lcid;

  du_hi->get_f1ap_pdu_handler().handle_message(dl_msg);

  // Wait for DL message to be sent to the PHY.
  if (not await_dl_msg_sched(u, dl_lcid)) {
    return false;
  }

  // Wait for DL message to be ACKed.
  unsigned dl_msg_k1 = 4;
  for (unsigned i = 0; i != dl_msg_k1; ++i) {
    run_slot();
  }

  // UE sends UL message. Wait until F1AP forwards UL RRC Message to CU-CP.
  cu_notifier.f1ap_ul_msgs.clear();
  u.sim->enqueue_ul_mac_sdu(ul_lcid, make_dummy_payload());
  bool     ret       = run_until([this]() { return not cu_notifier.f1ap_ul_msgs.empty(); });
  srb_id_t ul_srb_id = int_to_srb_id(ul_lcid);
  if (not ret or not test_helpers::is_ul_rrc_msg_transfer_valid(cu_notifier.f1ap_ul_msgs.rbegin()->second, ul_srb_id)) {
    test_logger.error("rnti={}: F1AP UL RRC Message not sent or is invalid", u.rnti);
    return false;
  }

  return true;
}

bool du_high_env_simulator::run_ue_context_setup(rnti_t rnti)
{
  auto it = ues.find(rnti);
  if (it == ues.end()) {
    return false;
  }
  auto& u = it->second;

  // DU receives UE Context Setup Request.
  cu_notifier.f1ap_ul_msgs.clear();
  f1ap_message msg = test_helpers::generate_ue_context_setup_request(
      *u.cu_ue_id,
      u.du_ue_id,
      u.srbs[LCID_SRB1].next_pdcp_sn++,
      {drb_id_t::drb1},
      {plmn_identity::test_value(), nr_cell_identity::create(0).value()});
  asn1::f1ap::ue_context_setup_request_s& cmd      = msg.pdu.init_msg().value.ue_context_setup_request();
  auto&                                   drb_item = cmd->drbs_to_be_setup_list[0].value().drbs_to_be_setup_item();
  auto&                                   drb_info = drb_item.qos_info.choice_ext().value().drb_info();
  drb_info.drb_qos.qos_characteristics.non_dyn_5qi().five_qi = 7U;
  drb_item.rlc_mode.value                                    = asn1::f1ap::rlc_mode_opts::rlc_um_bidirectional;
  // UE supports 256QAM.
  cmd->cu_to_du_rrc_info.ue_cap_rat_container_list =
      byte_buffer::create({0x10, 0xc9, 0x83, 0x40, 0x67, 0x40, 0x8e, 0x8c, 0xb4, 0x04, 0xbf, 0x1b, 0x07, 0x0a, 0x40,
                           0x00, 0x2c, 0x12, 0x62, 0xe0, 0x00, 0x30, 0x7e, 0x16, 0x00, 0x31, 0xbf, 0xf0, 0x01, 0x70,
                           0x00, 0x98, 0xa0, 0x51, 0x00, 0x00, 0x00, 0x04, 0x40, 0x02, 0xc6, 0x80, 0x30, 0x03, 0xd0,
                           0x38, 0xf2, 0x1c, 0xf8, 0x00, 0x01, 0x20, 0x20, 0x07, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x08,
                           0x05, 0x03, 0x60, 0x00, 0x03, 0x80, 0x40, 0x4a, 0xf8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                           0x39, 0x51, 0x40, 0x00, 0x40, 0x00, 0x02, 0x59, 0x65, 0x40, 0x0d, 0x2a, 0xaa, 0x1e, 0x00,
                           0x0e, 0x00, 0x1e, 0x00, 0x00, 0x00, 0x08, 0x01, 0x00, 0x20, 0x48, 0x14})
          .value();
  this->du_hi->get_f1ap_pdu_handler().handle_message(msg);

  // Wait until DU sends UE Context Setup Response and the whole RRC container is scheduled.
  constexpr unsigned max_slot_count   = 1000;
  const unsigned     srb1_pdu_size    = cmd->rrc_container.size();
  unsigned           srb1_bytes_sched = 0;
  for (unsigned i = 0; i != max_slot_count and (srb1_bytes_sched < srb1_pdu_size or cu_notifier.f1ap_ul_msgs.empty());
       ++i) {
    run_slot();

    const du_cell_index_t cell_idx = it->second.pcell_index;
    if (not phy.cells[cell_idx].last_dl_res.has_value()) {
      continue;
    }

    // Sum all the bytes scheduled for SRB1.
    const dl_msg_alloc* pdsch =
        find_ue_pdsch_with_lcid(rnti, LCID_SRB1, phy.cells[cell_idx].last_dl_res->dl_res.ue_grants());
    if (pdsch != nullptr) {
      for (const dl_msg_lc_info& lc_grant : pdsch->tb_list[0].lc_chs_to_sched) {
        if (lc_grant.lcid == LCID_SRB1) {
          srb1_bytes_sched += lc_grant.sched_bytes;
        }
      }
    }
  }

  if (cu_notifier.f1ap_ul_msgs.size() != 1) {
    // Response not sent back to CU-CP or too many responses were sent.
    test_logger.info("STATUS: No UE Context Setup Response was sent back to the CU-CP");
    return false;
  }
  if (not test_helpers::is_valid_ue_context_setup_response(cu_notifier.f1ap_ul_msgs.rbegin()->second, msg)) {
    // Bad response.
    test_logger.error("STATUS: UE Context Setup Response sent back to the CU-CP is not valid");
    return false;
  }
  if (srb1_bytes_sched < srb1_pdu_size) {
    // Not enough SRB1 bytes were scheduled for the RRC container.
    test_logger.error("STATUS: Not enough SRB1 bytes were scheduled for the RRC container ({} < {})",
                      srb1_bytes_sched,
                      srb1_pdu_size);
    return false;
  }

  // Await for Reconfiguration Complete that signals the UE config update completion.
  if (srb1_pdu_size > 0) {
    cu_notifier.f1ap_ul_msgs.clear();
    u.sim->enqueue_ul_mac_sdu(LCID_SRB1, make_dummy_payload());
    bool ret = run_until([this]() { return not cu_notifier.f1ap_ul_msgs.empty(); });
    if (not ret or
        not test_helpers::is_ul_rrc_msg_transfer_valid(cu_notifier.f1ap_ul_msgs.rbegin()->second, srb_id_t::srb1)) {
      test_logger.error("rnti={}: F1AP UL RRC Message not sent or is invalid", u.rnti);
      return false;
    }
  }

  return true;
}

bool du_high_env_simulator::run_ue_context_modification(rnti_t rnti, const byte_buffer& ue_capabilities)
{
  auto it = ues.find(rnti);
  if (it == ues.end()) {
    return false;
  }
  auto& u = it->second;

  // DU receives UE Context Modification Request carrying the UE capabilities.
  cu_notifier.f1ap_ul_msgs.clear();
  f1ap_message msg = test_helpers::generate_ue_context_modification_request(*u.du_ue_id, *u.cu_ue_id);
  asn1::f1ap::ue_context_mod_request_s& cmd        = msg.pdu.init_msg().value.ue_context_mod_request();
  cmd->cu_to_du_rrc_info_present                   = true;
  cmd->cu_to_du_rrc_info.ue_cap_rat_container_list = ue_capabilities.copy();
  this->du_hi->get_f1ap_pdu_handler().handle_message(msg);

  // Wait until the DU sends the UE Context Modification Response.
  if (not run_until([this]() { return not cu_notifier.f1ap_ul_msgs.empty(); })) {
    test_logger.error("rnti={}: No UE Context Modification Response was sent back to the CU-CP", rnti);
    return false;
  }
  if (not test_helpers::is_valid_ue_context_modification_response(cu_notifier.f1ap_ul_msgs.rbegin()->second, msg)) {
    test_logger.error("rnti={}: UE Context Modification Response sent back to the CU-CP is not valid", rnti);
    return false;
  }

  // CU-CP sends the RRC Reconfiguration. The DU takes its RLC delivery and the UL RRC message that follows as the
  // confirmation that the UE applied the new configuration, which takes the UE out of the fallback mode.
  cu_notifier.f1ap_ul_msgs.clear();
  msg = generate_dl_rrc_message_transfer(*u.du_ue_id, *u.cu_ue_id, srb_id_t::srb1, make_dummy_payload());
  return send_dl_rrc_msg_and_await_ul_rrc_msg(u, msg);
}

bool du_high_env_simulator::run_ue_context_release(rnti_t rnti, srb_id_t srb_id)
{
  auto it = ues.find(rnti);
  if (it == ues.end()) {
    return false;
  }
  auto& u = it->second;

  // Send UE Context Release Command which contains dummy RRC Release.
  cu_notifier.f1ap_ul_msgs.clear();
  f1ap_message msg = test_helpers::generate_ue_context_release_command(*u.cu_ue_id, *u.du_ue_id, srb_id);
  du_hi->get_f1ap_pdu_handler().handle_message(msg);

  // Await for RRC container to be scheduled in the MAC.
  lcid_t lcid = srb_id_to_lcid(srb_id);
  if (not await_dl_msg_sched(u, lcid, 120)) {
    return false;
  }

  // Wait for UE Context Release Complete.
  bool ret = run_until([this]() { return not cu_notifier.f1ap_ul_msgs.empty(); });
  if (not ret) {
    test_logger.error("Did not receive UE context release complete");
    return false;
  }
  if (not test_helpers::is_valid_ue_context_release_complete(cu_notifier.f1ap_ul_msgs.rbegin()->second, msg)) {
    test_logger.error("UE context release complete message is not valid");
    return false;
  }

  ues.erase(rnti);

  return true;
}

void du_high_env_simulator::run_slot()
{
  // Process any pending UE tasks (e.g. RLC PDUs from UEs).
  handle_slot_preamble_tasks();

  // Dispatch a slot indication to all cells in the L2 (fork work across cells).
  for (unsigned i = 0; i != du_high_cfg.ran.cells.size(); ++i) {
    du_hi->get_slot_handler(to_du_cell_index(i)).handle_slot_indication({next_slot, std::chrono::system_clock::now()});
  }

  // Wait for slot indication to be processed and the l2 results to be sent back to the l1 (join cell results, in this
  // case, with the join point being the test main thread).
  for (unsigned i = 0; i != du_high_cfg.ran.cells.size(); ++i) {
    constexpr unsigned max_count = 100000;
    for (unsigned count = 0; count < max_count and phy.cells[i].last_slot_res != next_slot.without_hyper_sfn();
         ++count) {
      // Process tasks dispatched to the test main thread (e.g. L2 slot result)
      workers.test_worker.run_pending_tasks();

      // Wait for tasks to arrive to test thread.
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    EXPECT_EQ(phy.cells[i].last_slot_res, next_slot.without_hyper_sfn())
        << fmt::format("Slot={} failed to be processed (last processed slot={}). Is there a deadlock?",
                       next_slot,
                       phy.cells[i].last_slot_res);
    const std::optional<mac_dl_sched_result>& dl_result = phy.cells[i].last_dl_res;
    if (dl_result.has_value()) {
      EXPECT_EQ(dl_result->slot, next_slot.without_hyper_sfn());
    }

    // Process results.
    handle_slot_results(to_du_cell_index(i));
  }

  // Signal pending tasks that a slot has completed.
  next_slot_signal.set();

  // Erase tasks that have completed.
  for (auto it = pending_tasks.begin(); it != pending_tasks.end();) {
    if (it->ready()) {
      it = pending_tasks.erase(it);
    } else {
      ++it;
    }
  }

  // Advance to next slot.
  ++next_slot;

  // Ensure the pending control executor does not get starved.
  workers.flush_pending_control_tasks();
}

void du_high_env_simulator::handle_slot_results(du_cell_index_t cell_index)
{
  auto& phy_cell = phy.cells[cell_index];

  // Auto-generate UCI indications.
  if (phy_cell.last_ul_res.has_value()) {
    const auto       ul_res = phy_cell.last_ul_res->ul_res;
    const slot_point sl_rx  = phy_cell.last_ul_res->slot;

    if (not ul_res.pucchs().empty()) {
      mac_uci_indication_message uci_ind =
          test_helpers::create_uci_indication(sl_rx, ul_res.pucchs().unsorted(), false);
      this->du_hi->get_control_info_handler(cell_index).handle_uci(uci_ind);
    }

    const auto pusch_list = ul_res.puschs();
    if (not pusch_list.empty()) {
      // The PUSCH grants are not contiguous in memory, so they are gathered before the indications are built.
      const static_vector<ul_sched_info, MAX_PUSCH_PDUS_PER_SLOT> puschs(pusch_list.begin(), pusch_list.end());

      mac_crc_indication_message crc_ind = test_helpers::create_crc_indication(sl_rx, puschs);
      if (not crc_modifier.is_empty()) {
        for (mac_crc_pdu& crc : crc_ind.crcs) {
          crc_modifier(crc);
        }
      }
      this->du_hi->get_control_info_handler(cell_index).handle_crc(crc_ind);

      std::optional<mac_uci_indication_message> uci_ind = create_pusch_uci_indication(sl_rx, puschs);
      if (uci_ind.has_value()) {
        this->du_hi->get_control_info_handler(cell_index).handle_uci(uci_ind.value());
      }
    }

    if (not ul_res.srss().empty()) {
      mac_srs_indication_message srs_ind = test_helpers::create_srs_indication(sl_rx, ul_res.srss(), srs_pos_aoa);
      this->du_hi->get_control_info_handler(cell_index).handle_srs(srs_ind);
    }
  }

  // Forward PDU data to the simulated UEs.
  if (phy_cell.last_dl_res.has_value()) {
    const auto ue_grants = phy_cell.last_dl_res->dl_res.ue_grants();

    if (phy_cell.last_dl_data.has_value()) {
      const auto& ue_pdus = phy_cell.last_dl_data->ue_pdus;
      for (unsigned pdu_idx = 0, sz = ue_pdus.size(); pdu_idx < sz; ++pdu_idx) {
        const mac_dl_data_result::dl_pdu& pdu   = ue_pdus[pdu_idx];
        const auto&                       grant = ue_grants[pdu_idx];
        auto                              ue_it = ues.find(grant.pdsch_cfg.rnti);
        if (ue_it == ues.end()) {
          test_logger.warning("rnti={}: Received DL PDUs for unknown UE", grant.pdsch_cfg.rnti);
          continue;
        }
        ue_sim_context& uectx = ue_it->second;
        uectx.sim->handle_dl_pdu(pdu);
      }
    }
  }
}

std::optional<mac_uci_indication_message>
du_high_env_simulator::create_pusch_uci_indication(slot_point sl_rx, span<const ul_sched_info> puschs)
{
  return test_helpers::create_uci_indication(sl_rx, puschs);
}

void du_high_env_simulator::schedule_task(async_task<void> task)
{
  if (task.ready()) {
    // Task is already completed.
    return;
  }

  // Convert async task to eager task and schedule it.
  pending_tasks.push_back(launch_async([t = std::move(task)](coro_context<eager_async_task<void>>& ctx) mutable {
    CORO_BEGIN(ctx);
    CORO_AWAIT(t);
    CORO_RETURN();
  }));
}

void du_high_env_simulator::run_until_all_pending_tasks_completion()
{
  while (not pending_tasks.empty()) {
    run_slot();
  }
}

async_task<void>
du_high_env_simulator::launch_ue_creation_task(rnti_t rnti, du_cell_index_t cell_index, bool assert_success)
{
  /// Note: This timeout needs to be higher than conRes timeout and the time for the DU to send init UL RRC message.
  static constexpr unsigned ue_creation_timeout = 500U;

  // Check if Init UL RRC Message has been sent for the given RNTI.
  // Note: We avoid re-checking messages that have already been checked via msgno.
  auto find_and_rem_init_ul_rrc_msg = [msgno = 0U](dummy_f1c_test_client& cu_notif, rnti_t rnti_val) mutable {
    std::unique_ptr<f1ap_message> ret;
    for (auto it = cu_notif.f1ap_ul_msgs.lower_bound(msgno); it != cu_notif.f1ap_ul_msgs.end(); ++it) {
      if (test_helpers::is_init_ul_rrc_msg_transfer_valid(it->second, rnti_val)) {
        ret = std::make_unique<f1ap_message>(it->second);
        cu_notif.f1ap_ul_msgs.erase(it);
        return ret;
      }
    }
    msgno = cu_notif.next_ul_message_number();
    return ret;
  };

  return launch_async([this,
                       rnti,
                       cell_index,
                       assert_success,
                       conres_sent = false,
                       count       = 0U,
                       find_and_rem_init_ul_rrc_msg,
                       init_ul_rrc_msg = std::unique_ptr<f1ap_message>{}](coro_context<async_task<void>>& ctx) mutable {
    CORO_BEGIN(ctx);

    // Check that UE does not already exist.
    if (ues.count(rnti) > 0) {
      report_fatal_error_if_not(assert_success, "rnti={}: UE already exists", rnti);
      CORO_EARLY_RETURN();
    }

    // Create UE sim context.
    report_fatal_error_if_not(
        ues.insert(std::make_pair(rnti,
                                  ue_sim_context{.rnti        = rnti,
                                                 .du_ue_id    = std::nullopt,
                                                 .cu_ue_id    = std::nullopt,
                                                 .pcell_index = cell_index,
                                                 .sim         = std::make_unique<du_high_ue_simulator>(
                                                     du_high_ue_simulator_config{rnti, cell_index, du_high_cfg},
                                                     du_hi_dependencies,
                                                     workers.test_worker)}))
            .second,
        "Unable to create UE sim context for rnti={}",
        rnti);

    // Forward UL-CCCH message.
    du_hi->get_pdu_handler().handle_rx_data_indication(
        test_helpers::create_ccch_message(next_slot.without_hyper_sfn(), rnti, cell_index));
    // Hold slots until Msg3 is decoded, so a stalled worker cannot expire ra-ContentionResolutionTimer.
    workers.flush_pending_msg3_pdus();

    for (count = 0; (not conres_sent or not init_ul_rrc_msg) and count < ue_creation_timeout; ++count) {
      // On every run_slot.
      CORO_AWAIT(next_slot_signal);

      // Wait for Init UL RRC Message to come out of the F1AP.
      if (not init_ul_rrc_msg) {
        init_ul_rrc_msg = find_and_rem_init_ul_rrc_msg(cu_notifier, rnti);
      }

      // Wait for ConRes CE to be scheduled.
      if (not conres_sent) {
        phy_cell_test_dummy& phy_cell = phy.cells[cell_index];
        if (phy_cell.last_dl_res.has_value()) {
          const auto ue_grants = phy_cell.last_dl_res->dl_res.ue_grants();
          if (find_ue_pdsch(rnti, ue_grants) != nullptr) {
            report_fatal_error_if_not(find_ue_pdsch_with_lcid(rnti, lcid_dl_sch_t::UE_CON_RES_ID, ue_grants) != nullptr,
                                      "rnti={}: UE ConRes not scheduled",
                                      rnti);
            conres_sent = true;
          }
        }
      }
    }
    report_fatal_error_if_not(not assert_success or (conres_sent and init_ul_rrc_msg),
                              "rnti={}: Unable to create UE. Timeout waiting for Init UL RRC Message or ConRes CE",
                              rnti);

    // Store F1AP UE IDs of the sim UE object.
    {
      auto du_ue_id =
          int_to_gnb_du_ue_f1ap_id(init_ul_rrc_msg->pdu.init_msg().value.init_ul_rrc_msg_transfer()->gnb_du_ue_f1ap_id);
      auto ue_it = ues.find(rnti);
      report_fatal_error_if_not(ue_it != ues.end(), "rnti={}: UE sim context not found", rnti);
      ue_sim_context& ue_ctxt  = ue_it->second;
      ue_ctxt.du_ue_id         = du_ue_id;
      ue_ctxt.cu_ue_id         = int_to_gnb_cu_ue_f1ap_id(next_cu_ue_id++);
      ue_ctxt.last_ul_f1ap_msg = std::move(init_ul_rrc_msg);
    }

    CORO_RETURN();
  });
}

async_task<void> du_high_env_simulator::launch_rrc_setup_task(rnti_t rnti, bool assert_success)
{
  const ue_sim_context* u = nullptr;
  return launch_async([this, rnti, assert_success, u](coro_context<async_task<void>>& ctx) mutable {
    CORO_BEGIN(ctx);

    // Find UE with matching RNTI.
    {
      auto it = ues.find(rnti);
      if (it == ues.end()) {
        test_logger.error("rnti={}: Failed to run RRC Setup procedure. Cause: UE not found", rnti);
        report_fatal_error_if_not(not assert_success, "rnti={}: UE not found", rnti);
        CORO_EARLY_RETURN();
      }
      u = &it->second;
    }

    if (u->last_ul_f1ap_msg != nullptr) {
      // Determine whether it is an RRC Setup or RRC Reject.
      if (test_helpers::get_du_to_cu_container(*u->last_ul_f1ap_msg).empty()) {
        // RRC container is empty, which means that a RRC Reject needs to be sent.
        report_fatal_error_if_not(
            not assert_success, "rnti={}: Failed RRC Setup procedure beause the DU-to-CU-RRC container is empty", rnti);
        CORO_AWAIT(launch_ue_context_release_task(rnti, srb_id_t::srb0));
        CORO_EARLY_RETURN();
      }
    }

    // Send DL RRC Message which contains RRC Setup and await response.
    test_logger.info("rnti={}: RRC Setup procedure starting...", rnti);
    CORO_AWAIT_VALUE(
        bool ret,
        launch_send_dl_rrc_msg_and_await_ul_rrc_msg_task(
            *u, generate_dl_rrc_message_transfer(*u->du_ue_id, *u->cu_ue_id, srb_id_t::srb0, make_dummy_payload())));
    if (not ret) {
      EXPECT_FALSE(assert_success) << fmt::format("rnti={}: Failed RRC Setup procedure", rnti);
      CORO_EARLY_RETURN();
    }
    test_logger.info("rnti={}: RRC Setup procedure completed", rnti);

    CORO_RETURN();
  });
}

async_task<void>
du_high_env_simulator::launch_ue_context_release_task(rnti_t rnti, srb_id_t srb_id, bool assert_success)
{
  const ue_sim_context* u = nullptr;
  return launch_async([this,
                       rnti,
                       srb_id,
                       u,
                       success = false,
                       assert_success,
                       msgno   = 0U,
                       rel_cmd = f1ap_message{},
                       rel_rx  = unique_function<bool()>{}](coro_context<async_task<void>>& ctx) mutable {
    CORO_BEGIN(ctx);

    {
      auto it = ues.find(rnti);
      if (it == ues.end()) {
        test_logger.error("rnti={}: Failed to run UE Context Release. Cause: UE not found", rnti);
        EXPECT_FALSE(assert_success) << fmt::format("rnti={}: UE not found", rnti);
        CORO_EARLY_RETURN();
      }
      u = &it->second;
    }

    {
      // Send UE Context Release Command which contains dummy RRC Release.
      msgno   = cu_notifier.next_ul_message_number();
      rel_cmd = test_helpers::generate_ue_context_release_command(*u->cu_ue_id, *u->du_ue_id, srb_id);
      du_hi->get_f1ap_pdu_handler().handle_message(rel_cmd);
    }

    // Await for RRC container to be scheduled in the MAC.
    CORO_AWAIT_VALUE(success, launch_await_dl_msg_sched_task(*u, srb_id_to_lcid(srb_id), 120));
    if (not success) {
      EXPECT_FALSE(assert_success) << fmt::format("rnti={}: RRC container not scheduled", rnti);
      CORO_EARLY_RETURN();
    }

    // Wait for UE Context Release Complete.
    rel_rx = [this, msgno, &rel_cmd]() mutable {
      auto it = std::find_if(
          cu_notifier.f1ap_ul_msgs.lower_bound(msgno), cu_notifier.f1ap_ul_msgs.end(), [&rel_cmd](const auto& pair) {
            return test_helpers::is_valid_ue_context_release_complete(pair.second, rel_cmd);
          });
      if (it != cu_notifier.f1ap_ul_msgs.end()) {
        cu_notifier.f1ap_ul_msgs.erase(it);
        return true;
      }
      msgno = cu_notifier.next_ul_message_number();
      return false;
    };
    CORO_AWAIT_VALUE(success, launch_run_until_task(std::move(rel_rx), 500));
    if (not success) {
      test_logger.error("Did not receive UE context release complete");
      EXPECT_FALSE(assert_success) << fmt::format("rnti={}: UE context release complete missing", rnti);
      CORO_EARLY_RETURN();
    }

    ues.erase(rnti);

    CORO_RETURN();
  });
}

async_task<bool> du_high_env_simulator::launch_await_dl_msg_sched_task(const ue_sim_context&   u,
                                                                       lcid_t                  lcid,
                                                                       std::optional<unsigned> max_slot_count)
{
  return launch_async(
      [this, &u, lcid, max_count = max_slot_count.value_or(1000), phy_cell = &phy.cells[u.pcell_index], count = 0U](
          coro_context<async_task<bool>>& ctx) mutable {
        CORO_BEGIN(ctx);

        for (count = 0U; count < max_count; ++count) {
          // Check LCID was scheduled for the given UE.
          if (phy_cell->last_dl_res.has_value()) {
            if (find_ue_pdsch_with_lcid(u.rnti, lcid, phy_cell->last_dl_res->dl_res.ue_grants()) != nullptr) {
              CORO_EARLY_RETURN(true);
            }
          }

          // Wait for next slot.
          CORO_AWAIT(next_slot_signal);
        }

        CORO_RETURN(false);
      });
}

async_task<bool> du_high_env_simulator::launch_send_dl_rrc_msg_and_await_ul_rrc_msg_task(const ue_sim_context& u,
                                                                                         const f1ap_message&   dl_msg)
{
  ocudu_assert(test_helpers::is_valid_dl_rrc_message_transfer(dl_msg), "Expected F1AP DL RRC Message");
  lcid_t                    dl_lcid   = uint_to_lcid(dl_msg.pdu.init_msg().value.dl_rrc_msg_transfer()->srb_id);
  lcid_t                    ul_lcid   = dl_lcid == LCID_SRB0 ? LCID_SRB1 : dl_lcid;
  static constexpr unsigned dl_msg_k1 = 4;

  return launch_async([this, &u, dl_msg, dl_lcid, ul_lcid, i = 0U, ul_msg_rx = unique_function<bool()>{}](
                          coro_context<async_task<bool>>& ctx) mutable {
    CORO_BEGIN(ctx);

    // Send DL RRC Message.
    du_hi->get_f1ap_pdu_handler().handle_message(dl_msg);

    // Wait until DL message is scheduled in the MAC.
    CORO_AWAIT(launch_await_dl_msg_sched_task(u, dl_lcid));

    // Wait for DL message to be ACKed.
    for (i = 0U; i != dl_msg_k1; ++i) {
      CORO_AWAIT(next_slot_signal);
    }

    // UE sends UL message. Await until F1AP forwards UL RRC Message to CU-CP.
    u.sim->enqueue_ul_mac_sdu(ul_lcid, make_dummy_payload());
    ul_msg_rx = [this, ul_lcid, msgno = cu_notifier.next_ul_message_number()]() mutable -> bool {
      for (auto it = cu_notifier.f1ap_ul_msgs.lower_bound(msgno); it != cu_notifier.f1ap_ul_msgs.end(); ++it) {
        if (test_helpers::is_ul_rrc_msg_transfer_valid(it->second, int_to_srb_id(ul_lcid))) {
          cu_notifier.f1ap_ul_msgs.erase(it);
          return true;
        }
      }
      msgno = cu_notifier.next_ul_message_number();
      return false;
    };
    CORO_AWAIT_VALUE(bool ret, launch_run_until_task(std::move(ul_msg_rx)));

    if (not ret) {
      test_logger.error("rnti={}: F1AP UL RRC Message not sent or is invalid", u.rnti);
    }

    CORO_RETURN(ret);
  });
}

async_task<bool> du_high_env_simulator::launch_run_until_task(unique_function<bool()> condition,
                                                              std::optional<unsigned> max_slot_count)
{
  static constexpr unsigned default_max_slot_count = 1000;
  return launch_async(
      [this, condition = std::move(condition), max_count = max_slot_count.value_or(default_max_slot_count), count = 0U](
          coro_context<async_task<bool>>& ctx) mutable {
        CORO_BEGIN(ctx);

        for (count = 0; count != max_count; ++count) {
          if (condition()) {
            CORO_EARLY_RETURN(true);
          }
          CORO_AWAIT(next_slot_signal);
        }

        CORO_RETURN(false);
      });
}

async_task<void> du_high_env_simulator::launch_rach_attempts_task(unsigned              nof_attempts,
                                                                  rach_attempts_result& result,
                                                                  unsigned              prach_ind_delay_slots,
                                                                  du_cell_index_t       cell_index)
{
  /// Note: This timeout needs to be higher than the number of slots that the requested PRACH occasions span.
  static constexpr unsigned rach_attempts_timeout = 2000U;

  /// State of a random access attempt that is waiting for its RAR.
  struct rach_attempt_context {
    mac_rach_indication ind;
    /// RA-RNTI that the RAR of this attempt is addressed to.
    rnti_t ra_rnti;
    /// Slot at which the RACH indication reaches the DU.
    slot_point tx_slot;
    /// Slot at which the attempt is given up.
    slot_point give_up_slot;
    /// Whether the RACH indication was already forwarded.
    bool sent = false;
  };

  const rach_config_common& rach_cfg = *du_high_cfg.ran.cells[cell_index].ran.ul_cfg_common.init_ul_bwp.rach_cfg_common;

  return launch_async([this,
                       nof_attempts,
                       cell_index,
                       prach_ind_delay_slots,
                       &result,
                       msg1_scs       = rach_cfg.msg1_scs,
                       ra_resp_window = unsigned{rach_cfg.rach_cfg_generic.ra_resp_window},
                       count          = 0U,
                       attempts = std::vector<rach_attempt_context>{}](coro_context<async_task<void>>& ctx) mutable {
    CORO_BEGIN(ctx);

    result = rach_attempts_result{};

    for (count = 0; (result.nof_attempts != nof_attempts or not attempts.empty()) and count != rach_attempts_timeout;
         ++count) {
      // On every run_slot.
      CORO_AWAIT(next_slot_signal);

      const slot_point           sl_tx    = next_slot.without_hyper_sfn();
      const phy_cell_test_dummy& phy_cell = phy.cells[cell_index];

      // Detect one contention-based preamble in the PRACH occasions of this slot.
      if (result.nof_attempts != nof_attempts and phy_cell.last_ul_res.has_value()) {
        for (const prach_occasion_info& occasion : phy_cell.last_ul_res->ul_res.prachs()) {
          rach_attempt_context& attempt = attempts.emplace_back();
          attempt.ind     = test_helpers::create_rach_indication(phy_cell.last_ul_res->slot, occasion, msg1_scs);
          const auto& occ = attempt.ind.occasions.front();
          attempt.ra_rnti = ra_helper::get_ra_rnti(occ.slot_index, occ.start_symbol, occ.frequency_index);
          attempt.tx_slot = attempt.ind.slot_rx + prach_ind_delay_slots;
          // [Implementation-defined] The scheduler enforces the RA window, so this only has to outlast it.
          attempt.give_up_slot = attempt.ind.slot_rx + 2 * ra_resp_window;
          if (++result.nof_attempts == nof_attempts) {
            break;
          }
        }
      }

      // Forward the RACH indications whose transport delay has elapsed.
      for (rach_attempt_context& attempt : attempts) {
        if (not attempt.sent and attempt.tx_slot <= sl_tx) {
          du_hi->get_rach_handler(cell_index).handle_rach_indication(attempt.ind);
          attempt.sent = true;
        }
      }

      // Resolve the attempts whose RAR the scheduler has sent.
      if (phy_cell.last_dl_res.has_value()) {
        for (const rar_information& rar : phy_cell.last_dl_res->dl_res.rar_grants()) {
          auto it = std::find_if(attempts.begin(), attempts.end(), [&rar](const rach_attempt_context& attempt) {
            return attempt.sent and attempt.ra_rnti == rar.pdsch_cfg.rnti;
          });
          if (it != attempts.end()) {
            attempts.erase(it);
            ++result.nof_rars_received;
          }
        }
      }

      // Give up on the attempts that got no RAR.
      attempts.erase(std::remove_if(attempts.begin(),
                                    attempts.end(),
                                    [sl_tx](const rach_attempt_context& a) { return a.give_up_slot <= sl_tx; }),
                     attempts.end());
    }
    report_fatal_error_if_not(result.nof_attempts == nof_attempts,
                              "Only {} of the {} requested PRACH occasions were detected before the timeout",
                              result.nof_attempts,
                              nof_attempts);

    CORO_RETURN();
  });
}

void du_high_env_simulator::handle_slot_preamble_tasks()
{
  // Handle any pending UE UL RLC SDUs.
  for (unsigned i = 0; i != du_high_cfg.ran.cells.size(); ++i) {
    mac_rx_data_indication rx_ind{.sl_rx = next_slot.without_hyper_sfn(), .cell_index = to_du_cell_index(i)};
    // Only process UEs with matching PCell.
    for (auto& [rnti, u] : ues) {
      if (u.pcell_index == i) {
        if (auto pdu_opt = u.sim->build_next_ul_mac_pdu(); pdu_opt.has_value()) {
          rx_ind.pdus.push_back(mac_rx_pdu{.rnti = rnti, .harq_id = 0, .pdu = std::move(pdu_opt.value())});
        }
      }
    }

    // Finally, forward MAC Rx indication to DU-high.
    if (not rx_ind.pdus.empty()) {
      du_hi->get_pdu_handler().handle_rx_data_indication(rx_ind);
    }
  }
}

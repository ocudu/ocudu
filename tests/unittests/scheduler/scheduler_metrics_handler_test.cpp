// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "lib/scheduler/config/cell_configuration.h"
#include "lib/scheduler/logging/cell_metrics_handler.h"
#include "tests/test_doubles/scheduler/scheduler_config_helper.h"
#include "tests/test_doubles/utils/test_rng.h"
#include "tests/unittests/scheduler/test_utils/config_generators.h"
#include "tests/unittests/scheduler/test_utils/indication_generators.h"
#include "ocudu/scheduler/config/scheduler_expert_config_factory.h"
#include "ocudu/scheduler/result/sched_result_grid.h"
#include <gtest/gtest.h>

using namespace ocudu;

class test_scheduler_cell_metrics_notifier : public scheduler_cell_metrics_notifier
{
public:
  unsigned                    period_slots = 1000;
  mutable slot_point_extended next_sl_report;
  scheduler_cell_metrics      last_report;

  scheduler_cell_metrics& get_next() override { return last_report; }

  void commit(scheduler_cell_metrics& ptr) override {}

  bool is_sched_report_required(slot_point_extended sl_tx) const override
  {
    if (not next_sl_report.valid()) {
      next_sl_report = sl_tx + period_slots - (sl_tx.count() % period_slots) - 1;
    }
    if (sl_tx >= next_sl_report) {
      next_sl_report += period_slots;
      return true;
    }
    return false;
  }
};

class test_scheduler_ue_metrics_notifier : public scheduler_metrics_notifier
{
public:
  scheduler_cell_metrics last_report;

  void report_metrics(const scheduler_cell_metrics& metrics) override { last_report = metrics; }
};

class scheduler_metrics_handler_tester : public ::testing::Test
{
protected:
  scheduler_metrics_handler_tester(
      std::chrono::milliseconds period = std::chrono::milliseconds{test_rng::uniform_int<unsigned>(2, 100)}) :
    report_period(period),
    cfg_mng{config_helpers::make_default_scheduler_expert_config()},
    cell_cfg(*cfg_mng.add_cell(sched_config_helper::make_default_sched_cell_configuration_request())),
    metrics(cell_cfg, sched_cell_configuration_request_message::metrics_config{&metrics_notif})
  {
    metrics_notif.period_slots = report_period.count() * get_nof_slots_per_subframe(cell_cfg.scs_common());
    metrics.handle_ue_creation(test_ue_index, to_rnti(0x4601), pci_t{0});
  }

  void run_slot(sched_slot_result_reader sched_res, std::chrono::microseconds latency = std::chrono::microseconds{0})
  {
    metrics.push_result(next_sl_tx, sched_res, latency);
    ++next_sl_tx;
    slot_count++;
  }

  void get_next_metric()
  {
    metrics_notif.last_report = {};
    sched_result sched_res;
    sched_res.dl.nof_dl_symbols = 14;
    sched_res.ul.nof_ul_symbols = 14;
    while (metrics_notif.last_report.ue_metrics.empty()) {
      run_slot(sched_res);
    }
  }

  std::chrono::milliseconds               report_period;
  test_scheduler_cell_metrics_notifier    metrics_notif;
  test_helpers::test_sched_config_manager cfg_mng;
  const cell_configuration&               cell_cfg;
  cell_metrics_handler                    metrics;
  du_ue_index_t test_ue_index = to_du_ue_index(test_rng::uniform_int<unsigned>(0, MAX_NOF_DU_UES - 1));

  slot_point_extended next_sl_tx{
      subcarrier_spacing::kHz15,
      test_rng::uniform_int<unsigned>(0, NOF_HYPER_SFNS * NOF_SFNS * NOF_SUBFRAMES_PER_FRAME - 1)};
  unsigned slot_count = 0;
};

TEST_F(scheduler_metrics_handler_tester, metrics_sent_with_defined_periodicity)
{
  unsigned nof_reports = test_rng::uniform_int<unsigned>(1, 10);
  ASSERT_TRUE(metrics_notif.last_report.ue_metrics.empty());

  // Discard first report, as it may have not enough slots.
  get_next_metric();
  ASSERT_LE(metrics_notif.last_report.nof_slots, report_period.count());
  unsigned last_slot_count = slot_count;

  for (unsigned i = 0; i != nof_reports; ++i) {
    get_next_metric();
    ASSERT_EQ(metrics_notif.last_report.ue_metrics.size(), 1);
    ASSERT_EQ(metrics_notif.last_report.nof_slots, report_period.count());
    ASSERT_EQ(slot_count - last_slot_count, report_period.count() * (i + 1));

    ASSERT_EQ(metrics_notif.last_report.ue_metrics[0].rnti, to_rnti(0x4601));
  }
}

TEST_F(scheduler_metrics_handler_tester, reports_nci_even_when_cells_share_pci)
{
  auto request            = sched_config_helper::make_default_sched_cell_configuration_request();
  request.cell_index      = to_du_cell_index(1);
  request.nci             = nr_cell_identity::create(gnb_id_t{411, 22}, 2).value();
  const auto* second_cell = cfg_mng.add_cell(request);
  ASSERT_NE(second_cell, nullptr);
  ASSERT_EQ(cell_cfg.params.pci, second_cell->params.pci);

  test_scheduler_cell_metrics_notifier notifier;
  notifier.period_slots = 1;
  cell_metrics_handler second_metrics(*second_cell,
                                      sched_cell_configuration_request_message::metrics_config{&notifier});
  sched_result         result;
  second_metrics.push_result(next_sl_tx, result, std::chrono::microseconds{0});
  EXPECT_EQ(request.nci, notifier.last_report.nci);
  EXPECT_NE(cell_cfg.nci, notifier.last_report.nci);
  EXPECT_EQ(second_cell->params.pci, notifier.last_report.pci);
}

TEST_F(scheduler_metrics_handler_tester, when_ue_metrics_disabled_then_only_cell_metrics_are_reported)
{
  test_scheduler_cell_metrics_notifier cell_only_notif;
  cell_only_notif.period_slots = report_period.count() * get_nof_slots_per_subframe(cell_cfg.scs_common());
  cell_metrics_handler cell_only_metrics(
      cell_cfg, sched_cell_configuration_request_message::metrics_config{&cell_only_notif, 64, false});
  cell_only_metrics.handle_ue_creation(test_ue_index, to_rnti(0x4601), pci_t{0});

  sched_result sched_res;
  sched_res.dl.nof_dl_symbols = 14;
  sched_res.ul.nof_ul_symbols = 14;

  // Drive enough slots to span at least two report periods.
  slot_point_extended sl = next_sl_tx;
  for (unsigned i = 0, e = 2 * cell_only_notif.period_slots; i != e; ++i) {
    cell_only_metrics.push_result(sl, sched_res, std::chrono::microseconds{0});
    ++sl;
  }

  ASSERT_GT(cell_only_notif.last_report.nof_slots, 0) << "Cell metrics must still be reported";
  ASSERT_FALSE(cell_only_notif.last_report.ue_metrics.empty()) << "UE metrics must still be computed";
  ASSERT_FALSE(cell_only_notif.last_report.report_ue_metrics) << "Per-UE reporting flag must be disabled";
}

TEST_F(scheduler_metrics_handler_tester, when_no_events_took_place_then_metrics_are_zero)
{
  this->get_next_metric();
  scheduler_ue_metrics ue_metrics = metrics_notif.last_report.ue_metrics[0];

  ASSERT_EQ(ue_metrics.rnti, to_rnti(0x4601));
  ASSERT_EQ(ue_metrics.dl_brate_kbps, 0);
  ASSERT_EQ(ue_metrics.ul_brate_kbps, 0);
  ASSERT_EQ(ue_metrics.dl_mcs, 0);
  ASSERT_EQ(ue_metrics.ul_mcs, 0);
  ASSERT_EQ(ue_metrics.dl_nof_ok, 0);
  ASSERT_EQ(ue_metrics.dl_nof_nok, 0);
  ASSERT_EQ(ue_metrics.ul_nof_ok, 0);
  ASSERT_EQ(ue_metrics.ul_nof_nok, 0);
  ASSERT_EQ(ue_metrics.pusch_snr_db, 0);
  ASSERT_EQ(ue_metrics.pusch_rsrp_db, -std::numeric_limits<float>::infinity());
  ASSERT_EQ(ue_metrics.pucch_snr_db, 0);
  ASSERT_EQ(ue_metrics.bsr, 0);

  // Check that the CQI and RI statistics have no observations.
  ASSERT_EQ(ue_metrics.cqi_stats.get_nof_observations(), 0);
  ASSERT_EQ(ue_metrics.dl_ri_stats.get_nof_observations(), 0);
  ASSERT_EQ(ue_metrics.ul_ri_stats.get_nof_observations(), 0);
}

// The reported PH is the floor of the average of the last reported PH interval, for negative and positive intervals
// alike: [-1, 0) dB is -1, not 0.
TEST_F(scheduler_metrics_handler_tester, last_phr_is_the_floor_of_the_interval_average)
{
  get_next_metric();
  const auto send_phr = [this](interval<int> ph) {
    ul_phr_indication_message phr_ind{};
    phr_ind.ue_index = test_ue_index;
    phr_ind.rnti     = to_rnti(0x4601);
    phr_ind.slot_rx  = next_sl_tx.without_hyper_sfn() - 1;
    phr_ind.phr.set_se_phr({.serv_cell_id = SERVING_PCELL_IDX,
                            .ph_type      = ph_field_type_t::type1,
                            .ph           = ph,
                            .p_cmax       = p_cmax_dbm_range{20, 21}});
    metrics.handle_ul_phr_indication(phr_ind);
  };

  struct test_case {
    interval<int> ph;
    int           expected_last_phr;
  };
  const test_case test_cases[] = {{{4, 5}, 4},
                                  {{0, 1}, 0},
                                  {{-1, 0}, -1},
                                  {{-6, -5}, -6},
                                  {{-32, -31}, -32},
                                  {{-32, -32}, -32},
                                  {{22, 24}, 23},
                                  {{36, 38}, 37},
                                  {{38, 38}, 38}};
  for (const test_case& tc : test_cases) {
    send_phr(tc.ph);
    get_next_metric();
    const auto& result = metrics_notif.last_report.ue_metrics[0];
    ASSERT_TRUE(result.last_phr.has_value());
    EXPECT_EQ(*result.last_phr, tc.expected_last_phr) << "PH interval " << tc.ph.start() << " to " << tc.ph.stop();
  }
}

TEST_F(scheduler_metrics_handler_tester, compute_nof_dl_oks_and_noks)
{
  unsigned nof_acks  = test_rng::uniform_int<unsigned>(1, 100);
  unsigned nof_nacks = test_rng::uniform_int<unsigned>(1, 100);

  for (unsigned i = 0; i != nof_acks; ++i) {
    metrics.handle_dl_harq_ack(test_ue_index, true, units::bytes{1});
  }
  for (unsigned i = 0; i != nof_nacks; ++i) {
    metrics.handle_dl_harq_ack(test_ue_index, false, units::bytes{1});
  }

  this->get_next_metric();
  scheduler_ue_metrics ue_metrics = metrics_notif.last_report.ue_metrics[0];
  ASSERT_EQ(ue_metrics.rnti, to_rnti(0x4601));
  ASSERT_EQ(ue_metrics.dl_nof_ok, nof_acks);
  ASSERT_EQ(ue_metrics.dl_nof_nok, nof_nacks);

  this->get_next_metric();
  ue_metrics = metrics_notif.last_report.ue_metrics[0];
  ASSERT_EQ(ue_metrics.rnti, to_rnti(0x4601));
  ASSERT_EQ(ue_metrics.dl_nof_ok, 0) << "Nof DL OKs not reset";
  ASSERT_EQ(ue_metrics.dl_nof_nok, 0) << "Nof DL NOKs not reset";
}

TEST_F(scheduler_metrics_handler_tester, compute_nof_ul_oks_and_noks)
{
  unsigned nof_acks  = test_rng::uniform_int<unsigned>(1, 100);
  unsigned nof_nacks = test_rng::uniform_int<unsigned>(1, 100);

  ul_crc_pdu_indication crc_pdu;
  crc_pdu.rnti           = to_rnti(0x4601);
  crc_pdu.ue_index       = test_ue_index;
  crc_pdu.tb_crc_success = true;
  for (unsigned i = 0; i != nof_acks; ++i) {
    metrics.handle_crc_indication(next_sl_tx.without_hyper_sfn() - 1, crc_pdu, units::bytes{1});
  }
  crc_pdu.tb_crc_success = false;
  for (unsigned i = 0; i != nof_nacks; ++i) {
    metrics.handle_crc_indication(next_sl_tx.without_hyper_sfn() - 1, crc_pdu, units::bytes{1});
  }

  this->get_next_metric();
  scheduler_ue_metrics ue_metrics = metrics_notif.last_report.ue_metrics[0];
  ASSERT_EQ(ue_metrics.rnti, to_rnti(0x4601));
  ASSERT_EQ(ue_metrics.pci, pci_t{0});
  ASSERT_EQ(ue_metrics.ul_nof_ok, nof_acks);
  ASSERT_EQ(ue_metrics.ul_nof_nok, nof_nacks);

  this->get_next_metric();
  ue_metrics = metrics_notif.last_report.ue_metrics[0];
  ASSERT_EQ(ue_metrics.rnti, to_rnti(0x4601));
  ASSERT_EQ(ue_metrics.ul_nof_ok, 0) << "Nof DL OKs not reset";
  ASSERT_EQ(ue_metrics.ul_nof_nok, 0) << "Nof DL NOKs not reset";
}

TEST_F(scheduler_metrics_handler_tester, compute_mcs)
{
  sch_mcs_index dl_mcs{test_rng::uniform_int<uint8_t>(1, 28)};
  sch_mcs_index ul_mcs{test_rng::uniform_int<uint8_t>(1, 28)};

  // Discard first report, as it may have not enough slots.
  get_next_metric();
  metrics_notif.last_report = {};

  sched_result_grid results{sched_result_grid_config{1}};
  results.reset_slot(0, 14, 14);
  const auto    res    = results.get_reader(0);
  dl_msg_alloc* dl_msg = results.get_builder(0).dl().ue_grants().emplace_back();
  ASSERT_NE(dl_msg, nullptr);
  dl_msg->pdsch_cfg.rnti = to_rnti(0x4601);
  auto&          cw      = dl_msg->pdsch_cfg.codewords.emplace_back();
  ul_sched_info* ul_msg  = results.get_builder(0).ul().puschs().emplace_back();
  ASSERT_NE(ul_msg, nullptr);
  ul_msg->pusch_cfg.rnti = to_rnti(0x4601);

  for (unsigned i = 0; i != report_period.count() and metrics_notif.last_report.nof_slots == 0; ++i) {
    cw.mcs_index                = dl_mcs;
    ul_msg->pusch_cfg.mcs_index = ul_mcs;
    run_slot(res);
  }

  scheduler_ue_metrics ue_metrics = metrics_notif.last_report.ue_metrics[0];
  ASSERT_EQ(ue_metrics.rnti, to_rnti(0x4601));
  ASSERT_EQ(ue_metrics.dl_mcs, dl_mcs);
  ASSERT_EQ(ue_metrics.ul_mcs, ul_mcs);

  this->get_next_metric();
  ue_metrics = metrics_notif.last_report.ue_metrics[0];
  ASSERT_EQ(ue_metrics.rnti, to_rnti(0x4601));
  ASSERT_EQ(ue_metrics.dl_mcs, 0) << "DL MCS not reset";
  ASSERT_EQ(ue_metrics.ul_mcs, 0) << "UL MCS not reset";
}

namespace {

/// RAN slices and PRBs of a DL and an UL grant of the test UE.
struct slice_grants {
  std::optional<uint8_t> dl_slice;
  unsigned               dl_prbs;
  std::optional<uint8_t> ul_slice;
  unsigned               ul_prbs;
};

} // namespace

TEST_F(scheduler_metrics_handler_tester, prbs_used_are_reported_per_slice)
{
  const rrm_policy_member member{plmn_identity::test_value(), s_nssai_t{slice_service_type{2}}};
  metrics.handle_slice_creation(ran_slice_id_t{1}, std::nullopt);
  metrics.handle_slice_creation(ran_slice_id_t{2}, member);

  // Discard first report, as it may have not enough slots.
  get_next_metric();
  metrics_notif.last_report = {};

  // Grants of the slice 2, of the slice 1, of no slice, and of a slice the handler does not know.
  const std::array<slice_grants, 4> grants    = {slice_grants{2, 10, 1, 4},
                                                 slice_grants{1, 3, 2, 5},
                                                 slice_grants{std::nullopt, 7, std::nullopt, 7},
                                                 slice_grants{9, 20, 9, 20}};
  unsigned                          nof_slots = 0;
  while (metrics_notif.last_report.nof_slots == 0) {
    ASSERT_LT(nof_slots, 1000U);
    sched_result_grid results{sched_result_grid_config{1}};
    results.reset_slot(0, 14, 14);
    for (const slice_grants& g : grants) {
      dl_msg_alloc* dl_msg = results.get_builder(0).dl().ue_grants().emplace_back();
      ASSERT_NE(dl_msg, nullptr);
      dl_msg->pdsch_cfg.rnti       = to_rnti(0x4601);
      dl_msg->pdsch_cfg.rbs        = vrb_interval{0, g.dl_prbs};
      dl_msg->context.ran_slice_id = g.dl_slice;
      ul_sched_info* ul_msg        = results.get_builder(0).ul().puschs().emplace_back();
      ASSERT_NE(ul_msg, nullptr);
      ul_msg->pusch_cfg.rnti       = to_rnti(0x4601);
      ul_msg->pusch_cfg.rbs        = vrb_interval{0, g.ul_prbs};
      ul_msg->context.ran_slice_id = g.ul_slice;
    }
    run_slot(results.get_reader(0));
    ++nof_slots;
  }

  const auto& slice_metrics = metrics_notif.last_report.slice_metrics;
  ASSERT_EQ(slice_metrics.size(), 2);
  auto find = [&](unsigned id) {
    return std::find_if(slice_metrics.begin(), slice_metrics.end(), [id](const scheduler_slice_metrics& m) {
      return m.slice_id == id;
    });
  };
  ASSERT_NE(find(1), slice_metrics.end());
  ASSERT_NE(find(2), slice_metrics.end());
  ASSERT_FALSE(find(1)->member.has_value());
  ASSERT_EQ(find(1)->tot_pdsch_prbs_used, 3 * nof_slots);
  ASSERT_EQ(find(1)->tot_pusch_prbs_used, 4 * nof_slots);
  ASSERT_EQ(find(2)->member, member);
  ASSERT_EQ(find(2)->tot_pdsch_prbs_used, 10 * nof_slots);
  ASSERT_EQ(find(2)->tot_pusch_prbs_used, 5 * nof_slots);

  // The counters are reset in every report.
  this->get_next_metric();
  ASSERT_EQ(metrics_notif.last_report.slice_metrics.size(), 2);
  for (const scheduler_slice_metrics& m : metrics_notif.last_report.slice_metrics) {
    ASSERT_EQ(m.tot_pdsch_prbs_used, 0);
    ASSERT_EQ(m.tot_pusch_prbs_used, 0);
  }
}

TEST_F(scheduler_metrics_handler_tester, when_a_slice_is_removed_then_it_is_reported_once_with_its_usage)
{
  const rrm_policy_member member{plmn_identity::test_value(), s_nssai_t{slice_service_type{2}}};
  metrics.handle_slice_creation(ran_slice_id_t{2}, member);

  // Discard first report, as it may have not enough slots.
  get_next_metric();
  metrics_notif.last_report = {};

  sched_result_grid results{sched_result_grid_config{1}};
  results.reset_slot(0, 14, 14);
  dl_msg_alloc* dl_msg = results.get_builder(0).dl().ue_grants().emplace_back();
  ASSERT_NE(dl_msg, nullptr);
  dl_msg->pdsch_cfg.rnti       = to_rnti(0x4601);
  dl_msg->pdsch_cfg.rbs        = vrb_interval{0, 6};
  dl_msg->context.ran_slice_id = 2;
  run_slot(results.get_reader(0));

  // The slice is removed, and another one takes its ID in the same report period.
  metrics.handle_slice_removal(ran_slice_id_t{2});
  const rrm_policy_member other_member{plmn_identity::test_value(), s_nssai_t{slice_service_type{3}}};
  metrics.handle_slice_creation(ran_slice_id_t{2}, other_member);

  this->get_next_metric();
  const auto& slice_metrics = metrics_notif.last_report.slice_metrics;
  ASSERT_EQ(slice_metrics.size(), 2);
  const auto removed = std::find_if(
      slice_metrics.begin(), slice_metrics.end(), [&](const scheduler_slice_metrics& m) { return m.member == member; });
  ASSERT_NE(removed, slice_metrics.end());
  ASSERT_EQ(removed->slice_id, 2);
  ASSERT_EQ(removed->tot_pdsch_prbs_used, 6);
  const auto created = std::find_if(slice_metrics.begin(), slice_metrics.end(), [&](const scheduler_slice_metrics& m) {
    return m.member == other_member;
  });
  ASSERT_NE(created, slice_metrics.end());
  ASSERT_EQ(created->slice_id, 2);
  ASSERT_EQ(created->tot_pdsch_prbs_used, 0);

  // The removed slice is not reported again.
  this->get_next_metric();
  ASSERT_EQ(metrics_notif.last_report.slice_metrics.size(), 1);
  ASSERT_EQ(metrics_notif.last_report.slice_metrics[0].member, other_member);
}

TEST_F(scheduler_metrics_handler_tester, mean_and_max_active_ues_are_reported_per_slice_and_reset_on_every_report)
{
  const rrm_policy_member member{plmn_identity::test_value(), s_nssai_t{slice_service_type{2}}};
  metrics.handle_slice_creation(ran_slice_id_t{1}, std::nullopt);
  metrics.handle_slice_creation(ran_slice_id_t{2}, member);

  // Discard first report, as it may have not enough slots.
  get_next_metric();

  // The slice 1 is sampled in four slots, the slice 2 is never sampled, and the slice 9 does not exist.
  metrics.handle_slice_active_ues(ran_slice_id_t{1}, 1, 0);
  metrics.handle_slice_active_ues(ran_slice_id_t{1}, 2, 0);
  metrics.handle_slice_active_ues(ran_slice_id_t{1}, 3, 0);
  metrics.handle_slice_active_ues(ran_slice_id_t{1}, 0, 4);
  metrics.handle_slice_active_ues(ran_slice_id_t{9}, 5, 5);

  this->get_next_metric();
  const auto& slice_metrics = metrics_notif.last_report.slice_metrics;
  ASSERT_EQ(slice_metrics.size(), 2);
  auto find = [&](unsigned id) {
    return std::find_if(slice_metrics.begin(), slice_metrics.end(), [id](const scheduler_slice_metrics& m) {
      return m.slice_id == id;
    });
  };
  ASSERT_NE(find(1), slice_metrics.end());
  ASSERT_NE(find(2), slice_metrics.end());
  ASSERT_FLOAT_EQ(find(1)->mean_active_ues_dl, 1.5F);
  ASSERT_FLOAT_EQ(find(1)->mean_active_ues_ul, 1.0F);
  ASSERT_EQ(find(1)->max_active_ues_dl, 3);
  ASSERT_EQ(find(1)->max_active_ues_ul, 4);
  ASSERT_EQ(find(2)->max_active_ues_dl, 0);
  ASSERT_EQ(find(2)->max_active_ues_ul, 0);
  ASSERT_FLOAT_EQ(find(2)->mean_active_ues_dl, 0.0F);
  ASSERT_FLOAT_EQ(find(2)->mean_active_ues_ul, 0.0F);

  // The samples do not carry over to the next report, which averages over its own samples only.
  metrics.handle_slice_active_ues(ran_slice_id_t{1}, 2, 0);
  this->get_next_metric();
  ASSERT_EQ(metrics_notif.last_report.slice_metrics.size(), 2);
  for (const scheduler_slice_metrics& m : metrics_notif.last_report.slice_metrics) {
    ASSERT_FLOAT_EQ(m.mean_active_ues_dl, m.slice_id == 1 ? 2.0F : 0.0F);
    ASSERT_FLOAT_EQ(m.mean_active_ues_ul, 0.0F);
    ASSERT_EQ(m.max_active_ues_dl, m.slice_id == 1 ? 2 : 0);
    ASSERT_EQ(m.max_active_ues_ul, 0);
  }
}

TEST_F(scheduler_metrics_handler_tester, when_a_slice_is_removed_then_its_mean_and_max_active_ues_are_reported_once)
{
  const rrm_policy_member member{plmn_identity::test_value(), s_nssai_t{slice_service_type{2}}};
  metrics.handle_slice_creation(ran_slice_id_t{2}, member);

  // Discard first report, as it may have not enough slots.
  get_next_metric();

  metrics.handle_slice_active_ues(ran_slice_id_t{2}, 2, 1);
  metrics.handle_slice_active_ues(ran_slice_id_t{2}, 4, 0);
  metrics.handle_slice_removal(ran_slice_id_t{2});

  // Sampling a removed slice has no effect.
  metrics.handle_slice_active_ues(ran_slice_id_t{2}, 7, 7);

  this->get_next_metric();
  ASSERT_EQ(metrics_notif.last_report.slice_metrics.size(), 1);
  ASSERT_EQ(metrics_notif.last_report.slice_metrics[0].member, member);
  ASSERT_FLOAT_EQ(metrics_notif.last_report.slice_metrics[0].mean_active_ues_dl, 3.0F);
  ASSERT_FLOAT_EQ(metrics_notif.last_report.slice_metrics[0].mean_active_ues_ul, 0.5F);
  ASSERT_EQ(metrics_notif.last_report.slice_metrics[0].max_active_ues_dl, 4);
  ASSERT_EQ(metrics_notif.last_report.slice_metrics[0].max_active_ues_ul, 1);
}

TEST_F(scheduler_metrics_handler_tester, compute_bitrate)
{
  units::bytes dl_tbs{test_rng::uniform_int<unsigned>(1, 1000)};
  units::bytes ul_tbs{test_rng::uniform_int<unsigned>(1, 1000)};

  // Slot with bytes ACKed.
  metrics.handle_dl_harq_ack(test_ue_index, true, dl_tbs);
  ul_crc_pdu_indication crc_pdu;
  crc_pdu.rnti           = to_rnti(0x4601);
  crc_pdu.ue_index       = test_ue_index;
  crc_pdu.tb_crc_success = true;
  metrics.handle_crc_indication(next_sl_tx.without_hyper_sfn() - 1, crc_pdu, ul_tbs);

  this->get_next_metric();
  unsigned             msec_elapsed = metrics_notif.last_report.nof_slots * next_sl_tx.nof_slots_per_subframe();
  scheduler_ue_metrics ue_metrics   = metrics_notif.last_report.ue_metrics[0];
  ASSERT_EQ(ue_metrics.rnti, to_rnti(0x4601));
  ASSERT_EQ(ue_metrics.pci, pci_t{0});
  ASSERT_EQ(ue_metrics.dl_brate_kbps, static_cast<double>(dl_tbs.value() * 8) / msec_elapsed);
  ASSERT_EQ(ue_metrics.ul_brate_kbps, static_cast<double>(ul_tbs.value() * 8) / msec_elapsed);

  // Slot with no ACKs.
  this->get_next_metric();
  ue_metrics = metrics_notif.last_report.ue_metrics[0];
  ASSERT_EQ(ue_metrics.rnti, to_rnti(0x4601));
  ASSERT_EQ(ue_metrics.dl_brate_kbps, 0) << "DL bitrate not reset";
  ASSERT_EQ(ue_metrics.ul_brate_kbps, 0) << "UL bitrate not reset";

  // Slot with bytes NACKed.
  metrics.handle_dl_harq_ack(test_ue_index, false, dl_tbs);
  crc_pdu.rnti           = to_rnti(0x4601);
  crc_pdu.ue_index       = test_ue_index;
  crc_pdu.tb_crc_success = false;
  metrics.handle_crc_indication(next_sl_tx.without_hyper_sfn() - 1, crc_pdu, ul_tbs);

  this->get_next_metric();
  ue_metrics = metrics_notif.last_report.ue_metrics[0];
  ASSERT_EQ(ue_metrics.rnti, to_rnti(0x4601));
  ASSERT_EQ(ue_metrics.dl_brate_kbps, 0) << "NACKs should not count for bitrate";
  ASSERT_EQ(ue_metrics.ul_brate_kbps, 0) << "NACKs should not count for bitrate";
}

TEST_F(scheduler_metrics_handler_tester, when_report_spans_no_slots_then_bitrates_are_zero)
{
  this->get_next_metric();

  // A report right after another spans no slots, e.g. when the cell is deactivated.
  metrics_notif.last_report = {};
  metrics.handle_dl_harq_ack(test_ue_index, true, units::bytes{100});
  metrics.handle_cell_deactivation();

  ASSERT_EQ(metrics_notif.last_report.nof_slots, 0);
  ASSERT_EQ(metrics_notif.last_report.ue_metrics.size(), 1);
  ASSERT_EQ(metrics_notif.last_report.ue_metrics[0].dl_brate_kbps, 0);
  ASSERT_EQ(metrics_notif.last_report.ue_metrics[0].ul_brate_kbps, 0);
}

TEST_F(scheduler_metrics_handler_tester, when_report_spans_less_than_a_subframe_then_bitrates_use_its_duration)
{
  // One slot of 30 kHz SCS, i.e. half a subframe, with no periodic report in between.
  next_sl_tx                   = slot_point_extended{subcarrier_spacing::kHz30, 0};
  metrics_notif.next_sl_report = next_sl_tx + 1000;
  metrics.handle_dl_harq_ack(test_ue_index, true, units::bytes{100});
  run_slot(sched_result{});
  metrics_notif.last_report = {};
  metrics.handle_cell_deactivation();

  ASSERT_EQ(metrics_notif.last_report.nof_slots, 1);
  ASSERT_EQ(metrics_notif.last_report.ue_metrics.size(), 1);
  ASSERT_EQ(metrics_notif.last_report.ue_metrics[0].dl_brate_kbps, 100 * 8 / 0.5);
}

TEST_F(scheduler_metrics_handler_tester, compute_latency_metric)
{
  using usecs                = std::chrono::microseconds;
  std::vector<usecs> samples = {usecs{10}, usecs{50}, usecs{150}, usecs{300}, usecs{500}};
  samples.resize(report_period.count());

  // Discard first report, as it may have not enough slots.
  get_next_metric();
  metrics_notif.last_report = {};

  sched_result sched_res;
  sched_res.dl.nof_dl_symbols = 14;
  sched_res.ul.nof_ul_symbols = 14;

  for (unsigned i = 0; i != samples.size(); ++i) {
    ASSERT_TRUE(metrics_notif.last_report.ue_metrics.empty());
    this->run_slot(sched_res, samples[i]);
  }
  ASSERT_FALSE(metrics_notif.last_report.ue_metrics.empty());
  scheduler_cell_metrics cell_metrics = metrics_notif.last_report;

  unsigned expected_avg = std::accumulate(samples.begin(), samples.end(), usecs{0}).count() / report_period.count();
  ASSERT_EQ(cell_metrics.average_decision_latency.count(), expected_avg);

  for (unsigned i = 0; i != cell_metrics.latency_histogram.size(); ++i) {
    unsigned expected = std::count_if(samples.begin(), samples.end(), [i](usecs u) {
      unsigned bin = u.count() / scheduler_cell_metrics::nof_usec_per_bin;
      bin          = std::min(bin, scheduler_cell_metrics::latency_hist_bins - 1);
      return bin == i;
    });
    ASSERT_EQ(cell_metrics.latency_histogram[i], expected);
  }
}

TEST_F(scheduler_metrics_handler_tester, when_ue_is_removed_mid_period_then_its_last_metrics_are_still_reported)
{
  unsigned nof_acks  = test_rng::uniform_int<unsigned>(1, 100);
  unsigned nof_nacks = test_rng::uniform_int<unsigned>(1, 100);

  ul_crc_pdu_indication crc_pdu;
  crc_pdu.rnti     = to_rnti(0x4601);
  crc_pdu.ue_index = test_ue_index;

  crc_pdu.tb_crc_success = true;
  for (unsigned i = 0; i != nof_acks; ++i) {
    metrics.handle_crc_indication(next_sl_tx.without_hyper_sfn() - 1, crc_pdu, units::bytes{1});
  }
  crc_pdu.tb_crc_success = false;
  for (unsigned i = 0; i != nof_nacks; ++i) {
    metrics.handle_crc_indication(next_sl_tx.without_hyper_sfn() - 1, crc_pdu, units::bytes{1});
  }

  // Remove the UE before the periodic report is generated.
  metrics.handle_ue_deletion(test_ue_index);

  // The next report must still carry the metrics accumulated by the removed UE.
  this->get_next_metric();
  ASSERT_EQ(metrics_notif.last_report.ue_metrics.size(), 1);
  scheduler_ue_metrics ue_metrics = metrics_notif.last_report.ue_metrics[0];
  ASSERT_EQ(ue_metrics.rnti, to_rnti(0x4601));
  ASSERT_EQ(ue_metrics.ul_nof_ok, nof_acks);
  ASSERT_EQ(ue_metrics.ul_nof_nok, nof_nacks);

  // The removed UE must not be reported again on subsequent reports.
  metrics_notif.last_report = {};
  sched_result sched_res;
  sched_res.dl.nof_dl_symbols = 14;
  sched_res.ul.nof_ul_symbols = 14;
  for (unsigned i = 0; i != report_period.count() * next_sl_tx.nof_slots_per_subframe(); ++i) {
    run_slot(sched_res);
  }
  ASSERT_TRUE(metrics_notif.last_report.ue_metrics.empty());
}

TEST_F(scheduler_metrics_handler_tester, compute_error_indications)
{
  metrics.handle_error_indication();
  metrics.handle_error_indication();
  this->get_next_metric();
  ASSERT_EQ(metrics_notif.last_report.nof_error_indications, 2);
  this->get_next_metric();
  ASSERT_EQ(metrics_notif.last_report.nof_error_indications, 0);
}

TEST_F(scheduler_metrics_handler_tester, failed_pdcch_allocs_are_accumulated_per_dl_ul_and_common)
{
  // Discard first report, as it may have not enough slots.
  get_next_metric();
  metrics_notif.last_report = {};

  // Per-slot failures: two DL (one of which in a common SearchSpace) and one common UL.
  sched_result sched_res;
  sched_res.dl.nof_dl_symbols               = 14;
  sched_res.ul.nof_ul_symbols               = 14;
  sched_res.failed_attempts.dl_pdcch        = 2;
  sched_res.failed_attempts.common_dl_pdcch = 1;
  sched_res.failed_attempts.ul_pdcch        = 1;
  sched_res.failed_attempts.common_ul_pdcch = 1;

  for (unsigned i = 0; i != report_period.count() and metrics_notif.last_report.nof_slots == 0; ++i) {
    run_slot(sched_res);
  }

  const scheduler_cell_metrics& report = metrics_notif.last_report;
  ASSERT_GT(report.nof_slots, 0);
  ASSERT_EQ(report.failed_dl_pdcch, report.nof_slots * 2);
  ASSERT_EQ(report.failed_common_dl_pdcch, report.nof_slots * 1);
  ASSERT_EQ(report.failed_ul_pdcch, report.nof_slots * 1);
  ASSERT_EQ(report.failed_common_ul_pdcch, report.nof_slots * 1);

  // Counters reset on the next report.
  this->get_next_metric();
  ASSERT_EQ(metrics_notif.last_report.failed_dl_pdcch, 0);
  ASSERT_EQ(metrics_notif.last_report.failed_common_dl_pdcch, 0);
  ASSERT_EQ(metrics_notif.last_report.failed_ul_pdcch, 0);
  ASSERT_EQ(metrics_notif.last_report.failed_common_ul_pdcch, 0);
}

class scheduler_metrics_handler_two_step_rach_tester : public ::testing::Test
{
protected:
  static constexpr unsigned MSGA_PREAMBLE_OFFSET = 60;

  static sched_cell_configuration_request_message make_two_step_rach_req()
  {
    auto  req  = sched_config_helper::make_default_sched_cell_configuration_request();
    auto& rach = *req.ran.ul_cfg_common.init_ul_bwp.rach_cfg_common;
    // Reserve preamble IDs [60, 64) for 2-step CB RACH.
    rach.nof_cb_preambles_per_ssb = MSGA_PREAMBLE_OFFSET;
    rach.two_step_rach_cfg.emplace();
    return req;
  }

  scheduler_metrics_handler_two_step_rach_tester() :
    cfg_mng{config_helpers::make_default_scheduler_expert_config()},
    cell_cfg(*cfg_mng.add_cell(make_two_step_rach_req())),
    metrics(cell_cfg, sched_cell_configuration_request_message::metrics_config{&metrics_notif})
  {
    // Force the very first push_result() call to trigger a report.
    metrics_notif.period_slots = 1;
  }

  test_scheduler_cell_metrics_notifier    metrics_notif;
  test_helpers::test_sched_config_manager cfg_mng;
  const cell_configuration&               cell_cfg;
  cell_metrics_handler                    metrics;
};

/// Detected PRACH preambles whose ID falls in the 2-step RACH (MsgA) range must be counted separately via
/// \c two_step_prachs_detected, while \c total_prach_preambles keeps counting every detected preamble regardless of
/// RACH type.
TEST_F(scheduler_metrics_handler_two_step_rach_tester, two_step_prach_preambles_are_counted_separately)
{
  const slot_point          sl_tx{to_numerology_value(cell_cfg.scs_common()), 0};
  const slot_point_extended sl_tx_ext{cell_cfg.scs_common(), 0};

  const rach_indication_message::preamble msg1_preamble = test_helper::create_preamble(0, to_rnti(0x4601));
  const rach_indication_message::preamble msga_preamble =
      test_helper::create_preamble(MSGA_PREAMBLE_OFFSET, to_rnti(0x4602));
  const rach_indication_message::preamble preambles[] = {msg1_preamble, msga_preamble};
  metrics.handle_rach_occasion(sl_tx, preambles, ssb_id_t{0});

  sched_result sched_res;
  sched_res.dl.nof_dl_symbols = 14;
  sched_res.ul.nof_ul_symbols = 14;
  metrics.push_result(sl_tx_ext, sched_res, std::chrono::microseconds{0});

  ASSERT_EQ(metrics_notif.last_report.total_prach_preambles, 2);
  ASSERT_EQ(metrics_notif.last_report.two_step_prachs_detected, 1);
}

class scheduler_metrics_handler_prach_per_ssb_tester : public ::testing::Test
{
protected:
  static sched_cell_configuration_request_message make_three_ssb_req()
  {
    auto req = sched_config_helper::make_default_sched_cell_configuration_request();
    // SSB 0, 1 and 2 are transmitted (L_max=4, the left most bit is SSB 0).
    req.ran.ssb_cfg.ssb_beams = ssb_beam_mapping(ssb_bitmap_t(0b1110, 4));
    return req;
  }

  scheduler_metrics_handler_prach_per_ssb_tester() :
    cfg_mng{config_helpers::make_default_scheduler_expert_config()},
    cell_cfg(*cfg_mng.add_cell(make_three_ssb_req())),
    metrics(cell_cfg, sched_cell_configuration_request_message::metrics_config{&metrics_notif})
  {
    // Report on every push_result() call.
    metrics_notif.period_slots = 1;
  }

  /// Registers a PRACH occasion with \c nof_preambles detected preambles.
  void detect_occasion(std::optional<ssb_id_t> ssb_index, unsigned nof_preambles)
  {
    std::vector<rach_indication_message::preamble> preambles;
    for (unsigned i = 0; i != nof_preambles; ++i) {
      preambles.push_back(test_helper::create_preamble(i, to_rnti(0x4601 + i)));
    }
    metrics.handle_rach_occasion(next_sl_tx.without_hyper_sfn(), preambles, ssb_index);
  }

  void push_slot()
  {
    sched_result sched_res;
    sched_res.dl.nof_dl_symbols = 14;
    sched_res.ul.nof_ul_symbols = 14;
    metrics.push_result(next_sl_tx, sched_res, std::chrono::microseconds{0});
    ++next_sl_tx;
  }

  test_scheduler_cell_metrics_notifier    metrics_notif;
  test_helpers::test_sched_config_manager cfg_mng;
  const cell_configuration&               cell_cfg;
  cell_metrics_handler                    metrics;
  slot_point_extended                     next_sl_tx{subcarrier_spacing::kHz15, 0};
};

TEST_F(scheduler_metrics_handler_prach_per_ssb_tester, prach_preambles_are_reported_per_ssb_and_reset_per_report)
{
  detect_occasion(ssb_id_t{1}, 2);
  detect_occasion(ssb_id_t{1}, 1);
  detect_occasion(ssb_id_t{2}, 1);
  push_slot();
  ASSERT_EQ(metrics_notif.last_report.prach_preambles_per_ssb, (std::vector<unsigned>{0, 3, 1}));

  // Counters reset on the next report, which still lists every transmitted SSB.
  push_slot();
  ASSERT_EQ(metrics_notif.last_report.prach_preambles_per_ssb, (std::vector<unsigned>{0, 0, 0}));
}

TEST_F(scheduler_metrics_handler_prach_per_ssb_tester, prach_on_a_non_transmitted_ssb_is_ignored)
{
  detect_occasion(ssb_id_t{3}, 1);
  push_slot();
  ASSERT_EQ(metrics_notif.last_report.prach_preambles_per_ssb, (std::vector<unsigned>{0, 0, 0}));
  ASSERT_EQ(metrics_notif.last_report.total_prach_preambles, 1);
}

/// The preambles of an occasion associated with no SS/PBCH block are still detected preambles.
TEST_F(scheduler_metrics_handler_prach_per_ssb_tester, prach_of_an_occasion_without_ssb_is_counted_in_the_total_only)
{
  detect_occasion(std::nullopt, 2);
  detect_occasion(ssb_id_t{0}, 1);
  push_slot();
  ASSERT_EQ(metrics_notif.last_report.prach_preambles_per_ssb, (std::vector<unsigned>{1, 0, 0}));
  ASSERT_EQ(metrics_notif.last_report.total_prach_preambles, 3);
}

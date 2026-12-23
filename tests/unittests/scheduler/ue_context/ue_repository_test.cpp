// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "lib/scheduler/config/sched_config_manager.h"
#include "lib/scheduler/support/dmrs_helpers.h"
#include "lib/scheduler/support/sch_pdu_builder.h"
#include "lib/scheduler/ue_context/ue_cell_repository.h"
#include "lib/scheduler/ue_context/ue_repository.h"
#include "tests/ocudu_test_requirements.h"
#include "tests/test_doubles/scheduler/scheduler_config_helper.h"
#include "tests/unittests/scheduler/test_utils/config_generators.h"
#include "tests/unittests/scheduler/test_utils/dummy_test_components.h"
#include "ocudu/mac/mac_pdu_format.h"
#include "ocudu/ran/csi_report/csi_report_config_helpers.h"
#include "ocudu/ran/csi_report/csi_report_on_pucch_helpers.h"
#include "ocudu/ran/csi_report/csi_report_on_pusch_helpers.h"
#include "ocudu/scheduler/config/cg_builder_params.h"
#include "ocudu/scheduler/config/ran_cell_config_helper.h"
#include "ocudu/scheduler/config/scheduler_expert_config_factory.h"
#include "ocudu/scheduler/config/serving_cell_config_factory.h"
#include <gtest/gtest.h>
#include <limits>

using namespace ocudu;

/// Test suit to hold context which are required to test a UE cell implementation.
class sched_ue_test : public ::testing::Test
{
protected:
  /// \param[in] cg_cfg Configured Grant of the cell, if any. The UE gets one too when the cell has it.
  explicit sched_ue_test(const std::optional<cg_builder_params>& cg_cfg = std::nullopt) :
    expert_cfg(config_helpers::make_default_scheduler_expert_config()),
    cfg_mng(scheduler_config{expert_cfg, metric_notif}),
    sched_cfg([this, &cg_cfg]() {
      auto req                = sched_config_helper::make_default_sched_cell_configuration_request(builder_params);
      req.ran.init_bwp.cg_cfg = cg_cfg;
      if (cg_cfg.has_value()) {
        req.rrm.cg = make_cell_cg_rrm_config(req.ran);
      }
      return req;
    }()),
    cell_cfg(*cfg_mng.add_cell(sched_cfg)),
    serv_cell_cfg(config_helpers::make_default_ue_cell_config(cell_cfg.params).serv_cell_cfg),
    ue_db(expert_cfg.ue)
  {
    ue_db.register_cell(cell_ues);

    sched_ue_creation_request_message ue_req = sched_config_helper::create_default_sched_ue_creation_request(
        cell_cfg.params, std::array<lcid_t, 3>{lcid_t::LCID_SRB1, lcid_t::LCID_SRB2, lcid_t::LCID_MIN_DRB});
    ue_config_update_event  ev     = cfg_mng.add_ue(ue_req);
    const ue_configuration& ue_cfg = ev.next_config();
    ue_db.add_ue(ue_cfg, {sched_config_helper::to_ue_creation_mode(ue_req), ue_req.ul_ccch_slot_rx});
    ev.notify_completion();
  }

  pdsch_config_params get_pdsch_cfg_params(const ue_cell&                               ue_cc,
                                           const pdsch_time_domain_resource_allocation& pdsch_td_cfg,
                                           dci_dl_rnti_config_type                      dci_type)
  {
    switch (dci_type) {
      case dci_dl_rnti_config_type::c_rnti_f1_0:
        return sched_helper::get_pdsch_config_f1_0_c_rnti(cell_cfg, ue_cc.cfg().pdsch_nof_oh_prb(), pdsch_td_cfg);
      case dci_dl_rnti_config_type::c_rnti_f1_1:
        return sched_helper::get_pdsch_config_f1_1_c_rnti(cell_cfg,
                                                          cell_cfg.bwp_res[to_bwp_id(0)].dl().pdsch.dmrs_add_pos,
                                                          cell_cfg.bwp_res[to_bwp_id(0)].dl().pdsch.dmrs_max_len,
                                                          ue_cc.cfg().bwp(to_bwp_id(0)).dl.ue_cfg()->pdsch.mcs_table,
                                                          ue_cc.cfg().pdsch_nof_oh_prb(),
                                                          pdsch_td_cfg,
                                                          ue_cc.channel_state_manager().get_nof_dl_layers());
      default:
        report_fatal_error("Unsupported PDCCH DCI DL format");
    }
  }

  pusch_config_params get_pusch_cfg_params(const ue_cell&                               ue_cc,
                                           const pusch_time_domain_resource_allocation& pusch_td_cfg,
                                           dci_ul_rnti_config_type                      dci_type)
  {
    // In the following, we allocate extra bits to account for the possible UCI overhead. At this point, we don't
    // differentiate between HARQ-ACK bits and CSI bits, which would be necessary to compute the beta-offset values.
    // Here, we only need to allocate some extra space.
    const unsigned uci_bits_overallocation = 20U;
    const bool     is_csi_report_slot      = false;

    switch (dci_type) {
      case dci_ul_rnti_config_type::c_rnti_f0_0:
        return get_pusch_config_f0_0_c_rnti(cell_cfg,
                                            &ue_cc.cfg(),
                                            ue_cc.cfg().bwp(ue_cc.active_bwp_id()).ul.common(),
                                            pusch_td_cfg,
                                            uci_bits_overallocation,
                                            is_csi_report_slot);
      case dci_ul_rnti_config_type::c_rnti_f0_1:
        return get_pusch_config_f0_1_c_rnti(ue_cc.cfg(),
                                            pusch_td_cfg,
                                            get_su_pusch_dmrs_ports(ue_cc.channel_state_manager().get_nof_ul_layers()),
                                            std::nullopt,
                                            uci_bits_overallocation,
                                            is_csi_report_slot);
      default:
        report_fatal_error("Unsupported PDCCH DCI UL format");
    }
  }

  scheduler_expert_config                  expert_cfg;
  sched_cfg_dummy_notifier                 metric_notif;
  cell_config_builder_params               builder_params;
  sched_config_manager                     cfg_mng;
  sched_cell_configuration_request_message sched_cfg;
  const cell_configuration&                cell_cfg;
  serving_cell_config                      serv_cell_cfg;
  ocudulog::basic_logger&                  logger = ocudulog::fetch_basic_logger("SCHED");
  ue_cell_repository                       cell_ues{cell_cfg, nullptr};
  ue_repository                            ue_db;
};

TEST_F(sched_ue_test, when_dl_nof_prb_allocated_increases_estimated_dl_rate_increases)
{
  auto&  ue_cc        = ue_db[to_du_ue_index(0)].get_pcell();
  double current_rate = 0;

  // We keep MCS constant for this test.
  const sch_mcs_index ue_mcs = 28;
  // Assume the DCI type to be format 1_1.
  const dci_dl_rnti_config_type dci_type = dci_dl_rnti_config_type::c_rnti_f1_1;

  for (unsigned nof_prbs = 0; nof_prbs < MAX_NOF_PRBS; ++nof_prbs) {
    for (const auto& pdsch_td_cfg :
         ue_cc.cfg().cell_cfg_common.params.dl_cfg_common.init_dl_bwp.pdsch_common.pdsch_td_alloc_list) {
      const pdsch_config_params pdsch_cfg      = get_pdsch_cfg_params(ue_cc, pdsch_td_cfg, dci_type);
      const double              estimated_rate = ue_cc.get_estimated_dl_rate(pdsch_cfg, ue_mcs, nof_prbs);
      ASSERT_GE(estimated_rate, current_rate);
      current_rate = estimated_rate;
    }
  }
}

TEST_F(sched_ue_test, when_mcs_increases_estimated_dl_rate_increases)
{
  auto& ue_cc = ue_db[to_du_ue_index(0)].get_pcell();

  // Maximum MCS value for 64QAM MCS table.
  const sch_mcs_index max_mcs = 28;

  double current_rate = 0;

  // We keep nof. PRBs allocated constant for this test.
  const unsigned nof_prbs = 20;
  // Assume the DCI type to be format 1_1.
  const dci_dl_rnti_config_type dci_type = dci_dl_rnti_config_type::c_rnti_f1_1;

  for (sch_mcs_index ue_mcs = 1; ue_mcs < max_mcs; ++ue_mcs) {
    for (const auto& pdsch_td_cfg :
         ue_cc.cfg().cell_cfg_common.params.dl_cfg_common.init_dl_bwp.pdsch_common.pdsch_td_alloc_list) {
      const pdsch_config_params pdsch_cfg      = get_pdsch_cfg_params(ue_cc, pdsch_td_cfg, dci_type);
      const double              estimated_rate = ue_cc.get_estimated_dl_rate(pdsch_cfg, ue_mcs, nof_prbs);
      // NOTE: In case of 64QAM MCS table MCS 17 has lower spectral density than MCS 16 but the estimated bitrate will
      // remain equal hence its required to use the check greater than or equal below.
      ASSERT_GE(estimated_rate, current_rate);
      current_rate = estimated_rate;
    }
  }
}

TEST_F(sched_ue_test, when_ul_nof_prb_allocated_increases_estimated_ul_rate_increases)
{
  auto&  ue_cc        = ue_db[to_du_ue_index(0)].get_pcell();
  double current_rate = 0;

  // We keep MCS constant for this test.
  const sch_mcs_index ue_mcs = 15;
  // Assume the DCI type to be format 0_1.
  const dci_ul_rnti_config_type dci_type = dci_ul_rnti_config_type::c_rnti_f0_1;

  for (unsigned nof_prbs = 0; nof_prbs < MAX_NOF_PRBS; ++nof_prbs) {
    for (const auto& pusch_td_cfg :
         ue_cc.cfg().cell_cfg_common.params.ul_cfg_common.init_ul_bwp.pusch_cfg_common->pusch_td_alloc_list) {
      const pusch_config_params pusch_cfg      = get_pusch_cfg_params(ue_cc, pusch_td_cfg, dci_type);
      const double              estimated_rate = ue_cc.get_estimated_ul_rate(pusch_cfg, ue_mcs, nof_prbs);
      ASSERT_GE(estimated_rate, current_rate);
      current_rate = estimated_rate;
    }
  }
}

TEST_F(sched_ue_test, when_mcs_increases_estimated_ul_rate_increases)
{
  auto& ue_cc = ue_db[to_du_ue_index(0)].get_pcell();

  // Maximum MCS value for 64QAM MCS table.
  const sch_mcs_index max_mcs = 28;

  double current_rate = 0;

  // We keep nof. PRBs allocated constant for this test.
  const unsigned nof_prbs = 20;
  // Assume the DCI type to be format 0_1.
  const dci_ul_rnti_config_type dci_type = dci_ul_rnti_config_type::c_rnti_f0_1;

  for (sch_mcs_index ue_mcs = 1; ue_mcs < max_mcs; ++ue_mcs) {
    for (const auto& pusch_td_cfg :
         ue_cc.cfg().cell_cfg_common.params.ul_cfg_common.init_ul_bwp.pusch_cfg_common->pusch_td_alloc_list) {
      const pusch_config_params pusch_cfg      = get_pusch_cfg_params(ue_cc, pusch_td_cfg, dci_type);
      const double              estimated_rate = ue_cc.get_estimated_ul_rate(pusch_cfg, ue_mcs, nof_prbs);
      // NOTE: In case of 64QAM MCS table MCS 17 has lower spectral density than MCS 16 but the estimated bitrate will
      // remain equal hence its required to use the check greater than or equal below.
      ASSERT_GE(estimated_rate, current_rate);
      current_rate = estimated_rate;
    }
  }
}

/// A CRC report for a PUSCH, together with whether the UE cell should take the PUSCH as transmitted.
struct crc_dtx_test_params {
  std::string          name;
  bool                 is_cg;
  bool                 crc_ok;
  std::optional<float> sinr_dB;
  /// False if the CRC should be taken as a DTX, i.e. the UE did not transmit.
  bool pusch_transmitted;
};

/// Formatter for CRC DTX params, used by gtest. Avoids the fallback raw-byte printer, which reads uninitialized padding
/// bytes.
void PrintTo(const crc_dtx_test_params& value, ::std::ostream* os)
{
  *os << value.name;
}

class ue_cell_crc_dtx_test : public sched_ue_test, public ::testing::WithParamInterface<crc_dtx_test_params>
{
protected:
  ue_cell_crc_dtx_test() : sched_ue_test(cg_builder_params{}) {}
};

TEST_P(ue_cell_crc_dtx_test, crc_ko_on_cg_pusch_is_dtx_only_when_the_sinr_is_low_or_invalid)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-BW-16-3");

  // The SINR values of the test cases are chosen around the default threshold.
  ASSERT_EQ(cell_cfg.expert_cfg.ue.cg_pusch_sinr_threshold_dB, -8.0F);

  ue_cell& ue_cc = ue_db[to_du_ue_index(0)].get_pcell();
  ASSERT_TRUE(ue_cc.cfg().has_cg()) << "the UE has no CG configured";
  // The CG HARQ processes are only reserved by a reconfiguration, as a UE gets its CG together with its first DRB.
  ue_cc.handle_reconfiguration_request(ue_cc.cfg());

  // A CG PUSCH is never retransmitted, so its HARQ process is allocated with no retransmissions.
  const slot_point pdcch_slot{cell_cfg.scs_common(), 0};
  const slot_point pusch_slot = pdcch_slot + 4;
  const unsigned   max_retxs  = 0;
  const auto       h_ul =
      GetParam().is_cg
                ? ue_cc.harqs.alloc_ul_harq(pdcch_slot,
                                      pusch_slot,
                                      max_retxs,
                                      cg_harq_alloc_params{.harq_id = to_harq_id(0), .cg_harq_timeout = 160})
                : ue_cc.harqs.alloc_ul_harq(pdcch_slot, pusch_slot, max_retxs);
  ASSERT_TRUE(h_ul.has_value());
  ASSERT_EQ(h_ul->is_cg(), GetParam().is_cg);

  const ul_crc_pdu_indication crc{.rnti           = ue_cc.rnti(),
                                  .ue_index       = ue_cc.ue_index,
                                  .harq_id        = h_ul->id(),
                                  .tb_crc_success = GetParam().crc_ok,
                                  .ul_sinr_dB     = GetParam().sinr_dB};
  const auto                  outcome = ue_cc.handle_crc_pdu(pusch_slot, crc);
  ASSERT_TRUE(outcome.has_value()) << "the CRC was not attributed to the HARQ process of the PUSCH";
  EXPECT_EQ(outcome->is_cg, GetParam().is_cg);
  EXPECT_EQ(outcome->pusch_transmitted, GetParam().pusch_transmitted)
      << (GetParam().pusch_transmitted ? "the CRC was wrongly taken as a DTX" : "the CRC was not taken as a DTX");
  if (not GetParam().pusch_transmitted) {
    EXPECT_EQ(outcome->tbs, units::bytes{0U}) << "a DTX carries no TBS";
  }
}

INSTANTIATE_TEST_SUITE_P(
    crc_report,
    ue_cell_crc_dtx_test,
    ::testing::Values(
        crc_dtx_test_params{"cg_crc_ko_below_sinr_threshold", true, false, -20.0F, false},
        crc_dtx_test_params{"cg_crc_ko_infinite_sinr", true, false, std::numeric_limits<float>::infinity(), false},
        crc_dtx_test_params{"cg_crc_ko_nan_sinr", true, false, std::numeric_limits<float>::quiet_NaN(), false},
        crc_dtx_test_params{"cg_crc_ko_at_sinr_threshold", true, false, -8.0F, true},
        crc_dtx_test_params{"cg_crc_ko_above_sinr_threshold", true, false, 10.0F, true},
        crc_dtx_test_params{"cg_crc_ko_without_sinr", true, false, std::nullopt, true},
        crc_dtx_test_params{"cg_crc_ok_below_sinr_threshold", true, true, -20.0F, true},
        crc_dtx_test_params{"dynamic_crc_ko_below_sinr_threshold", false, false, -20.0F, true}),
    [](const auto& p) { return p.param.name; });

class ue_cell_rach_less_ho_crc_test : public sched_ue_test, public ::testing::WithParamInterface<bool>
{};

TEST_P(ue_cell_rach_less_ho_crc_test, crc_of_a_rach_less_ho_grant_does_not_drive_link_adaptation)
{
  ue_cell&    ue_cc  = ue_db[to_du_ue_index(0)].get_pcell();
  const bool  crc_ok = GetParam();
  const float offset = ue_cc.link_adaptation_controller().ul_snr_offset_db();

  // A grant for the first PUSCH of a RACH-less handover.
  const slot_point pdcch_slot{cell_cfg.scs_common(), 0};
  const slot_point pusch_slot = pdcch_slot + 4;
  auto             h_ul       = ue_cc.harqs.alloc_ul_harq(pdcch_slot, pusch_slot, 0);
  ASSERT_TRUE(h_ul.has_value());
  pusch_information pusch{};
  pusch.rnti          = ue_cc.rnti();
  pusch.harq_id       = h_ul->id();
  pusch.tb_size_bytes = units::bytes{34};
  pusch.symbols       = {0, 14};
  h_ul->save_grant_params(
      ul_harq_alloc_context{.dci_cfg_type = dci_ul_rnti_config_type::c_rnti_f0_0, .is_rach_less_ho = true}, pusch);
  ASSERT_TRUE(h_ul->is_rach_less_ho());

  // The CRC may arrive after the UE completed its access through an earlier grant.
  const ul_crc_pdu_indication crc{.rnti           = ue_cc.rnti(),
                                  .ue_index       = ue_cc.ue_index,
                                  .harq_id        = h_ul->id(),
                                  .tb_crc_success = crc_ok,
                                  .ul_sinr_dB     = -20.0F};
  const auto                  outcome = ue_cc.handle_crc_pdu(pusch_slot, crc);
  ASSERT_TRUE(outcome.has_value());

  // A failed grant went unused, so it is a DTX.
  EXPECT_EQ(outcome->pusch_transmitted, crc_ok);
  EXPECT_EQ(ue_cc.link_adaptation_controller().ul_snr_offset_db(), offset);
}

INSTANTIATE_TEST_SUITE_P(rach_less_ho_crc, ue_cell_rach_less_ho_crc_test, ::testing::Bool());

/// A CRC report for a dynamic grant PUSCH, together with whether its SINR should update the PUSCH SINR of the UE.
struct crc_sinr_update_test_params {
  std::string name;
  bool        crc_ok;
  float       sinr_dB;
  bool        sinr_updated;
};

void PrintTo(const crc_sinr_update_test_params& value, ::std::ostream* os)
{
  *os << value.name;
}

class ue_cell_crc_sinr_update_test : public sched_ue_test,
                                     public ::testing::WithParamInterface<crc_sinr_update_test_params>
{};

TEST_P(ue_cell_crc_sinr_update_test, sinr_of_a_crc_ko_at_the_noise_floor_is_discarded)
{
  // The SINR values of the test cases are chosen around the default noise floor.
  ASSERT_EQ(cell_cfg.expert_cfg.ue.pusch_min_snr_thres, -8.0F);

  ue_cell&         ue_cc = ue_db[to_du_ue_index(0)].get_pcell();
  const slot_point pdcch_slot{cell_cfg.scs_common(), 0};
  const slot_point pusch_slot = pdcch_slot + 4;
  auto             h_ul       = ue_cc.harqs.alloc_ul_harq(pdcch_slot, pusch_slot, 0);
  ASSERT_TRUE(h_ul.has_value());
  pusch_information pusch{};
  pusch.rnti          = ue_cc.rnti();
  pusch.harq_id       = h_ul->id();
  pusch.tb_size_bytes = units::bytes{34};
  pusch.symbols       = {0, 14};
  h_ul->save_grant_params(ul_harq_alloc_context{.dci_cfg_type = dci_ul_rnti_config_type::c_rnti_f0_1}, pusch);

  const float                 sinr_before = ue_cc.channel_state_manager().get_pusch_snr();
  const ul_crc_pdu_indication crc{.rnti           = ue_cc.rnti(),
                                  .ue_index       = ue_cc.ue_index,
                                  .harq_id        = h_ul->id(),
                                  .tb_crc_success = GetParam().crc_ok,
                                  .ul_sinr_dB     = GetParam().sinr_dB};
  ASSERT_TRUE(ue_cc.handle_crc_pdu(pusch_slot, crc).has_value());

  EXPECT_EQ(ue_cc.channel_state_manager().get_pusch_snr(), GetParam().sinr_updated ? GetParam().sinr_dB : sinr_before);
}

INSTANTIATE_TEST_SUITE_P(
    crc_report,
    ue_cell_crc_sinr_update_test,
    ::testing::Values(
        crc_sinr_update_test_params{"crc_ko_below_noise_floor", false, -25.0F, false},
        crc_sinr_update_test_params{"crc_ko_nan_sinr", false, std::numeric_limits<float>::quiet_NaN(), false},
        crc_sinr_update_test_params{"crc_ko_at_noise_floor", false, -8.0F, true},
        crc_sinr_update_test_params{"crc_ko_above_noise_floor", false, 8.0F, true},
        crc_sinr_update_test_params{"crc_ok_below_noise_floor", true, -25.0F, true}),
    [](const auto& p) { return p.param.name; });

/// Reports CRC indications for new UL HARQ processes of the first UE.
class ue_cell_crc_run_test : public sched_ue_test
{
protected:
  void report_crc(bool crc_ok, std::optional<float> sinr_dB)
  {
    ue_cell&         ue_cc      = ue_db[to_du_ue_index(0)].get_pcell();
    const slot_point pusch_slot = pdcch_slot + 4;
    auto             h_ul       = ue_cc.harqs.alloc_ul_harq(pdcch_slot, pusch_slot, 0);
    ASSERT_TRUE(h_ul.has_value());
    pusch_information pusch{};
    pusch.rnti          = ue_cc.rnti();
    pusch.harq_id       = h_ul->id();
    pusch.tb_size_bytes = units::bytes{34};
    pusch.symbols       = {0, 14};
    h_ul->save_grant_params(ul_harq_alloc_context{.dci_cfg_type = dci_ul_rnti_config_type::c_rnti_f0_1}, pusch);
    const ul_crc_pdu_indication crc{.rnti           = ue_cc.rnti(),
                                    .ue_index       = ue_cc.ue_index,
                                    .harq_id        = h_ul->id(),
                                    .tb_crc_success = crc_ok,
                                    .ul_sinr_dB     = sinr_dB};
    ASSERT_TRUE(ue_cc.handle_crc_pdu(pusch_slot, crc).has_value());
    ++pdcch_slot;
  }

  float pusch_snr() { return ue_db[to_du_ue_index(0)].get_pcell().channel_state_manager().get_pusch_snr(); }

  slot_point pdcch_slot{cell_cfg.scs_common(), 0};
};

TEST_F(ue_cell_crc_run_test, sinr_of_a_long_run_of_crc_kos_at_the_noise_floor_is_used)
{
  const float sinr_before = pusch_snr();
  for (unsigned i = 0; i != 4; ++i) {
    report_crc(false, -20.0F);
    ASSERT_EQ(pusch_snr(), sinr_before);
  }
  report_crc(false, -20.0F);
  EXPECT_EQ(pusch_snr(), -20.0F);
}

TEST_F(ue_cell_crc_run_test, crc_ok_without_sinr_ends_the_run_of_crc_kos_at_the_noise_floor)
{
  const float sinr_before = pusch_snr();
  for (unsigned i = 0; i != 4; ++i) {
    report_crc(false, -20.0F);
  }
  report_crc(true, std::nullopt);
  report_crc(false, -20.0F);
  EXPECT_EQ(pusch_snr(), sinr_before);
}

class cfra_ue_repository_test : public ::testing::Test
{
protected:
  cfra_ue_repository_test() :
    expert_cfg(config_helpers::make_default_scheduler_expert_config()),
    cfg_mng(scheduler_config{expert_cfg, metric_notif}),
    sched_cfg(sched_config_helper::make_default_sched_cell_configuration_request(builder_params)),
    cell_cfg(*cfg_mng.add_cell(sched_cfg)),
    ue_db(expert_cfg.ue)
  {
    OCUDU_TEST_REQUIREMENTS("MVP-FUNC-RACH-16-1", "DU-GEN-2-b");

    ue_db.register_cell(cell_ues);
  }

  du_ue_index_t add_ue(bool cfra_enabled, bool starts_in_fallback, rnti_t crnti = to_rnti(0x4601))
  {
    sched_ue_creation_request_message ue_req = sched_config_helper::create_default_sched_ue_creation_request(
        cell_cfg.params, std::array<lcid_t, 3>{lcid_t::LCID_SRB1, lcid_t::LCID_SRB2, lcid_t::LCID_MIN_DRB});
    ue_req.crnti                   = crnti;
    ue_req.starts_in_fallback      = starts_in_fallback;
    ue_req.cfra_enabled            = cfra_enabled;
    ue_req.ul_ccch_slot_rx         = std::nullopt;
    ue_config_update_event  ev     = cfg_mng.add_ue(ue_req);
    const ue_configuration& ue_cfg = ev.next_config();
    du_ue_index_t           ue_idx = ue_req.ue_index;
    ue_db.add_ue(ue_cfg, {sched_config_helper::to_ue_creation_mode(ue_req), ue_req.ul_ccch_slot_rx});
    ev.notify_completion();
    return ue_idx;
  }

  scheduler_expert_config                  expert_cfg;
  sched_cfg_dummy_notifier                 metric_notif;
  cell_config_builder_params               builder_params;
  sched_config_manager                     cfg_mng;
  sched_cell_configuration_request_message sched_cfg;
  const cell_configuration&                cell_cfg;
  ue_cell_repository                       cell_ues{cell_cfg, nullptr};
  ue_repository                            ue_db;
  /// PRACH slot of the RA attempt of the CFRA UE.
  const slot_point prach_slot{cell_cfg.scs_common(), 10};
};

TEST_F(cfra_ue_repository_test, reestablishment_returns_the_ue_to_the_cell_specific_koffset)
{
  const du_ue_index_t ue_idx = add_ue(false, false);
  const slot_point    sl_tx{cell_cfg.scs_common(), 0};
  ue_koffset_tracker& koffset = ue_db[ue_idx].koffset_tracker();

  koffset.handle_ce_sent(std::chrono::milliseconds{7}, sl_tx);
  koffset.handle_ce_acked();
  koffset.slot_indication(sl_tx, {});
  ASSERT_EQ(koffset.applied_koffset(), std::chrono::milliseconds{7});

  // Reestablishment resets the UE MAC, which clears the Differential Koffset, as per TS 38.321, Section 5.12.
  sched_ue_creation_request_message ue_req = sched_config_helper::create_default_sched_ue_creation_request(
      cell_cfg.params, std::array<lcid_t, 3>{lcid_t::LCID_SRB1, lcid_t::LCID_SRB2, lcid_t::LCID_MIN_DRB});
  ue_req.cfg.cause = sched_ue_config_request::causes::rrc_reconf_after_reest;

  ue_config_update_event ev = cfg_mng.update_ue(sched_ue_reconfiguration_message{ue_idx, ue_req.crnti, ue_req.cfg});
  ASSERT_TRUE(ev.valid());
  ue_db.reconfigure_ue(ev.next_config(), sched_ue_config_request::causes::rrc_reconf_after_reest);
  ev.notify_completion();

  ASSERT_EQ(ue_db[ue_idx].koffset_tracker().applied_koffset(), std::chrono::milliseconds{0});
  ASSERT_FALSE(ue_db[ue_idx].koffset_tracker().has_pending_ce());
}

TEST_F(cfra_ue_repository_test, cfra_ue_starts_in_pending_cfra_state)
{
  du_ue_index_t         ue_idx   = add_ue(true, true);
  const ue_pcell_state& pcell_st = ue_db[ue_idx].get_pcell().get_pcell_state();
  ASSERT_EQ(pcell_st.conres_st, ue_conres_state::pending_cfra);
  ASSERT_TRUE(is_in_fallback(pcell_st.config_st, pcell_st.conres_st));
}

TEST_F(cfra_ue_repository_test, cfra_msg3_acked_transitions_to_conres_completed)
{
  du_ue_index_t ue_idx = add_ue(true, true);
  ASSERT_TRUE(ue_db.handle_cfra_msg3_outcome(ue_idx, true, false, prach_slot));
  const ue_pcell_state& pcell_st = ue_db[ue_idx].get_pcell().get_pcell_state();
  ASSERT_EQ(pcell_st.conres_st, ue_conres_state::conres_completed);
  ASSERT_FALSE(is_in_fallback(pcell_st.config_st, pcell_st.conres_st));
}

TEST_F(cfra_ue_repository_test, crnti_ce_in_pending_cfra_transitions_to_conres_completed)
{
  du_ue_index_t ue_idx = add_ue(true, true);
  ASSERT_TRUE(ue_db.crnti_ce_received(ue_idx));
  const ue_pcell_state& pcell_st = ue_db[ue_idx].get_pcell().get_pcell_state();
  ASSERT_EQ(pcell_st.conres_st, ue_conres_state::conres_completed);
  ASSERT_FALSE(is_in_fallback(pcell_st.config_st, pcell_st.conres_st));
}

TEST_F(cfra_ue_repository_test, cfra_msg3_acked_is_noop_when_not_in_pending_cfra)
{
  du_ue_index_t ue_idx = add_ue(false, false);
  ASSERT_EQ(ue_db[ue_idx].get_pcell().get_pcell_state().conres_st, ue_conres_state::conres_completed);
  ASSERT_FALSE(ue_db.handle_cfra_msg3_outcome(ue_idx, true, false, prach_slot));
  ASSERT_EQ(ue_db[ue_idx].get_pcell().get_pcell_state().conres_st, ue_conres_state::conres_completed);
}

TEST_F(cfra_ue_repository_test, sr_without_a_nacked_cfra_msg3_does_not_complete_the_cfra)
{
  du_ue_index_t ue_idx = add_ue(true, true);
  ASSERT_FALSE(ue_db.cfra_sr_detected(ue_idx, prach_slot));
  ASSERT_EQ(ue_db[ue_idx].get_pcell().get_pcell_state().conres_st, ue_conres_state::pending_cfra);
}

TEST_F(cfra_ue_repository_test, sr_after_a_nacked_cfra_msg3_completes_the_cfra)
{
  du_ue_index_t ue_idx = add_ue(true, true);
  ASSERT_TRUE(ue_db.handle_cfra_msg3_outcome(ue_idx, false, false, prach_slot));
  ASSERT_EQ(ue_db[ue_idx].get_pcell().get_pcell_state().conres_st, ue_conres_state::pending_cfra);

  ASSERT_TRUE(ue_db.cfra_sr_detected(ue_idx, prach_slot));
  const ue_pcell_state& pcell_st = ue_db[ue_idx].get_pcell().get_pcell_state();
  ASSERT_EQ(pcell_st.conres_st, ue_conres_state::conres_completed);
  ASSERT_FALSE(is_in_fallback(pcell_st.config_st, pcell_st.conres_st));
}

TEST_F(cfra_ue_repository_test, dtx_cfra_msg3_discards_an_earlier_nacked_cfra_msg3)
{
  du_ue_index_t ue_idx = add_ue(true, true);
  ASSERT_TRUE(ue_db.handle_cfra_msg3_outcome(ue_idx, false, false, prach_slot));
  ASSERT_TRUE(ue_db.handle_cfra_msg3_outcome(ue_idx, false, true, prach_slot));

  ASSERT_FALSE(ue_db.cfra_sr_detected(ue_idx, prach_slot));
  ASSERT_EQ(ue_db[ue_idx].get_pcell().get_pcell_state().conres_st, ue_conres_state::pending_cfra);
}

TEST_F(cfra_ue_repository_test, nacked_cfra_msg3_of_an_earlier_ra_attempt_does_not_complete_the_cfra)
{
  du_ue_index_t ue_idx = add_ue(true, true);
  ASSERT_TRUE(ue_db.handle_cfra_msg3_outcome(ue_idx, false, false, prach_slot));

  // The UE resent its dedicated preamble, and the new RA attempt has not sent its RAR UL grant PUSCH yet.
  ASSERT_FALSE(ue_db.cfra_sr_detected(ue_idx, prach_slot + 20));
  ASSERT_EQ(ue_db[ue_idx].get_pcell().get_pcell_state().conres_st, ue_conres_state::pending_cfra);
}

TEST_F(cfra_ue_repository_test, nacked_cfra_msg3_completes_the_cfra_after_the_ra_attempt_ended)
{
  du_ue_index_t ue_idx = add_ue(true, true);
  ASSERT_TRUE(ue_db.handle_cfra_msg3_outcome(ue_idx, false, false, prach_slot));

  ASSERT_TRUE(ue_db.cfra_sr_detected(ue_idx, slot_point{}));
  ASSERT_EQ(ue_db[ue_idx].get_pcell().get_pcell_state().conres_st, ue_conres_state::conres_completed);
}

TEST_F(cfra_ue_repository_test, cfra_events_are_noop_when_not_in_pending_cfra)
{
  du_ue_index_t ue_idx = add_ue(false, false);
  ASSERT_FALSE(ue_db.handle_cfra_msg3_outcome(ue_idx, false, false, prach_slot));
  ASSERT_FALSE(ue_db.handle_cfra_msg3_outcome(ue_idx, false, true, prach_slot));
  ASSERT_FALSE(ue_db.cfra_sr_detected(ue_idx, prach_slot));
  ASSERT_EQ(ue_db[ue_idx].get_pcell().get_pcell_state().conres_st, ue_conres_state::conres_completed);
}

/// Checks that a handover target UE switched to a RACH-less handover waits in fallback for its first PUSCH.
static void check_rach_less_ho_access(ue_repository& ue_db, du_ue_index_t ue_idx)
{
  ASSERT_TRUE(ue_db.rach_less_ho_started(ue_idx));
  const ue_pcell_state& pcell_st = ue_db[ue_idx].get_pcell().get_pcell_state();
  ASSERT_EQ(pcell_st.conres_st, ue_conres_state::pending_rach_less);
  ASSERT_TRUE(is_in_fallback(pcell_st.config_st, pcell_st.conres_st));

  // A CFRA Msg3 does not complete a RACH-less access.
  ASSERT_FALSE(ue_db.handle_cfra_msg3_outcome(ue_idx, true, false, slot_point{}));
  ASSERT_EQ(pcell_st.conres_st, ue_conres_state::pending_rach_less);

  // The first PUSCH does.
  ASSERT_TRUE(ue_db.rach_less_ho_first_pusch_received(ue_idx));
  ASSERT_EQ(pcell_st.conres_st, ue_conres_state::conres_completed);
  ASSERT_FALSE(is_in_fallback(pcell_st.config_st, pcell_st.conres_st));

  // Later PUSCHs are ordinary ones.
  ASSERT_FALSE(ue_db.rach_less_ho_first_pusch_received(ue_idx));
}

TEST_F(cfra_ue_repository_test, rach_less_ho_of_a_ue_created_for_contention_based_access)
{
  check_rach_less_ho_access(ue_db, add_ue(false, true));
}

TEST_F(cfra_ue_repository_test, rach_less_ho_of_a_ue_created_for_contention_free_access)
{
  check_rach_less_ho_access(ue_db, add_ue(true, true));
}

TEST_F(cfra_ue_repository_test, c_rnti_ce_completes_a_pending_rach_less_ho)
{
  const du_ue_index_t ue_idx = add_ue(false, true);
  ASSERT_TRUE(ue_db.rach_less_ho_started(ue_idx));

  // The UE accessed the cell through a random access instead of its first grant.
  ASSERT_TRUE(ue_db.crnti_ce_received(ue_idx));
  const ue_pcell_state& pcell_st = ue_db[ue_idx].get_pcell().get_pcell_state();
  ASSERT_EQ(pcell_st.conres_st, ue_conres_state::conres_completed);
  ASSERT_FALSE(ue_db.rach_less_ho_first_pusch_received(ue_idx));
}

TEST_F(cfra_ue_repository_test, rach_less_ho_is_refused_for_a_ue_that_already_accessed_the_cell)
{
  const du_ue_index_t ue_idx = add_ue(false, false);
  ASSERT_FALSE(ue_db.rach_less_ho_started(ue_idx));
  ASSERT_EQ(ue_db[ue_idx].get_pcell().get_pcell_state().conres_st, ue_conres_state::conres_completed);
}

/// \brief Test fixture of an NTN cell, where an uplink transmission of the UE reaches the gNB the cell-specific
/// Koffset and k_mac after the downlink that granted it.
class ntn_ue_repository_test : public ::testing::Test
{
protected:
  /// Cell-specific Koffset, which the UE adds to its own uplink.
  static constexpr std::chrono::milliseconds cell_koffset{30};
  /// \brief Slots the uplink of the UE takes to reach the gNB on top of the Koffset.
  ///
  /// Larger than the processing time of a TA command, so that the slots it adds to the window of stale N_TA updates
  /// are told apart from the ones the Koffset adds.
  static constexpr std::chrono::milliseconds k_mac{20};
  /// TA command the reported N_TA updates lead to, far enough from the zero offset of 31 to cross the threshold.
  static constexpr uint8_t reported_ta_cmd = 33;

  ntn_ue_repository_test() :
    expert_cfg(config_helpers::make_default_scheduler_expert_config()),
    cfg_mng(scheduler_config{expert_cfg, metric_notif}),
    sched_cfg(make_ntn_sched_cfg()),
    cell_cfg(*cfg_mng.add_cell(sched_cfg)),
    ue_db(expert_cfg.ue),
    next_sl_tx(cell_cfg.scs_common(), 0)
  {
    ue_db.register_cell(cell_ues);
  }

  static sched_cell_configuration_request_message make_ntn_sched_cfg()
  {
    cell_config_builder_params params;
    auto                       req = sched_config_helper::make_default_sched_cell_configuration_request(params);
    req.ran.ntn_params.emplace();
    req.ran.ntn_params->ntn_cfg.cell_specific_koffset = cell_koffset;
    req.ran.ntn_params->ntn_cfg.k_mac                 = k_mac;
    return req;
  }

  du_ue_index_t add_ue()
  {
    sched_ue_creation_request_message ue_req = sched_config_helper::create_default_sched_ue_creation_request(
        cell_cfg.params, std::array<lcid_t, 3>{lcid_t::LCID_SRB1, lcid_t::LCID_SRB2, lcid_t::LCID_MIN_DRB});
    ue_config_update_event  ev     = cfg_mng.add_ue(ue_req);
    const ue_configuration& ue_cfg = ev.next_config();
    ue_db.add_ue(ue_cfg, {sched_config_helper::to_ue_creation_mode(ue_req), ue_req.ul_ccch_slot_rx});
    ev.notify_completion();
    return ue_req.ue_index;
  }

  void run_slot() { ue_db.slot_indication(++next_sl_tx); }

  /// Reports an N_TA update of the UE that the TA manager turns into \c reported_ta_cmd.
  void report_n_ta_update(du_ue_index_t ue_idx)
  {
    // N_TA update in T_C units, as per TS 38.213, Section 4.2, where 31 is the TA command leaving the offset in place.
    const int64_t n_ta_diff = (static_cast<int64_t>(reported_ta_cmd) - 31) * 16 * 64 /
                              static_cast<int64_t>(1U << to_numerology_value(cell_cfg.scs_common()));
    ue_db[ue_idx].handle_ul_n_ta_update_indication(time_alignment_group::id_t{0},
                                                   phy_time_unit::from_units_of_Tc(n_ta_diff),
                                                   expert_cfg.ue.ta_control.update_measurement_ul_sinr_threshold + 10);
  }

  /// Returns whether the UE holds a TA command, which the call consumes.
  bool fetch_ta_cmd(du_ue_index_t ue_idx)
  {
    const lcid_dl_sch_t lcid            = lcid_dl_sch_t::TA_CMD;
    const unsigned      remaining_bytes = lcid.sizeof_ce() + FIXED_SIZED_MAC_CE_SUBHEADER_SIZE + 3;
    dl_msg_lc_info      subpdu{};
    return ue_db[ue_idx].logical_channels().allocate_mac_ce(subpdu, remaining_bytes) > 0;
  }

  scheduler_expert_config                  expert_cfg;
  sched_cfg_dummy_notifier                 metric_notif;
  sched_config_manager                     cfg_mng;
  sched_cell_configuration_request_message sched_cfg;
  const cell_configuration&                cell_cfg;
  ue_cell_repository                       cell_ues{cell_cfg, nullptr};
  ue_repository                            ue_db;
  slot_point                               next_sl_tx;
};

/// \brief The measurements the TA manager discards after a TA command cover k_mac.
///
/// The UE applies a TA command in an uplink slot past its Koffset, as per TS 38.213, Section 4.2, and the first
/// uplink it sends with the new timing reaches the gNB k_mac slots later still. Every N_TA update measured until
/// then carries the timing the command already corrects, so acting on one corrects the same offset twice.
TEST_F(ntn_ue_repository_test, n_ta_updates_are_discarded_until_an_uplink_with_the_new_timing_reaches_the_gnb)
{
  ASSERT_GT(cell_cfg.ntn_cs_koffset, 0U);
  ASSERT_GT(cell_cfg.ntn_k_mac_slots, 0U);

  const du_ue_index_t ue_idx = add_ue();
  run_slot();

  report_n_ta_update(ue_idx);
  bool ta_cmd_sent = false;
  for (unsigned count = 0; count != expert_cfg.ue.ta_control.measurement_period and not ta_cmd_sent; ++count) {
    run_slot();
    ta_cmd_sent = fetch_ta_cmd(ue_idx);
  }
  ASSERT_TRUE(ta_cmd_sent) << "No TA command was sent for the UE";

  const unsigned stale_slots =
      expert_cfg.ue.ta_control.measurement_prohibit_period + cell_cfg.ntn_cs_koffset + cell_cfg.ntn_k_mac_slots;
  for (unsigned count = 0; count != stale_slots; ++count) {
    report_n_ta_update(ue_idx);
    run_slot();
    ASSERT_FALSE(fetch_ta_cmd(ue_idx)) << "A TA command was sent for an N_TA update measured before the uplink of the "
                                          "UE carried the previous one";
  }
  for (unsigned count = 0; count != expert_cfg.ue.ta_control.measurement_period; ++count) {
    run_slot();
    ASSERT_FALSE(fetch_ta_cmd(ue_idx))
        << "N_TA updates measured before the uplink of the UE carried the previous TA command were not discarded";
  }
}

class mimo_layers_ue_repository_test : public ::testing::Test
{
protected:
  /// Number of DL antenna ports, and therefore of PDSCH layers, of the cell under test.
  static constexpr unsigned cell_nof_layers = 4;

  static cell_config_builder_params make_builder_params()
  {
    cell_config_builder_params params;
    params.dl_carrier.nof_ant = cell_nof_layers;
    return params;
  }

  mimo_layers_ue_repository_test() :
    expert_cfg(config_helpers::make_default_scheduler_expert_config()),
    cfg_mng(scheduler_config{expert_cfg, metric_notif}),
    builder_params(make_builder_params()),
    sched_cfg(sched_config_helper::make_default_sched_cell_configuration_request(builder_params)),
    cell_cfg(*cfg_mng.add_cell(sched_cfg)),
    ue_db(expert_cfg.ue)
  {
    ue_db.register_cell(cell_ues);
  }

  /// Creates a UE configured with the given maxMIMO-Layers.
  ue_cell& add_ue(unsigned max_mimo_layers)
  {
    last_ue_req = sched_config_helper::create_default_sched_ue_creation_request(
        cell_cfg.params, std::array<lcid_t, 3>{lcid_t::LCID_SRB1, lcid_t::LCID_SRB2, lcid_t::LCID_MIN_DRB});
    last_ue_req.ue_index = to_du_ue_index(nof_ues);
    last_ue_req.crnti    = to_rnti(0x4601 + nof_ues);
    ++nof_ues;

    set_max_mimo_layers(last_ue_req, max_mimo_layers);

    ue_config_update_event  ev     = cfg_mng.add_ue(last_ue_req);
    const ue_configuration& ue_cfg = ev.next_config();
    ue_db.add_ue(ue_cfg, {sched_config_helper::to_ue_creation_mode(last_ue_req), last_ue_req.ul_ccch_slot_rx});
    ev.notify_completion();
    return ue_db[last_ue_req.ue_index].get_pcell();
  }

  /// Reconfigures the last UE added with the given maxMIMO-Layers.
  void reconfigure_ue(unsigned max_mimo_layers)
  {
    set_max_mimo_layers(last_ue_req, max_mimo_layers);

    last_ue_req.cfg.cause = sched_ue_config_request::causes::other_rrc_proc;
    ue_config_update_event ev =
        cfg_mng.update_ue(sched_ue_reconfiguration_message{last_ue_req.ue_index, last_ue_req.crnti, last_ue_req.cfg});
    ue_db.reconfigure_ue(ev.next_config(), last_ue_req.cfg.cause);
    ev.notify_completion();
  }

  /// Returns the CSI-MeasConfig signalled to the last UE added.
  const csi_meas_config& ue_csi_meas_cfg() const
  {
    return *(*last_ue_req.cfg.cells)[0].ded->serv_cell_cfg.csi_meas_cfg;
  }

  /// Sets the PDSCH layer limit of the UE, as the DU does.
  static void set_max_mimo_layers(sched_ue_creation_request_message& ue_req, unsigned max_mimo_layers)
  {
    (*ue_req.cfg.cells)[0].ded->rrm.pdsch.max_nof_layers = static_cast<uint8_t>(max_mimo_layers);
  }

  scheduler_expert_config                  expert_cfg;
  sched_cfg_dummy_notifier                 metric_notif;
  sched_config_manager                     cfg_mng;
  cell_config_builder_params               builder_params;
  sched_cell_configuration_request_message sched_cfg;
  const cell_configuration&                cell_cfg;
  ue_cell_repository                       cell_ues{cell_cfg, nullptr};
  ue_repository                            ue_db;
  /// Number of UEs added.
  unsigned nof_ues = 0;
  /// Request of the last UE added.
  sched_ue_creation_request_message last_ue_req;
};

TEST_F(mimo_layers_ue_repository_test, csi_report_of_the_scheduler_does_not_depend_on_max_mimo_layers)
{
  // The size of the CSI report depends on the ranks allowed by the RI restriction of the UE, as per TS 38.212, Section
  // 6.3.1.1.2.
  for (unsigned max_mimo_layers : {1U, 2U, cell_nof_layers}) {
    const ue_cell&                  ue_cc     = add_ue(max_mimo_layers);
    const csi_report_configuration& sched_rep = ue_cc.cfg().csi_report_cfg();
    const csi_report_configuration  signalled = create_csi_report_configuration(ue_csi_meas_cfg());

    ASSERT_EQ(sched_rep.ri_restriction.count(), cell_nof_layers);
    ASSERT_EQ(sched_rep.ri_restriction, signalled.ri_restriction);
    ASSERT_EQ(get_csi_report_pucch_size(sched_rep).part1_size, get_csi_report_pucch_size(signalled).part1_size);
    ASSERT_EQ(get_csi_report_pusch_size(sched_rep).part1_size, get_csi_report_pusch_size(signalled).part1_size);
    ASSERT_EQ(get_csi_report_pusch_size(sched_rep).part2_max_size, get_csi_report_pusch_size(signalled).part2_max_size);
  }
}

TEST_F(mimo_layers_ue_repository_test, reconfiguration_updates_the_pdsch_layers_and_keeps_the_csi_report)
{
  // The UE is configured with a single layer until its capabilities are decoded.
  ue_cell& ue_cc = add_ue(1);

  csi_report_data csi_report;
  csi_report.ri = csi_report_data::ri_type{cell_nof_layers};
  ue_cc.handle_csi_report(csi_report);
  ASSERT_EQ(ue_cc.channel_state_manager().get_nof_dl_layers(), 1);

  const ri_restriction_type ri_restriction = ue_cc.cfg().csi_report_cfg().ri_restriction;
  const units::bits         csi_pucch_size = get_csi_report_pucch_size(ue_cc.cfg().csi_report_cfg()).part1_size;

  for (unsigned max_mimo_layers : {2U, cell_nof_layers}) {
    reconfigure_ue(max_mimo_layers);

    ASSERT_EQ(ue_cc.channel_state_manager().get_nof_dl_layers(), max_mimo_layers);
    ASSERT_EQ(ue_cc.cfg().csi_report_cfg().ri_restriction, ri_restriction);
    ASSERT_EQ(get_csi_report_pucch_size(ue_cc.cfg().csi_report_cfg()).part1_size, csi_pucch_size);
  }
}

TEST_F(mimo_layers_ue_repository_test, pdsch_layers_do_not_exceed_max_mimo_layers)
{
  // maxMIMO-Layers of PDSCH-ServingCellConfig limits the number of layers of every PDSCH to the UE (TS 38.331).
  ue_cell& ue_cc = add_ue(2);

  csi_report_data csi_report;
  csi_report.ri = csi_report_data::ri_type{cell_nof_layers};
  ue_cc.handle_csi_report(csi_report);

  ASSERT_EQ(ue_cc.channel_state_manager().get_nof_dl_layers(), 2);
}

TEST_F(mimo_layers_ue_repository_test, pdsch_layers_follow_the_ri_within_max_mimo_layers)
{
  ue_cell& ue_cc = add_ue(cell_nof_layers);

  csi_report_data csi_report;
  csi_report.ri = csi_report_data::ri_type{cell_nof_layers};
  ue_cc.handle_csi_report(csi_report);

  ASSERT_EQ(ue_cc.channel_state_manager().get_nof_dl_layers(), cell_nof_layers);
}

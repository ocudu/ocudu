// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "lib/du/du_high/du_manager/ran_resource_management/du_ran_resource_manager_impl.h"
#include "lib/du/du_high/du_manager/ran_resource_management/ra_resource_manager.h"
#include "tests/ocudu_test_requirements.h"
#include "tests/test_doubles/rrc/redcap_ue_capability_fixture.h"
#include "tests/test_doubles/utils/test_rng.h"
#include "ocudu/adt/format.h"
#include "ocudu/du/du_cell_config_helpers.h"
#include "ocudu/du/du_high/du_qos_config_helpers.h"
#include "ocudu/scheduler/config/cg_builder_params.h"
#include "ocudu/scheduler/config/serving_cell_config_builder.h"
#include "ocudu/scheduler/config/serving_cell_config_factory.h"
#include "ocudu/support/math/pow2_utils.h"
#include "fmt/ostream.h"
#include <gtest/gtest.h>
#include <set>

using namespace ocudu;
using namespace odu;

class du_ran_resource_manager_tester_base
{
protected:
  explicit du_ran_resource_manager_tester_base(cell_config_builder_params params_,
                                               du_cell_config             du_cfg_param_,
                                               unsigned                   max_pucch_grants = 31) :
    params(params_),
    du_cfg_param(du_cfg_param_),
    cell_cfg_list({du_cfg_param_}),
    qos_cfg_list(config_helpers::make_default_du_qos_config_list(/* warn_on_drop */ true, 1000)),
    default_ue_cell_cfg(
        config_helpers::make_default_ue_cell_config(du_cfg_param.ran, to_du_cell_index(0)).serv_cell_cfg),
    res_mng(std::make_unique<du_ran_resource_manager_impl>(
        cell_cfg_list,
        scheduler_expert_config{.ue = {.max_pucchs_per_slot = max_pucch_grants}},
        srb_cfg_list,
        qos_cfg_list,
        dummy_test_mode_cfg))
  {
    if (params.csi_rs_enabled) {
      default_csi_pucch_res_cfg = std::get<csi_report_config::periodic_or_semi_persistent_report_on_pucch>(
          default_ue_cell_cfg.csi_meas_cfg.value().csi_report_cfg_list[0].report_cfg_type);
    }
  }

  ue_ran_resource_configurator* create_ue(du_ue_index_t ue_index, bool has_tc_rnti = true)
  {
    auto result = res_mng->create_ue_resource_configurator(ue_index, to_du_cell_index(0), has_tc_rnti);
    if (not result.has_value()) {
      return nullptr;
    }
    ues.emplace(ue_index, std::move(result.value()));
    return &ues[ue_index];
  }

  // Creates UE contexts until the cell runs out of them. Returns the number of created UE contexts.
  unsigned fill_cell_ue_contexts()
  {
    const unsigned max_nof_ue_ctxts = get_max_nof_ue_contexts();
    for (unsigned i = 0; i != max_nof_ue_ctxts; ++i) {
      if (create_ue(to_du_ue_index(i)) == nullptr) {
        return i;
      }
    }
    return max_nof_ue_ctxts;
  }

  unsigned get_max_nof_ue_contexts() const
  {
    return res_mng->get_max_nof_established_ue_contexts(to_du_cell_index(0)) +
           res_mng->get_max_nof_rejected_ue_contexts(to_du_cell_index(0));
  }

  static f1ap_ue_context_update_request srb1_creation_req(du_ue_index_t ue_index)
  {
    f1ap_ue_context_update_request req;
    req.ue_index = ue_index;
    req.srbs_to_setup.resize(1);
    req.srbs_to_setup[0] = srb_id_t::srb1;
    return req;
  }

  /// \brief Build a request to set up a DRB that uses a GBR 5QI, optionally without the GBR QoS Flow Information.
  static f1ap_ue_context_update_request gbr_drb_creation_req(du_ue_index_t ue_index, bool set_gbr_qos_info)
  {
    f1ap_ue_context_update_request req;
    req.ue_index = ue_index;

    f1ap_drb_to_setup& drb = req.drbs_to_setup.emplace_back();
    drb.drb_id             = drb_id_t::drb1;
    // The default QoS configuration of 5QI 1, a GBR 5QI, uses the UM bidirectional RLC mode.
    drb.mode        = rlc_mode::um_bidir;
    drb.pdcp_sn_len = pdcp_sn_size::size12bits;
    drb.uluptnl_info_list.push_back(
        up_transport_layer_info{transport_layer_address::create_from_string("127.0.0.1"), int_to_gtpu_teid(1)});
    drb.qos_info.drb_qos.qos_desc = non_dyn_5qi_descriptor{uint_to_five_qi(1), {}, {}, {}};
    if (set_gbr_qos_info) {
      drb.qos_info.drb_qos.gbr_qos_info.emplace(gbr_qos_flow_information{1000000, 1000000, 1000000, 1000000});
    }

    return req;
  }

  unsigned get_config_sr_period() const
  {
    return sr_periodicity_to_slot(res_mng->get_cell_rrm_config(to_du_cell_index(0)).pucch.sr_period);
  }

  unsigned get_config_csi_period() const { return to_underlying(default_csi_pucch_res_cfg.report_slot_period); }

  bool has_ue_csi_cfg(const serving_cell_config& serv_cell_cfg) const
  {
    return serv_cell_cfg.csi_meas_cfg.has_value() and
           not serv_cell_cfg.csi_meas_cfg.value().csi_report_cfg_list.empty() and
           std::holds_alternative<csi_report_config::periodic_or_semi_persistent_report_on_pucch>(
               serv_cell_cfg.csi_meas_cfg.value().csi_report_cfg_list[0].report_cfg_type);
  }

  const csi_report_config::periodic_or_semi_persistent_report_on_pucch&
  get_ue_csi_cfg(const serving_cell_config& serv_cell_cfg) const
  {
    ocudu_assert(has_ue_csi_cfg(serv_cell_cfg), "CSI configuration not found");

    return std::get<csi_report_config::periodic_or_semi_persistent_report_on_pucch>(
        serv_cell_cfg.csi_meas_cfg.value().csi_report_cfg_list[0].report_cfg_type);
  }

  unsigned get_nof_sr_slot_offsets() const
  {
    const unsigned slots_per_frame =
        NOF_SUBFRAMES_PER_FRAME *
        get_nof_slots_per_subframe(cell_cfg_list[0].ran.dl_cfg_common.init_dl_bwp.generic_params.scs);
    const unsigned sr_period_slots = get_config_sr_period();
    unsigned       nof_offsets     = 0;
    if (cell_cfg_list[0].ran.tdd_cfg.has_value()) {
      for (unsigned j = 0; j != sr_period_slots; ++j) {
        if (get_active_tdd_ul_symbols(*cell_cfg_list[0].ran.tdd_cfg, j % slots_per_frame, cyclic_prefix::NORMAL)
                .length() == NOF_OFDM_SYM_PER_SLOT_NORMAL_CP) {
          nof_offsets++;
        }
      }
    } else {
      nof_offsets += sr_period_slots;
    }
    // Note: right now we are using two PUCCH resources for SR.
    return nof_offsets * 2;
  }

  bool verify_pucch_cfg(const ue_cell_config& ue_cell_cfg)
  {
    const pucch_resource_builder_params& res_params = cell_cfg_list[0].ran.init_bwp.pucch.resources;
    const cell_rrm_config&               cell_rrm   = res_mng->get_cell_rrm_config(to_du_cell_index(0));
    const ue_rrm_config&                 ue_rrm_cfg = ue_cell_cfg.rrm;
    const auto         layout                = config_helpers::make_ue_pucch_res_layout(cell_rrm.pucch.res, ue_rrm_cfg);
    constexpr unsigned nof_sr_f1_res_per_ue  = 1U;
    constexpr unsigned nof_csi_f2_res_per_ue = 1U;
    bool pucch_checker = layout.res_list.size() == res_params.res_set_size.value() + res_params.res_set_size.value() +
                                                       nof_sr_f1_res_per_ue + nof_csi_f2_res_per_ue;

    // Check that the SR resource of the PUCCH-Config is the SR resource allocated to the UE.
    pucch_checker = pucch_checker and
                    layout.res_list[layout.sr_res_id] == cell_rrm.pucch.res.get_sr(ue_rrm_cfg.pucch.sr_res_id).res_id;

    // Check that the CSI resource of the CSI report is the CSI resource allocated to the UE.
    if (ue_rrm_cfg.csi.periodic_report.has_value()) {
      const unsigned csi_ue_res_id = get_ue_csi_cfg(ue_cell_cfg.serv_cell_cfg).pucch_csi_res_list.front().pucch_res_id;
      pucch_checker =
          pucch_checker and csi_ue_res_id == layout.csi_res_id and
          layout.res_list[csi_ue_res_id] == cell_rrm.pucch.res.get_csi(ue_rrm_cfg.csi.periodic_report->res_id).res_id;
    }

    return pucch_checker;
  }

  cell_config_builder_params                                            params;
  du_cell_config                                                        du_cfg_param;
  du_test_mode_config                                                   dummy_test_mode_cfg{};
  std::vector<du_cell_config>                                           cell_cfg_list;
  std::map<srb_id_t, du_srb_config>                                     srb_cfg_list;
  std::map<five_qi_t, du_qos_config>                                    qos_cfg_list;
  const serving_cell_config                                             default_ue_cell_cfg;
  ocudu::csi_report_config::periodic_or_semi_persistent_report_on_pucch default_csi_pucch_res_cfg;
  std::unique_ptr<du_ran_resource_manager>                              res_mng;
  slotted_array<ue_ran_resource_configurator, MAX_NOF_DU_UES>           ues;
};

struct params {
  duplex_mode duplx_mode;
};

class du_ran_resource_manager_tester : public du_ran_resource_manager_tester_base,
                                       public ::testing::TestWithParam<params>
{
protected:
  explicit du_ran_resource_manager_tester(cell_config_builder_params params_ = {.dl_carrier{
                                              .arfcn_f_ref = GetParam().duplx_mode == duplex_mode::FDD ? 365000U
                                                                                                       : 520002U}}) :
    du_ran_resource_manager_tester_base(params_, config_helpers::make_default_du_cell_config(params_))
  {
    ocudu_assert(default_ue_cell_cfg.csi_meas_cfg.has_value() and
                     not default_ue_cell_cfg.csi_meas_cfg.value().csi_report_cfg_list.empty() and
                     std::holds_alternative<csi_report_config::periodic_or_semi_persistent_report_on_pucch>(
                         default_ue_cell_cfg.csi_meas_cfg.value().csi_report_cfg_list[0].report_cfg_type),
                 "CSI report configuration is required for this unittest;");
  }
};

TEST_P(du_ran_resource_manager_tester, when_ue_resource_config_is_created_then_pcell_is_configured)
{
  const du_ue_index_t                 ue_idx1 = to_du_ue_index(0);
  const ue_ran_resource_configurator* ue_res  = create_ue(ue_idx1);

  ASSERT_NE(ue_res, nullptr);
  ASSERT_FALSE(ue_res->resource_alloc_failed());
  ASSERT_EQ(ue_res->value().cell_group.cells.size(), 1);
  ASSERT_TRUE(ue_res->value().cell_group.cells.contains(SERVING_PCELL_IDX));
  ASSERT_TRUE(ue_res->value().srbs.empty());
  ASSERT_TRUE(ue_res->value().drbs.empty());
  ASSERT_EQ(ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).serv_cell_cfg.cell_index, to_du_cell_index(0));
  ASSERT_FALSE(ue_res->value().cell_group.mcg_cfg.scheduling_request_config.empty());
}

TEST_P(du_ran_resource_manager_tester, when_srb1_is_added_then_ue_resource_config_is_updated)
{
  const du_ue_index_t           ue_idx1 = to_du_ue_index(0);
  ue_ran_resource_configurator* ue_res  = create_ue(ue_idx1);
  ASSERT_NE(ue_res, nullptr);
  auto resp = ue_res->update(to_du_cell_index(0), srb1_creation_req(ue_idx1));

  ASSERT_FALSE(resp.failed());
  ASSERT_EQ(ue_res->value().srbs.size(), 1);
  ASSERT_TRUE(ue_res->value().srbs.contains(srb_id_t::srb1));
  ASSERT_EQ(ue_res->value().srbs[srb_id_t::srb1].rlc_cfg.mode, rlc_mode::am);
}

TEST_P(du_ran_resource_manager_tester, when_gbr_drb_has_no_gbr_qos_information_then_drb_setup_fails)
{
  OCUDU_TEST_REQUIREMENTS("DU-QOS-1");

  const du_ue_index_t           ue_idx1 = to_du_ue_index(0);
  ue_ran_resource_configurator* ue_res  = create_ue(ue_idx1);
  ASSERT_NE(ue_res, nullptr);
  ASSERT_FALSE(ue_res->update(to_du_cell_index(0), srb1_creation_req(ue_idx1)).failed());

  auto resp = ue_res->update(to_du_cell_index(0), gbr_drb_creation_req(ue_idx1, false));

  // The DRB is reported as failed to setup and isn't added to the UE configuration.
  ASSERT_EQ(resp.failed_drbs.size(), 1);
  ASSERT_EQ(resp.failed_drbs[0], drb_id_t::drb1);
  ASSERT_TRUE(ue_res->value().drbs.empty());
}

TEST_P(du_ran_resource_manager_tester, when_gbr_drb_has_gbr_qos_information_then_drb_setup_succeeds)
{
  OCUDU_TEST_REQUIREMENTS("DU-QOS-1");

  const du_ue_index_t           ue_idx1 = to_du_ue_index(0);
  ue_ran_resource_configurator* ue_res  = create_ue(ue_idx1);
  ASSERT_NE(ue_res, nullptr);
  ASSERT_FALSE(ue_res->update(to_du_cell_index(0), srb1_creation_req(ue_idx1)).failed());

  auto resp = ue_res->update(to_du_cell_index(0), gbr_drb_creation_req(ue_idx1, true));

  ASSERT_TRUE(resp.failed_drbs.empty());
  ASSERT_TRUE(ue_res->value().drbs.contains(drb_id_t::drb1));
}

/// The UL HARQ processes of a UE that does not support mode B all operate in mode A, so a restriction none of them
/// meets is dropped rather than left to keep the logical channel out of every grant.
TEST_P(du_ran_resource_manager_tester, when_no_ul_harq_process_is_in_mode_b_then_the_allowed_harq_mode_is_dropped)
{
  qos_cfg_list.at(uint_to_five_qi(1)).allowed_harq_mode = ul_harq_mode::mode_b;

  const du_ue_index_t           ue_idx1 = to_du_ue_index(0);
  ue_ran_resource_configurator* ue_res  = create_ue(ue_idx1);
  ASSERT_NE(ue_res, nullptr);
  ASSERT_FALSE(ue_res->update(to_du_cell_index(0), srb1_creation_req(ue_idx1)).failed());
  ASSERT_FALSE(ue_res->update(to_du_cell_index(0), gbr_drb_creation_req(ue_idx1, true)).failed());

  ASSERT_TRUE(ue_res->value().drbs.contains(drb_id_t::drb1));
  ASSERT_FALSE(ue_res->value().drbs[drb_id_t::drb1].mac_cfg.allowed_harq_mode.has_value());
}

/// A restriction every UL HARQ process of the UE meets selects nothing, so it is dropped as well.
TEST_P(du_ran_resource_manager_tester, when_every_ul_harq_process_is_in_mode_a_then_the_allowed_harq_mode_is_dropped)
{
  qos_cfg_list.at(uint_to_five_qi(1)).allowed_harq_mode = ul_harq_mode::mode_a;

  const du_ue_index_t           ue_idx1 = to_du_ue_index(0);
  ue_ran_resource_configurator* ue_res  = create_ue(ue_idx1);
  ASSERT_NE(ue_res, nullptr);
  ASSERT_FALSE(ue_res->update(to_du_cell_index(0), srb1_creation_req(ue_idx1)).failed());
  ASSERT_FALSE(ue_res->update(to_du_cell_index(0), gbr_drb_creation_req(ue_idx1, true)).failed());

  ASSERT_TRUE(ue_res->value().drbs.contains(drb_id_t::drb1));
  ASSERT_FALSE(ue_res->value().drbs[drb_id_t::drb1].mac_cfg.allowed_harq_mode.has_value());
}

/// A restriction that selects a part of the UL HARQ processes of the UE reaches the logical channel configuration.
TEST_P(du_ran_resource_manager_tester, when_a_ul_harq_process_is_in_mode_a_then_the_allowed_harq_mode_is_kept)
{
  qos_cfg_list.at(uint_to_five_qi(1)).allowed_harq_mode = ul_harq_mode::mode_a;
  // The UE only takes the UL HARQ mode mask of the cell when it reports support for mode B, as per TS 38.306,
  // Section 4.2.6.1. A bit set to zero identifies a process in mode B, and only the processes the UE is given exist,
  // so the mask puts the second half of those in mode B to offer both modes.
  const unsigned nof_harqs = std::min<unsigned>(cell_cfg_list[0].ran.init_bwp.pusch.max_harq_procs,
                                                ue_capability_summary::default_max_harq_process_num);
  cell_cfg_list[0].ran.init_bwp.pusch.ul_harq_mode.fill(nof_harqs / 2, nof_harqs, false);
  ue_capability_summary ue_caps;
  ue_caps.ntn_supported            = true;
  ue_caps.ul_harq_mode_b_supported = true;

  const du_ue_index_t           ue_idx1 = to_du_ue_index(0);
  ue_ran_resource_configurator* ue_res  = create_ue(ue_idx1);
  ASSERT_NE(ue_res, nullptr);
  ASSERT_FALSE(ue_res->update(to_du_cell_index(0), srb1_creation_req(ue_idx1)).failed());
  ASSERT_FALSE(ue_res->update(to_du_cell_index(0), gbr_drb_creation_req(ue_idx1, true), nullptr, &ue_caps).failed());

  ASSERT_TRUE(ue_res->value().drbs.contains(drb_id_t::drb1));
  ASSERT_TRUE(ue_res->value().drbs[drb_id_t::drb1].mac_cfg.allowed_harq_mode.has_value());
  ASSERT_EQ(*ue_res->value().drbs[drb_id_t::drb1].mac_cfg.allowed_harq_mode, ul_harq_mode::mode_a);
}

/// The grants of a data slice take a mode B process whenever the UE has one, and an unrestricted SRB rides them. The
/// SRBs therefore take mode A as soon as the capabilities of the UE give it both modes, and not before, when the
/// restriction would select every process it has.
TEST_P(du_ran_resource_manager_tester, when_the_ue_has_both_ul_harq_modes_then_the_srbs_take_mode_a)
{
  const unsigned nof_harqs = std::min<unsigned>(cell_cfg_list[0].ran.init_bwp.pusch.max_harq_procs,
                                                ue_capability_summary::default_max_harq_process_num);
  cell_cfg_list[0].ran.init_bwp.pusch.ul_harq_mode.fill(nof_harqs / 2, nof_harqs, false);
  ue_capability_summary ue_caps;
  ue_caps.ntn_supported            = true;
  ue_caps.ul_harq_mode_b_supported = true;

  const du_ue_index_t           ue_idx1 = to_du_ue_index(0);
  ue_ran_resource_configurator* ue_res  = create_ue(ue_idx1);
  ASSERT_NE(ue_res, nullptr);
  ASSERT_FALSE(ue_res->update(to_du_cell_index(0), srb1_creation_req(ue_idx1)).failed());
  ASSERT_TRUE(ue_res->value().srbs.contains(srb_id_t::srb1));
  ASSERT_FALSE(ue_res->value().srbs[srb_id_t::srb1].mac_cfg.allowed_harq_mode.has_value())
      << "every UL HARQ process of the UE is in mode A until it reports the capability";

  ASSERT_FALSE(ue_res->update(to_du_cell_index(0), gbr_drb_creation_req(ue_idx1, true), nullptr, &ue_caps).failed());

  ASSERT_TRUE(ue_res->value().srbs[srb_id_t::srb1].mac_cfg.allowed_harq_mode.has_value());
  EXPECT_EQ(*ue_res->value().srbs[srb_id_t::srb1].mac_cfg.allowed_harq_mode, ul_harq_mode::mode_a);
}

/// A restriction no DL HARQ process of the UE carries is dropped, as it would leave the channel out of every block.
TEST_P(du_ran_resource_manager_tester, when_every_dl_harq_process_carries_feedback_then_the_restriction_is_dropped)
{
  qos_cfg_list.at(uint_to_five_qi(1)).allowed_dl_harq_feedback = dl_harq_feedback::disabled;

  const du_ue_index_t           ue_idx1 = to_du_ue_index(0);
  ue_ran_resource_configurator* ue_res  = create_ue(ue_idx1);
  ASSERT_NE(ue_res, nullptr);
  ASSERT_FALSE(ue_res->update(to_du_cell_index(0), srb1_creation_req(ue_idx1)).failed());
  ASSERT_FALSE(ue_res->update(to_du_cell_index(0), gbr_drb_creation_req(ue_idx1, true)).failed());

  ASSERT_TRUE(ue_res->value().drbs.contains(drb_id_t::drb1));
  ASSERT_FALSE(ue_res->value().drbs[drb_id_t::drb1].mac_cfg.allowed_dl_harq_feedback.has_value());
}

/// The SRBs take a process with feedback as soon as the capabilities of the UE give it processes without.
TEST_P(du_ran_resource_manager_tester, when_the_ue_has_dl_harq_processes_without_feedback_then_the_srbs_keep_it)
{
  // The DL mask only reaches a UE on an NTN band that reports both the band and the capability, where the UL mode mask
  // asks for the capability alone.
  cell_cfg_list[0].ran.dl_carrier.band = nr_band::n256;
  cell_cfg_list[0].ran.ul_carrier.band = nr_band::n256;
  // An NTN cell with more HARQ processes than the default, which the UE supports.
  constexpr unsigned nof_harqs                       = 32;
  cell_cfg_list[0].ran.init_bwp.pdsch.max_harq_procs = nof_harqs;
  cell_cfg_list[0].ran.init_bwp.pusch.max_harq_procs = nof_harqs;
  // A bit set to one disables the feedback, so the second half of the processes loses it and both remain available.
  cell_cfg_list[0].ran.init_bwp.pdsch.dl_harq_feedback_disabled.fill(nof_harqs / 2, nof_harqs, true);
  ue_capability_summary ue_caps;
  ue_caps.ntn_supported                                = true;
  ue_caps.disabled_dl_harq_feedback_supported          = true;
  ue_caps.bands[nr_band::n256].max_dl_harq_process_num = nof_harqs;
  ue_caps.bands[nr_band::n256].max_ul_harq_process_num = nof_harqs;

  const du_ue_index_t           ue_idx1 = to_du_ue_index(0);
  ue_ran_resource_configurator* ue_res  = create_ue(ue_idx1);
  ASSERT_NE(ue_res, nullptr);
  // Without the UE capabilities, the UE gets at most the default number of HARQ processes.
  const ue_rrm_config& rrm = ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).rrm;
  ASSERT_EQ(rrm.pdsch.nof_harqs, ue_capability_summary::default_max_harq_process_num);
  ASSERT_EQ(rrm.pusch.nof_harqs, ue_capability_summary::default_max_harq_process_num);
  ASSERT_EQ(static_cast<unsigned>(rrm.pdsch.dci_harq_field_size),
            log2_ceil(ue_capability_summary::default_max_harq_process_num));
  ASSERT_FALSE(ue_res->update(to_du_cell_index(0), srb1_creation_req(ue_idx1)).failed());
  ASSERT_TRUE(ue_res->value().srbs.contains(srb_id_t::srb1));
  ASSERT_FALSE(ue_res->value().srbs[srb_id_t::srb1].mac_cfg.allowed_dl_harq_feedback.has_value())
      << "every DL HARQ process of the UE carries feedback until it reports the capability";

  ASSERT_FALSE(ue_res->update(to_du_cell_index(0), gbr_drb_creation_req(ue_idx1, true), nullptr, &ue_caps).failed());

  ASSERT_TRUE(ue_res->value().srbs[srb_id_t::srb1].mac_cfg.allowed_dl_harq_feedback.has_value());
  EXPECT_EQ(*ue_res->value().srbs[srb_id_t::srb1].mac_cfg.allowed_dl_harq_feedback, dl_harq_feedback::enabled);

  // The UE gets the HARQ processes of the cell, as it reports to support them.
  EXPECT_EQ(rrm.pdsch.nof_harqs, nof_harqs);
  EXPECT_EQ(rrm.pusch.nof_harqs, nof_harqs);
  // The HARQ process number field of the DCI has the bits for all the processes.
  EXPECT_EQ(static_cast<unsigned>(rrm.pdsch.dci_harq_field_size), log2_ceil(nof_harqs));
}

TEST_P(du_ran_resource_manager_tester, when_multiple_ues_are_created_then_they_use_different_sr_offsets)
{
  const unsigned sr_period = get_config_sr_period();
  const unsigned slots_per_frame =
      NOF_SUBFRAMES_PER_FRAME *
      get_nof_slots_per_subframe(cell_cfg_list[0].ran.dl_cfg_common.init_dl_bwp.generic_params.scs);
  const unsigned nof_avail_sr_offsets = this->get_nof_sr_slot_offsets();
  du_ue_index_t  next_ue_index        = to_du_ue_index(0);

  // > Created UEs have unique (PUCCH resource, SR offset) pairs.
  std::set<std::pair<unsigned, unsigned>> sr_offsets;
  for (unsigned i = 0; i != nof_avail_sr_offsets; ++i) {
    const ue_ran_resource_configurator* ue_res = create_ue(next_ue_index);
    ASSERT_NE(ue_res, nullptr);
    ASSERT_FALSE(ue_res->resource_alloc_failed());
    const ue_rrm_config& ue_rrm_cfg = ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).rrm;
    ASSERT_LT(ue_rrm_cfg.pucch.sr_offset, sr_period);
    if (cell_cfg_list[0].ran.tdd_cfg.has_value()) {
      ASSERT_TRUE(get_active_tdd_ul_symbols(*cell_cfg_list[0].ran.tdd_cfg,
                                            ue_rrm_cfg.pucch.sr_offset % slots_per_frame,
                                            cyclic_prefix::NORMAL)
                      .length() == NOF_OFDM_SYM_PER_SLOT_NORMAL_CP);
    }
    const unsigned sr_res_id = ue_rrm_cfg.pucch.sr_res_id.value();
    ASSERT_EQ(sr_offsets.count(std::make_pair(sr_res_id, ue_rrm_cfg.pucch.sr_offset)), 0);
    sr_offsets.insert(std::make_pair(sr_res_id, ue_rrm_cfg.pucch.sr_offset));

    // Check if PUCCH config is correctly updated.
    ASSERT_TRUE(verify_pucch_cfg(ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX)));

    next_ue_index = to_du_ue_index((unsigned)next_ue_index + 1);
  }

  {
    // > No more SR offsets available. UE Resource Allocation fails.
    const ue_ran_resource_configurator* ue_res_no_resources = create_ue(next_ue_index);
    ASSERT_NE(ue_res_no_resources, nullptr);
    ASSERT_TRUE(ue_res_no_resources->resource_alloc_failed());
    ASSERT_FALSE(ue_res_no_resources->value().cell_group.cells.contains(SERVING_PCELL_IDX));
    ues.erase(next_ue_index);
  }

  // Removing one UE, should make one SR offset available.
  const du_ue_index_t ue_idx_to_rem = to_du_ue_index(test_rng::uniform_int<unsigned>(0, ues.size() - 1));
  const unsigned      rem_pucch_resource =
      ues[ue_idx_to_rem]->cell_group.cells.at(SERVING_PCELL_IDX).rrm.pucch.sr_res_id.value();
  const unsigned rem_sr_offset = ues[ue_idx_to_rem]->cell_group.cells.at(SERVING_PCELL_IDX).rrm.pucch.sr_offset;
  ues.erase(ue_idx_to_rem);
  next_ue_index                              = to_du_ue_index((unsigned)next_ue_index + 1);
  const ue_ran_resource_configurator* ue_res = create_ue(next_ue_index);
  ASSERT_NE(ue_res, nullptr);
  ASSERT_FALSE(ue_res->resource_alloc_failed());
  ASSERT_EQ(rem_pucch_resource, ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).rrm.pucch.sr_res_id.value());
  ASSERT_EQ(rem_sr_offset, ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).rrm.pucch.sr_offset);
}

TEST_P(du_ran_resource_manager_tester, max_nof_ue_contexts_of_a_cell_fits_the_du_limit)
{
  ASSERT_LE(get_max_nof_ue_contexts(), static_cast<unsigned>(MAX_NOF_DU_UES_PER_CELL));
}

TEST_P(du_ran_resource_manager_tester, when_ues_are_created_then_max_nof_ue_contexts_does_not_change)
{
  const unsigned max_nof_established = res_mng->get_max_nof_established_ue_contexts(to_du_cell_index(0));
  const unsigned max_nof_rejected    = res_mng->get_max_nof_rejected_ue_contexts(to_du_cell_index(0));
  ASSERT_GT(max_nof_established, 0);

  for (unsigned i = 0; i != 4; ++i) {
    ASSERT_NE(create_ue(to_du_ue_index(i)), nullptr);
    ASSERT_EQ(res_mng->get_max_nof_established_ue_contexts(to_du_cell_index(0)), max_nof_established);
    ASSERT_EQ(res_mng->get_max_nof_rejected_ue_contexts(to_du_cell_index(0)), max_nof_rejected);
  }
}

TEST_P(du_ran_resource_manager_tester, when_cell_runs_out_of_ue_contexts_then_ue_resource_creation_fails)
{
  const unsigned max_nof_ue_ctxts = get_max_nof_ue_contexts();
  ASSERT_EQ(fill_cell_ue_contexts(), max_nof_ue_ctxts);

  // The number of established UEs cannot exceed its upper-bound, so the last UE contexts of the cell can only be used
  // to RRC Reject UEs.
  ASSERT_TRUE(ues[to_du_ue_index(max_nof_ue_ctxts - 1)].resource_alloc_failed());

  ASSERT_EQ(create_ue(to_du_ue_index(max_nof_ue_ctxts)), nullptr);
}

TEST_P(du_ran_resource_manager_tester, when_ue_context_is_released_then_cell_accepts_a_new_ue)
{
  const unsigned max_nof_ue_ctxts = get_max_nof_ue_contexts();
  ASSERT_EQ(fill_cell_ue_contexts(), max_nof_ue_ctxts);
  ASSERT_EQ(create_ue(to_du_ue_index(max_nof_ue_ctxts)), nullptr);

  ues.erase(to_du_ue_index(0));

  ASSERT_NE(create_ue(to_du_ue_index(max_nof_ue_ctxts)), nullptr);
}

TEST_P(du_ran_resource_manager_tester, when_ue_without_resources_is_released_then_its_context_is_reused)
{
  // Use all the UE contexts of the cell. No context is left for another UE.
  const unsigned max_nof_ue_ctxts = get_max_nof_ue_contexts();
  ASSERT_EQ(fill_cell_ue_contexts(), max_nof_ue_ctxts);
  ASSERT_EQ(create_ue(to_du_ue_index(max_nof_ue_ctxts)), nullptr);

  // The last UE has a context but no PCell resources.
  const du_ue_index_t rejected_ue = to_du_ue_index(max_nof_ue_ctxts - 1);
  ASSERT_TRUE(ues[rejected_ue].resource_alloc_failed());
  ues.erase(rejected_ue);

  ASSERT_NE(create_ue(to_du_ue_index(max_nof_ue_ctxts)), nullptr);
}

INSTANTIATE_TEST_SUITE_P(du_ran_resource_manager_tester,
                         du_ran_resource_manager_tester,
                         ::testing::Values(params{duplex_mode::FDD}, params{duplex_mode::TDD}));

/////////     Test DU RAN resource manager for multiple UE PUCCH configurations      /////////

namespace du_test_multiple_pucch_cfg {

struct pucch_cfg_builder_params {
  unsigned nof_res_harq = 6;
  unsigned nof_harq_cfg = 1;
  unsigned nof_res_sr   = 2;
  unsigned nof_res_csi  = 1;
};

struct pucch_cnt_builder_params {
  unsigned               nof_res_sr               = 2;
  unsigned               nof_res_csi              = 1;
  unsigned               max_allowed_pucch_grants = 4;
  sr_periodicity         sr_period                = sr_periodicity::sl_40;
  csi_report_periodicity csi_period               = csi_report_periodicity::slots80;
};

std::ostream& operator<<(std::ostream& out, const pucch_cnt_builder_params& params)
{
  out << fmt::format("nof_res_sr={}, nof_res_csi={}, max_pucch_grants={}, sr_period_slots={}, csi_period_slots={}",
                     params.nof_res_sr,
                     params.nof_res_csi,
                     params.max_allowed_pucch_grants,
                     sr_periodicity_to_slot(params.sr_period),
                     to_underlying(params.csi_period));
  return out;
}

} // namespace du_test_multiple_pucch_cfg

using namespace du_test_multiple_pucch_cfg;

static du_cell_config make_custom_du_cell_config(const pucch_cfg_builder_params& pucch_params_)
{
  du_cell_config du_cfg                 = config_helpers::make_default_du_cell_config();
  auto&          pucch_params           = du_cfg.ran.init_bwp.pucch.resources;
  pucch_params.res_set_size             = pucch_params_.nof_res_harq;
  pucch_params.nof_cell_sr_resources    = pucch_params_.nof_res_sr;
  pucch_params.nof_cell_csi_resources   = pucch_params_.nof_res_csi;
  pucch_params.nof_cell_res_set_configs = pucch_params_.nof_harq_cfg;
  auto& f1_params                       = std::get<pucch_f1_params>(pucch_params.f0_or_f1_params);
  f1_params.nof_cyc_shifts              = pucch_nof_cyclic_shifts::six;
  f1_params.occ_supported               = true;

  return du_cfg;
}

class du_ran_res_mng_multiple_cfg_tester : public du_ran_resource_manager_tester_base,
                                           public ::testing::TestWithParam<pucch_cfg_builder_params>
{
protected:
  explicit du_ran_res_mng_multiple_cfg_tester() :
    du_ran_resource_manager_tester_base(cell_config_builder_params{}, make_custom_du_cell_config(GetParam()))
  {
    ocudu_assert(default_ue_cell_cfg.csi_meas_cfg.has_value() and
                     not default_ue_cell_cfg.csi_meas_cfg.value().csi_report_cfg_list.empty() and
                     std::holds_alternative<csi_report_config::periodic_or_semi_persistent_report_on_pucch>(
                         default_ue_cell_cfg.csi_meas_cfg.value().csi_report_cfg_list[0].report_cfg_type),
                 "CSI report configuration is required for this unittest;");
  }

  // Retrieve the interval [ ID_start, ID_stop] with the initial and final IDs of the UE's PUCCH resources used for
  // HARQ from the UE's PUCCH resource layout.
  interval<unsigned, true> get_pucch_res_id_interval(const config_helpers::ue_pucch_res_layout& layout,
                                                     pucch_format                               format) const
  {
    const auto&    pucch_res_set = format == pucch_format::FORMAT_1 ? layout.res_set_0 : layout.res_set_1;
    const unsigned expected_pucch_res_set_size =
        format == pucch_format::FORMAT_1 ? cell_cfg_list[0].ran.init_bwp.pucch.resources.res_set_size.value()
                                         : cell_cfg_list[0].ran.init_bwp.pucch.resources.res_set_size.value();
    if (expected_pucch_res_set_size != pucch_res_set.size()) {
      return {};
    }

    return {layout.res_list[pucch_res_set.front()].ded_id(), layout.res_list[pucch_res_set.back()].ded_id()};
  }

  // Retrieve the expected interval [ ID_start, ID_stop] with the initial and final IDs of the UE's PUCCH resources used
  // for HARQ.
  interval<unsigned, true> get_expected_pucch_res_id_interval(unsigned ue_idx, pucch_format format) const
  {
    const unsigned expected_nof_pucch_res = format == pucch_format::FORMAT_1
                                                ? cell_cfg_list[0].ran.init_bwp.pucch.resources.res_set_size.value()
                                                : cell_cfg_list[0].ran.init_bwp.pucch.resources.res_set_size.value();

    if (expected_nof_pucch_res == 0) {
      return interval<unsigned, true>{};
    }

    const unsigned nof_harq_cfgs = cell_cfg_list[0].ran.init_bwp.pucch.resources.nof_cell_res_set_configs;
    const unsigned f2_res_idx_offset =
        format == pucch_format::FORMAT_1
            ? 0U
            : cell_cfg_list[0].ran.init_bwp.pucch.resources.res_set_size.value() * nof_harq_cfgs +
                  cell_cfg_list[0].ran.init_bwp.pucch.resources.nof_cell_sr_resources;
    return {f2_res_idx_offset + (ue_idx % nof_harq_cfgs) * expected_nof_pucch_res,
            f2_res_idx_offset + (ue_idx % nof_harq_cfgs) * expected_nof_pucch_res + expected_nof_pucch_res - 1};
  }

  // Get the number of available resources and offsets for SR/CSI. The return value is the minimum(available_SR_offset *
  // available_SR_resources, available_CSI_offset * available_CSI_resources). The booleans indicates whether the
  // resources and offsets are limited by the SR (bool_0 == true) or CSI (bool_1 == true), or both (bool_0 == true and
  // bool_1 == true).
  std::tuple<unsigned, bool, bool> get_nof_available_resources() const
  {
    const unsigned slots_per_frame =
        NOF_SUBFRAMES_PER_FRAME *
        get_nof_slots_per_subframe(cell_cfg_list[0].ran.dl_cfg_common.init_dl_bwp.generic_params.scs);
    unsigned nof_sr_offsets  = 0;
    unsigned nof_csi_offsets = 0;

    // Get the available offsets for SR.
    const unsigned sr_period_slots = get_config_sr_period();
    if (cell_cfg_list[0].ran.tdd_cfg.has_value()) {
      for (unsigned j = 0; j != sr_period_slots; ++j) {
        if (get_active_tdd_ul_symbols(*cell_cfg_list[0].ran.tdd_cfg, j % slots_per_frame, cyclic_prefix::NORMAL)
                .length() == NOF_OFDM_SYM_PER_SLOT_NORMAL_CP) {
          nof_sr_offsets++;
        }
      }
    } else {
      nof_sr_offsets += sr_period_slots;
    }
    const unsigned nof_avail_sr_res =
        nof_sr_offsets * cell_cfg_list[0].ran.init_bwp.pucch.resources.nof_cell_sr_resources;

    // Get the available offsets for CSI.
    const unsigned csi_period_slots = to_underlying(default_csi_pucch_res_cfg.report_slot_period);
    if (cell_cfg_list[0].ran.tdd_cfg.has_value()) {
      for (unsigned j = 0; j != csi_period_slots; ++j) {
        if (get_active_tdd_ul_symbols(*cell_cfg_list[0].ran.tdd_cfg, j % slots_per_frame, cyclic_prefix::NORMAL)
                .length() == NOF_OFDM_SYM_PER_SLOT_NORMAL_CP) {
          nof_csi_offsets++;
        }
      }
    } else {
      nof_csi_offsets += csi_period_slots;
    }

    const unsigned nof_avail_csi_res =
        nof_csi_offsets * cell_cfg_list[0].ran.init_bwp.pucch.resources.nof_cell_csi_resources;

    // Note: right now we are using two PUCCH resources for SR.
    return {std::min(nof_avail_sr_res, nof_avail_csi_res),
            nof_avail_sr_res <= nof_avail_csi_res,
            nof_avail_csi_res <= nof_avail_sr_res};
  }
};

TEST_P(du_ran_res_mng_multiple_cfg_tester, test_correct_resource_creation_indexing)
{
  const unsigned sr_period  = get_config_sr_period();
  const unsigned csi_period = get_config_csi_period();
  const unsigned slots_per_frame =
      NOF_SUBFRAMES_PER_FRAME *
      get_nof_slots_per_subframe(cell_cfg_list[0].ran.dl_cfg_common.init_dl_bwp.generic_params.scs);
  std::tuple<unsigned, bool, bool> avail_res     = get_nof_available_resources();
  du_ue_index_t                    next_ue_index = to_du_ue_index(0);

  // > Created UEs have unique (PUCCH resource, SR offset) pairs.
  std::set<std::pair<unsigned, unsigned>> sr_offsets;
  std::set<std::pair<unsigned, unsigned>> csi_offsets;
  for (unsigned i = 0; i != std::get<0>(avail_res); ++i) {
    const ue_ran_resource_configurator* ue_res = create_ue(next_ue_index);
    ASSERT_NE(ue_res, nullptr);
    ASSERT_FALSE(ue_res->resource_alloc_failed());

    // Check if the SR has been assigned to the UE.
    const ue_rrm_config& ue_rrm_cfg = ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).rrm;
    ASSERT_LT(ue_rrm_cfg.pucch.sr_offset, sr_period);
    // Make sure the SR is in a fully-UL slot.
    if (cell_cfg_list[0].ran.tdd_cfg.has_value()) {
      ASSERT_TRUE(get_active_tdd_ul_symbols(*cell_cfg_list[0].ran.tdd_cfg,
                                            ue_rrm_cfg.pucch.sr_offset % slots_per_frame,
                                            cyclic_prefix::NORMAL)
                      .length() == NOF_OFDM_SYM_PER_SLOT_NORMAL_CP);
    }
    const unsigned sr_res_id = ue_rrm_cfg.pucch.sr_res_id.value();
    ASSERT_EQ(sr_offsets.count(std::make_pair(sr_res_id, ue_rrm_cfg.pucch.sr_offset)), 0);
    sr_offsets.insert(std::make_pair(sr_res_id, ue_rrm_cfg.pucch.sr_offset));

    // Check if the CSI has been assigned to the UE.
    ASSERT_TRUE(has_ue_csi_cfg(ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).serv_cell_cfg));
    const auto& ue_csi_cfg = get_ue_csi_cfg(ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).serv_cell_cfg);
    ASSERT_FALSE(ue_csi_cfg.pucch_csi_res_list.empty());
    const unsigned ue_csi_pucch_res_id =
        ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).rrm.csi.periodic_report->res_id.value();
    const unsigned ue_csi_pucch_offset = ue_csi_cfg.report_slot_offset;
    ASSERT_EQ(csi_period, to_underlying(ue_csi_cfg.report_slot_period));
    // Make sure the CSI is in a fully-UL slot.
    if (cell_cfg_list[0].ran.tdd_cfg.has_value()) {
      ASSERT_TRUE(get_active_tdd_ul_symbols(
                      *cell_cfg_list[0].ran.tdd_cfg, ue_csi_pucch_offset % slots_per_frame, cyclic_prefix::NORMAL)
                      .length() == NOF_OFDM_SYM_PER_SLOT_NORMAL_CP);
    }
    ASSERT_EQ(csi_offsets.count(std::make_pair(ue_csi_pucch_res_id, ue_csi_pucch_offset)), 0);
    csi_offsets.insert(std::make_pair(ue_csi_pucch_res_id, ue_csi_pucch_offset));

    // Check if PUCCH resources for HARQ indexing is distributed over different HARQ configurations.
    const interval<unsigned, true> expected_f1 =
        get_expected_pucch_res_id_interval(static_cast<unsigned>(next_ue_index), ocudu::pucch_format::FORMAT_1);
    const auto layout = config_helpers::make_ue_pucch_res_layout(
        res_mng->get_cell_rrm_config(to_du_cell_index(0)).pucch.res, ue_rrm_cfg);
    const interval<unsigned, true> actual_f1 = get_pucch_res_id_interval(layout, ocudu::pucch_format::FORMAT_1);
    const interval<unsigned, true> expected_f2 =
        get_expected_pucch_res_id_interval(static_cast<unsigned>(next_ue_index), ocudu::pucch_format::FORMAT_2);
    const interval<unsigned, true> actual_f2 = get_pucch_res_id_interval(layout, ocudu::pucch_format::FORMAT_2);

    ASSERT_TRUE(expected_f1.start() == actual_f1.start() and expected_f1.stop() == actual_f1.stop());
    ASSERT_TRUE(expected_f2.start() == actual_f2.start() and expected_f2.stop() == actual_f2.stop());

    next_ue_index = to_du_ue_index((unsigned)next_ue_index + 1);
  }

  {
    // > No more SR offsets available. UE Resource Allocation fails.
    const ue_ran_resource_configurator* empty_ue_res = create_ue(next_ue_index);
    ASSERT_NE(empty_ue_res, nullptr);
    ASSERT_TRUE(empty_ue_res->resource_alloc_failed());
    ues.erase(next_ue_index);
  }

  // Remove 1 UE and verify if the new resource can be allocated to another UE.
  const du_ue_index_t ue_idx_to_rem = to_du_ue_index(test_rng::uniform_int<unsigned>(0, ues.size() - 1));
  const unsigned      rem_sr_pucch_resource =
      ues[ue_idx_to_rem]->cell_group.cells.at(SERVING_PCELL_IDX).rrm.pucch.sr_res_id.value();
  const unsigned rem_sr_offset = ues[ue_idx_to_rem]->cell_group.cells.at(SERVING_PCELL_IDX).rrm.pucch.sr_offset;
  const unsigned rem_csi_pucch_resource_id =
      ues[ue_idx_to_rem]->cell_group.cells.at(SERVING_PCELL_IDX).rrm.csi.periodic_report->res_id.value();
  const unsigned rem_csi_offset =
      get_ue_csi_cfg(ues[ue_idx_to_rem]->cell_group.cells.at(SERVING_PCELL_IDX).serv_cell_cfg).report_slot_offset;

  ues.erase(ue_idx_to_rem);
  next_ue_index                              = to_du_ue_index((unsigned)next_ue_index + 1);
  const ue_ran_resource_configurator* ue_res = create_ue(next_ue_index);
  ASSERT_NE(ue_res, nullptr);
  ASSERT_FALSE(ue_res->resource_alloc_failed());

  // If the resources and offset were limited by the SR, then check if a new SR can be allocated.
  const bool nof_ue_limited_by_sr_resources = std::get<1>(avail_res);
  if (nof_ue_limited_by_sr_resources) {
    ASSERT_EQ(rem_sr_pucch_resource,
              ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).rrm.pucch.sr_res_id.value());
    ASSERT_EQ(rem_sr_offset, ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).rrm.pucch.sr_offset);
  }

  // If the resources and offset were limited by the CSI, then check if a new CSI can be allocated.
  const bool nof_ue_limited_by_csi_resources = std::get<2>(avail_res);
  if (nof_ue_limited_by_csi_resources) {
    ASSERT_EQ(rem_csi_pucch_resource_id,
              ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).rrm.csi.periodic_report->res_id.value());
    ASSERT_EQ(rem_csi_offset,
              get_ue_csi_cfg(ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).serv_cell_cfg).report_slot_offset);
  }
}

INSTANTIATE_TEST_SUITE_P(different_pucch_resources,
                         du_ran_res_mng_multiple_cfg_tester,
                         // clang-format off
                         //                                   nof: harq | harq cfg | sr | csi
                         ::testing::Values(pucch_cfg_builder_params{ 6,        1,    4,   1 },
                                           pucch_cfg_builder_params{ 6,        3,    6,   3 },
                                           pucch_cfg_builder_params{ 8,        5,    4,   7 },
                                           pucch_cfg_builder_params{ 3,        1,    1,   1 },
                                           pucch_cfg_builder_params{ 7,        7,    4,   9 },
                                           pucch_cfg_builder_params{ 8,        8,    4,  10 })
                         // clang-format on
);

static du_cell_config
make_custom_du_cell_config_for_pucch_cnt(const pucch_cnt_builder_params&                            pucch_params_,
                                         const config_helpers::cell_config_builder_params_extended& params = {})
{
  du_cell_config du_cfg               = config_helpers::make_default_du_cell_config(params);
  auto&          pucch_params         = du_cfg.ran.init_bwp.pucch.resources;
  pucch_params.nof_cell_sr_resources  = pucch_params_.nof_res_sr;
  pucch_params.nof_cell_csi_resources = pucch_params_.nof_res_csi;
  auto& f1_params                     = std::get<pucch_f1_params>(pucch_params.f0_or_f1_params);
  f1_params.nof_cyc_shifts            = pucch_nof_cyclic_shifts::six;
  f1_params.occ_supported             = true;

  du_cfg.ran.init_bwp.pucch.sr_period = pucch_params_.sr_period;
  if (du_cfg.ran.init_bwp.csi.has_value()) {
    auto&          csi_params       = du_cfg.ran.init_bwp.csi.value();
    const unsigned csi_period_slots = to_underlying(pucch_params_.csi_period);
    csi_params.csi_rs_period        = static_cast<csi_resource_periodicity>(csi_period_slots);

    // Ensure CSI offsets remain within the selected period.
    for (unsigned& offset : csi_params.meas_csi_slot_offsets) {
      offset = offset % csi_period_slots;
    }
    for (unsigned& offset : csi_params.zp_csi_slot_offsets) {
      offset = offset % csi_period_slots;
    }
    csi_params.tracking_csi_slot_offset = csi_params.tracking_csi_slot_offset % csi_period_slots;
    if (csi_params.tracking_csi_slot_offset + 1 >= csi_period_slots) {
      csi_params.tracking_csi_slot_offset = csi_period_slots > 1 ? csi_period_slots - 2 : 0;
    }
    if (csi_params.csi_report_slot_offset.has_value()) {
      csi_params.csi_report_slot_offset = *csi_params.csi_report_slot_offset % csi_period_slots;
    }
  }

  return du_cfg;
}

class du_ran_res_mng_pucch_cnt_tester : public du_ran_resource_manager_tester_base,
                                        public ::testing::TestWithParam<pucch_cnt_builder_params>
{
protected:
  explicit du_ran_res_mng_pucch_cnt_tester(cell_config_builder_params params_ = {.dl_carrier{.arfcn_f_ref = 520002U}}) :
    du_ran_resource_manager_tester_base(params_,
                                        make_custom_du_cell_config_for_pucch_cnt(GetParam(), params_),
                                        GetParam().max_allowed_pucch_grants)
  {
    ocudu_assert(default_ue_cell_cfg.csi_meas_cfg.has_value() and
                     not default_ue_cell_cfg.csi_meas_cfg.value().csi_report_cfg_list.empty() and
                     std::holds_alternative<csi_report_config::periodic_or_semi_persistent_report_on_pucch>(
                         default_ue_cell_cfg.csi_meas_cfg.value().csi_report_cfg_list[0].report_cfg_type),
                 "CSI report configuration is required for this unittest;");
    lcm_csi_sr_period = std::lcm(sr_periodicity_to_slot(GetParam().sr_period), to_underlying(GetParam().csi_period));
    pucch_cnts.resize(lcm_csi_sr_period, 0);
  }

  unsigned              lcm_csi_sr_period;
  std::vector<unsigned> pucch_cnts;
};

TEST_P(du_ran_res_mng_pucch_cnt_tester, test_du_pucch_cnt)
{
  du_ue_index_t next_ue_index = to_du_ue_index(0);

  // > Created UEs have unique (PUCCH resource, SR offset) pairs.
  std::set<std::pair<unsigned, unsigned>> sr_offsets;
  std::set<std::pair<unsigned, unsigned>> csi_offsets;
  for (unsigned i = 0; i != 1000; ++i) {
    const ue_ran_resource_configurator* ue_res = create_ue(next_ue_index);
    if (ue_res == nullptr) {
      break;
    }
    if (ue_res->resource_alloc_failed()) {
      ues.erase(next_ue_index);
      break;
    }

    // Check if the SR has been assigned to the UE.
    const unsigned sr_res_id = ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).rrm.pucch.sr_res_id.value();
    const unsigned sr_offset = ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).rrm.pucch.sr_offset;
    ASSERT_EQ(sr_offsets.count(std::make_pair(sr_res_id, sr_offset)), 0);
    sr_offsets.insert(std::make_pair(sr_res_id, sr_offset));

    // Check if the CSI has been assigned to the UE.
    ASSERT_TRUE(has_ue_csi_cfg(ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).serv_cell_cfg));
    const auto& ue_csi_cfg = get_ue_csi_cfg(ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).serv_cell_cfg);
    ASSERT_FALSE(ue_csi_cfg.pucch_csi_res_list.empty());
    const unsigned csi_pucch_res_id =
        ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).rrm.csi.periodic_report->res_id.value();
    const unsigned csi_offset = ue_csi_cfg.report_slot_offset;
    ASSERT_EQ(csi_offsets.count(std::make_pair(csi_pucch_res_id, csi_offset)), 0);
    csi_offsets.insert(std::make_pair(csi_pucch_res_id, csi_offset));

    // Check the offsets results in the SR and CSI not exceeding the max PUCCH grants.
    std::set<unsigned> csi_sr_offset_for_pucch_cnt;
    for (unsigned sr_off = sr_offset; sr_off < lcm_csi_sr_period; sr_off += get_config_sr_period()) {
      csi_sr_offset_for_pucch_cnt.emplace(sr_off);
    }

    for (unsigned csi_off = csi_offset; csi_off < lcm_csi_sr_period; csi_off += get_config_csi_period()) {
      csi_sr_offset_for_pucch_cnt.emplace(csi_off);
    }

    for (auto offset : csi_sr_offset_for_pucch_cnt) {
      ocudu_assert(offset < static_cast<unsigned>(pucch_cnts.size()),
                   "Index exceeds the size of the PUCCH grants vector");
      ++pucch_cnts[offset];
    }

    for (auto pucch_slot_cnt : pucch_cnts) {
      ASSERT_TRUE(pucch_slot_cnt <= GetParam().max_allowed_pucch_grants);
    }

    next_ue_index = to_du_ue_index((unsigned)next_ue_index + 1);
  }

  // Erase a random UE and attempt.
  const du_ue_index_t ue_idx_to_rem = to_du_ue_index(test_rng::uniform_int<unsigned>(0, ues.size() - 1));
  ues.erase(ue_idx_to_rem);

  // Attempt a new allocation and verify it is successful.
  next_ue_index                              = to_du_ue_index((unsigned)next_ue_index + 1);
  const ue_ran_resource_configurator* ue_res = create_ue(next_ue_index);
  ASSERT_NE(ue_res, nullptr);
  ASSERT_FALSE(ue_res->resource_alloc_failed());
}

INSTANTIATE_TEST_SUITE_P(
    parametrized_test_for_du_pucch_cnt,
    du_ran_res_mng_pucch_cnt_tester,
    // clang-format off
       ::testing::Values(
       pucch_cnt_builder_params{ 2, 2, 5, ocudu::sr_periodicity::sl_10, ocudu::csi_report_periodicity::slots10 },
       pucch_cnt_builder_params{ 2, 2, 5, ocudu::sr_periodicity::sl_20, ocudu::csi_report_periodicity::slots20 },
       pucch_cnt_builder_params{ 2, 2, 5, ocudu::sr_periodicity::sl_20, ocudu::csi_report_periodicity::slots20 },
       pucch_cnt_builder_params{ 7, 4, 11, ocudu::sr_periodicity::sl_20, ocudu::csi_report_periodicity::slots40 },
       pucch_cnt_builder_params{ 10, 5, 15,  ocudu::sr_periodicity::sl_40, ocudu::csi_report_periodicity::slots80 },
       pucch_cnt_builder_params{ 19, 20, 29, ocudu::sr_periodicity::sl_40, ocudu::csi_report_periodicity::slots80 }
       )
    // clang-format on
);

class du_ran_res_mng_pucch_cnt_sr_only_tester : public du_ran_resource_manager_tester_base,
                                                public ::testing::TestWithParam<pucch_cnt_builder_params>
{
protected:
  explicit du_ran_res_mng_pucch_cnt_sr_only_tester(
      cell_config_builder_params params_ = {.dl_carrier{.arfcn_f_ref = 520002U}, .csi_rs_enabled = false}) :
    du_ran_resource_manager_tester_base(params_,
                                        make_custom_du_cell_config_for_pucch_cnt(GetParam(), params_),
                                        GetParam().max_allowed_pucch_grants)
  {
    pucch_cnts.resize(sr_periodicity_to_slot(GetParam().sr_period), 0);
  }

  std::vector<unsigned> pucch_cnts;
};

TEST_P(du_ran_res_mng_pucch_cnt_sr_only_tester, test_du_pucch_cnt_sr_only)
{
  du_ue_index_t next_ue_index = to_du_ue_index(0);

  // > Created UEs have unique (PUCCH resource, SR offset) pairs.
  std::set<std::pair<unsigned, unsigned>> sr_offsets;
  for (unsigned i = 0; i != 1000; ++i) {
    const ue_ran_resource_configurator* ue_res = create_ue(next_ue_index);
    if (ue_res == nullptr) {
      break;
    }
    if (ue_res->resource_alloc_failed()) {
      ues.erase(next_ue_index);
      break;
    }

    // Check if the SR has been assigned to the UE.
    const unsigned sr_res_id = ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).rrm.pucch.sr_res_id.value();
    const unsigned sr_offset = ue_res->value().cell_group.cells.at(SERVING_PCELL_IDX).rrm.pucch.sr_offset;
    ASSERT_EQ(sr_offsets.count(std::make_pair(sr_res_id, sr_offset)), 0);
    sr_offsets.insert(std::make_pair(sr_res_id, sr_offset));

    ocudu_assert(sr_offset < static_cast<unsigned>(pucch_cnts.size()),
                 "Index exceeds the size of the PUCCH grants vector");
    ++pucch_cnts[sr_offset];

    for (auto pucch_slot_cnt : pucch_cnts) {
      ASSERT_TRUE(pucch_slot_cnt <= GetParam().max_allowed_pucch_grants);
    }

    next_ue_index = to_du_ue_index((unsigned)next_ue_index + 1);
  }

  // Erase a random UE and attempt.
  const du_ue_index_t ue_idx_to_rem = to_du_ue_index(test_rng::uniform_int<unsigned>(0, ues.size() - 1));
  ues.erase(ue_idx_to_rem);

  // Attempt a new allocation and verify it is successful.
  next_ue_index                              = to_du_ue_index((unsigned)next_ue_index + 1);
  const ue_ran_resource_configurator* ue_res = create_ue(next_ue_index);
  ASSERT_NE(ue_res, nullptr);
  ASSERT_FALSE(ue_res->resource_alloc_failed());
}

INSTANTIATE_TEST_SUITE_P(
    parametrized_test_for_du_pucch_cnt,
    du_ran_res_mng_pucch_cnt_sr_only_tester,
    // clang-format off
       ::testing::Values(
       pucch_cnt_builder_params{ 5, 0, 5, ocudu::sr_periodicity::sl_10, ocudu::csi_report_periodicity::slots10 },
       pucch_cnt_builder_params{ 5, 0, 5, ocudu::sr_periodicity::sl_20, ocudu::csi_report_periodicity::slots10 },
       pucch_cnt_builder_params{ 11, 0, 11, ocudu::sr_periodicity::sl_20, ocudu::csi_report_periodicity::slots10 },
       pucch_cnt_builder_params{ 15, 0, 15,  ocudu::sr_periodicity::sl_40, ocudu::csi_report_periodicity::slots10 },
       pucch_cnt_builder_params{ 29, 0, 29, ocudu::sr_periodicity::sl_40, ocudu::csi_report_periodicity::slots10 }
       )
    // clang-format on
);

/////////     Test the DU RAN resource manager for both PUCCH and SRS resources      /////////

// This helper builds a DU cell configuration with a custom PUCCH and SRS configuration. The input parameter
// pucch_has_more_res_than_srs indicates whether the PUCCH or SRS configuration allows more resources than the other.
// This way, we can test the allocation and de-allocation of resources when the DU rejects a UE due to lack of PUCCH or
// SRS resources.
static du_cell_config make_custom_pucch_srs_cell_config(bool pucch_has_more_res_than_srs)
{
  du_cell_config du_cfg                 = config_helpers::make_default_du_cell_config();
  auto&          pucch_params           = du_cfg.ran.init_bwp.pucch.resources;
  pucch_params.res_set_size             = 6U;
  pucch_params.res_set_size             = 6U;
  pucch_params.nof_cell_sr_resources    = pucch_has_more_res_than_srs ? 10U : 1U;
  pucch_params.nof_cell_csi_resources   = pucch_has_more_res_than_srs ? 10U : 1U;
  pucch_params.nof_cell_res_set_configs = 1U;
  auto& f1_params                       = std::get<pucch_f1_params>(pucch_params.f0_or_f1_params);
  f1_params.nof_cyc_shifts              = pucch_nof_cyclic_shifts::no_cyclic_shift;
  f1_params.occ_supported               = false;

  auto& tdd_cfg                              = du_cfg.ran.tdd_cfg.emplace();
  tdd_cfg.pattern1.dl_ul_tx_period_nof_slots = 10;
  tdd_cfg.pattern1.nof_dl_slots              = 7;
  tdd_cfg.pattern1.nof_dl_symbols            = 10;
  tdd_cfg.pattern1.nof_ul_slots              = 2;
  tdd_cfg.pattern1.nof_ul_symbols            = 0;

  du_cfg.ran.init_bwp.pucch.sr_period = ocudu::sr_periodicity::sl_10;

  auto& srs_cfg = du_cfg.ran.init_bwp.srs_cfg.emplace();

  // Generates a random SRS configuration.
  srs_cfg.srs_type_enabled          = srs_type::periodic;
  srs_cfg.tx_comb                   = tx_comb_size::n2;
  srs_cfg.max_nof_symbols           = 1U;
  srs_cfg.nof_symbols               = srs_nof_symbols::n1;
  srs_cfg.cyclic_shift_reuse_factor = nof_cyclic_shifts::no_cyclic_shift;
  srs_cfg.sequence_id_reuse_factor  = 1U;
  srs_cfg.srs_period_prohib_time    = du_cfg.ran.tdd_cfg.has_value() ? srs_periodicity::sl10 : srs_periodicity::sl1;

  pucch_params.max_nof_symbols = NOF_OFDM_SYM_PER_SLOT_NORMAL_CP - srs_cfg.max_nof_symbols.value();
  f1_params.nof_syms           = std::min(f1_params.nof_syms.value(), pucch_params.max_nof_symbols.value());

  return du_cfg;
}

class du_ran_res_mng_pucch_srs_tester : public du_ran_resource_manager_tester_base,
                                        public ::testing::TestWithParam<bool>
{
protected:
  explicit du_ran_res_mng_pucch_srs_tester() :
    du_ran_resource_manager_tester_base(cell_config_builder_params{}, make_custom_pucch_srs_cell_config(GetParam()))
  {
    ocudu_assert(default_ue_cell_cfg.csi_meas_cfg.has_value() and
                     not default_ue_cell_cfg.csi_meas_cfg.value().csi_report_cfg_list.empty() and
                     std::holds_alternative<csi_report_config::periodic_or_semi_persistent_report_on_pucch>(
                         default_ue_cell_cfg.csi_meas_cfg.value().csi_report_cfg_list[0].report_cfg_type),
                 "CSI report configuration is required for this unittest;");
  }
};

TEST_P(du_ran_res_mng_pucch_srs_tester, when_alloc_fails_then_ue_has_no_pcell_cfg)
{
  // This tests how the DU handles the RAN resource allocation failure due to lack of PUCCH or SRS resources.
  for (unsigned i = 0; i != MAX_NOF_DU_UES; ++i) {
    du_ue_index_t                       next_ue_index = to_du_ue_index(i);
    const ue_ran_resource_configurator* ue_res        = create_ue(next_ue_index);
    ASSERT_NE(ue_res, nullptr);
    if (ue_res->resource_alloc_failed()) {
      ASSERT_FALSE(ue_res->value().cell_group.cells.contains(SERVING_PCELL_IDX));
      break;
    } else {
      ASSERT_FALSE(ue_res->value()
                       .cell_group.cells.at(SERVING_PCELL_IDX)
                       .serv_cell_cfg.csi_meas_cfg->csi_report_cfg_list.empty());
      ASSERT_TRUE(ue_res->value()
                      .cell_group.cells.at(SERVING_PCELL_IDX)
                      .serv_cell_cfg.ul_config->init_ul_bwp.srs_cfg.has_value());
    }
  }
}

INSTANTIATE_TEST_SUITE_P(different_f1_f2_resources, du_ran_res_mng_pucch_srs_tester, ::testing::Values(true, false));

// ---- Configured Grant type consistency across cells ----

namespace {

// Builds a DU cell list of two cells, each with the given Configured Grant type, or with CG disabled when unset.
std::vector<du_cell_config> make_two_cell_cfg_list(std::optional<cg_builder_params::cg_type> cell0_cg,
                                                   std::optional<cg_builder_params::cg_type> cell1_cg)
{
  std::vector<du_cell_config> cells(2, config_helpers::make_default_du_cell_config());
  cells[1].ran.pci = static_cast<pci_t>(cells[0].ran.pci + 1);
  for (unsigned i = 0; i != cells.size(); ++i) {
    const std::optional<cg_builder_params::cg_type>& cg_type = i == 0 ? cell0_cg : cell1_cg;
    if (cg_type.has_value()) {
      cells[i].ran.init_bwp.cg_cfg = cg_builder_params{.type = cg_type.value()};
    }
  }
  return cells;
}

std::unique_ptr<du_ran_resource_manager_impl> make_res_mng(std::vector<du_cell_config>& cells)
{
  static const std::map<srb_id_t, du_srb_config>  srbs;
  static const std::map<five_qi_t, du_qos_config> qos =
      config_helpers::make_default_du_qos_config_list(/* warn_on_drop */ true, 1000);
  static const du_test_mode_config test_mode_cfg{};
  return std::make_unique<du_ran_resource_manager_impl>(cells, scheduler_expert_config{}, srbs, qos, test_mode_cfg);
}

} // namespace

/// The DU builds one Configured Grant resource manager for all its cells, picking the implementation from the first
/// cell. A cell configured for the other CG type would be served by the wrong implementation, so the DU must refuse
/// the configuration at construction rather than mis-serve UEs later.
TEST(du_ran_resource_manager_cg_type_test, cells_disagreeing_on_the_cg_type_are_rejected)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-BW-16-3");

  const std::vector<std::pair<std::optional<cg_builder_params::cg_type>, std::optional<cg_builder_params::cg_type>>>
      mismatches = {{cg_builder_params::cg_type::type1, cg_builder_params::cg_type::type2},
                    {cg_builder_params::cg_type::type2, cg_builder_params::cg_type::type1},
                    // A first cell with no CG at all yields the Type 1 manager, so a Type 2 cell behind it is a
                    // mismatch as well.
                    {std::nullopt, cg_builder_params::cg_type::type2}};

  for (const auto& [cell0_cg, cell1_cg] : mismatches) {
    std::vector<du_cell_config> cells = make_two_cell_cfg_list(cell0_cg, cell1_cg);
    EXPECT_DEATH({ auto res_mng = make_res_mng(cells); }, "All cells of a DU must use the same Configured Grant type");
  }
}

/// The counterpart: cells that agree, and a cell left without CG behind a Type 1 cell, must be accepted.
TEST(du_ran_resource_manager_cg_type_test, cells_agreeing_on_the_cg_type_are_accepted)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-BW-16-3");

  const std::vector<std::pair<std::optional<cg_builder_params::cg_type>, std::optional<cg_builder_params::cg_type>>>
      matches = {{cg_builder_params::cg_type::type1, cg_builder_params::cg_type::type1},
                 {cg_builder_params::cg_type::type2, cg_builder_params::cg_type::type2},
                 {std::nullopt, std::nullopt},
                 {std::nullopt, cg_builder_params::cg_type::type1},
                 {cg_builder_params::cg_type::type1, std::nullopt}};

  for (const auto& [cell0_cg, cell1_cg] : matches) {
    std::vector<du_cell_config> cells = make_two_cell_cfg_list(cell0_cg, cell1_cg);
    EXPECT_NE(make_res_mng(cells), nullptr);
  }
}

namespace {

/// Builds a request to set up a DRB that uses a GBR 5QI, with the given DRB ID.
f1ap_ue_context_update_request make_drb_setup_req(du_ue_index_t ue_index, drb_id_t drb_id)
{
  f1ap_ue_context_update_request req;
  req.ue_index = ue_index;

  f1ap_drb_to_setup& drb = req.drbs_to_setup.emplace_back();
  drb.drb_id             = drb_id;
  // The default QoS configuration of 5QI 1, a GBR 5QI, uses the UM bidirectional RLC mode.
  drb.mode        = rlc_mode::um_bidir;
  drb.pdcp_sn_len = pdcp_sn_size::size12bits;
  drb.uluptnl_info_list.push_back(
      up_transport_layer_info{transport_layer_address::create_from_string("127.0.0.1"), int_to_gtpu_teid(1)});
  drb.qos_info.drb_qos.qos_desc = non_dyn_5qi_descriptor{uint_to_five_qi(1), {}, {}, {}};
  drb.qos_info.drb_qos.gbr_qos_info.emplace(gbr_qos_flow_information{1000000, 1000000, 1000000, 1000000});
  return req;
}

} // namespace

/// A UE keeps its Configured Grant across the UE Context Modifications that leave it with DRBs (e.g., a second PDU
/// session), so each of them must keep requesting the CS-RNTI; otherwise the MAC releases it while the UE keeps the CG.
TEST(du_ran_resource_manager_cg_cs_rnti_test, cs_rnti_is_requested_as_long_as_the_ue_keeps_the_cg)
{
  for (const cg_builder_params::cg_type cg_type :
       {cg_builder_params::cg_type::type1, cg_builder_params::cg_type::type2}) {
    std::vector<du_cell_config> cells(1, config_helpers::make_default_du_cell_config());
    cells[0].ran.init_bwp.cg_cfg                          = cg_builder_params{.type = cg_type};
    std::unique_ptr<du_ran_resource_manager_impl> res_mng = make_res_mng(cells);

    const du_ue_index_t ue_idx = to_du_ue_index(0);
    auto                result = res_mng->create_ue_resource_configurator(ue_idx, to_du_cell_index(0), true);
    ASSERT_TRUE(result.has_value());
    ue_ran_resource_configurator ue_res = std::move(result.value());

    // First DRB: the CG is allocated and the CS-RNTI is requested.
    auto resp = ue_res.update(to_du_cell_index(0), make_drb_setup_req(ue_idx, drb_id_t::drb1));
    ASSERT_FALSE(resp.failed());
    ASSERT_TRUE(resp.failed_drbs.empty());
    ASSERT_TRUE(ue_res->cell_group.cells.at(SERVING_PCELL_IDX).rrm.cg.has_value());
    EXPECT_TRUE(resp.cs_rnti_requested);

    // Second DRB: the UE keeps its CG, so the CS-RNTI is still requested.
    resp = ue_res.update(to_du_cell_index(0), make_drb_setup_req(ue_idx, drb_id_t::drb2));
    ASSERT_FALSE(resp.failed());
    ASSERT_TRUE(resp.failed_drbs.empty());
    ASSERT_TRUE(ue_res->cell_group.cells.at(SERVING_PCELL_IDX).rrm.cg.has_value());
    EXPECT_TRUE(resp.cs_rnti_requested) << "the CS-RNTI would be released while the UE keeps its CG";

    // All DRBs removed: the CG is released, and so is the CS-RNTI.
    f1ap_ue_context_update_request rem_req;
    rem_req.ue_index    = ue_idx;
    rem_req.drbs_to_rem = {drb_id_t::drb1, drb_id_t::drb2};
    resp                = ue_res.update(to_du_cell_index(0), rem_req);
    ASSERT_FALSE(resp.failed());
    ASSERT_FALSE(ue_res->cell_group.cells.at(SERVING_PCELL_IDX).rrm.cg.has_value());
    EXPECT_FALSE(resp.cs_rnti_requested);
  }
}

/// A UE that reestablishes gets its old DRBs back without a DRB setup, so it must get a CG and its CS-RNTI too.
TEST(du_ran_resource_manager_cg_cs_rnti_test, reestablished_drbs_get_a_cg)
{
  for (const cg_builder_params::cg_type cg_type :
       {cg_builder_params::cg_type::type1, cg_builder_params::cg_type::type2}) {
    std::vector<du_cell_config> cells(1, config_helpers::make_default_du_cell_config());
    cells[0].ran.init_bwp.cg_cfg                          = cg_builder_params{.type = cg_type};
    std::unique_ptr<du_ran_resource_manager_impl> res_mng = make_res_mng(cells);

    // The old UE context, with a DRB.
    const du_ue_index_t old_idx = to_du_ue_index(0);
    auto                old_res = res_mng->create_ue_resource_configurator(old_idx, to_du_cell_index(0), true);
    ASSERT_TRUE(old_res.has_value());
    ASSERT_FALSE(old_res->update(to_du_cell_index(0), make_drb_setup_req(old_idx, drb_id_t::drb1)).failed());
    const du_ue_resource_config old_cfg = old_res->value();

    // The new UE context restores the DRB, without any DRB to set up.
    const du_ue_index_t new_idx = to_du_ue_index(1);
    auto                new_res = res_mng->create_ue_resource_configurator(new_idx, to_du_cell_index(0), true);
    ASSERT_TRUE(new_res.has_value());
    f1ap_ue_context_update_request req;
    req.ue_index    = new_idx;
    const auto resp = new_res->update(to_du_cell_index(0), req, &old_cfg);
    ASSERT_FALSE(resp.failed());
    ASSERT_TRUE(new_res.value()->drbs.contains(drb_id_t::drb1));
    EXPECT_TRUE(new_res.value()->cell_group.cells.at(SERVING_PCELL_IDX).rrm.cg.has_value());
    EXPECT_TRUE(resp.cs_rnti_requested);
  }
}

/// When the cell has no CG resources left, the DRB setup of a UE fails before the UE is changed (TS 38.473 section
/// 8.3.4.3), and a UE that releases its CG makes room for the next one.
TEST(du_ran_resource_manager_cg_test, drb_setup_fails_without_changing_the_ue_when_cg_resources_run_out)
{
  for (const cg_builder_params::cg_type cg_type :
       {cg_builder_params::cg_type::type1, cg_builder_params::cg_type::type2}) {
    std::vector<du_cell_config> cells(1, config_helpers::make_default_du_cell_config());
    cells[0].ran.init_bwp.cg_cfg = cg_builder_params{.periodicity = cg_periodicity::sl10, .type = cg_type};
    std::unique_ptr<du_ran_resource_manager_impl> res_mng = make_res_mng(cells);

    // Fill the cell with CG UEs until a DRB setup fails.
    std::vector<ue_ran_resource_configurator> ues;
    std::optional<size_t>                     failed_ue;
    for (unsigned i = 0; i != 79 and not failed_ue.has_value(); ++i) {
      const du_ue_index_t ue_idx = to_du_ue_index(i);
      auto                result = res_mng->create_ue_resource_configurator(ue_idx, to_du_cell_index(0), true);
      ASSERT_TRUE(result.has_value());
      ues.push_back(std::move(result.value()));
      const auto resp = ues.back().update(to_du_cell_index(0), make_drb_setup_req(ue_idx, drb_id_t::drb1));
      if (resp.failed()) {
        failed_ue = ues.size() - 1;
      }
    }
    ASSERT_TRUE(failed_ue.has_value()) << "the cell never ran out of CG resources";
    ASSERT_GT(*failed_ue, 0U);

    // The UE whose DRB setup failed is left unchanged.
    ue_ran_resource_configurator& ue_res = ues[*failed_ue];
    EXPECT_TRUE(ue_res->drbs.empty());
    EXPECT_FALSE(ue_res->cell_group.cells.at(SERVING_PCELL_IDX).rrm.cg.has_value());

    // Releasing the DRB of the first UE returns its CG resources, so the DRB setup now succeeds.
    f1ap_ue_context_update_request rem_req;
    rem_req.ue_index    = to_du_ue_index(0);
    rem_req.drbs_to_rem = {drb_id_t::drb1};
    ASSERT_FALSE(ues[0].update(to_du_cell_index(0), rem_req).failed());
    const auto resp =
        ue_res.update(to_du_cell_index(0), make_drb_setup_req(to_du_ue_index(*failed_ue), drb_id_t::drb1));
    ASSERT_FALSE(resp.failed());
    EXPECT_TRUE(ue_res->cell_group.cells.at(SERVING_PCELL_IDX).rrm.cg.has_value());
    EXPECT_TRUE(resp.cs_rnti_requested);
  }
}

TEST_P(du_ran_resource_manager_tester, redcap_rlc_policy_uses_rlc_capability_and_preserves_cu_pdcp_selection)
{
  cell_cfg_list[0].redcap.enabled = true;
  auto& qos                       = qos_cfg_list.at(uint_to_five_qi(9));
  qos.rlc.am.tx.sn_field_length   = rlc_am_sn_size::size18bits;
  qos.rlc.am.rx.sn_field_length   = rlc_am_sn_size::size18bits;
  unsigned index                  = 0;
  for (bool redcap : {false, true}) {
    for (bool long_sn : {false, true}) {
      const auto ue_idx = to_du_ue_index(index++);
      auto*      ue     = create_ue(ue_idx);
      ASSERT_NE(ue, nullptr);
      auto  request                 = gbr_drb_creation_req(ue_idx, false);
      auto& drb                     = request.drbs_to_setup.front();
      drb.mode                      = rlc_mode::am;
      drb.qos_info.drb_qos.qos_desc = non_dyn_5qi_descriptor{uint_to_five_qi(9), {}, {}, {}};
      drb.pdcp_sn_len               = pdcp_sn_size::size18bits;
      ue_capability_summary caps;
      caps.is_redcap                       = redcap;
      caps.redcap_rlc_am_long_sn_supported = long_sn;
      auto response                        = ue->update(to_du_cell_index(0), request, nullptr, &caps);
      ASSERT_FALSE(response.failed());
      ASSERT_TRUE(response.failed_drbs.empty());
      const auto& configured = ue->value().drbs[drb_id_t::drb1];
      auto        expected   = redcap && !long_sn ? rlc_am_sn_size::size12bits : rlc_am_sn_size::size18bits;
      EXPECT_EQ(configured.rlc_cfg.am.tx.sn_field_length, expected);
      EXPECT_EQ(configured.rlc_cfg.am.rx.sn_field_length, expected);
      EXPECT_EQ(configured.pdcp_sn_len, pdcp_sn_size::size18bits);
    }
  }
}

TEST_P(du_ran_resource_manager_tester, redcap_admission_rejects_disabled_and_barred_cells)
{
  unsigned idx = 0;
  for (unsigned mode = 0; mode != 2; ++mode) {
    cell_cfg_list[0].redcap.enabled     = mode != 0;
    cell_cfg_list[0].redcap.cell_barred = mode == 1;
    auto  index                         = to_du_ue_index(idx++);
    auto* ue                            = create_ue(index);
    ASSERT_NE(ue, nullptr);
    ue_capability_summary caps;
    caps.is_redcap = true;
    EXPECT_TRUE(ue->update(to_du_cell_index(0), srb1_creation_req(index), nullptr, &caps).failed());
  }
}

TEST_P(du_ran_resource_manager_tester, redcap_admission_accepts_scell_removal_and_rejects_kept_scell)
{
  cell_cfg_list[0].redcap.enabled = true;
  for (bool remove_scell : {false, true}) {
    const auto index = to_du_ue_index(remove_scell ? 1 : 0);
    auto*      ue    = create_ue(index);
    ASSERT_NE(ue, nullptr);
    auto scell_req = srb1_creation_req(index);
    scell_req.scells_to_setup.push_back(f1ap_scell_to_setup{to_serv_cell_index(1), to_du_cell_index(0)});
    ASSERT_FALSE(ue->update(to_du_cell_index(0), scell_req).failed());
    ASSERT_EQ(ue->value().cell_group.cells.size(), 2);

    // The RedCap capabilities arrive with or without the removal of the SCell.
    ue_capability_summary caps;
    caps.is_redcap = true;
    f1ap_ue_context_update_request caps_req;
    caps_req.ue_index = index;
    if (remove_scell) {
      caps_req.scells_to_rem.push_back(to_serv_cell_index(1));
    }
    EXPECT_EQ(ue->update(to_du_cell_index(0), caps_req, nullptr, &caps).failed(), not remove_scell);
    EXPECT_EQ(ue->value().cell_group.cells.size(), remove_scell ? 1 : 2);
  }
}

TEST_P(du_ran_resource_manager_tester, redcap_malformed_capability_update_preserves_previous_summary)
{
  cell_cfg_list[0].redcap.enabled = true;
  auto  index                     = to_du_ue_index(0);
  auto* ue                        = create_ue(index);
  ASSERT_NE(ue, nullptr);
  ue_capability_summary caps;
  caps.is_redcap = true;
  ASSERT_FALSE(ue->update(to_du_cell_index(0), srb1_creation_req(index), nullptr, &caps).failed());
  auto request            = srb1_creation_req(index);
  request.ue_cap_rat_list = byte_buffer::create({0xff}).value();
  EXPECT_TRUE(ue->update(to_du_cell_index(0), request).failed());
  ASSERT_TRUE(ue->get_ue_capabilities().has_value());
  EXPECT_TRUE(ue->get_ue_capabilities()->is_redcap);
}

TEST_P(du_ran_resource_manager_tester, redcap_handover_resources_use_capabilities_without_early_identity)
{
  cell_cfg_list[0].redcap.enabled = true;
  unsigned next_index             = 0;
  for (bool use_handover_preparation : {false, true}) {
    const auto index = to_du_ue_index(next_index++);
    auto*      ue    = create_ue(index, false);
    ASSERT_NE(ue, nullptr);
    auto  request                 = gbr_drb_creation_req(index, false);
    auto& drb                     = request.drbs_to_setup.front();
    drb.mode                      = rlc_mode::am;
    drb.qos_info.drb_qos.qos_desc = non_dyn_5qi_descriptor{uint_to_five_qi(9), {}, {}, {}};
    auto packed_info              = test_helpers::make_redcap_handover_preparation(false);
    if (use_handover_preparation) {
      request.ho_prep_info = std::move(packed_info);
    } else {
      asn1::rrc_nr::ho_prep_info_s info;
      asn1::cbit_ref               reader{packed_info};
      ASSERT_EQ(asn1::unpack(info, reader), asn1::OCUDUASN_SUCCESS);
      asn1::bit_ref writer{request.ue_cap_rat_list};
      ASSERT_EQ(asn1::pack_dyn_seq_of(writer, info.crit_exts.c1().ho_prep_info().ue_cap_rat_list, 0, 8),
                asn1::OCUDUASN_SUCCESS);
    }
    auto response = ue->update(to_du_cell_index(0), request);
    ASSERT_FALSE(response.failed());
    ASSERT_TRUE(response.failed_drbs.empty());
    ASSERT_TRUE(ue->get_ue_capabilities().has_value());
    EXPECT_TRUE(ue->get_ue_capabilities()->is_redcap);
    EXPECT_TRUE(ue->value().drbs.contains(drb_id_t::drb1));
  }
}

TEST_P(du_ran_resource_manager_tester, redcap_reestablishment_preserves_supported_rlc_sn_and_rejects_unsupported_sn)
{
  cell_cfg_list[0].redcap.enabled = true;
  unsigned index                  = 0;
  for (bool long_sn_supported : {false, true}) {
    for (auto source_sn : {rlc_am_sn_size::size12bits, rlc_am_sn_size::size18bits}) {
      auto  ue_idx = to_du_ue_index(index++);
      auto* ue     = create_ue(ue_idx);
      ASSERT_NE(ue, nullptr);
      du_ue_resource_config source;
      du_ue_drb_config      drb;
      drb.drb_id                        = drb_id_t::drb1;
      drb.lcid                          = LCID_MIN_DRB;
      drb.rlc_cfg.mode                  = rlc_mode::am;
      drb.rlc_cfg.am.tx.sn_field_length = source_sn;
      drb.rlc_cfg.am.rx.sn_field_length = source_sn;
      source.drbs.emplace(drb.drb_id, drb);
      ue_capability_summary caps;
      caps.is_redcap                       = true;
      caps.redcap_rlc_am_long_sn_supported = long_sn_supported;
      auto response                        = ue->update(to_du_cell_index(0), srb1_creation_req(ue_idx), &source, &caps);
      if (source_sn == rlc_am_sn_size::size18bits and not long_sn_supported) {
        EXPECT_TRUE(response.failed());
        EXPECT_TRUE(ue->value().drbs.empty());
      } else {
        ASSERT_FALSE(response.failed());
        ASSERT_TRUE(ue->value().drbs.contains(drb_id_t::drb1));
        EXPECT_EQ(ue->value().drbs[drb_id_t::drb1].rlc_cfg.am.tx.sn_field_length, source_sn);
        EXPECT_EQ(ue->value().drbs[drb_id_t::drb1].rlc_cfg.am.rx.sn_field_length, source_sn);
      }
    }
  }
}

TEST_P(du_ran_resource_manager_tester, ordinary_handover_without_nr_capabilities_remains_accepted)
{
  auto  index = to_du_ue_index(0);
  auto* ue    = create_ue(index);
  ASSERT_NE(ue, nullptr);
  asn1::rrc_nr::ho_prep_info_s info;
  info.crit_exts.set_c1().set_ho_prep_info();
  auto          request = srb1_creation_req(index);
  asn1::bit_ref writer{request.ho_prep_info};
  ASSERT_EQ(asn1::pack(writer, info), asn1::OCUDUASN_SUCCESS);
  EXPECT_FALSE(ue->update(to_du_cell_index(0), request).failed());
  EXPECT_FALSE(ue->get_ue_capabilities().has_value());
  request.ho_prep_info = byte_buffer::create({0xff}).value();
  EXPECT_TRUE(ue->update(to_du_cell_index(0), request).failed());
  EXPECT_FALSE(ue->get_ue_capabilities().has_value());
}

TEST_P(du_ran_resource_manager_tester, when_redcap_capabilities_arrive_on_two_antenna_cell_then_resources_are_admitted)
{
  cell_cfg_list[0].redcap.enabled         = true;
  cell_cfg_list[0].ran.dl_carrier.nof_ant = 2;
  cell_cfg_list[0].ran.ul_carrier.nof_ant = 2;
  auto  index                             = to_du_ue_index(0);
  auto* ue                                = create_ue(index);
  ASSERT_NE(ue, nullptr);
  ue_capability_summary capabilities;
  capabilities.is_redcap = true;
  EXPECT_FALSE(ue->update(to_du_cell_index(0), srb1_creation_req(index), nullptr, &capabilities).failed());
}

TEST_P(du_ran_resource_manager_tester, when_capability_update_fails_then_ue_capabilities_are_left_unchanged)
{
  auto  index = to_du_ue_index(0);
  auto* ue    = create_ue(index);
  ASSERT_NE(ue, nullptr);
  ASSERT_FALSE(ue->update(to_du_cell_index(0), srb1_creation_req(index)).failed());
  ASSERT_FALSE(ue->get_ue_capabilities().has_value());

  // The reestablished capabilities come with an invalid capability container, so the update is rejected as a whole.
  ue_capability_summary reest_caps;
  auto                  request = srb1_creation_req(index);
  request.ue_cap_rat_list       = byte_buffer::create({0xff}).value();
  auto resp                     = ue->update(to_du_cell_index(0), request, nullptr, &reest_caps);
  EXPECT_TRUE(resp.failed());
  EXPECT_FALSE(ue->get_ue_capabilities().has_value());
}

/// The 2-step CB preambles of each SSB lie between its 4-step CB and its contention-free preambles, so CFRA must not
/// hand out the preambles of one of the CB ranges.
TEST(ra_resource_manager_test, when_two_step_rach_is_enabled_then_cfra_preambles_are_contention_free)
{
  for (ssb_per_rach_occasions nof_ssb_per_ro : {ssb_per_rach_occasions::one, ssb_per_rach_occasions::two}) {
    du_cell_config cell_cfg                 = config_helpers::make_default_du_cell_config();
    cell_cfg.ran.init_bwp.rach.cfra_enabled = true;
    rach_config_common& rach                = cell_cfg.ran.ul_cfg_common.init_ul_bwp.rach_cfg_common.value();
    rach.nof_ssb_per_ro                     = nof_ssb_per_ro;
    rach.nof_cb_preambles_per_ssb           = 20;
    rach.two_step_rach_cfg.emplace();
    rach.two_step_rach_cfg->cb_preambles_per_ssb_per_shared_ro = 4;

    unsigned nof_cf_preambles = 0;
    for (unsigned preamble_id = 0; preamble_id != rach.total_nof_ra_preambles; ++preamble_id) {
      nof_cf_preambles += ra_helper::is_msg1_cf_preamble(rach, preamble_id) ? 1 : 0;
    }

    ra_resource_manager ra_mng(span<const du_cell_config>(&cell_cfg, 1));
    std::set<unsigned>  allocated;
    for (unsigned count = 0; count != rach.total_nof_ra_preambles; ++count) {
      du_ue_resource_config ue_res;
      ue_res.cell_group.cells.emplace(SERVING_PCELL_IDX,
                                      config_helpers::make_default_ue_cell_config(cell_cfg.ran, to_du_cell_index(0)));
      ra_mng.allocate_cfra_resources(ue_res);
      if (not ue_res.cfra.has_value()) {
        break;
      }
      ASSERT_TRUE(ra_helper::is_msg1_cf_preamble(rach, ue_res.cfra->preamble_id))
          << fmt::format("CFRA was given the contention-based preamble {}", ue_res.cfra->preamble_id);
      allocated.insert(ue_res.cfra->preamble_id);
    }
    ASSERT_EQ(allocated.size(), nof_cf_preambles) << "Not every contention-free preamble is available to CFRA";
  }
}

/// The preambles past the preamble sets of the SSBs of a RACH occasion have no CFRA entry in the MAC, so CFRA must not
/// hand them out.
TEST(ra_resource_manager_test, when_total_nof_preambles_is_not_split_evenly_then_cfra_preambles_belong_to_an_ssb)
{
  du_cell_config cell_cfg                 = config_helpers::make_default_du_cell_config();
  cell_cfg.ran.init_bwp.rach.cfra_enabled = true;
  rach_config_common& rach                = cell_cfg.ran.ul_cfg_common.init_ul_bwp.rach_cfg_common.value();
  rach.nof_ssb_per_ro                     = ssb_per_rach_occasions::four;
  rach.total_nof_ra_preambles             = 62;
  rach.nof_cb_preambles_per_ssb           = 1;
  const unsigned nof_ssb_preambles        = ra_helper::get_preambles_per_ssb(rach) * 4;

  ra_resource_manager ra_mng(span<const du_cell_config>(&cell_cfg, 1));
  for (unsigned count = 0; count != rach.total_nof_ra_preambles; ++count) {
    du_ue_resource_config ue_res;
    ue_res.cell_group.cells.emplace(SERVING_PCELL_IDX,
                                    config_helpers::make_default_ue_cell_config(cell_cfg.ran, to_du_cell_index(0)));
    ra_mng.allocate_cfra_resources(ue_res);
    if (not ue_res.cfra.has_value()) {
      break;
    }
    ASSERT_LT(ue_res.cfra->preamble_id, nof_ssb_preambles) << fmt::format(
        "CFRA was given the preamble {} outside the preamble sets of the SSBs", ue_res.cfra->preamble_id);
  }
}

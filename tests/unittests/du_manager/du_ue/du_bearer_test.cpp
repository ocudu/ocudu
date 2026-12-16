// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "lib/du/du_high/du_manager/du_ue/du_bearer.h"
#include "lib/du/du_high/du_manager/du_ue/du_ue_bearer_manager.h"
#include "tests/test_doubles/utils/test_rng.h"
#include "tests/unittests/du_manager/du_manager_test_helpers.h"
#include "ocudu/adt/format.h"
#include "ocudu/du/du_cell_config_helpers.h"
#include <gtest/gtest.h>
#include <numeric>

using namespace ocudu;
using namespace odu;

namespace {

class dummy_rlc_rlf_notifier : public rlc_tx_upper_layer_control_notifier, public rlc_rx_upper_layer_control_notifier
{
public:
  void on_protocol_failure(rb_id_t rb_id) override {}

  void on_max_retx(rb_id_t rb_id) override {}
};

} // namespace

class du_ue_bearer_manager_test : public ::testing::Test
{
protected:
  du_ue_bearer_manager_test()
  {
    du_mng = std::make_unique<du_manager_test_bench>(
        std::vector<du_cell_config>{config_helpers::make_default_du_cell_config()});
    dummy_slice_info = s_nssai_t{.sst = slice_service_type{1}};
  }

  void SetUp() override
  {
    // init test's logger
    ocudulog::init();
  }

  void TearDown() override
  {
    // flush logger after each test
    ocudulog::flush();
  }

  std::unique_ptr<du_manager_test_bench> du_mng = std::make_unique<du_manager_test_bench>(
      std::vector<du_cell_config>{config_helpers::make_default_du_cell_config()});
  dummy_teid_pool        teid_pool;
  dummy_rlc_rlf_notifier rlf_notifier;
  s_nssai_t              dummy_slice_info = s_nssai_t{.sst = slice_service_type{1}};

  std::unique_ptr<du_ue_drb> create_dummy_drb(drb_id_t drb_id, lcid_t lcid)
  {
    std::array<up_transport_layer_info, 1> ul_tnls = {
        up_transport_layer_info{transport_layer_address::create_from_string("127.0.0.1"), gtpu_teid_t{0}}};
    return create_drb(drb_creation_info{to_du_ue_index(0),
                                        to_du_cell_index(0),
                                        drb_id,
                                        lcid,
                                        s_nssai_t{},
                                        five_qi_t{9},
                                        rlc_config{},
                                        f1u_config{},
                                        false,
                                        ul_tnls,
                                        teid_pool,
                                        du_mng->params,
                                        du_mng->mem_resources,
                                        rlf_notifier,
                                        rlf_notifier});
  }
};

TEST_F(du_ue_bearer_manager_test, when_no_drbs_allocated_lcid_is_min)
{
  du_ue_bearer_manager bearers;
  ASSERT_EQ(bearers.allocate_lcid(), LCID_MIN_DRB);
}

TEST_F(du_ue_bearer_manager_test, when_all_drbs_are_allocated_then_no_lcid_is_available)
{
  std::vector<unsigned> lcids(MAX_NOF_DRBS);
  std::iota(lcids.begin(), lcids.end(), (unsigned)LCID_MIN_DRB);
  std::shuffle(lcids.begin(), lcids.end(), test_rng::tls_gen());

  du_ue_bearer_manager bearers;
  for (unsigned i = 0; i != MAX_NOF_DRBS; ++i) {
    drb_id_t drb_id = (drb_id_t)((unsigned)drb_id_t::drb1 + i);
    bearers.add_drb(create_dummy_drb(drb_id, uint_to_lcid(lcids[i])));
  }
  ASSERT_FALSE(bearers.allocate_lcid().has_value());
}

TEST_F(du_ue_bearer_manager_test, when_there_is_a_hole_in_allocated_lcids_then_allocate_lcid_method_finds_it)
{
  std::vector<unsigned> lcids(MAX_NOF_DRBS);
  std::iota(lcids.begin(), lcids.end(), (unsigned)LCID_MIN_DRB);
  std::shuffle(lcids.begin(), lcids.end(), test_rng::tls_gen());
  lcid_t lcid_hole = uint_to_lcid(lcids.back());
  lcids.pop_back();
  std::shuffle(lcids.begin(), lcids.end(), test_rng::tls_gen());

  du_ue_bearer_manager bearers;
  for (unsigned i = 0; i != lcids.size(); ++i) {
    drb_id_t drb_id = (drb_id_t)((unsigned)drb_id_t::drb1 + i);
    bearers.add_drb(create_dummy_drb(drb_id, uint_to_lcid(lcids[i])));
  }
  std::optional<lcid_t> found_lcid = bearers.allocate_lcid();
  ASSERT_TRUE(found_lcid.has_value());
  ASSERT_EQ(*found_lcid, lcid_hole);
}

TEST_F(du_ue_bearer_manager_test, when_drb_is_stopped_then_it_is_detached_from_the_f1u_gateway)
{
  std::unique_ptr<du_ue_drb> drb = create_dummy_drb(drb_id_t::drb1, LCID_MIN_DRB);
  ASSERT_NE(drb, nullptr);
  auto& f1u_gw_bearer = static_cast<f1u_gw_bearer_dummy&>(*drb->f1u_gw_bearer);
  ASSERT_FALSE(f1u_gw_bearer.stopped);

  // The DRB is stopped in the UE execution context, where the F1-U DL PDUs are handled, but destroyed elsewhere. The
  // F1-U gateway must stop forwarding DL PDUs to the DRB before then.
  drb->stop();
  ASSERT_TRUE(f1u_gw_bearer.stopped);
}

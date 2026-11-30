// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "lib/cu_cp/eps_fallback/eps_fallback_helpers.h"
#include "tests/ocudu_test_requirements.h"
#include <algorithm>
#include <gtest/gtest.h>

using namespace ocudu;
using namespace ocucp;

namespace {

const nr_cell_identity serving_nci    = nr_cell_identity::create(gnb_id_t{411, 22}, 0U).value();
const pdu_session_id_t psi            = uint_to_pdu_session_id(1);
const qos_flow_id_t    signal_qfi     = uint_to_qos_flow_id(1);
const qos_flow_id_t    voice_qfi      = uint_to_qos_flow_id(2);
const qos_flow_id_t    default_qfi    = uint_to_qos_flow_id(3);
const ngap_cause_t eps_fallback_cause = ngap_cause_radio_network_t::ims_voice_eps_fallback_or_rat_fallback_triggered;

/// E-UTRA neighbor cells of the serving cell, in order of preference.
constexpr uint16_t first_eutra_band       = 3;
constexpr uint32_t first_eutra_dl_earfcn  = 1300;
constexpr uint16_t second_eutra_band      = 7;
constexpr uint32_t second_eutra_dl_earfcn = 3350;
/// E-UTRA band of no configured E-UTRA neighbor cell.
constexpr uint16_t other_eutra_band = 20;

/// UE capabilities with a configurable list of supported E-UTRA bands.
class test_ue_capabilities : public rrc_ue_capability_handler
{
public:
  explicit test_ue_capabilities(std::vector<uint16_t> eutra_bands)
  {
    capabilities.supported_eutra_bands = std::move(eutra_bands);
  }

  const rrc_ue_capabilities_t& get_capabilities() const override { return capabilities; }
  bool                         is_rrc_inactive_supported() const override { return false; }
  bool                         is_conditional_handover_supported() const override { return false; }
  bool                         is_conditional_handover_two_trigger_events_supported() const override { return false; }
  bool                         is_conditional_handover_event_a4_supported() const override { return false; }
  bool                         is_conditional_handover_location_based_supported() const override { return false; }
  bool                         is_conditional_handover_time_based_supported() const override { return false; }
  bool                         is_eutra_band_supported(uint16_t band) const override
  {
    return std::find(capabilities.supported_eutra_bands.begin(), capabilities.supported_eutra_bands.end(), band) !=
           capabilities.supported_eutra_bands.end();
  }

private:
  rrc_ue_capabilities_t capabilities;
};

eps_fallback_configuration make_eps_fallback_config()
{
  eps_fallback_configuration cfg;
  cfg.eutra_ncells[serving_nci] = {{first_eutra_dl_earfcn, first_eutra_band},
                                   {second_eutra_dl_earfcn, second_eutra_band}};
  return cfg;
}

qos_flow_setup_request_item make_qos_flow(qos_flow_id_t qfi, uint16_t five_qi)
{
  qos_flow_setup_request_item qos_flow;
  qos_flow.qos_flow_id                                                 = qfi;
  qos_flow.qos_flow_level_qos_params.qos_desc.get_nondyn_5qi().five_qi = uint_to_five_qi(five_qi);
  return qos_flow;
}

/// Adds the PDU session with one DRB that carries the given QoS flow to the UE.
void set_up_pdu_session(up_resource_manager& up_resource_mng, qos_flow_id_t qfi)
{
  up_context             ctx;
  up_pdu_session_context pdu_session{psi, pdu_session_type_t::ipv4, {}};
  up_drb_context         drb;
  drb.drb_id         = drb_id_t::drb2;
  drb.pdu_session_id = psi;
  drb.qos_flows.emplace(qfi, up_qos_flow_context{qfi, {}});
  pdu_session.drbs.emplace(drb.drb_id, drb);
  ctx.pdu_sessions.emplace(psi, pdu_session);
  up_resource_mng.set_up_context(ctx, {});
}

ngap_pdu_session_resource_setup_request make_setup_request(std::vector<qos_flow_setup_request_item> qos_flows)
{
  ngap_pdu_session_resource_setup_request request;
  cu_cp_pdu_session_res_setup_item        item;
  item.pdu_session_id = psi;
  for (const auto& qos_flow : qos_flows) {
    item.qos_flow_setup_request_items.emplace(qos_flow.qos_flow_id, qos_flow);
  }
  request.pdu_session_res_setup_items.emplace(psi, std::move(item));
  return request;
}

ngap_pdu_session_resource_modify_request make_modify_request(std::vector<qos_flow_setup_request_item> qos_flows)
{
  ngap_pdu_session_resource_modify_request request;
  ngap_pdu_session_res_modify_item_mod_req item;
  item.pdu_session_id = psi;
  for (const auto& qos_flow : qos_flows) {
    item.transfer.qos_flow_add_or_modify_request_list.emplace(qos_flow.qos_flow_id, qos_flow);
  }
  request.pdu_session_res_modify_items.emplace(psi, std::move(item));
  return request;
}

} // namespace

TEST(eps_fallback_helpers_test, redirection_targets_the_first_eutra_neighbor_cell_in_a_band_that_the_ue_supports)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-SVCS-16-7");

  std::optional<cu_cp_release_redirect_info> redirect = select_eps_fallback_redirection(
      make_eps_fallback_config(), serving_nci, std::nullopt, test_ue_capabilities{{second_eutra_band}});

  ASSERT_TRUE(redirect.has_value());
  const auto& eutra_info = std::get<cu_cp_release_redirect_eutra_info>(redirect->redirected_carrier_info);
  EXPECT_EQ(eutra_info.eutra_freq, second_eutra_dl_earfcn);
  EXPECT_EQ(eutra_info.cn_type, cu_cp_eutra_cn_type::epc);
  EXPECT_TRUE(redirect->voice_fallback_ind);
}

TEST(eps_fallback_helpers_test, no_redirection_if_the_amf_does_not_allow_the_redirection_for_voice)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-SVCS-16-7");

  EXPECT_FALSE(select_eps_fallback_redirection(make_eps_fallback_config(),
                                               serving_nci,
                                               cu_cp_redirection_voice_fallback::not_possible,
                                               test_ue_capabilities{{first_eutra_band, second_eutra_band}})
                   .has_value());
}

TEST(eps_fallback_helpers_test, no_redirection_if_the_serving_cell_has_no_supported_eutra_neighbor_cell)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-SVCS-16-7");

  EXPECT_FALSE(select_eps_fallback_redirection(
                   make_eps_fallback_config(), serving_nci, std::nullopt, test_ue_capabilities{{other_eutra_band}})
                   .has_value());
  EXPECT_FALSE(select_eps_fallback_redirection(make_eps_fallback_config(),
                                               nr_cell_identity::create(gnb_id_t{411, 22}, 1U).value(),
                                               std::nullopt,
                                               test_ue_capabilities{{first_eutra_band, second_eutra_band}})
                   .has_value());
}

TEST(eps_fallback_helpers_test, request_with_only_a_voice_qos_flow_rejects_the_pdu_session)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-SVCS-16-7");

  up_resource_manager up_resource_mng{up_resource_manager_cfg{{}, 8}};
  set_up_pdu_session(up_resource_mng, default_qfi);
  ngap_pdu_session_resource_modify_request request = make_modify_request({make_qos_flow(voice_qfi, 1)});

  ASSERT_TRUE(has_new_ims_voice_qos_flow(request, up_resource_mng));
  eps_fallback_rejections rejections = remove_new_ims_voice_qos_flows(request, up_resource_mng);
  EXPECT_TRUE(request.pdu_session_res_modify_items.empty());
  EXPECT_EQ(rejections.pdu_sessions, std::vector<pdu_session_id_t>{psi});

  ngap_pdu_session_resource_modify_response response;
  EXPECT_TRUE(add_eps_fallback_rejections(response, rejections));
  ASSERT_TRUE(response.pdu_session_res_failed_to_modify_list.contains(psi));
  EXPECT_EQ(response.pdu_session_res_failed_to_modify_list[psi].unsuccessful_transfer.cause, eps_fallback_cause);
}

TEST(eps_fallback_helpers_test, request_with_other_qos_flows_rejects_only_the_voice_qos_flow)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-SVCS-16-7");

  up_resource_manager up_resource_mng{up_resource_manager_cfg{{}, 8}};
  set_up_pdu_session(up_resource_mng, default_qfi);
  ngap_pdu_session_resource_modify_request request =
      make_modify_request({make_qos_flow(signal_qfi, 5), make_qos_flow(voice_qfi, 1)});

  eps_fallback_rejections rejections = remove_new_ims_voice_qos_flows(request, up_resource_mng);
  ASSERT_TRUE(request.pdu_session_res_modify_items.contains(psi));
  const auto& remaining_qos_flows =
      request.pdu_session_res_modify_items[psi].transfer.qos_flow_add_or_modify_request_list;
  EXPECT_TRUE(remaining_qos_flows.contains(signal_qfi));
  EXPECT_FALSE(remaining_qos_flows.contains(voice_qfi));
  EXPECT_TRUE(rejections.pdu_sessions.empty());

  ngap_pdu_session_resource_modify_response response;
  response.pdu_session_res_modify_list.emplace(psi, ngap_pdu_session_resource_modify_response_item{psi, {}});
  EXPECT_TRUE(add_eps_fallback_rejections(response, rejections));
  const auto& failed_qos_flows =
      response.pdu_session_res_modify_list[psi].transfer.qos_flow_failed_to_add_or_modify_list;
  ASSERT_TRUE(failed_qos_flows.contains(voice_qfi));
  EXPECT_EQ(failed_qos_flows[voice_qfi].cause, eps_fallback_cause);
}

TEST(eps_fallback_helpers_test, request_that_modifies_an_existing_voice_qos_flow_is_not_rejected)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-SVCS-16-7");

  up_resource_manager up_resource_mng{up_resource_manager_cfg{{}, 8}};
  set_up_pdu_session(up_resource_mng, voice_qfi);

  ngap_pdu_session_resource_modify_request request = make_modify_request({make_qos_flow(voice_qfi, 1)});

  EXPECT_FALSE(has_new_ims_voice_qos_flow(request, up_resource_mng));
  eps_fallback_rejections rejections = remove_new_ims_voice_qos_flows(request, up_resource_mng);
  EXPECT_TRUE(rejections.pdu_sessions.empty());
  EXPECT_TRUE(rejections.qos_flows.empty());
}

TEST(eps_fallback_helpers_test, voice_qos_flow_of_an_unknown_pdu_session_is_not_rejected)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-SVCS-16-7");

  up_resource_manager                      up_resource_mng{up_resource_manager_cfg{{}, 8}};
  ngap_pdu_session_resource_modify_request request = make_modify_request({make_qos_flow(voice_qfi, 1)});

  EXPECT_FALSE(has_new_ims_voice_qos_flow(request, up_resource_mng));
  eps_fallback_rejections rejections = remove_new_ims_voice_qos_flows(request, up_resource_mng);
  EXPECT_TRUE(request.pdu_session_res_modify_items.contains(psi));
  EXPECT_TRUE(rejections.pdu_sessions.empty());
  EXPECT_TRUE(rejections.qos_flows.empty());
}

TEST(eps_fallback_helpers_test, voice_qos_flow_of_a_failed_pdu_session_is_not_reported)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-SVCS-16-7");

  eps_fallback_rejections rejections;
  rejections.qos_flows.emplace_back(psi, voice_qfi);

  ngap_pdu_session_resource_modify_response       response;
  ngap_pdu_session_resource_failed_to_modify_item failed_item;
  failed_item.pdu_session_id              = psi;
  failed_item.unsuccessful_transfer.cause = ngap_cause_radio_network_t::unspecified;
  response.pdu_session_res_failed_to_modify_list.emplace(psi, failed_item);

  EXPECT_FALSE(add_eps_fallback_rejections(response, rejections));
  EXPECT_EQ(response.pdu_session_res_failed_to_modify_list[psi].unsuccessful_transfer.cause,
            ngap_cause_t{ngap_cause_radio_network_t::unspecified});
}

TEST(eps_fallback_helpers_test, setup_request_with_only_a_voice_qos_flow_rejects_the_pdu_session)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-SVCS-16-7");

  up_resource_manager                     up_resource_mng{up_resource_manager_cfg{{}, 8}};
  ngap_pdu_session_resource_setup_request request = make_setup_request({make_qos_flow(voice_qfi, 1)});

  ASSERT_TRUE(has_new_ims_voice_qos_flow(request, up_resource_mng));
  eps_fallback_rejections rejections = remove_new_ims_voice_qos_flows(request, up_resource_mng);
  EXPECT_TRUE(request.pdu_session_res_setup_items.empty());

  ngap_pdu_session_resource_setup_response response;
  EXPECT_TRUE(add_eps_fallback_rejections(response, rejections));
  ASSERT_TRUE(response.pdu_session_res_failed_to_setup_items.contains(psi));
  EXPECT_EQ(response.pdu_session_res_failed_to_setup_items[psi].unsuccessful_transfer.cause, eps_fallback_cause);
}

TEST(eps_fallback_helpers_test, setup_request_for_an_existing_pdu_session_is_not_rejected)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-SVCS-16-7");

  up_resource_manager up_resource_mng{up_resource_manager_cfg{{}, 8}};
  set_up_pdu_session(up_resource_mng, default_qfi);
  ngap_pdu_session_resource_setup_request request = make_setup_request({make_qos_flow(voice_qfi, 1)});

  EXPECT_FALSE(has_new_ims_voice_qos_flow(request, up_resource_mng));
  eps_fallback_rejections rejections = remove_new_ims_voice_qos_flows(request, up_resource_mng);
  EXPECT_TRUE(request.pdu_session_res_setup_items.contains(psi));
  EXPECT_TRUE(rejections.pdu_sessions.empty());
  EXPECT_TRUE(rejections.qos_flows.empty());
}

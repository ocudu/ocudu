// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "f1ap_du_test_helpers.h"
#include "tests/ocudu_test_requirements.h"
#include "tests/test_doubles/f1ap/f1ap_test_message_validators.h"
#include "tests/test_doubles/f1ap/f1ap_test_messages.h"
#include "ocudu/adt/format.h"
#include "ocudu/asn1/f1ap/common.h"
#include "ocudu/asn1/f1ap/f1ap_pdu_contents.h"
#include "ocudu/du/du_cell_config_helpers.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace odu;

namespace {

/// Logs the JSON representation of an F1AP PDU, to ease debugging of positioning measurement test failures.
void log_f1ap_pdu(ocudulog::basic_logger& logger, const char* label, const f1ap_message& msg)
{
  asn1::json_writer js;
  asn1::to_json(js, msg.pdu);
  logger.info("{}: {}", label, js.to_string());
}

} // namespace

class f1ap_du_positioning_measurement_procedure_test : public f1ap_du_test
{
protected:
  f1ap_du_positioning_measurement_procedure_test()
  {
    // Test Preamble.
    run_f1_setup_procedure();
    run_f1ap_ue_create(test_ue_index);
    f1ap_message msg = test_helpers::generate_ue_context_setup_request(
        gnb_cu_ue_f1ap_id_t{0}, gnb_du_ue_f1ap_id_t{0}, 1, {}, config_helpers::make_default_du_cell_config().nr_cgi);
    run_ue_context_setup_procedure(test_ue_index, msg);

    this->f1c_gw.clear_tx_pdus();
  }

  du_ue_index_t test_ue_index = to_du_ue_index(0);
};

TEST_F(f1ap_du_positioning_measurement_procedure_test, when_valid_request_is_received_then_du_is_notified)
{
  f1ap_message req =
      test_helpers::generate_positioning_measurement_request({trp_id_t::min}, lmf_meas_id_t::min, ran_meas_id_t::min);
  log_f1ap_pdu(test_logger, "Positioning Measurement Request", req);

  this->f1ap->handle_message(req);

  ASSERT_TRUE(this->f1ap_du_cfg_handler.last_positioning_meas_request.has_value());
}

TEST_F(f1ap_du_positioning_measurement_procedure_test, when_invalid_request_is_received_then_failure_is_sent_to_cu)
{
  f1ap_message req =
      test_helpers::generate_positioning_measurement_request({trp_id_t::min},
                                                             lmf_meas_id_t::min,
                                                             ran_meas_id_t::min,
                                                             {asn1::f1ap::pos_meas_type_opts::options::ul_rtoa,
                                                              asn1::f1ap::pos_meas_type_opts::options::ul_srs_rsrp,
                                                              asn1::f1ap::pos_meas_type_opts::options::ul_aoa});

  // Remove SRS Configuration from the request to simulate an invalid request.
  req.pdu.init_msg().value.positioning_meas_request()->srs_cfg_present = false;
  log_f1ap_pdu(test_logger, "Positioning Measurement Request", req);

  this->f1ap->handle_message(req);

  // DU is not notified about the invalid request.
  ASSERT_FALSE(this->f1ap_du_cfg_handler.last_positioning_meas_request.has_value());

  auto tx_msg = this->f1c_gw.pop_tx_pdu();
  ASSERT_TRUE(tx_msg.has_value());
  log_f1ap_pdu(test_logger, "Positioning Measurement Failure", tx_msg.value());
  ASSERT_TRUE(test_helpers::is_valid_f1ap_positioning_measurement_failure(tx_msg.value()));
}

/// Sets the NR CGI of the first TRP of a Positioning Measurement Request.
static void set_trp_nr_cgi(f1ap_message& req, const std::array<uint8_t, 3>& plmn_bytes, uint64_t nci)
{
  asn1::f1ap::trp_meas_request_item_s& trp_item =
      req.pdu.init_msg().value.positioning_meas_request()->trp_meas_request_list[0];
  trp_item.ie_exts_present        = true;
  trp_item.ie_exts.nr_cgi_present = true;
  trp_item.ie_exts.nr_cgi.plmn_id = plmn_bytes;
  trp_item.ie_exts.nr_cgi.nr_cell_id.from_number(nci);
}

TEST_F(f1ap_du_positioning_measurement_procedure_test, when_request_has_valid_trp_nr_cgi_then_du_gets_the_cgi)
{
  const nr_cell_global_id_t cgi{plmn_identity::parse("20893").value(), nr_cell_identity::create(1).value()};
  f1ap_message              req =
      test_helpers::generate_positioning_measurement_request({trp_id_t::min}, lmf_meas_id_t::min, ran_meas_id_t::min);
  set_trp_nr_cgi(req, cgi.plmn_id.to_bytes(), cgi.nci.value());

  this->f1ap->handle_message(req);

  ASSERT_TRUE(this->f1ap_du_cfg_handler.last_positioning_meas_request.has_value());
  const du_positioning_meas_request& du_req = this->f1ap_du_cfg_handler.last_positioning_meas_request.value();
  ASSERT_EQ(du_req.trp_meas_req_list.size(), 1);
  EXPECT_EQ(du_req.trp_meas_req_list[0].cgi, cgi);
}

TEST_F(f1ap_du_positioning_measurement_procedure_test,
       when_request_has_invalid_trp_nr_cgi_plmn_then_failure_is_sent_to_cu)
{
  f1ap_message req =
      test_helpers::generate_positioning_measurement_request({trp_id_t::min}, lmf_meas_id_t::min, ran_meas_id_t::min);
  // The PLMN holds non-BCD digits.
  set_trp_nr_cgi(req, {0xaa, 0xaa, 0xaa}, 1);

  this->f1ap->handle_message(req);

  // DU is not notified about the invalid request.
  ASSERT_FALSE(this->f1ap_du_cfg_handler.last_positioning_meas_request.has_value());

  auto tx_msg = this->f1c_gw.pop_tx_pdu();
  ASSERT_TRUE(tx_msg.has_value());
  ASSERT_TRUE(test_helpers::is_valid_f1ap_positioning_measurement_failure(tx_msg.value()));
}

TEST_F(f1ap_du_positioning_measurement_procedure_test,
       when_positioning_measurement_succeeds_then_response_is_sent_to_cu)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-POS-16-3-b");

  // Program the DU to report a measurement for the requested TRP.
  du_positioning_meas_response& meas_resp  = this->f1ap_du_cfg_handler.next_positioning_meas_response;
  pos_meas_result&              trp_result = meas_resp.pos_meas_list.emplace_back();
  trp_result.trp_id                        = trp_id_t::min;
  trp_result.sl_rx                         = slot_point{subcarrier_spacing::kHz15, 0, 0};
  trp_result.results.push_back(pos_meas_result_ul_rtoa{.granularity = 1, .ul_rtoa = 0});

  f1ap_message req =
      test_helpers::generate_positioning_measurement_request({trp_id_t::min}, lmf_meas_id_t::min, ran_meas_id_t::min);
  log_f1ap_pdu(test_logger, "Positioning Measurement Request", req);

  this->f1ap->handle_message(req);

  auto tx_msg = this->f1c_gw.pop_tx_pdu();
  ASSERT_TRUE(tx_msg.has_value());
  log_f1ap_pdu(test_logger, "Positioning Measurement Response", tx_msg.value());
  ASSERT_TRUE(test_helpers::is_valid_f1ap_positioning_measurement_response(tx_msg.value()));
}

/// The DU reports a failure when it produced no measurement result, for example after a MAC timeout.
TEST_F(f1ap_du_positioning_measurement_procedure_test, when_du_produces_no_result_then_failure_is_sent_to_cu)
{
  // The DU test double reports no measurement.
  f1ap_message req =
      test_helpers::generate_positioning_measurement_request({trp_id_t::min}, lmf_meas_id_t::min, ran_meas_id_t::min);

  this->f1ap->handle_message(req);

  auto tx_msg = this->f1c_gw.pop_tx_pdu();
  ASSERT_TRUE(tx_msg.has_value());
  ASSERT_TRUE(test_helpers::is_valid_f1ap_positioning_measurement_failure(tx_msg.value()));
}

TEST_F(f1ap_du_positioning_measurement_procedure_test, when_ul_aoa_is_requested_then_response_contains_ul_aoa)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-POS-16-3-c");

  static constexpr uint16_t                 azimuth_aoa = 1234;
  static constexpr uint16_t                 zenith_aoa  = 567;
  static constexpr lcs_to_gcs_translation_t lcs_to_gcs{.alpha = 2700, .beta = 60, .gamma = 3590};

  // Program the DU to report a UL-AoA measurement for the requested TRP.
  du_positioning_meas_response& meas_resp  = this->f1ap_du_cfg_handler.next_positioning_meas_response;
  pos_meas_result&              trp_result = meas_resp.pos_meas_list.emplace_back();
  trp_result.trp_id                        = trp_id_t::min;
  trp_result.sl_rx                         = slot_point{subcarrier_spacing::kHz15, 0, 0};
  trp_result.results.push_back(pos_meas_result_ul_aoa{
      .azimuth_aoa = azimuth_aoa, .zenith_aoa = zenith_aoa, .lcs_to_gcs_translation = lcs_to_gcs});

  f1ap_message req = test_helpers::generate_positioning_measurement_request(
      {trp_id_t::min}, lmf_meas_id_t::min, ran_meas_id_t::min, {asn1::f1ap::pos_meas_type_opts::options::ul_aoa});
  log_f1ap_pdu(test_logger, "Positioning Measurement Request", req);

  this->f1ap->handle_message(req);

  ASSERT_TRUE(this->f1ap_du_cfg_handler.last_positioning_meas_request.has_value());

  auto tx_msg = this->f1c_gw.pop_tx_pdu();
  ASSERT_TRUE(tx_msg.has_value());
  log_f1ap_pdu(test_logger, "Positioning Measurement Response", tx_msg.value());
  ASSERT_TRUE(test_helpers::is_valid_f1ap_positioning_measurement_response(tx_msg.value()));

  const auto& resp = tx_msg.value().pdu.successful_outcome().value.positioning_meas_resp();
  ASSERT_TRUE(resp->pos_meas_result_list_present);
  ASSERT_EQ(resp->pos_meas_result_list.size(), 1U);
  const auto& pos_meas_result = resp->pos_meas_result_list[0].pos_meas_result;
  ASSERT_EQ(pos_meas_result.size(), 1U);
  ASSERT_EQ(pos_meas_result[0].measured_results_value.type(),
            asn1::f1ap::measured_results_value_c::types_opts::ul_angle_of_arrival);
  const auto& asn1_aoa = pos_meas_result[0].measured_results_value.ul_angle_of_arrival();
  ASSERT_EQ(asn1_aoa.azimuth_ao_a, azimuth_aoa);
  ASSERT_TRUE(asn1_aoa.zenith_ao_a_present);
  ASSERT_EQ(asn1_aoa.zenith_ao_a, zenith_aoa);
  ASSERT_TRUE(asn1_aoa.lcs_to_gcs_translation_present);
  ASSERT_EQ(asn1_aoa.lcs_to_gcs_translation.alpha, lcs_to_gcs.alpha);
  ASSERT_EQ(asn1_aoa.lcs_to_gcs_translation.beta, lcs_to_gcs.beta);
  ASSERT_EQ(asn1_aoa.lcs_to_gcs_translation.gamma, lcs_to_gcs.gamma);
}

TEST_F(f1ap_du_positioning_measurement_procedure_test, when_du_reports_a_zenith_only_then_response_contains_zoa)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-POS-16-3-c");

  static constexpr uint16_t                 zenith_aoa = 600;
  static constexpr lcs_to_gcs_translation_t lcs_to_gcs{.alpha = 2700, .beta = 60, .gamma = 2700};

  // Program the DU to report a Zenith Angle of Arrival measurement for the requested TRP.
  du_positioning_meas_response& meas_resp  = this->f1ap_du_cfg_handler.next_positioning_meas_response;
  pos_meas_result&              trp_result = meas_resp.pos_meas_list.emplace_back();
  trp_result.trp_id                        = trp_id_t::min;
  trp_result.sl_rx                         = slot_point{subcarrier_spacing::kHz15, 0, 0};
  trp_result.results.push_back(pos_meas_result_zoa{.zenith_aoa = zenith_aoa, .lcs_to_gcs_translation = lcs_to_gcs});

  this->f1ap->handle_message(test_helpers::generate_positioning_measurement_request(
      {trp_id_t::min}, lmf_meas_id_t::min, ran_meas_id_t::min, {asn1::f1ap::pos_meas_type_opts::options::ul_aoa}));

  auto tx_msg = this->f1c_gw.pop_tx_pdu();
  ASSERT_TRUE(tx_msg.has_value());
  log_f1ap_pdu(test_logger, "Positioning Measurement Response", tx_msg.value());
  ASSERT_TRUE(test_helpers::is_valid_f1ap_positioning_measurement_response(tx_msg.value()));

  const auto& resp            = tx_msg.value().pdu.successful_outcome().value.positioning_meas_resp();
  const auto& pos_meas_result = resp->pos_meas_result_list[0].pos_meas_result;
  ASSERT_EQ(pos_meas_result.size(), 1U);
  ASSERT_EQ(pos_meas_result[0].measured_results_value.type(),
            asn1::f1ap::measured_results_value_c::types_opts::choice_ext);
  const auto& asn1_ext = pos_meas_result[0].measured_results_value.choice_ext();
  ASSERT_EQ(asn1_ext->type(), asn1::f1ap::measured_results_value_ext_ies_o::value_c::types_opts::zo_a_info);
  const auto& asn1_zoa = asn1_ext->zo_a_info();
  ASSERT_EQ(asn1_zoa.zenith_ao_a, zenith_aoa);
  ASSERT_TRUE(asn1_zoa.lcs_to_gcs_translation_present);
  ASSERT_EQ(asn1_zoa.lcs_to_gcs_translation.alpha, lcs_to_gcs.alpha);
  ASSERT_EQ(asn1_zoa.lcs_to_gcs_translation.beta, lcs_to_gcs.beta);
  ASSERT_EQ(asn1_zoa.lcs_to_gcs_translation.gamma, lcs_to_gcs.gamma);
}

/// The gNB-CU expects the result within the Response Time, as per TS 38.473 section 8.13.2.2, so that time caps how
/// long the DU waits for the SRS.
TEST_F(f1ap_du_positioning_measurement_procedure_test,
       when_response_time_is_shorter_than_the_srs_period_then_it_caps_the_wait)
{
  // 5 units of ten milliseconds, which is shorter than the two SRS periods of the generated request.
  f1ap_message req =
      test_helpers::generate_positioning_measurement_request({trp_id_t::min},
                                                             lmf_meas_id_t::min,
                                                             ran_meas_id_t::min,
                                                             {asn1::f1ap::pos_meas_type_opts::options::ul_rtoa},
                                                             subcarrier_spacing::kHz15,
                                                             0U,
                                                             5U);

  this->f1ap->handle_message(req);

  ASSERT_TRUE(this->f1ap_du_cfg_handler.last_positioning_meas_request.has_value());
  ASSERT_TRUE(this->f1ap_du_cfg_handler.last_positioning_meas_request->response_time.has_value());
  ASSERT_EQ(this->f1ap_du_cfg_handler.last_positioning_meas_request->response_time.value(),
            std::chrono::milliseconds{50});
}

TEST_F(f1ap_du_positioning_measurement_procedure_test,
       when_a_measurement_waits_for_the_srs_then_the_du_task_loop_and_other_measurements_go_on)
{
  du_positioning_meas_response& meas_resp  = this->f1ap_du_cfg_handler.next_positioning_meas_response;
  pos_meas_result&              trp_result = meas_resp.pos_meas_list.emplace_back();
  trp_result.trp_id                        = trp_id_t::min;
  trp_result.sl_rx                         = slot_point{subcarrier_spacing::kHz15, 0, 0};
  trp_result.results.push_back(pos_meas_result_ul_rtoa{.granularity = 1, .ul_rtoa = 0});
  this->f1ap_du_cfg_handler.hold_measurements = true;

  // Two measurements start, and neither waits for the other.
  this->f1ap->handle_message(
      test_helpers::generate_positioning_measurement_request({trp_id_t::min}, lmf_meas_id_t::min, ran_meas_id_t::min));
  this->f1ap->handle_message(test_helpers::generate_positioning_measurement_request(
      {trp_id_t::min}, uint_to_lmf_meas_id(2), uint_to_ran_meas_id(2)));
  ASSERT_EQ(this->f1ap_du_cfg_handler.nof_positioning_meas_requests, 2);
  ASSERT_FALSE(this->f1c_gw.pop_tx_pdu().has_value());

  // The DU task loop is free while the measurements wait.
  bool task_ran = false;
  this->f1ap_du_cfg_handler.schedule_async_task(launch_async([&task_ran](coro_context<async_task<void>>& ctx) {
    CORO_BEGIN(ctx);
    task_ran = true;
    CORO_RETURN();
  }));
  ASSERT_TRUE(task_ran) << "A waiting positioning measurement blocks the DU task loop";

  // Both measurements complete once the SRS is measured.
  this->f1ap_du_cfg_handler.release_measurements();
  for (unsigned i = 0; i != 2; ++i) {
    auto tx_msg = this->f1c_gw.pop_tx_pdu();
    ASSERT_TRUE(tx_msg.has_value());
    ASSERT_TRUE(test_helpers::is_valid_f1ap_positioning_measurement_response(tx_msg.value()));
  }
}

TEST_F(f1ap_du_positioning_measurement_procedure_test, when_f1_removal_starts_then_waiting_measurements_send_nothing)
{
  this->f1ap_du_cfg_handler.hold_measurements = true;
  this->f1ap->handle_message(
      test_helpers::generate_positioning_measurement_request({trp_id_t::min}, lmf_meas_id_t::min, ran_meas_id_t::min));
  ASSERT_EQ(this->f1ap_du_cfg_handler.nof_positioning_meas_requests, 1);

  // The F1 removal drops the waiting procedure, which belongs to the association being removed.
  // The drop happens in the call. The returned removal procedure is kept, but never started.
  async_task<void> removal = this->f1ap->handle_f1_removal_request();

  this->f1ap_du_cfg_handler.release_measurements();
  ASSERT_FALSE(this->f1c_gw.pop_tx_pdu().has_value()) << "A dropped measurement sent a message to the CU-CP";
}

TEST_F(f1ap_du_positioning_measurement_procedure_test,
       when_the_du_reconnects_after_a_connection_loss_then_waiting_measurements_send_nothing)
{
  this->f1ap_du_cfg_handler.hold_measurements = true;
  this->f1ap->handle_message(
      test_helpers::generate_positioning_measurement_request({trp_id_t::min}, lmf_meas_id_t::min, ran_meas_id_t::min));
  ASSERT_EQ(this->f1ap_du_cfg_handler.nof_positioning_meas_requests, 1);

  // The connection with the CU-CP is lost, and the DU connects again.
  this->f1c_gw.lose_connection();
  this->ctrl_worker.run_pending_tasks();
  ASSERT_TRUE(this->f1ap->connect_to_cu_cp());

  // The waiting procedure belongs to the previous association, and the connection drops it.
  this->f1ap_du_cfg_handler.release_measurements();
  ASSERT_FALSE(this->f1c_gw.pop_tx_pdu().has_value()) << "A dropped measurement sent a message to the CU-CP";
}

TEST_F(f1ap_du_positioning_measurement_procedure_test, when_the_du_disconnects_then_waiting_measurements_send_nothing)
{
  this->f1ap_du_cfg_handler.hold_measurements = true;
  this->f1ap->handle_message(
      test_helpers::generate_positioning_measurement_request({trp_id_t::min}, lmf_meas_id_t::min, ran_meas_id_t::min));
  ASSERT_EQ(this->f1ap_du_cfg_handler.nof_positioning_meas_requests, 1);

  // The drop happens in the call. The returned disconnection procedure is kept, but never started.
  async_task<void> disconnection = this->f1ap->disconnect_from_cu_cp();

  this->f1ap_du_cfg_handler.release_measurements();
  ASSERT_FALSE(this->f1c_gw.pop_tx_pdu().has_value()) << "A dropped measurement sent a message to the CU-CP";
}

TEST_F(f1ap_du_positioning_measurement_procedure_test,
       when_multiple_srs_carriers_are_received_then_failure_is_sent_to_cu)
{
  f1ap_message req =
      test_helpers::generate_positioning_measurement_request({trp_id_t::min}, lmf_meas_id_t::min, ran_meas_id_t::min);

  auto& carriers = req.pdu.init_msg().value.positioning_meas_request()->srs_cfg.srs_carrier_list;
  carriers.push_back(carriers[0]);
  carriers[1].active_ul_bwp.srs_cfg.srs_res_set_list[0].res_set_type.set_choice_ext();

  this->f1ap->handle_message(req);

  ASSERT_FALSE(this->f1ap_du_cfg_handler.last_positioning_meas_request.has_value());

  auto tx_msg = this->f1c_gw.pop_tx_pdu();
  ASSERT_TRUE(tx_msg.has_value());
  ASSERT_TRUE(test_helpers::is_valid_f1ap_positioning_measurement_failure(tx_msg.value()));
}

/// Returns the only SRS resource of a Positioning Measurement Request.
static asn1::f1ap::srs_res_s& get_srs_resource(f1ap_message& req)
{
  return req.pdu.init_msg()
      .value.positioning_meas_request()
      ->srs_cfg.srs_carrier_list[0]
      .active_ul_bwp.srs_cfg.srs_res_list[0];
}

TEST_F(f1ap_du_positioning_measurement_procedure_test, when_srs_has_b_srs_above_zero_then_failure_is_sent_to_cu)
{
  f1ap_message req =
      test_helpers::generate_positioning_measurement_request({trp_id_t::min}, lmf_meas_id_t::min, ran_meas_id_t::min);
  get_srs_resource(req).b_srs = 1;

  this->f1ap->handle_message(req);

  ASSERT_FALSE(this->f1ap_du_cfg_handler.last_positioning_meas_request.has_value());

  auto tx_msg = this->f1c_gw.pop_tx_pdu();
  ASSERT_TRUE(tx_msg.has_value());
  ASSERT_TRUE(test_helpers::is_valid_f1ap_positioning_measurement_failure(tx_msg.value()));
}

class f1ap_du_positioning_measurement_srs_hopping_test
  : public f1ap_du_positioning_measurement_procedure_test,
    public ::testing::WithParamInterface<asn1::f1ap::srs_res_s::group_or_seq_hop_opts::options>
{};

TEST_P(f1ap_du_positioning_measurement_srs_hopping_test, when_srs_has_hopping_then_failure_is_sent_to_cu)
{
  f1ap_message req =
      test_helpers::generate_positioning_measurement_request({trp_id_t::min}, lmf_meas_id_t::min, ran_meas_id_t::min);
  get_srs_resource(req).group_or_seq_hop = GetParam();

  this->f1ap->handle_message(req);

  ASSERT_FALSE(this->f1ap_du_cfg_handler.last_positioning_meas_request.has_value());

  auto tx_msg = this->f1c_gw.pop_tx_pdu();
  ASSERT_TRUE(tx_msg.has_value());
  ASSERT_TRUE(test_helpers::is_valid_f1ap_positioning_measurement_failure(tx_msg.value()));
}

INSTANTIATE_TEST_SUITE_P(f1ap_du_positioning_measurement_procedure,
                         f1ap_du_positioning_measurement_srs_hopping_test,
                         ::testing::Values(asn1::f1ap::srs_res_s::group_or_seq_hop_opts::group_hop,
                                           asn1::f1ap::srs_res_s::group_or_seq_hop_opts::seq_hop));

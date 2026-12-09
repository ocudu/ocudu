// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "lib/du/du_high/du_manager/converters/f1ap_configuration_helpers.h"
#include "ocudu/adt/slotted_array.h"
#include "ocudu/asn1/f1ap/f1ap_ies.h"
#include "ocudu/f1ap/du/f1ap_du.h"
#include "ocudu/f1ap/du/f1ap_du_factory.h"
#include "ocudu/f1ap/du/f1ap_du_positioning_handler.h"
#include "ocudu/f1ap/f1ap_message.h"
#include "ocudu/f1ap/gateways/f1c_connection_client.h"
#include "ocudu/f1u/du/f1u_rx_sdu_notifier.h"
#include "ocudu/mac/mac_paging_information_handler.h"
#include "ocudu/support/async/async_no_op_task.h"
#include "ocudu/support/async/fifo_async_task_scheduler.h"
#include "ocudu/support/async/protocol_transaction_manager.h"
#include "ocudu/support/executors/manual_task_worker.h"
#include "ocudu/support/ocudu_assert.h"
#include <gtest/gtest.h>
#include <queue>

namespace ocudu::odu {

/// \brief Generate a random gnb_du_ue_f1ap_id
gnb_du_ue_f1ap_id_t generate_random_gnb_du_ue_f1ap_id();

class dummy_f1ap_du_configurator : public f1ap_du_configurator, public f1ap_du_positioning_handler
{
public:
  struct dummy_ue_task_sched : public f1ap_ue_task_scheduler {
    dummy_f1ap_du_configurator* parent;

    explicit dummy_ue_task_sched(dummy_f1ap_du_configurator* parent_) : parent(parent_) {}

    unique_timer create_timer() override { return parent->timers.create_timer(); }

    /// \brief Schedule Async Task respective to a given UE.
    void schedule_async_task(async_task<void>&& task) override { parent->task_loop.schedule(std::move(task)); }
  };

  timer_factory             timers;
  fifo_async_task_scheduler task_loop;
  dummy_ue_task_sched       ue_sched;
  f1ap_du*                  f1ap;

  // DU manager -> F1AP.
  f1ap_ue_creation_request                               next_ue_creation_req;
  std::optional<f1ap_ue_creation_response>               last_ue_creation_response;
  f1ap_ue_configuration_request                          next_ue_cfg_req;
  std::optional<f1ap_ue_configuration_response>          last_ue_cfg_response;
  std::optional<std::pair<du_ue_index_t, du_ue_index_t>> last_reestablishment_ue_indexes;
  du_positioning_info_response                           next_positioning_info_response;
  du_positioning_meas_response                           next_positioning_meas_response;
  du_e_cid_meas_response                                 next_e_cid_meas_response;

  // F1AP procedures.
  std::optional<gnbcu_config_update_request> last_cu_upd_req;
  gnbcu_config_update_response               next_cu_upd_resp;
  /// Gate for a UE creation response held by a test.
  manual_event_flag ue_creation_ready;
  bool              hold_ue_creation = false;
  /// Gate for a UE configuration response held by a test.
  manual_event_flag ue_configuration_ready;
  bool              hold_ue_configuration = false;

  std::optional<f1ap_ue_context_creation_request> last_ue_context_creation_req;
  f1ap_ue_context_creation_response               next_ue_context_creation_response;
  std::optional<f1ap_ue_context_update_request>   last_ue_context_update_req;
  f1ap_ue_context_update_response                 next_ue_context_update_response;
  std::optional<f1ap_ue_delete_request>           last_ue_delete_req;
  std::optional<du_ue_index_t>                    last_ue_cfg_applied;
  std::optional<du_ue_index_t>                    last_ue_drb_deactivation;
  std::optional<std::vector<du_ue_index_t>>       last_ues_to_reset;
  std::optional<du_positioning_info_request>      last_positioning_info_request;
  std::optional<du_positioning_meas_request>      last_positioning_meas_request;
  std::optional<du_e_cid_meas_request>            last_e_cid_meas_request;

  explicit dummy_f1ap_du_configurator(timer_factory& timers_) :
    timers(timers_), task_loop(128), ue_sched(this), held_measurements(MAX_NOF_HELD_MEASUREMENTS, timers_)
  {
  }

  void connect(f1ap_du& f1ap_) { f1ap = &f1ap_; }

  timer_factory& get_timer_factory() override { return timers; }

  void schedule_async_task(async_task<void>&& task) override { task_loop.schedule(std::move(task)); }

  void on_f1c_disconnection() override {}

  async_task<void> request_reset(const std::vector<du_ue_index_t>& ues_to_reset) override
  {
    last_ues_to_reset = ues_to_reset;
    return launch_no_op_task();
  }

  async_task<gnbcu_config_update_response>
  request_cu_context_update(const gnbcu_config_update_request& request) override
  {
    last_cu_upd_req = request;
    return launch_no_op_task(next_cu_upd_resp);
  }

  du_ue_index_t find_free_ue_index() override { return next_ue_creation_req.ue_index; }

  /// Creates the F1AP UE context and optionally waits before returning the DU response.
  async_task<f1ap_ue_context_creation_response>
  request_ue_creation(const f1ap_ue_context_creation_request& request) override
  {
    last_ue_context_creation_req = request;
    return launch_async([this](coro_context<async_task<f1ap_ue_context_creation_response>>& ctx) {
      CORO_BEGIN(ctx);
      if (hold_ue_creation) {
        CORO_AWAIT(ue_creation_ready);
      }
      if (next_ue_context_creation_response.result) {
        last_ue_creation_response = f1ap->handle_ue_creation_request(next_ue_creation_req);
      }
      CORO_RETURN(next_ue_context_creation_response);
    });
  }

  /// Configures the F1AP UE context and optionally waits before returning the DU response.
  async_task<f1ap_ue_context_update_response>
  request_ue_context_update(const f1ap_ue_context_update_request& request) override
  {
    last_ue_context_update_req = request;
    return launch_async([this](coro_context<async_task<f1ap_ue_context_update_response>>& ctx) {
      CORO_BEGIN(ctx);
      last_ue_cfg_response = f1ap->handle_ue_configuration_request(next_ue_cfg_req);
      if (hold_ue_configuration) {
        CORO_AWAIT(ue_configuration_ready);
      }
      CORO_RETURN(next_ue_context_update_response);
    });
  }

  async_task<void> request_ue_removal(const f1ap_ue_delete_request& request) override
  {
    last_ue_delete_req = request;
    return launch_async([](coro_context<async_task<void>>& ctx) {
      CORO_BEGIN(ctx);
      CORO_RETURN();
    });
  }

  void on_ue_config_applied(du_ue_index_t ue_index) override { last_ue_cfg_applied = ue_index; }

  async_task<void> request_ue_drb_deactivation(du_ue_index_t ue_index) override
  {
    last_ue_drb_deactivation = ue_index;
    return launch_no_op_task();
  }

  void notify_reestablishment_of_old_ue(du_ue_index_t new_ue_index, du_ue_index_t old_ue_index) override
  {
    last_reestablishment_ue_indexes = std::make_pair(new_ue_index, old_ue_index);
  }

  f1ap_du_positioning_handler& get_positioning_handler() override { return *this; }

  du_trp_info_response request_trp_info() override
  {
    ng_ran_access_point_position_t position;
    position.latitude_sign             = latitude_sign_t::north;
    position.latitude                  = 6791812;
    position.longitude                 = 1288490;
    position.direction_of_altitude     = direction_of_altitude_t::height;
    position.altitude                  = 35;
    position.uncertainty_semi_major    = 10;
    position.uncertainty_semi_minor    = 8;
    position.orientation_of_major_axis = 45;
    position.uncertainty_altitude      = 5;
    position.confidence                = 90;
    geographical_coordinates_t geo_coords;
    geo_coords.trp_position_definition_type = trp_position_direct_t{position};

    return du_trp_info_response{
        {{.trp_id = trp_id_t{1}, .pci = MIN_PCI},
         {.trp_id = trp_id_t{1}, .cgi = nr_cell_global_id_t{plmn_identity::test_value(), nr_cell_identity::min()}},
         {.trp_id = trp_id_t{1}, .arfcn = 368500},
         {.trp_id = trp_id_t{1}, .geo_coords = geo_coords}}};
  }

  async_task<du_positioning_info_response> request_positioning_info(const du_positioning_info_request& req) override
  {
    last_positioning_info_request = req;
    return launch_no_op_task(du_positioning_info_response{next_positioning_info_response});
  }

  async_task<du_positioning_meas_response>
  request_positioning_measurement(const du_positioning_meas_request& req) override
  {
    last_positioning_meas_request = req;
    ++nof_positioning_meas_requests;
    return wait_for_measurement(du_positioning_meas_response{next_positioning_meas_response});
  }

  async_task<du_e_cid_meas_response> request_e_cid_measurement(const du_e_cid_meas_request& req) override
  {
    last_e_cid_meas_request = req;
    ++nof_e_cid_meas_requests;
    return wait_for_measurement(du_e_cid_meas_response{next_e_cid_meas_response});
  }

  /// Maximum number of measurements that wait at the same time.
  static constexpr unsigned MAX_NOF_HELD_MEASUREMENTS = 16;

  /// When set, the positioning measurements wait until the test calls \c release_measurements.
  bool     hold_measurements             = false;
  unsigned nof_positioning_meas_requests = 0;
  unsigned nof_e_cid_meas_requests       = 0;

  /// Completes the held measurements whose procedures still exist.
  void release_measurements()
  {
    // The transaction of a procedure destroyed while it waits no longer exists, so its response is dropped.
    auto ids = std::move(held_measurement_ids);
    for (protocol_transaction_id_t id : ids) {
      (void)held_measurements.set_response(id, true);
    }
  }

  /// Returns the measurement response right away, or once the test releases the held measurements.
  template <typename Response>
  async_task<Response> wait_for_measurement(Response resp)
  {
    if (not hold_measurements) {
      return launch_no_op_task(std::move(resp));
    }
    protocol_transaction<bool> transaction = held_measurements.create_transaction();
    held_measurement_ids.push_back(transaction.id());
    return launch_async([transaction = std::move(transaction),
                         resp        = std::move(resp)](coro_context<async_task<Response>>& ctx) mutable {
      CORO_BEGIN(ctx);
      CORO_AWAIT(transaction);
      CORO_RETURN(std::move(resp));
    });
  }

  /// Transactions of the held measurements, owned by the waiting tasks.
  protocol_transaction_manager<bool>     held_measurements;
  std::vector<protocol_transaction_id_t> held_measurement_ids;

  /// \brief Retrieve task scheduler specific to a given UE.
  f1ap_ue_task_scheduler& get_ue_handler(du_ue_index_t ue_index) override { return ue_sched; }

  void connect_time_provider(f1ap_du_time_provider& tp) { time_provider = &tp; }

  f1ap_du_time_provider& get_time_provider() override
  {
    ocudu_assert(time_provider != nullptr, "F1AP time provider not set in test double");
    return *time_provider;
  }

private:
  f1ap_du_time_provider* time_provider = nullptr;
};

class dummy_ue_executor_mapper : public f1ap_ue_executor_mapper
{
public:
  dummy_ue_executor_mapper(task_executor& exec_) : exec(exec_) {}

  task_executor& f1c_dl_sdu_executor(du_ue_index_t ue_index) override { return exec; }

  task_executor& exec;
};

f1_setup_request_message generate_f1_setup_request_message();

/// \brief Generate F1AP ASN.1 DRB AM Setup configuration.
asn1::f1ap::drbs_to_be_setup_item_s generate_drb_am_setup_item(drb_id_t drbid);

/// \brief Generate F1AP ASN.1 DRB AM Setup configuration.
asn1::f1ap::drbs_to_be_setup_mod_item_s generate_drb_am_mod_item(drb_id_t drbid);

/// \brief Generate an F1AP UE Context Release Command message.
f1ap_message generate_ue_context_release_command();

/// \brief Generate an F1AP DL RRC Message Transfer message.
f1ap_message generate_dl_rrc_message_transfer(gnb_du_ue_f1ap_id_t du_ue_id,
                                              gnb_cu_ue_f1ap_id_t cu_ue_id,
                                              srb_id_t            srb_id,
                                              byte_buffer         rrc_container);

class dummy_f1c_connection_client : public odu::f1c_connection_client
{
public:
  bool                        tx_pdus_sent() const { return not tx_f1ap_pdus.empty(); }
  const f1ap_message&         last_tx_pdu() const { return tx_f1ap_pdus.back(); }
  std::optional<f1ap_message> pop_tx_pdu()
  {
    std::optional<f1ap_message> ret;
    if (tx_f1ap_pdus.empty()) {
      return ret;
    }
    ret = tx_f1ap_pdus.front();
    tx_f1ap_pdus.pop_front();
    return ret;
  }
  void clear_tx_pdus() { tx_f1ap_pdus.clear(); }

  /// Takes down the F1-C Rx path, as on a loss of the connection with the CU-CP.
  void lose_connection() { du_rx_pdu_notifier.reset(); }

  std::unique_ptr<f1ap_message_notifier>
  handle_du_connection_request(std::unique_ptr<f1ap_message_notifier> du_rx_pdu_notifier) override;

private:
  std::unique_ptr<f1ap_message_notifier> du_rx_pdu_notifier;
  std::deque<f1ap_message>               tx_f1ap_pdus;
};

class dummy_f1c_rx_sdu_notifier : public f1c_rx_sdu_notifier
{
public:
  byte_buffer last_pdu;

  void on_new_sdu(byte_buffer pdu) override { last_pdu = std::move(pdu); }
};

class dummy_f1u_rx_sdu_notifier : public f1u_rx_sdu_notifier
{
public:
  byte_buffer last_pdu;
  bool        last_pdu_is_retx;

  void on_new_sdu(byte_buffer sdu, bool is_retx) override
  {
    last_pdu         = std::move(sdu);
    last_pdu_is_retx = is_retx;
  }

  void on_discard_sdu(uint32_t pdcp_sn_start, uint32_t block_size) override {}
};

class dummy_mac_f1ap_paging_handler : public f1ap_du_paging_notifier
{
public:
  std::optional<paging_information> last_paging_info;

  void connect(mac_paging_information_handler& mac_) { mac = &mac_; }

  void on_paging_received(const paging_information& msg) override
  {
    if (mac != nullptr) {
      mac->handle_paging_information(msg);
    }
    last_paging_info = msg;
  }

private:
  mac_paging_information_handler* mac = nullptr;
};

class dummy_du_manager_f1ap_pws_handler : public f1ap_du_pws_notifier
{
public:
  std::optional<write_replace_warning_information> last_pws_info;
  std::vector<du_cell_index_t>                     cells_to_accept;

  async_task<std::vector<du_cell_index_t>>
  on_write_replace_warning_received(const write_replace_warning_information& msg) override
  {
    last_pws_info.emplace(msg);
    return launch_no_op_task(cells_to_accept);
  }
};

/// Fixture class for F1AP
class f1ap_du_test : public ::testing::Test
{
public:
  ~f1ap_du_test();

protected:
  struct f1c_test_bearer {
    // This user provided constructor is added here to fix a Clang compilation error related to the use of nested
    // types with std::optional.
    f1c_test_bearer() {}

    srb_id_t                  srb_id = srb_id_t::nulltype;
    dummy_f1c_rx_sdu_notifier rx_sdu_notifier;
    f1c_bearer*               bearer = nullptr;
  };
  struct f1u_test_bearer {
    // This user provided constructor is added here to fix a Clang compilation error related to the use of nested
    // types with std::optional.
    f1u_test_bearer() {}

    drb_id_t                  drb_id = drb_id_t::invalid;
    dummy_f1u_rx_sdu_notifier rx_sdu_notifier;
    f1u_bearer*               bearer = nullptr;
  };
  struct ue_test_context {
    du_ue_index_t                                ue_index;
    rnti_t                                       crnti;
    std::optional<gnb_du_ue_f1ap_id_t>           gnb_du_ue_f1ap_id;
    std::optional<gnb_cu_ue_f1ap_id_t>           gnb_cu_ue_f1ap_id;
    slotted_array<f1c_test_bearer, MAX_NOF_SRBS> f1c_bearers;
    slotted_array<f1u_test_bearer, MAX_NOF_DRBS> f1u_bearers;
  };

  f1ap_du_test();

  /// \brief Run F1 Setup Procedure to completion.
  void run_f1_setup_procedure();

  void run_f1_removal_procedure();

  /// \brief Create new UE in F1AP.
  ue_test_context* run_f1ap_ue_create(du_ue_index_t ue_index, bool is_redcap = false);

  void run_ue_context_setup_procedure(du_ue_index_t ue_index, const f1ap_message& msg);

  /// \brief Update UE config in F1AP.
  f1ap_ue_configuration_response update_f1ap_ue_config(du_ue_index_t                   ue_index,
                                                       std::initializer_list<srb_id_t> srbs,
                                                       std::initializer_list<drb_id_t> drbs);

  void tick();

  /// Dummy F1-C gateway to connect to CU-CP and send F1AP PDUs.
  dummy_f1c_connection_client f1c_gw;

  timer_manager                     timer_service;
  timer_factory                     f1ap_timers{timer_service, ctrl_worker};
  dummy_f1ap_du_configurator        f1ap_du_cfg_handler{f1ap_timers};
  manual_task_worker                ctrl_worker{128};
  dummy_ue_executor_mapper          ue_exec_mapper{ctrl_worker};
  dummy_mac_f1ap_paging_handler     paging_handler;
  dummy_du_manager_f1ap_pws_handler pws_handler;
  std::unique_ptr<f1ap_du>          f1ap;

  /// Storage of UE context related to the current unit test.
  slotted_array<ue_test_context, MAX_NOF_DU_UES> test_ues;

  ocudulog::basic_logger& test_logger = ocudulog::fetch_basic_logger("TEST");
};

} // namespace ocudu::odu

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "du_high_sim_dependencies.h"
#include "tests/test_doubles/f1ap/f1ap_test_messages.h"
#include "ocudu/asn1/f1ap/common.h"
#include "ocudu/asn1/f1ap/f1ap.h"

using namespace ocudu;
using namespace odu;

namespace {

/// Dummy F1AP Tx PDU notifier that emulates the CU-CP side.
class dummy_du_f1ap_tx_pdu_notifier : public f1ap_message_notifier
{
public:
  dummy_du_f1ap_tx_pdu_notifier(task_executor&                                 test_exec_,
                                std::map<uint64_t, f1ap_message>&              f1ap_ul_msgs_,
                                uint64_t&                                      next_msg_number_,
                                std::unique_ptr<f1ap_message_notifier>         du_rx_notifier_,
                                bool                                           cell_start_on_f1_setup_,
                                std::atomic<unsigned>&                         nof_f1_setups_to_reject_,
                                std::atomic<bool>&                             hold_f1_setup_answer_,
                                unique_function<void(unique_function<void()>)> on_f1_setup_answer_held_,
                                unique_function<void()>                        on_destruction_) :
    test_exec(test_exec_),
    f1ap_ul_msgs(f1ap_ul_msgs_),
    next_msg_number(next_msg_number_),
    du_rx_notifier(std::move(du_rx_notifier_)),
    cell_start_on_f1_setup(cell_start_on_f1_setup_),
    nof_f1_setups_to_reject(nof_f1_setups_to_reject_),
    hold_f1_setup_answer(hold_f1_setup_answer_),
    on_f1_setup_answer_held(std::move(on_f1_setup_answer_held_)),
    on_destruction(std::move(on_destruction_))
  {
  }
  ~dummy_du_f1ap_tx_pdu_notifier() override
  {
    // Notify the test client that this Tx notifier is being destroyed (e.g. due to F1 connection loss).
    on_destruction();
  }

  void on_new_message(const f1ap_message& msg) override
  {
    if (msg.pdu.type().value == asn1::f1ap::f1ap_pdu_c::types_opts::init_msg) {
      if (msg.pdu.init_msg().proc_code == ASN1_F1AP_ID_F1_SETUP) {
        // Auto-schedule CU response.
        // Note: Only the DU thread decrements the counter.
        const bool reject = nof_f1_setups_to_reject > 0;
        if (reject) {
          --nof_f1_setups_to_reject;
        }
        f1ap_message answer = reject ? test_helpers::generate_f1_setup_failure(msg)
                                     : test_helpers::generate_f1_setup_response(msg, cell_start_on_f1_setup);
        if (hold_f1_setup_answer.exchange(false)) {
          on_f1_setup_answer_held(
              [rx_notifier = du_rx_notifier.get(), answer]() { rx_notifier->on_new_message(answer); });
        } else {
          du_rx_notifier->on_new_message(answer);
        }
      } else if (msg.pdu.init_msg().proc_code == ASN1_F1AP_ID_F1_REMOVAL) {
        // Auto-schedule CU response.
        du_rx_notifier->on_new_message(test_helpers::generate_f1_removal_response(msg));
      }
    }

    // Dispatch storing of message to test main thread so it can be safely checked in the test function body.
    // Note: F1AP Tx PDU notifier can be deleted by the F1AP-DU at any moment. Therefore, we cannot pass this in the
    // capture.
    bool result = test_exec.execute([ul_msgs = &f1ap_ul_msgs, next_msg_no = &next_msg_number, msg]() {
      static ocudulog::basic_logger& logger = ocudulog::fetch_basic_logger("TEST");
      logger.info("Received F1 UL message with {}", msg.pdu.type().to_string());
      ul_msgs->emplace(std::make_pair((*next_msg_no)++, msg));
    });
    report_fatal_error_if_not(result, "Failed to execute task");
  }

  void trigger_cu_connection_loss() { du_rx_notifier.reset(); }

  task_executor&                                 test_exec;
  std::map<uint64_t, f1ap_message>&              f1ap_ul_msgs;
  uint64_t&                                      next_msg_number;
  std::unique_ptr<f1ap_message_notifier>         du_rx_notifier;
  const bool                                     cell_start_on_f1_setup;
  std::atomic<unsigned>&                         nof_f1_setups_to_reject;
  std::atomic<bool>&                             hold_f1_setup_answer;
  unique_function<void(unique_function<void()>)> on_f1_setup_answer_held;
  unique_function<void()>                        on_destruction;
};

} // namespace

dummy_f1c_test_client::dummy_f1c_test_client(task_executor& test_exec_, bool cell_start_on_f1_setup_) :
  cell_start_on_f1_setup(cell_start_on_f1_setup_), test_exec(test_exec_)
{
}

std::unique_ptr<f1ap_message_notifier>
dummy_f1c_test_client::handle_du_connection_request(std::unique_ptr<f1ap_message_notifier> du_rx_pdu_notifier)
{
  // Note: Called from a DU thread, while the test thread can change the F1 channel state.
  std::lock_guard<std::mutex> lock(mutex);

  if (not f1c_is_up) {
    // Not accepting new connections.
    return nullptr;
  }
  du_released_client = false;
  auto ret           = std::make_unique<dummy_du_f1ap_tx_pdu_notifier>(
      test_exec,
      f1ap_ul_msgs,
      next_msg_number,
      std::move(du_rx_pdu_notifier),
      cell_start_on_f1_setup,
      nof_f1_setups_to_reject,
      hold_f1_setup_answer,
      [this](unique_function<void()> send_answer) {
        std::lock_guard<std::mutex> hold_lock(mutex);
        held_f1_setup_answer = std::move(send_answer);
      },
      [this]() {
        bool success = test_exec.defer([this]() {
          std::lock_guard<std::mutex> release_lock(mutex);
          du_released_client = true;
          on_connection_loss = {};
        });
        report_fatal_error_if_not(success, "Failed to defer destruction task");
      });
  on_connection_loss = [tx_notif = ret.get()]() { tx_notif->trigger_cu_connection_loss(); };
  return ret;
}

bool dummy_f1c_test_client::du_released_connection() const
{
  std::lock_guard<std::mutex> lock(mutex);
  return du_released_client;
}

bool dummy_f1c_test_client::release_f1_setup_answer()
{
  unique_function<void()> send_answer;
  {
    std::lock_guard<std::mutex> lock(mutex);
    send_answer          = std::move(held_f1_setup_answer);
    held_f1_setup_answer = {};
  }
  if (send_answer.is_empty()) {
    return false;
  }
  send_answer();
  return true;
}

void dummy_f1c_test_client::set_f1_channel_state(bool up)
{
  unique_function<void()> func;
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (up == f1c_is_up) {
      // Nothing happens.
      return;
    }
    f1c_is_up = up;
    if (not up) {
      // Remote node disconnected.
      func = std::move(on_connection_loss);
    }
  }

  // Note: The callable is empty when no connection was ever established, e.g. when emulating a CU-CP that is not
  // reachable yet. It is run outside of the critical section, because it reaches the DU.
  if (not func.is_empty()) {
    func();
  }
}

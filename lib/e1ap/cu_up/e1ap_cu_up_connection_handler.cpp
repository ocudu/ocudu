// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "e1ap_cu_up_connection_handler.h"
#include <utility>

using namespace ocudu;
using namespace ocuup;

namespace {

/// Adapter used to convert E1AP Rx PDUs coming from the CU-CP into E1AP messages.
class e1ap_rx_pdu_adapter final : public e1ap_message_notifier
{
public:
  e1ap_rx_pdu_adapter(e1ap_message_handler& msg_handler_, std::function<void()> on_connection_loss_) :
    msg_handler(msg_handler_), on_connection_loss(std::move(on_connection_loss_))
  {
  }

  ~e1ap_rx_pdu_adapter() override { on_connection_loss(); }
  void on_new_message(const e1ap_message& msg) override { msg_handler.handle_message(msg); }

private:
  e1ap_message_handler& msg_handler;
  std::function<void()> on_connection_loss;
};

/// Adapter to forward E1AP PDUs to the E1 GW that drops them once the TNL association is down.
class e1_tx_channel final : public e1ap_message_notifier
{
public:
  e1_tx_channel(std::unique_ptr<e1ap_message_notifier>& e1_notifier_, e1ap_logger& logger_) :
    e1_notifier(e1_notifier_), logger(logger_)
  {
  }

  void on_new_message(const e1ap_message& msg) override
  {
    if (e1_notifier == nullptr) {
      logger.log_warning("Dropping E1AP Tx PDU. Cause: The E1 TNL association is down");
      return;
    }
    e1_notifier->on_new_message(msg);
  }

private:
  std::unique_ptr<e1ap_message_notifier>& e1_notifier;
  e1ap_logger&                            logger;
};

} // namespace

e1ap_cu_up_connection_handler::e1ap_cu_up_connection_handler(
    const e1ap_cu_up_connection_handler_dependencies& dependencies) :
  e1_client_handler(dependencies.e1ap_client_handler),
  e1ap_pdu_handler(dependencies.e1ap_pdu_handler),
  e1ap_ev_handler(dependencies.e1ap_ev_handler),
  cu_up_executor(dependencies.cu_up_executor),
  logger(dependencies.logger)
{
}

e1ap_cu_up_connection_handler::~e1ap_cu_up_connection_handler()
{
  // Check whether the N2 TNL association was previously shutdown as part of the E1 Removal procedure.
  if (is_connected()) {
    logger.log_warning("E1 TNL association was not properly shutdown before E1AP shutdown. Forcing it...");
  }

  // Tear down Tx PDU notifier, which will trigger the shutdown of the Rx path as well.
  handle_connection_loss_impl();
}

std::unique_ptr<e1ap_message_notifier> e1ap_cu_up_connection_handler::connect_to_cu_cp()
{
  rx_path_disconnected.reset();

  // Tag the Rx path with the association attempt it belongs to. A rejected connection request tears its Rx path down
  // before this function even returns, and the resulting disconnection is handled asynchronously. Without the tag, it
  // could be mistaken for the loss of the association established by a later attempt.
  const unsigned session = ++e1_session_epoch;

  e1ap_notifier = e1_client_handler.handle_cu_up_connection_request(
      std::make_unique<e1ap_rx_pdu_adapter>(e1ap_pdu_handler, [this, session]() { handle_connection_loss(session); }));
  if (e1ap_notifier == nullptr) {
    return nullptr;
  }

  // Connection successful.
  connected_flag = true;

  return std::make_unique<e1_tx_channel>(e1ap_notifier, logger);
}

void e1ap_cu_up_connection_handler::handle_connection_loss(unsigned session)
{
  auto handle_loss_of_session = [this, session]() {
    if (session != e1_session_epoch) {
      // The Rx path of an earlier association attempt was torn down. The current association is unaffected.
      return;
    }
    handle_connection_loss_impl();
  };

  // Signal back (via CU-UP control executor) that the Rx channel has been shut down.
  // Note: The caller might be in a different thread than the E1AP, so we dispatch the continuation to the E1AP
  // executor.
  // Note: We use defer, because we want to handle all the already enqueued E1AP events before the association
  // shutdown. This way no pending task is left pointing to an inexistent E1AP context.
  while (!cu_up_executor.defer(handle_loss_of_session)) {
    // Note: This defer cannot fail. Keep trying.
    logger.log_warning(
        "Failed to dispatch handling of E1 Rx path disconnection. Cause: Task queue is full. Retrying...");
    std::this_thread::sleep_for(std::chrono::microseconds{10});
  }
}

void e1ap_cu_up_connection_handler::handle_connection_loss_impl()
{
  connected_flag = false;

  // In case of unexpected E1 connection loss, the Tx path is still up.
  if (e1ap_notifier != nullptr) {
    // Disconnect Tx path.
    e1ap_notifier.reset();

    // Signal to the E1AP that the E1 connection is lost.
    e1ap_ev_handler.handle_connection_loss();
  }

  // Signal back that the E1 Rx path has been successfully shutdown to any awaiting coroutine.
  rx_path_disconnected.set();
}

async_task<void> e1ap_cu_up_connection_handler::handle_tnl_association_removal()
{
  return launch_async([this](coro_context<async_task<void>>& ctx) {
    CORO_BEGIN(ctx);

    if (not is_connected()) {
      // No need to wait for any event if the E1 TNL association is already down.
      CORO_EARLY_RETURN();
    }

    // Stop Tx PDU path.
    // Note: This should notify the E1 GW that the Rx path should be disconnected as well.
    e1ap_notifier.reset();

    // Wait for Rx PDU disconnection notification.
    CORO_AWAIT(rx_path_disconnected);

    CORO_RETURN();
  });
}

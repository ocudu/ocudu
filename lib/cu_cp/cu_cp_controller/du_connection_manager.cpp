// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "du_connection_manager.h"
#include "../du_processor/du_processor_repository.h"
#include "ocudu/f1ap/f1ap_message.h"

using namespace ocudu;
using namespace ocucp;

/// Context of a DU connection which is shared between the du_connection_manager and the f1ap_message_notifier.
class du_connection_manager::shared_du_connection_context
{
public:
  explicit shared_du_connection_context(du_connection_manager& parent_) : parent(parent_) {}
  shared_du_connection_context(const shared_du_connection_context&)            = delete;
  shared_du_connection_context(shared_du_connection_context&&)                 = delete;
  shared_du_connection_context& operator=(const shared_du_connection_context&) = delete;
  shared_du_connection_context& operator=(shared_du_connection_context&&)      = delete;
  ~shared_du_connection_context() { disconnect(); }

  /// \brief Assign a DU repository index to the context. This is called when the DU repository is actually created.
  /// \param[in] tx_notifier_ Notifier of the F1AP messages sent to the DU, owned by the DU processor.
  void connect_du(cu_cp_du_index_t du_idx_, f1ap_message_notifier& tx_notifier_)
  {
    du_idx      = du_idx_;
    msg_handler = &parent.dus.get_du_processor(du_idx).get_f1ap_handler();
    tx_notifier = &tx_notifier_;

    // A connection that does not complete the F1 Setup in time is closed, so that it does not hold a DU connection
    // slot.
    f1_setup_timer = parent.timers.create_unique_timer(parent.cu_cp_exec);
    f1_setup_timer.set(parent.f1_setup_timeout, [this]() {
      if (connected() and parent.dus.get_du_processor(du_idx).get_context() == nullptr) {
        parent.logger.warning("Closing TNL connection to DU {}. Cause: No F1 Setup completed within {}ms",
                              du_idx,
                              parent.f1_setup_timeout.count());
        // Abort the connection, so that the slot is freed even if the DU does not agree to close it.
        tx_notifier->abort_connection();
        disconnect();
      }
    });
    f1_setup_timer.run();
  }

  /// Determines whether a DU repository has been created for this connection.
  bool connected() const { return msg_handler != nullptr; }

  /// Deletes the associated DU repository, if it exists.
  void disconnect()
  {
    // Release the F1 Setup timer while the CU-CP and its timers are still running: the context itself may only be
    // destroyed later, from the F1-C GW. A timer may release itself from its own callback.
    f1_setup_timer.reset();

    if (!connected()) {
      // DU was never allocated or was already removed.
      return;
    }

    // Notify DU that the connection is closed.
    parent.handle_f1c_gw_connection_closed(du_idx);

    du_idx      = cu_cp_du_index_t::invalid;
    msg_handler = nullptr;
    tx_notifier = nullptr;
  }

  /// Handle F1AP message coming from the DU.
  void handle_message(const f1ap_message& msg)
  {
    if (!connected()) {
      parent.logger.warning("Discarding DU F1AP message. Cause: DU connection has been closed.");
      return;
    }

    // Forward message.
    msg_handler->handle_message(msg);
  }

private:
  du_connection_manager& parent;
  cu_cp_du_index_t       du_idx      = cu_cp_du_index_t::invalid;
  f1ap_message_handler*  msg_handler = nullptr;
  f1ap_message_notifier* tx_notifier = nullptr;
  unique_timer           f1_setup_timer;
};

/// Notifier used to forward Rx F1AP messages from the F1-C GW to CU-CP in a thread safe manner.
class du_connection_manager::f1_gw_to_cu_cp_pdu_adapter final : public f1ap_message_notifier
{
public:
  f1_gw_to_cu_cp_pdu_adapter(du_connection_manager& parent_, std::shared_ptr<shared_du_connection_context> ctxt_) :
    parent(parent_), ctxt(std::move(ctxt_))
  {
    // Increment number of DU connections.
    parent.du_count.fetch_add(1, std::memory_order_release);
  }

  ~f1_gw_to_cu_cp_pdu_adapter() override
  {
    // Decrement the number of active DU connections.
    parent.du_count.fetch_sub(1, std::memory_order_release);

    // Defer destruction of context to CU-CP execution context.
    // Note: We make a copy of the shared_ptr of the context to extend its lifetime to when the defer callback actually
    // gets executed.
    // Note: We don't use move because the defer may fail.
    while (!parent.cu_cp_exec.defer([ctxt_cpy = ctxt]() { ctxt_cpy->disconnect(); })) {
      parent.logger.error("Failed to schedule DU removal task. Retrying...");
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }

  void on_new_message(const f1ap_message& msg) override
  {
    // Dispatch the F1AP Rx message handling to the CU-CP executor.
    // Note: The F1-C GW may destroy this adapter before the task runs, so the task holds the context itself.
    while (!parent.cu_cp_exec.execute([ctxt_cpy = ctxt, msg]() { ctxt_cpy->handle_message(msg); })) {
      parent.logger.error("Failed to dispatch F1AP message to CU-CP. Retrying...");
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }

private:
  du_connection_manager&                        parent;
  std::shared_ptr<shared_du_connection_context> ctxt;
};

du_connection_manager::du_connection_manager(const du_connection_manager_config&       cfg,
                                             const du_connection_manager_dependencies& dependencies) :
  max_nof_dus(cfg.max_nof_dus),
  f1_setup_timeout(cfg.f1_setup_timeout),
  dus(dependencies.dus),
  cu_cp_exec(dependencies.cu_cp_exec),
  timers(dependencies.timers),
  common_task_sched(dependencies.common_task_sched),
  logger(dependencies.logger)
{
}

std::unique_ptr<f1ap_message_notifier>
du_connection_manager::handle_new_du_connection(std::unique_ptr<f1ap_message_notifier> f1ap_tx_pdu_notifier)
{
  // Note: This function may be called from a different execution context than the CU-CP.

  if (stopped.load(std::memory_order_acquire)) {
    // CU-CP is in the process of being stopped.
    return nullptr;
  }

  // Verify that there is space for new DU connection.
  if (du_count.load(std::memory_order_acquire) >= max_nof_dus) {
    logger.warning("Rejecting new DU connection. Cause: Maximum number of DUs connected ({})", max_nof_dus);
    fmt::print("DU connection failed. Cause: Maximum number of DUs connected ({}). To increase the number of allowed "
               "DUs change the \"--max_nof_dus\" in the CU-CP configuration\n",
               max_nof_dus);
    return nullptr;
  }

  // We create a "detached" notifier, that has no associated DU processor yet.
  auto shared_ctxt     = std::make_shared<shared_du_connection_context>(*this);
  auto rx_pdu_notifier = std::make_unique<f1_gw_to_cu_cp_pdu_adapter>(*this, shared_ctxt);

  // We dispatch the task to allocate a DU processor and "attach" it to the notifier.
  while (!cu_cp_exec.execute([this, shared_ctxt, sender_notifier = std::move(f1ap_tx_pdu_notifier)]() mutable {
    // Create a new DU processor, which takes ownership of the Tx notifier.
    f1ap_message_notifier& tx_notifier = *sender_notifier;
    cu_cp_du_index_t       du_index    = dus.add_du(std::move(sender_notifier));
    if (du_index == cu_cp_du_index_t::invalid) {
      logger.warning("Rejecting new DU connection. Cause: Failed to create a new DU");
      return;
    }

    // Register the allocated DU processor index in the DU connection context.
    shared_ctxt->connect_du(du_index, tx_notifier);

    if (!du_connections.insert(std::make_pair(du_index, std::move(shared_ctxt))).second) {
      logger.error("Failed to store new DU connection {}", du_index);
      return;
    }

    logger.info("Added TNL connection to DU {}", du_index);
  })) {
    logger.debug("Failed to dispatch CU-CP DU connection task. Retrying...");
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }

  return rx_pdu_notifier;
}

void du_connection_manager::handle_f1c_gw_connection_closed(cu_cp_du_index_t du_idx)
{
  // Note: Called from within CU-CP execution context.

  common_task_sched.schedule(launch_async([this, du_idx](coro_context<async_task<void>>& ctx) {
    CORO_BEGIN(ctx);
    if (du_connections.find(du_idx) == du_connections.end()) {
      // DU was already removed.
      CORO_EARLY_RETURN();
    }

    // Await for clean removal of the DU from the DU repository.
    CORO_AWAIT(dus.remove_du(du_idx));

    // Mark the connection as closed.
    du_connections.erase(du_idx);

    // Flag that all DUs got removed.
    if (stopped && du_connections.empty()) {
      std::unique_lock<std::mutex> lock(stop_mutex);
      stop_completed = true;
      stop_cvar.notify_one();
    }

    CORO_RETURN();
  }));
}

void du_connection_manager::stop()
{
  // Note: Called from outside of the CU-CP execution context.
  stop_completed = false;
  stopped        = true;

  while (!cu_cp_exec.execute([this]() mutable {
    if (du_connections.empty()) {
      // No DUs connected. Notify completion.
      std::unique_lock<std::mutex> lock(stop_mutex);
      stop_completed = true;
      stop_cvar.notify_one();
      return;
    }

    // For each created DU connection context, launch the deletion routine.
    std::vector<cu_cp_du_index_t> du_idxs;
    du_idxs.reserve(du_connections.size());
    for (const auto& [du_idx, ctxt] : du_connections) {
      du_idxs.push_back(du_idx);
    }
    for (cu_cp_du_index_t du_idx : du_idxs) {
      // Disconnect DU notifier.
      du_connections[du_idx]->disconnect();
    }
  })) {
    logger.debug("Failed to dispatch CU-CP DU disconnection task. Retrying...");
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }

  // Wait for DU stop to complete.
  {
    std::unique_lock<std::mutex> lock(stop_mutex);
    stop_cvar.wait(lock, [this] { return stop_completed; });
  }
}

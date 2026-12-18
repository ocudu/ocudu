// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "cu_up_ue_logger.h"
#include "ngu_session_manager.h"
#include "pdu_session_manager.h"
#include "pdu_session_manager_impl.h"
#include "xnu_session_manager.h"
#include "ocudu/cu_up/cu_up_types.h"
#include "ocudu/e1ap/cu_up/e1ap_cu_up.h"
#include "ocudu/f1u/cu_up/f1u_gateway.h"
#include "ocudu/gtpu/gtpu_teid_pool.h"
#include "ocudu/support/async/execute_on_blocking.h"
#include "ocudu/support/async/fifo_async_task_scheduler.h"
#include <map>
#include <utility>

namespace ocudu::ocuup {

constexpr uint16_t UE_TASK_QUEUE_SIZE = 1024;

enum class bearer_context_state_t { suspended, active };

/// \brief UE context setup configuration
struct ue_context_cfg {
  security::sec_as_config                      security_info;
  activity_notification_level_t                activity_level;
  std::optional<std::chrono::seconds>          ue_inactivity_timeout;
  std::map<five_qi_t, ocuup::cu_up_qos_config> qos;
  uint64_t                                     ue_dl_aggregate_maximum_bit_rate;
  cu_up_test_mode_config                       test_mode_config;
};

struct ue_context_dependencies {
  e1ap_interface&                     e1ap;
  std::unique_ptr<ue_executor_mapper> ue_exec_mapper;
  fifo_async_task_scheduler&          task_sched;
  timer_factory                       ue_dl_timer_factory;
  timer_factory                       ue_ctrl_timer_factory;
  timer_manager&                      timers;
  f1u_cu_up_gateway&                  f1u_gw;
  ngu_session_manager&                ngu_session_mngr;
  cu_up_manager_pdcp_interface&       cu_up_mngr_pdcp_if;
  gtpu_teid_pool&                     ngu_teid_allocator;
  gtpu_teid_pool&                     xnu_teid_allocator;
  xnu_session_manager*                xnu_session_mngr;
  gtpu_teid_pool&                     f1u_teid_allocator;
  drb_limiter&                        drb_limit;
  gtpu_demux_ctrl&                    ngu_gtpu_rx_demux;
  gtpu_demux_ctrl&                    xnu_gtpu_rx_demux;
  dlt_pcap&                           ngu_gtpu_pcap;
  dlt_pcap&                           xnu_gtpu_pcap;
};

/// \brief Context for a UE within the CU-UP with storage for all active PDU sessions.
class ue_context : public pdu_session_manager_ctrl
{
public:
  ue_context(cu_up_ue_index_t              index_,
             ue_context_cfg                cfg_,
             const ngu_interface_config&   ngu_config_,
             const cu_up_test_mode_config& test_mode_config_,
             ue_context_dependencies       dependencies) :
    task_sched(dependencies.task_sched),
    ue_exec_mapper(std::move(dependencies.ue_exec_mapper)),
    index(index_),
    cfg(std::move(cfg_)),
    logger("CU-UP", {index_}),
    e1ap(dependencies.e1ap),
    pdu_session_manager(index,
                        cfg.qos,
                        cfg.security_info,
                        ngu_config_,
                        test_mode_config_,
                        cfg.ue_dl_aggregate_maximum_bit_rate,
                        {
                            logger,
                            ue_inactivity_timer,
                            dependencies.ue_dl_timer_factory,
                            dependencies.ue_ctrl_timer_factory,
                            dependencies.e1ap,
                            dependencies.f1u_gw,
                            dependencies.ngu_session_mngr,
                            dependencies.cu_up_mngr_pdcp_if,
                            dependencies.ngu_teid_allocator,
                            dependencies.xnu_teid_allocator,
                            dependencies.xnu_session_mngr,
                            dependencies.f1u_teid_allocator,
                            dependencies.drb_limit,
                            dependencies.ngu_gtpu_rx_demux,
                            dependencies.xnu_gtpu_rx_demux,
                            ue_exec_mapper->dl_pdu_executor(),
                            ue_exec_mapper->ul_pdu_executor(),
                            ue_exec_mapper->ctrl_executor(),
                            ue_exec_mapper->crypto_executor(),
                            dependencies.ngu_gtpu_pcap,
                            dependencies.xnu_gtpu_pcap,
                        }),
    timers(dependencies.timers),
    ue_dl_timer_factory(dependencies.ue_dl_timer_factory),
    ue_ctrl_timer_factory(dependencies.ue_ctrl_timer_factory)
  {
    if (cfg.activity_level == activity_notification_level_t::ue) {
      if (not cfg.ue_inactivity_timeout.has_value()) {
        report_error(
            "Failed to create UE context. Activity notification level is UE, but no UE inactivity timer configured\n");
      }
      ue_inactivity_timer = ue_ctrl_timer_factory.create_timer();
      ue_inactivity_timer.set(*cfg.ue_inactivity_timeout, [this]() { on_ue_inactivity_timer_expired(); });
      ue_inactivity_timer.run();
    }
  }
  ~ue_context() override = default;

  /// Stop UE executors. This routine will switch between executors as required
  /// to stop/wait on events as required. At the end, it will return to the provided control executor.
  async_task<void> stop(task_executor& ctrl_executor)
  {
    return launch_async([this, &ctrl_executor](coro_context<async_task<void>>& ctx) mutable {
      CORO_BEGIN(ctx);

      // Switch to UE control executor. Disconnect DRBS.
      // Stop UE wide timers.
      CORO_AWAIT(execute_on_blocking(ue_exec_mapper->ctrl_executor(), timers));
      pdu_session_manager.disconnect_all_pdu_sessions();
      ue_inactivity_timer.stop();

      // Switch to UE UL executor. Flush pending UL tasks and
      // await pending UL crypto tasks.
      CORO_AWAIT(execute_on_blocking(ue_exec_mapper->ul_pdu_executor(), timers));
      CORO_AWAIT(pdu_session_manager.await_crypto_rx_all_pdu_sessions());

      // Switch to UE DL executor. Await pending DL crypto tasks.
      CORO_AWAIT(execute_on_blocking(ue_exec_mapper->dl_pdu_executor(), timers));
      CORO_AWAIT(pdu_session_manager.await_crypto_tx_all_pdu_sessions());

      // Return to UE control executor.
      CORO_AWAIT(execute_on_blocking(ue_exec_mapper->ctrl_executor(), timers));

      // Continuation in the original executor.
      CORO_AWAIT(execute_on_blocking(ctrl_executor, timers));

      CORO_RETURN();
    });
  }

  /// Stop the bearers that a Bearer Context Modification Request removes and wait for the tasks still pending for
  /// them in the UE executors, so that they can be safely destroyed afterwards. Like \ref stop, this routine switches
  /// between executors as required. It has to be called from, and returns to, the UE control executor.
  async_task<void> stop_bearers_to_remove(const std::vector<ocudu::pdu_session_id_t>&              pdu_sessions_to_rem,
                                          const std::map<pdu_session_id_t, std::vector<drb_id_t>>& drbs_to_rem)
  {
    return launch_async([this, &pdu_sessions_to_rem, &drbs_to_rem](coro_context<async_task<void>>& ctx) mutable {
      CORO_BEGIN(ctx);

      // Stop the bearers to be removed. Nothing to wait for if there are none.
      pdu_session_manager.disconnect_pdu_sessions(pdu_sessions_to_rem);
      pdu_session_manager.disconnect_drbs(drbs_to_rem);

      //// Switch to UE UL executor. Flush pending UL tasks and await pending UL crypto tasks of the stopped bearers.
      CORO_AWAIT(execute_on_blocking(ue_exec_mapper->ul_pdu_executor(), timers));
      CORO_AWAIT(pdu_session_manager.await_crypto_rx_pdu_sessions(pdu_sessions_to_rem));
      CORO_AWAIT(pdu_session_manager.await_crypto_rx_drbs(drbs_to_rem));
      //// Switch to UE DL executor. Flush pending DL tasks and await pending DL crypto tasks of the stopped bearers.
      CORO_AWAIT(execute_on_blocking(ue_exec_mapper->dl_pdu_executor(), timers));
      CORO_AWAIT(pdu_session_manager.await_crypto_tx_pdu_sessions(pdu_sessions_to_rem));
      CORO_AWAIT(pdu_session_manager.await_crypto_tx_drbs(drbs_to_rem));

      // Return to UE control executor.
      CORO_AWAIT(execute_on_blocking(ue_exec_mapper->ctrl_executor(), timers));

      CORO_RETURN();
    });
  }

  // security management
  void set_security_config(const security::sec_as_config& security_info)
  {
    cfg.security_info = security_info;
    pdu_session_manager.update_security_config(security_info);
  }

  void notify_pdcp_pdu_processing_stopped() { pdu_session_manager.notify_pdcp_pdu_processing_stopped(); }
  void restart_pdcp_pdu_processing() { pdu_session_manager.restart_pdcp_pdu_processing(); }

  void begin_pdcp_buffering() { pdu_session_manager.begin_pdcp_buffering(); }
  void end_pdcp_buffering() { pdu_session_manager.end_pdcp_buffering(); }

  async_task<void> await_rx_crypto_tasks() { return pdu_session_manager.await_crypto_rx_all_pdu_sessions(); }
  async_task<void> await_tx_crypto_tasks() { return pdu_session_manager.await_crypto_tx_all_pdu_sessions(); }

  // pdu_session_manager_ctrl
  pdu_session_setup_result setup_pdu_session(const e1ap_pdu_session_res_to_setup_item& session,
                                             bool direct_forwarding_path_available) override
  {
    return pdu_session_manager.setup_pdu_session(session, direct_forwarding_path_available);
  }
  pdu_session_modification_result modify_pdu_session(const e1ap_pdu_session_res_to_modify_item& session,
                                                     bool new_ul_tnl_info_required) override
  {
    return pdu_session_manager.modify_pdu_session(session, new_ul_tnl_info_required);
  }
  void remove_pdu_session(pdu_session_id_t pdu_session_id) override
  {
    pdu_session_manager.remove_pdu_session(pdu_session_id);
  }
  size_t get_nof_pdu_sessions() override { return pdu_session_manager.get_nof_pdu_sessions(); }

  pdu_session_state_t get_pdu_session_state() override { return pdu_session_manager.get_pdu_session_state(); }

  [[nodiscard]] cu_up_ue_index_t get_index() const { return index; }

  [[nodiscard]] const cu_up_ue_logger& get_logger() const { return logger; }

  fifo_async_task_scheduler& task_sched;

  std::unique_ptr<ue_executor_mapper> ue_exec_mapper;

  bool is_suspended() const { return st == bearer_context_state_t::suspended; }

  bool resume_pending() const { return resume_requested; }

  /// \brief Checks whether the removal of this UE context is pending to avoid duplication.
  bool remove_pending() const { return remove_requested; }

  void suspend()
  {
    ocudu_assert(st != bearer_context_state_t::suspended, "Trying to suspend already suspended bearer context");
    st = bearer_context_state_t::suspended;
    pdu_session_manager.suspend();
    ue_inactivity_timer.stop();
  }

  void resume()
  {
    ocudu_assert(st != bearer_context_state_t::active, "Trying to activate an already active bearer context");
    st = bearer_context_state_t::active;
    pdu_session_manager.resume();
    resume_requested = false;
    if (ue_inactivity_timer.is_valid()) {
      ue_inactivity_timer.run();
    }
  }

  /// \brief Flags the removal of this UE context as pending to avoid duplication.
  void request_removal() { remove_requested = true; }

  cu_up_e1_index_t get_e1_index() { return e1ap.get_e1_index(); }

private:
  cu_up_ue_index_t index;
  ue_context_cfg   cfg;
  cu_up_ue_logger  logger;

  e1ap_interface&          e1ap;
  pdu_session_manager_impl pdu_session_manager;

  timer_manager& timers;
  timer_factory  ue_dl_timer_factory;
  timer_factory  ue_ctrl_timer_factory;

  // Inactivity related variables.
  unique_timer           ue_inactivity_timer;
  bearer_context_state_t st{bearer_context_state_t::active};
  bool                   resume_requested{false};
  bool                   remove_requested{false};

  /// Handle expired UE inactivity timer. This function is called from a timer that is run in UE executor,
  /// therefore it handovers the handling to control executor.
  void on_ue_inactivity_timer_expired()
  {
    // [Implementation-defined] Repeat the notification while the UE stays inactive.
    ue_inactivity_timer.run();

    if (!ue_exec_mapper->ctrl_executor().execute([this]() mutable {
          if (is_suspended()) {
            return;
          }
          e1ap_bearer_context_inactivity_notification msg = {};
          msg.ue_index                                    = index;
          e1ap.handle_bearer_context_inactivity_notification(msg);
        })) {
      logger.log_warning("Could not handle expired UE inactivity handler, queue is full. ue={}", index);
    }
  }
};

} // namespace ocudu::ocuup

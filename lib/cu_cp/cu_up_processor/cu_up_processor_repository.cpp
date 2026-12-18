// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "cu_up_processor_repository.h"
#include "../ue_manager/ue_manager_impl.h"
#include "cu_up_processor_factory.h"

using namespace ocudu;
using namespace ocucp;

cu_up_processor_repository::cu_up_processor_repository(const cu_up_repository_config&       cfg_,
                                                       const cu_up_repository_dependencies& dependencies) :
  cfg(cfg_),
  cu_cp_executor(dependencies.cu_cp_executor),
  timers(dependencies.timers),
  e1ap_ev_notifier(dependencies.e1ap_ev_notifier),
  common_task_sched(dependencies.common_task_sched),
  ue_mng(dependencies.ue_mng),
  logger(dependencies.logger)
{
}

cu_cp_cu_up_index_t cu_up_processor_repository::add_cu_up(std::unique_ptr<e1ap_message_notifier> e1ap_tx_pdu_notifier)
{
  cu_cp_cu_up_index_t cu_up_index = allocate_cu_up_index();
  if (cu_up_index == cu_cp_cu_up_index_t::invalid) {
    logger.warning("CU-UP connection failed. Cause: Maximum number of CU-UPs connected ({})", cfg.max_nof_cu_ups);
    fmt::print(
        "CU-UP connection failed. Cause: Maximum number of CU-UPs connected ({}). To increase the number of allowed "
        "CU-UPs change the \"--max_nof_cu_ups\" in the CU-CP configuration\n",
        cfg.max_nof_cu_ups);
    return cu_cp_cu_up_index_t::invalid;
  }

  // Create CU-UP object.
  auto it = cu_up_db.insert(std::make_pair(cu_up_index, cu_up_context{}));
  ocudu_assert(it.second, "Unable to insert CU-UP in map");
  cu_up_context& cu_up_ctxt       = it.first->second;
  cu_up_ctxt.e1ap_tx_pdu_notifier = std::move(e1ap_tx_pdu_notifier);

  // TODO: use real config
  auto cu_up_cfg = cu_up_processor_config{
      .name = "ocucp", .cu_up_index = cu_up_index, .e1ap = cfg.e1ap, .max_nof_ues = cfg.max_nof_ues};
  auto                             cu_up_deps = cu_up_processor_dependencies{.cu_cp_executor = cu_cp_executor,
                                                                             .timers         = timers,
                                                                             .e1ap_notifier = *cu_up_ctxt.e1ap_tx_pdu_notifier,
                                                                             .cu_cp_notifier    = e1ap_ev_notifier,
                                                                             .common_task_sched = common_task_sched};
  std::unique_ptr<cu_up_processor> cu_up      = create_cu_up_processor(cu_up_cfg, cu_up_deps);

  ocudu_assert(cu_up, "Failed to create CU-UP processor");
  cu_up_ctxt.processor = std::move(cu_up);

  return cu_up_index;
}

cu_cp_cu_up_index_t cu_up_processor_repository::allocate_cu_up_index()
{
  for (unsigned cu_up_index_int = cu_cp_cu_up_index_to_uint(cu_cp_cu_up_index_t::min), e = cfg.max_nof_cu_ups;
       cu_up_index_int != e;
       ++cu_up_index_int) {
    cu_cp_cu_up_index_t cu_up_index = uint_to_cu_cp_cu_up_index(cu_up_index_int);
    if (cu_up_db.find(cu_up_index) == cu_up_db.end()) {
      return cu_up_index;
    }
  }
  return cu_cp_cu_up_index_t::invalid;
}

async_task<void> cu_up_processor_repository::remove_cu_up(cu_cp_cu_up_index_t cu_up_index)
{
  ocudu_assert(cu_up_index != cu_cp_cu_up_index_t::invalid, "Invalid cu_up_index={}", cu_up_index);
  logger.debug("Removing CU-UP {}...", cu_up_index);

  return launch_async([this, cu_up_index](coro_context<async_task<void>>& ctx) {
    CORO_BEGIN(ctx);

    // Remove CU-UP.
    if (cu_up_db.find(cu_up_index) == cu_up_db.end()) {
      logger.debug("Remove CU-UP called for non-existent cu_up_index={}", cu_up_index);
      CORO_EARLY_RETURN();
    }

    // Stop CU-UP activity, eliminating pending transactions for the CU-UP and respective UEs.
    CORO_AWAIT(cu_up_db.find(cu_up_index)->second.processor->get_e1ap_handler().stop());

    // Remove CU-UP.
    cu_up_db.erase(cu_up_index);
    logger.info("Removed CU-UP {}", cu_up_index);

    // The stop above released the UEs that had a bearer context at the CU-UP. The other UEs, e.g. those whose PDU
    // sessions were all released, are left without CU-UP, so that their next PDU session setup selects a CU-UP.
    for (cu_cp_ue* ue : ue_mng.find_ues(cu_up_index)) {
      ue->set_cu_up_index(cu_cp_cu_up_index_t::invalid);
    }

    CORO_RETURN();
  });
}

cu_up_processor_e1ap_interface& cu_up_processor_repository::get_cu_up(cu_cp_cu_up_index_t cu_up_index)
{
  ocudu_assert(cu_up_index != cu_cp_cu_up_index_t::invalid, "Invalid cu_up_index={}", cu_up_index);
  ocudu_assert(cu_up_db.find(cu_up_index) != cu_up_db.end(), "CU-UP not found cu_up_index={}", cu_up_index);
  return *cu_up_db.at(cu_up_index).processor;
}

cu_up_processor* cu_up_processor_repository::find_cu_up_processor(cu_cp_cu_up_index_t cu_up_index)
{
  if (cu_up_index == cu_cp_cu_up_index_t::invalid or cu_up_db.find(cu_up_index) == cu_up_db.end()) {
    return nullptr;
  }
  return cu_up_db.at(cu_up_index).processor.get();
}

cu_cp_cu_up_index_t cu_up_processor_repository::select_cu_up()
{
  if (cu_up_db.empty()) {
    return cu_cp_cu_up_index_t::invalid;
  }

  // Equally distribute UEs among available CU-UPs. A peer only serves UEs once it completed the E1 Setup, which is
  // when the CU-CP learns its identity (TS 38.463 section 8.2.3).
  unsigned            min_nof_ues    = 0;
  cu_cp_cu_up_index_t selected_cu_up = cu_cp_cu_up_index_t::invalid;
  for (const auto& [cu_up_idx, cu_up] : cu_up_db) {
    if (not cu_up.processor->get_context().e1_setup_completed) {
      continue;
    }
    if (cu_up.processor->get_e1ap_statistics_handler().get_nof_ues() < min_nof_ues ||
        selected_cu_up == cu_cp_cu_up_index_t::invalid) {
      min_nof_ues    = cu_up.processor->get_e1ap_statistics_handler().get_nof_ues();
      selected_cu_up = cu_up_idx;
    }
  }

  return selected_cu_up;
}

size_t cu_up_processor_repository::get_nof_e1ap_ues() const
{
  size_t nof_ues = 0;
  for (const auto& cu_up : cu_up_db) {
    nof_ues += cu_up.second.processor->get_e1ap_statistics_handler().get_nof_ues();
  }
  return nof_ues;
}

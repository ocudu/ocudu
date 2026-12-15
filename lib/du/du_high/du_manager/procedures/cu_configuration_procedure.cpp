// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "cu_configuration_procedure.h"
#include "../du_cell_manager.h"
#include "../du_ue/du_ue_manager.h"
#include "../metrics/du_metrics_aggregator_impl.h"
#include "du_cell_stop_procedure.h"
#include "du_ue_reset_procedure.h"
#include "ocudu/adt/format.h"
#include "ocudu/support/async/async_no_op_task.h"
#include "ocudu/support/async/async_timer.h"

using namespace ocudu;
using namespace odu;

cu_configuration_procedure::cu_configuration_procedure(const gnbcu_config_update_request&  request_,
                                                       du_cell_manager&                    cell_mng_,
                                                       du_ue_manager&                      ue_mng_,
                                                       const du_manager_params&            du_params_,
                                                       du_manager_metrics_aggregator_impl& metrics_) :
  request(request_), cell_mng(cell_mng_), ue_mng(ue_mng_), du_params(du_params_), metrics(metrics_)
{
}

void cu_configuration_procedure::operator()(coro_context<async_task<gnbcu_config_update_response>>& ctx)
{
  CORO_BEGIN(ctx);

  // Bar/unbar cells (TS 38.473 Cells to be Barred List). Applied before any deactivation, so that a bar and a
  // deactivation carried in the same message bar the cell first.
  for (list_index = 0; list_index != request.cells_to_bar.size(); ++list_index) {
    CORO_AWAIT(bar_cell(request.cells_to_bar[list_index]));
  }

  // Deactivate cells.
  for (list_index = 0; list_index != request.cells_to_deactivate.size(); ++list_index) {
    CORO_AWAIT(stop_cell(request.cells_to_deactivate[list_index]));
  }

  // Activate cells.
  for (list_index = 0; list_index != request.cells_to_activate.size(); ++list_index) {
    // A cell that is already active keeps running. The CU-CP lists an active cell to make more of its PLMNs
    // available again (e.g. after an AMF of a MOCN cell reconnects), and the DU broadcasts all the PLMNs of an
    // active cell anyway.
    if (is_cell_active(request.cells_to_activate[list_index].cgi)) {
      continue;
    }
    CORO_AWAIT_VALUE(bool success, start_cell(request.cells_to_activate[list_index].cgi));
    if (not success) {
      // Failed to start cell.
      resp.cells_failed_to_activate.push_back(request.cells_to_activate[list_index].cgi);
    }

    // Add cell to metrics.
    metrics.handle_cell_start(cell_mng.get_cell_index(request.cells_to_activate[list_index].cgi));
  }

  CORO_RETURN(resp);
}

bool cu_configuration_procedure::is_cell_active(const nr_cell_global_id_t& cgi) const
{
  const du_cell_index_t cell_index = cell_mng.get_cell_index(cgi);
  return cell_index != INVALID_DU_CELL_INDEX and cell_mng.has_cell(cell_index) and cell_mng.is_cell_active(cell_index);
}

async_task<bool> cu_configuration_procedure::start_cell(const nr_cell_global_id_t& cgi)
{
  const du_cell_index_t cell_index = cell_mng.get_cell_index(cgi);
  if (cell_index == INVALID_DU_CELL_INDEX) {
    return launch_no_op_task(false);
  }
  return cell_mng.start(cell_index);
}

async_task<void> cu_configuration_procedure::stop_cell(const nr_cell_global_id_t& cgi)
{
  const du_cell_index_t cell_index = cell_mng.get_cell_index(cgi);
  if (cell_index == INVALID_DU_CELL_INDEX) {
    return launch_no_op_task();
  }

  return launch_async<du_cell_stop_procedure>(
      ue_mng, cell_mng, du_params, cell_index, du_cell_stop_procedure::ue_removal_mode::trigger_f1_ue_release_request);
}

async_task<void> cu_configuration_procedure::bar_cell(const f1ap_cell_to_bar& cell)
{
  const du_cell_index_t cell_index = cell_mng.get_cell_index(cell.cgi);
  if (cell_index == INVALID_DU_CELL_INDEX) {
    return launch_no_op_task();
  }
  return cell_mng.set_cell_barred(cell_index, cell.barred);
}

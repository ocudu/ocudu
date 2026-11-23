// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "du_manager_procedure_test_helpers.h"
#include "lib/du/du_high/du_manager/procedures/du_ue_positioning_info_procedure.h"
#include "ocudu/du/du_cell_config_helpers.h"
#include "ocudu/du/du_update_config_helpers.h"
#include "ocudu/support/async/async_test_utils.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace odu;

namespace {

class du_ue_positioning_info_procedure_test : public du_manager_proc_tester, public ::testing::Test
{
protected:
  du_ue_positioning_info_procedure_test() : du_manager_proc_tester(make_cells()) {}

  static std::vector<du_cell_config> make_cells()
  {
    std::vector<du_cell_config> cells = {config_helpers::make_default_du_cell_config()};
    cells[0].ran.init_bwp.srs_cfg.reset();
    return cells;
  }

  du_positioning_info_response run_procedure(du_ue_index_t ue_index)
  {
    async_task<du_positioning_info_response> t = launch_async<du_ue_positioning_info_procedure>(
        du_positioning_info_request{.ue_index = ue_index}, cell_mng, static_cast<du_ue_manager_repository&>(ue_mng));
    lazy_task_launcher<du_positioning_info_response> launcher{t};
    ocudu_assert(launcher.ready(), "The positioning information procedure should have completed by now");
    return t.get();
  }
};

} // namespace

TEST_F(du_ue_positioning_info_procedure_test, when_cell_has_no_srs_then_response_has_no_srs_carrier)
{
  const du_ue_index_t ue_index = to_du_ue_index(0);
  create_ue(ue_index);

  ASSERT_TRUE(run_procedure(ue_index).srs_carriers.empty());
}

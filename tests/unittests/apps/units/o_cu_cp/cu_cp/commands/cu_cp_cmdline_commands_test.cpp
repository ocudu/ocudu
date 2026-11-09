// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "apps/units/o_cu_cp/cu_cp/cu_cp_cmdline_commands.h"
#include <gtest/gtest.h>

using namespace ocudu;

namespace {

/// Fake cu_cp_command_handler that records the UE release triggers. Other accessors abort if called.
class fake_cu_cp_command_handler : public ocucp::cu_cp_command_handler, public ocucp::cu_cp_ue_release_command_handler
{
public:
  struct release_args {
    pci_t                                             serving_pci;
    rnti_t                                            rnti;
    std::optional<ocucp::cu_cp_release_redirect_info> redirect_info;
  };
  std::optional<release_args> last_release;

  void trigger_release(pci_t                                             source_pci,
                       rnti_t                                            rnti,
                       std::optional<ocucp::cu_cp_release_redirect_info> redirect_info) override
  {
    last_release = release_args{source_pci, rnti, redirect_info};
  }

  ocucp::cu_cp_ue_release_command_handler& get_ue_release_command_handler() override { return *this; }
  ocucp::cu_cp_mobility_command_handler&   get_mobility_command_handler() override { std::abort(); }
  ocucp::cu_cp_ntn_meas_update_handler&    get_ntn_meas_update_handler() override { std::abort(); }
  ocucp::cu_cp_cell_command_handler&       get_cell_command_handler() override { std::abort(); }
  ocucp::cu_cp_mobility_config_handler&    get_mobility_config_handler() override { std::abort(); }
};

class release_app_command_test : public ::testing::Test
{
protected:
  void execute(std::vector<std::string> args) { command.execute(args); }

  fake_cu_cp_command_handler cu_cp;
  release_app_command        command{cu_cp};
};

constexpr pci_t    serving_pci  = 1;
constexpr rnti_t   ue_rnti      = to_rnti(0x4601);
constexpr unsigned nr_arfcn     = 520000;
constexpr unsigned eutra_earfcn = 3350;

} // namespace

TEST_F(release_app_command_test, release_without_redirection_is_triggered)
{
  execute({"1", "4601"});

  ASSERT_TRUE(cu_cp.last_release.has_value());
  EXPECT_EQ(cu_cp.last_release->serving_pci, serving_pci);
  EXPECT_EQ(cu_cp.last_release->rnti, ue_rnti);
  EXPECT_FALSE(cu_cp.last_release->redirect_info.has_value());
}

TEST_F(release_app_command_test, nr_redirection_is_triggered_with_the_given_arfcn_and_scs)
{
  execute({"1", "4601", "nr", std::to_string(nr_arfcn), "scs", "30"});

  ASSERT_TRUE(cu_cp.last_release.has_value());
  ASSERT_TRUE(cu_cp.last_release->redirect_info.has_value());
  const auto* nr_info =
      std::get_if<ocucp::cu_cp_release_redirect_nr_info>(&cu_cp.last_release->redirect_info->redirected_carrier_info);
  ASSERT_NE(nr_info, nullptr);
  EXPECT_EQ(nr_info->arfcn, nr_arfcn);
  EXPECT_EQ(nr_info->ssb_scs, subcarrier_spacing::kHz30);
}

TEST_F(release_app_command_test, eutra_redirection_is_triggered_with_the_given_earfcn_and_core_network)
{
  execute({"1", "4601", "eutra", std::to_string(eutra_earfcn), "cn", "epc"});

  ASSERT_TRUE(cu_cp.last_release.has_value());
  ASSERT_TRUE(cu_cp.last_release->redirect_info.has_value());
  const auto* eutra_info = std::get_if<ocucp::cu_cp_release_redirect_eutra_info>(
      &cu_cp.last_release->redirect_info->redirected_carrier_info);
  ASSERT_NE(eutra_info, nullptr);
  EXPECT_EQ(eutra_info->eutra_freq, eutra_earfcn);
  EXPECT_EQ(eutra_info->cn_type, ocucp::cu_cp_eutra_cn_type::epc);
}

TEST_F(release_app_command_test, arfcn_without_rat_keyword_is_rejected)
{
  execute({"1", "4601", std::to_string(nr_arfcn)});

  EXPECT_FALSE(cu_cp.last_release.has_value());
}

TEST_F(release_app_command_test, arguments_after_the_redirection_are_rejected)
{
  execute({"1", "4601", "nr", std::to_string(nr_arfcn), "scs", "30", "garbage"});
  EXPECT_FALSE(cu_cp.last_release.has_value());

  execute({"1", "4601", "eutra", std::to_string(eutra_earfcn), "cn", "epc", "garbage"});
  EXPECT_FALSE(cu_cp.last_release.has_value());
}

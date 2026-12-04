// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "lib/cu_cp/routines/mobility/mobility_helpers.h"
#include "tests/ocudu_test_requirements.h"
#include "ocudu/asn1/rrc_nr/rrc_nr.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace ocucp;

namespace {

/// Packs a HandoverPreparationInformation whose AS-Config carries the given RRCReconfiguration.
byte_buffer pack_handover_preparation_information(const asn1::rrc_nr::rrc_recfg_s& source_recfg)
{
  byte_buffer   packed_recfg;
  asn1::bit_ref recfg_writer{packed_recfg};
  report_fatal_error_if_not(asn1::pack(recfg_writer, source_recfg) == asn1::OCUDUASN_SUCCESS,
                            "Invalid source configuration");

  asn1::rrc_nr::ho_prep_info_s info;
  auto&                        ies = info.crit_exts.set_c1().set_ho_prep_info();
  ies.source_cfg_present           = true;
  ies.source_cfg.rrc_recfg         = std::move(packed_recfg);

  byte_buffer   result;
  asn1::bit_ref writer{result};
  report_fatal_error_if_not(asn1::pack(writer, info) == asn1::OCUDUASN_SUCCESS, "Invalid handover preparation");
  return result;
}

/// Builds a source measConfig with two NR measurement objects, two report configs and two measurement ids.
asn1::rrc_nr::meas_cfg_s make_source_meas_config()
{
  asn1::rrc_nr::meas_cfg_s meas_cfg;

  // MO1 on the serving frequency without cells, MO2 on another frequency with the cells 7 and 8.
  using meas_obj_freq = std::pair<uint8_t, uint32_t>;
  for (const auto& [meas_obj_id, ssb_freq] : {meas_obj_freq{1, 632628}, meas_obj_freq{2, 633000}}) {
    meas_cfg.meas_obj_to_add_mod_list.push_back({});
    asn1::rrc_nr::meas_obj_to_add_mod_s& meas_obj = meas_cfg.meas_obj_to_add_mod_list.back();
    meas_obj.meas_obj_id                          = meas_obj_id;
    asn1::rrc_nr::meas_obj_nr_s& meas_obj_nr      = meas_obj.meas_obj.set_meas_obj_nr();
    meas_obj_nr.ssb_freq_present                  = true;
    meas_obj_nr.ssb_freq                          = ssb_freq;
  }
  for (uint16_t pci : {7, 8}) {
    asn1::rrc_nr::cells_to_add_mod_s cell;
    cell.pci = pci;
    meas_cfg.meas_obj_to_add_mod_list[1].meas_obj.meas_obj_nr().cells_to_add_mod_list.push_back(cell);
  }

  // RC1 and RC3.
  for (uint8_t report_cfg_id : {1, 3}) {
    meas_cfg.report_cfg_to_add_mod_list.push_back({});
    asn1::rrc_nr::report_cfg_to_add_mod_s& report_cfg = meas_cfg.report_cfg_to_add_mod_list.back();
    report_cfg.report_cfg_id                          = report_cfg_id;
    asn1::rrc_nr::periodical_report_cfg_s& periodical =
        report_cfg.report_cfg.set_report_cfg_nr().report_type.set_periodical();
    periodical.rs_type       = asn1::rrc_nr::nr_rs_type_opts::ssb;
    periodical.report_interv = asn1::rrc_nr::report_interv_opts::ms1024;
    periodical.report_amount = asn1::rrc_nr::periodical_report_cfg_s::report_amount_opts::r1;
  }

  // measId 1 = {MO1, RC1}, measId 2 = {MO2, RC3}.
  meas_cfg.meas_id_to_add_mod_list.push_back({});
  asn1::rrc_nr::meas_id_to_add_mod_s& meas_id1 = meas_cfg.meas_id_to_add_mod_list.back();
  meas_id1.meas_id                             = 1;
  meas_id1.meas_obj_id                         = 1;
  meas_id1.report_cfg_id                       = 1;
  meas_cfg.meas_id_to_add_mod_list.push_back({});
  asn1::rrc_nr::meas_id_to_add_mod_s& meas_id2 = meas_cfg.meas_id_to_add_mod_list.back();
  meas_id2.meas_id                             = 2;
  meas_id2.meas_obj_id                         = 2;
  meas_id2.report_cfg_id                       = 3;

  return meas_cfg;
}

ocudulog::basic_logger& test_logger()
{
  return ocudulog::fetch_basic_logger("CU-CP");
}

/// Packs a CHO candidate RRCReconfiguration, with a reconfigurationWithSync carrying the given T304 if any.
byte_buffer pack_cho_rrc_recfg(std::optional<asn1::rrc_nr::recfg_with_sync_s::t304_e_> t304)
{
  asn1::rrc_nr::cell_group_cfg_s cell_group_cfg;
  if (t304.has_value()) {
    cell_group_cfg.sp_cell_cfg_present                   = true;
    cell_group_cfg.sp_cell_cfg.recfg_with_sync_present   = true;
    cell_group_cfg.sp_cell_cfg.recfg_with_sync.new_ue_id = 0x4602;
    cell_group_cfg.sp_cell_cfg.recfg_with_sync.t304      = *t304;
  }
  byte_buffer   packed_cell_group;
  asn1::bit_ref cell_group_writer{packed_cell_group};
  report_fatal_error_if_not(asn1::pack(cell_group_writer, cell_group_cfg) == asn1::OCUDUASN_SUCCESS,
                            "Invalid cell group configuration");

  asn1::rrc_nr::rrc_recfg_s rrc_recfg;
  auto&                     ies      = rrc_recfg.crit_exts.set_rrc_recfg();
  ies.non_crit_ext_present           = true;
  ies.non_crit_ext.master_cell_group = std::move(packed_cell_group);

  byte_buffer   result;
  asn1::bit_ref writer{result};
  report_fatal_error_if_not(asn1::pack(writer, rrc_recfg) == asn1::OCUDUASN_SUCCESS, "Invalid RRCReconfiguration");
  return result;
}

} // namespace

TEST(mobility_helpers_test, when_cho_rrc_recfg_has_reconfiguration_with_sync_then_t304_is_decoded)
{
  const byte_buffer packed = pack_cho_rrc_recfg(asn1::rrc_nr::recfg_with_sync_s::t304_opts::ms2000);

  ASSERT_EQ(get_t304_from_cho_rrc_recfg(packed), std::chrono::milliseconds{2000});
}

TEST(mobility_helpers_test, when_cho_rrc_recfg_has_no_reconfiguration_with_sync_then_no_t304_is_decoded)
{
  ASSERT_FALSE(get_t304_from_cho_rrc_recfg(pack_cho_rrc_recfg(std::nullopt)).has_value());
  ASSERT_FALSE(get_t304_from_cho_rrc_recfg(byte_buffer{}).has_value());
}

TEST(mobility_helpers_test, when_as_config_contains_meas_config_then_it_is_decoded)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-MOB-3", "MVP-FUNC-MOB-4");

  asn1::rrc_nr::rrc_recfg_s source_recfg;
  auto&                     recfg_ies = source_recfg.crit_exts.set_rrc_recfg();
  recfg_ies.meas_cfg_present          = true;
  recfg_ies.meas_cfg                  = make_source_meas_config();

  std::optional<rrc_meas_cfg> meas_cfg =
      get_meas_config_from_as_config(pack_handover_preparation_information(source_recfg), test_logger());
  ASSERT_TRUE(meas_cfg.has_value());

  // Measurement objects with their SSB frequency and cells.
  ASSERT_EQ(meas_cfg->meas_obj_to_add_mod_list.size(), 2U);
  const rrc_meas_obj_to_add_mod& meas_obj1 = meas_cfg->meas_obj_to_add_mod_list[0];
  EXPECT_EQ(meas_obj1.meas_obj_id, uint_to_meas_obj_id(1));
  ASSERT_TRUE(meas_obj1.meas_obj_nr.has_value());
  EXPECT_EQ(meas_obj1.meas_obj_nr->ssb_freq, 632628U);
  EXPECT_TRUE(meas_obj1.meas_obj_nr->cells_to_add_mod_list.empty());
  const rrc_meas_obj_to_add_mod& meas_obj2 = meas_cfg->meas_obj_to_add_mod_list[1];
  EXPECT_EQ(meas_obj2.meas_obj_id, uint_to_meas_obj_id(2));
  ASSERT_TRUE(meas_obj2.meas_obj_nr.has_value());
  EXPECT_EQ(meas_obj2.meas_obj_nr->ssb_freq, 633000U);
  ASSERT_EQ(meas_obj2.meas_obj_nr->cells_to_add_mod_list.size(), 2U);
  EXPECT_EQ(meas_obj2.meas_obj_nr->cells_to_add_mod_list[0].pci, 7U);
  EXPECT_EQ(meas_obj2.meas_obj_nr->cells_to_add_mod_list[1].pci, 8U);

  // Report config ids.
  ASSERT_EQ(meas_cfg->report_cfg_to_add_mod_list.size(), 2U);
  EXPECT_EQ(meas_cfg->report_cfg_to_add_mod_list[0].report_cfg_id, uint_to_report_cfg_id(1));
  EXPECT_EQ(meas_cfg->report_cfg_to_add_mod_list[1].report_cfg_id, uint_to_report_cfg_id(3));

  // Measurement ids with their measurement object and report config.
  ASSERT_EQ(meas_cfg->meas_id_to_add_mod_list.size(), 2U);
  EXPECT_EQ(meas_cfg->meas_id_to_add_mod_list[0].meas_id, uint_to_meas_id(1));
  EXPECT_EQ(meas_cfg->meas_id_to_add_mod_list[0].meas_obj_id, uint_to_meas_obj_id(1));
  EXPECT_EQ(meas_cfg->meas_id_to_add_mod_list[0].report_cfg_id, uint_to_report_cfg_id(1));
  EXPECT_EQ(meas_cfg->meas_id_to_add_mod_list[1].meas_id, uint_to_meas_id(2));
  EXPECT_EQ(meas_cfg->meas_id_to_add_mod_list[1].meas_obj_id, uint_to_meas_obj_id(2));
  EXPECT_EQ(meas_cfg->meas_id_to_add_mod_list[1].report_cfg_id, uint_to_report_cfg_id(3));

  // Nothing is removed in a complete configuration.
  EXPECT_TRUE(meas_cfg->meas_obj_to_rem_list.empty());
  EXPECT_TRUE(meas_cfg->report_cfg_to_rem_list.empty());
  EXPECT_TRUE(meas_cfg->meas_id_to_rem_list.empty());
}

TEST(mobility_helpers_test, when_as_config_has_no_meas_config_then_no_meas_config_is_decoded)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-MOB-3", "MVP-FUNC-MOB-4");

  asn1::rrc_nr::rrc_recfg_s source_recfg;
  source_recfg.crit_exts.set_rrc_recfg();

  EXPECT_FALSE(
      get_meas_config_from_as_config(pack_handover_preparation_information(source_recfg), test_logger()).has_value());
}

TEST(mobility_helpers_test, when_handover_preparation_information_is_missing_then_no_meas_config_is_decoded)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-MOB-3", "MVP-FUNC-MOB-4");

  EXPECT_FALSE(get_meas_config_from_as_config(byte_buffer{}, test_logger()).has_value());
}

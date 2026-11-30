// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "../test_utils/config_generators.h"
#include "lib/scheduler/srs/srs_scheduler_impl.h"
#include "lib/scheduler/ue_context/ue_cell_repository.h"
#include "lib/scheduler/ue_context/ue_repository.h"
#include "tests/ocudu_test_requirements.h"
#include "tests/test_doubles/scheduler/cell_config_builder_profiles.h"
#include "tests/test_doubles/scheduler/scheduler_config_helper.h"
#include "tests/test_doubles/utils/test_rng.h"
#include "tests/unittests/scheduler/test_utils/scheduler_test_suite.h"
#include "ocudu/ran/slot_pdu_capacity_constants.h"
#include "ocudu/ran/srs/srs_bandwidth_configuration.h"
#include "ocudu/scheduler/config/scheduler_expert_config_factory.h"
#include "ocudu/scheduler/rrm/srs_resource_builder.h"
#include "ocudu/scheduler/sched_consts.h"
#include "ocudu/support/test_utils.h"
#include <algorithm>
#include <gtest/gtest.h>

using namespace ocudu;

// Log spy that counts the error and warning entries of the scheduler.
static log_sink_spy& sched_log_spy = []() -> log_sink_spy& {
  if (!ocudulog::install_custom_sink(log_sink_spy::name(),
                                     std::make_unique<log_sink_spy>(ocudulog::get_default_log_formatter()))) {
    report_fatal_error("Unable to create logger spy");
  }
  auto* spy = static_cast<log_sink_spy*>(ocudulog::find_sink(log_sink_spy::name()));
  if (spy == nullptr) {
    report_fatal_error("Unable to create logger spy");
  }
  ocudulog::fetch_basic_logger("SCHED", *spy, true);
  return *spy;
}();

static unsigned compute_c_srs(unsigned nof_ul_crbs)
{
  // In this test, we only consider the case where B_SRS is 0.
  constexpr uint8_t b_srs           = 0U;
  unsigned          candidate_c_srs = 0U;
  unsigned          candidate_m_srs = 0U;
  // Spans over Table 6.4.1.4.3-1 in TS 38.211 and find the smallest C_SRS that maximizes m_srs_0 under the
  // constraint of m_SRS <= nof_BW_RBs.
  for (unsigned c_srs_it = 0; c_srs_it != 64; ++c_srs_it) {
    std::optional<srs_configuration> srs_cfg = srs_configuration_get(c_srs_it, b_srs);
    ocudu_assert(srs_cfg.has_value(), "C_SRS is required for this unittest");
    if (srs_cfg.value().m_srs <= nof_ul_crbs and srs_cfg.value().m_srs > candidate_m_srs) {
      candidate_m_srs = srs_cfg->m_srs;
      candidate_c_srs = c_srs_it;
    }
  }
  return candidate_c_srs;
}

static bool is_ul_slot(unsigned offset, const tdd_ul_dl_config_common& tdd_cfg)
{
  const unsigned slot_index = offset % (NOF_SUBFRAMES_PER_FRAME * get_nof_slots_per_subframe(tdd_cfg.ref_scs));
  return ocudu::get_active_tdd_ul_symbols(tdd_cfg, slot_index, cyclic_prefix::NORMAL).length() != 0;
}

/// Makes the SRS of a cell, with a single periodic SRS resource that is placed in the last symbol of the slot.
static cell_srs_rrm_config make_cell_srs(srs_periodicity srs_period, unsigned nof_ul_crbs)
{
  cell_srs_rrm_config cell_srs;
  cell_srs.type                    = srs_type::periodic;
  cell_srs.period_or_prohibit_time = srs_period;
  cell_srs.tx_comb                 = ocudu::tx_comb_size::n4;
  // Frequency hopping is disabled.
  cell_srs.c_srs = static_cast<uint8_t>(compute_c_srs(nof_ul_crbs));
  // SRS placed in the middle of the BW.
  std::optional<srs_configuration> srs_bw_cfg = srs_configuration_get(cell_srs.c_srs, 0U);
  ocudu_assert(srs_bw_cfg.has_value(), "C_SRS is required for this unittest");
  cell_srs.freq_domain_shift = (nof_ul_crbs - srs_bw_cfg->m_srs) / 2U;

  // This is for 1 UE only. If more UEs are added, this should be updated.
  cell_srs_resource& res = cell_srs.res.emplace_back();
  res.tx_comb_offset     = 0U;
  res.cs                 = 0U;
  // Set SRS in symbols [13, 14).
  res.symbols           = {NOF_OFDM_SYM_PER_SLOT_NORMAL_CP - 1, NOF_OFDM_SYM_PER_SLOT_NORMAL_CP};
  res.freq_dom_position = 0U;
  // Select a non-zero sequence identifier that requires more than 8 bits.
  res.sequence_id = 667U;

  return cell_srs;
}

/// Gives to the UE of the request the SRS resource of the cell, with a random offset in the period.
static sched_ue_creation_request_message
create_sched_ue_creation_request_for_srs_cfg(const sched_ue_creation_request_message&      base_ue_req,
                                             srs_periodicity                               srs_period,
                                             const std::optional<tdd_ul_dl_config_common>& tdd_cfg)
{
  sched_ue_creation_request_message ue_req = base_ue_req;

  uint16_t srs_offset = 0U;
  // The offset needs to be an UL slot.
  if (tdd_cfg.has_value()) {
    ocudu_assert(static_cast<unsigned>(srs_period) >= tdd_cfg.value().pattern1.dl_ul_tx_period_nof_slots,
                 "SRS period cannot be smaller than the TDD period");

    srs_offset = test_rng::uniform_int<uint16_t>(0, static_cast<uint16_t>(srs_period) - 1);
    while (not is_ul_slot(srs_offset, tdd_cfg.value())) {
      srs_offset = test_rng::uniform_int<uint16_t>(0, static_cast<uint16_t>(srs_period) - 1);
    }
  } else {
    srs_offset = test_rng::uniform_int<uint16_t>(0, static_cast<uint16_t>(srs_period) - 1);
  }
  ue_req.cfg.cells.value().front().ded->rrm.srs = ue_srs_rrm_config{.cell_res_id = 0, .offset = srs_offset};

  return ue_req;
}

using srs_resource_list = static_vector<srs_resource, srs_res_id::MAX_NOF_SRS_RES>;

static srs_resource_list make_srs_res_list(const cell_srs_rrm_config& cell, const ue_srs_rrm_config& ue)
{
  srs_resource_list res_list;
  res_list.push_back(make_ue_srs_resource(cell, ue));
  return res_list;
}

static positioning_measurement_request::cell_info make_positioning_cell_request(rnti_t                       pos_rnti,
                                                                                std::optional<du_ue_index_t> ue_index,
                                                                                du_cell_index_t              cell_index,
                                                                                const srs_resource_list& srs_to_measure)
{
  positioning_measurement_request::cell_info cell{};
  cell.pos_rnti       = pos_rnti;
  cell.ue_index       = ue_index;
  cell.cell_index     = cell_index;
  cell.srs_to_measure = srs_to_measure;
  return cell;
}

namespace srs_periodicity_test {

struct srs_test_params {
  bool            is_tdd;
  srs_periodicity period;
};

std::ostream& operator<<(std::ostream& os, const srs_test_params& params)
{
  // Make sure there are no spaces nor colons in this string, otherwise Gtest complains about the test name being
  // invalid.
  os << "Is_tdd_" << params.is_tdd << "_srs_period_slots_" << static_cast<unsigned>(params.period);
  return os;
}

} // namespace srs_periodicity_test

using namespace srs_periodicity_test;

static sched_cell_configuration_request_message
make_srs_cell_request(test_helpers::test_sched_config_manager&  cfg_mng,
                      const std::optional<cell_srs_rrm_config>& cell_srs,
                      unsigned                                  k_mac_ms,
                      unsigned                                  cs_koffset_ms)
{
  auto req    = cfg_mng.get_default_cell_config_request();
  req.rrm.srs = cell_srs;
  if (k_mac_ms != 0 or cs_koffset_ms != 0) {
    req.ran.ntn_params.emplace();
    if (k_mac_ms != 0) {
      req.ran.ntn_params->ntn_cfg.k_mac = std::chrono::milliseconds{k_mac_ms};
    }
    if (cs_koffset_ms != 0) {
      req.ran.ntn_params->ntn_cfg.cell_specific_koffset = std::chrono::milliseconds{cs_koffset_ms};
    }
  }
  return req;
}

class srs_sched_test_bench
{
public:
  srs_sched_test_bench(const srs_test_params& params, unsigned k_mac_ms = 0, unsigned cs_koffset_ms = 0) :
    expert_cfg{config_helpers::make_default_scheduler_expert_config()},
    cfg_mng{cell_config_builder_profiles::create(params.is_tdd ? duplex_mode::TDD : duplex_mode::FDD), expert_cfg},
    cell_srs{make_cell_srs(
        params.period,
        cfg_mng.get_default_cell_config_request().ran.ul_cfg_common.init_ul_bwp.generic_params.crbs.length())},
    cell_cfg(*cfg_mng.add_cell(make_srs_cell_request(cfg_mng, cell_srs, k_mac_ms, cs_koffset_ms))),
    cell_ues(cell_cfg, nullptr),
    ues(expert_cfg.ue),
    srs_sched(cell_cfg, cell_ues),
    current_sl_tx{to_numerology_value(cell_cfg.params.dl_cfg_common.init_dl_bwp.generic_params.scs), 0}
  {
    ues.register_cell(cell_ues);
    slot_indication(current_sl_tx);
    mac_logger.set_level(ocudulog::basic_levels::debug);

    ocudulog::init();
  }

  // Class members.
  scheduler_expert_config                 expert_cfg;
  test_helpers::test_sched_config_manager cfg_mng;
  std::optional<cell_srs_rrm_config>      cell_srs;
  const cell_configuration&               cell_cfg;
  ue_cell_repository                      cell_ues;
  ue_repository                           ues;
  std::vector<const ue_configuration*>    ue_ded_cfgs;
  std::vector<ue_rrm_config>              ue_rrm_cfgs;
  cell_resource_allocator                 res_grid{cell_cfg};
  srs_scheduler_impl                      srs_sched;
  slot_point                              current_sl_tx;

  ocudulog::basic_logger& mac_logger  = ocudulog::fetch_basic_logger("SCHED", true);
  ocudulog::basic_logger& test_logger = ocudulog::fetch_basic_logger("TEST");

  // Class methods.
  void add_ue(srs_periodicity         srs_period,
              du_ue_index_t           ue_index   = to_du_ue_index(0),
              rnti_t                  crnti      = to_rnti(0x4601),
              std::optional<uint16_t> srs_offset = std::nullopt)
  {
    sched_ue_creation_request_message ue_req = create_sched_ue_creation_request_for_srs_cfg(
        cfg_mng.get_default_ue_config_request(), srs_period, cell_cfg.params.tdd_cfg);
    if (srs_offset.has_value()) {
      ue_req.cfg.cells.value().front().ded->rrm.srs->offset = srs_offset.value();
    }
    ue_req.ue_index = ue_index;
    ue_req.crnti    = crnti;
    ue_ded_cfgs.emplace_back(cfg_mng.add_ue(ue_req));
    ue_rrm_cfgs.push_back(ue_req.cfg.cells.value().front().ded->rrm);
    report_error_if_not(ue_ded_cfgs.back() != nullptr, "Failed to create UE configuration");
    ues.add_ue(*ue_ded_cfgs.back(), {sched_config_helper::to_ue_creation_mode(ue_req), ue_req.ul_ccch_slot_rx});
    srs_sched.add_ue(ues[ue_req.ue_index].get_pcell().cfg());
  }

  /// Builds the SRS resources of a UE of the test.
  srs_resource_list get_ue_srs_res_list(unsigned ue_idx) const
  {
    return make_srs_res_list(*cell_srs, *ue_rrm_cfgs[ue_idx].srs);
  }

  void slot_indication(slot_point slot_tx)
  {
    mac_logger.set_context(slot_tx.sfn(), slot_tx.slot_index());
    test_logger.set_context(slot_tx.sfn(), slot_tx.slot_index());
    res_grid.slot_indication(slot_tx);
  }

  expected<bool, std::string> test_srs_pdu(const srs_info& srs_pdu) const
  {
    const ue_cell_configuration& ue_cfg       = ues[to_du_ue_index(0)].get_pcell().cfg();
    const cell_srs_res_config&   cell_srs_cfg = *ue_cfg.cell_srs();
    const ue_srs_config&         ue_srs       = *ue_cfg.srs();
    const auto&                  res          = cell_srs_cfg.res[ue_srs.cell_res_id];

    if (srs_pdu.crnti != ues[to_du_ue_index(0)].crnti) {
      return make_unexpected(std::string("RNTI mismatch"));
    }
    if (srs_pdu.bwp_cfg != &cell_cfg.params.ul_cfg_common.init_ul_bwp.generic_params) {
      return make_unexpected(std::string("BWP mismatch"));
    }
    if (srs_pdu.nof_antenna_ports != cell_cfg.params.ul_carrier.nof_ant) {
      return make_unexpected(std::string("Nof antenna ports mismatch"));
    }
    if (srs_pdu.symbols != res.symbols) {
      return make_unexpected(std::string("Symbols mismatch"));
    }
    if (srs_pdu.nof_repetitions != srs_nof_symbols::n1) {
      return make_unexpected(std::string("Repetition factor mismatch"));
    }
    if (srs_pdu.config_index != cell_srs_cfg.c_srs) {
      return make_unexpected(std::string("C_SRS mismatch"));
    }
    if (srs_pdu.sequence_id != res.sequence_id) {
      return make_unexpected(std::string("Sequence ID mismatch"));
    }
    if (srs_pdu.bw_index != 0) {
      return make_unexpected(std::string("B_srs mismatch"));
    }
    if (srs_pdu.tx_comb != cell_srs_cfg.tx_comb) {
      return make_unexpected(std::string("TX comb size mismatch"));
    }
    if (srs_pdu.comb_offset != res.tx_comb_offset.value()) {
      return make_unexpected(std::string("TX comb offset mismatch"));
    }
    if (srs_pdu.cyclic_shift != res.cs) {
      return make_unexpected(std::string("TX comb cyclic shift mismatch"));
    }
    if (srs_pdu.freq_position != res.freq_dom_position) {
      return make_unexpected(std::string("Freq. domain position mismatch"));
    }
    if (srs_pdu.freq_shift != cell_srs_cfg.freq_domain_shift) {
      return make_unexpected(std::string("Freq. domain shift mismatch"));
    }
    if (srs_pdu.freq_hopping != 0) {
      return make_unexpected(std::string("b_hop mismatch"));
    }
    if (srs_pdu.group_or_seq_hopping != srs_group_or_sequence_hopping::neither) {
      return make_unexpected(std::string("group_or_seq_hopping mismatch"));
    }
    if (srs_pdu.resource_type != srs_resource_type::periodic) {
      return make_unexpected(std::string("Resource type mismatch"));
    }
    if (srs_pdu.t_srs_period != cell_srs_cfg.period) {
      return make_unexpected(std::string("Periodicity mismatch"));
    }
    if (srs_pdu.t_offset != ue_srs.offset) {
      return make_unexpected(std::string("Offset mismatch"));
    }

    return true;
  }

  uint16_t get_offset() const
  {
    if (ues.empty()) {
      return 0;
    }
    return ues[to_du_ue_index(0U)].get_pcell().cfg().srs()->offset;
  }
};

class srs_scheduler_tester : public ::testing::TestWithParam<srs_test_params>, public srs_sched_test_bench
{
protected:
  srs_scheduler_tester() : srs_sched_test_bench(GetParam()) {}
};

class srs_scheduler_ntn_kmac_test : public ::testing::Test, public srs_sched_test_bench
{
protected:
  static constexpr unsigned K_MAC_MS = 19;
  static constexpr auto     PERIOD   = srs_periodicity::sl20;

  srs_scheduler_ntn_kmac_test() : srs_sched_test_bench({false, PERIOD}, K_MAC_MS) {}
};

TEST_F(srs_scheduler_ntn_kmac_test, periodic_srs_uses_dl_time_slot_and_removal_clears_shifted_wheel_entry)
{
  add_ue(PERIOD);

  const unsigned period_slots         = static_cast<unsigned>(PERIOD);
  const unsigned shifted_offset       = (get_offset() + cell_cfg.ntn_k_mac_slots) % period_slots;
  bool           observed_shifted_srs = false;

  for (unsigned sl_cnt = 0; sl_cnt != res_grid.ring_size() * 2; ++sl_cnt) {
    srs_sched.run_slot(res_grid);
    if (sl_cnt >= SCHEDULER_MAX_K2) {
      if (current_sl_tx.count() % period_slots == shifted_offset) {
        ASSERT_EQ(res_grid[0].result_reader().ul().srss().size(), 1);
        observed_shifted_srs = true;
      } else {
        ASSERT_TRUE(res_grid[0].result_reader().ul().srss().empty());
      }
    }
    slot_indication(++current_sl_tx);
  }
  ASSERT_TRUE(observed_shifted_srs);

  srs_sched.rem_ue(ues[to_du_ue_index(0)].get_pcell().cfg());
  const unsigned preallocated_slots = res_grid.max_ul_slot_alloc_delay;
  for (unsigned sl_cnt = 0; sl_cnt != preallocated_slots + period_slots; ++sl_cnt) {
    srs_sched.run_slot(res_grid);
    if (sl_cnt >= preallocated_slots) {
      ASSERT_TRUE(res_grid[0].result_reader().ul().srss().empty());
    }
    slot_indication(++current_sl_tx);
  }
}

/// Fixture with more UEs than the SRS PDUs a slot can hold, all with a periodic SRS resource at the same offset.
class srs_scheduler_full_slot_test : public ::testing::Test, public srs_sched_test_bench
{
protected:
  static constexpr auto     PERIOD     = srs_periodicity::sl10;
  static constexpr uint16_t SRS_OFFSET = 0;
  static constexpr unsigned NOF_UES    = MAX_SRS_PDUS_PER_SLOT + 1;

  srs_scheduler_full_slot_test() : srs_sched_test_bench({false, PERIOD}) {}

  static rnti_t ue_rnti(unsigned ue_idx) { return to_rnti(0x4601 + ue_idx); }

  /// SRS configuration of a UE of another cell, with one periodic SRS resource of the given period and offset.
  srs_resource_list make_neighbor_ue_srs_cfg(srs_periodicity period, uint16_t offset)
  {
    sched_ue_creation_request_message req = create_sched_ue_creation_request_for_srs_cfg(
        cfg_mng.get_default_ue_config_request(), period, cell_cfg.params.tdd_cfg);
    ue_srs_rrm_config ue_srs                  = req.cfg.cells.value().front().ded->rrm.srs.value();
    ue_srs.offset                             = offset;
    cell_srs_rrm_config neighbor_cell_srs     = cell_srs.value();
    neighbor_cell_srs.period_or_prohibit_time = period;
    return make_srs_res_list(neighbor_cell_srs, ue_srs);
  }

  /// Number of SRS PDUs in the current slot with the given RNTI.
  unsigned nof_srs_pdus(rnti_t rnti) const
  {
    const auto& srss = res_grid[0].result_reader().ul().srss();
    return std::count_if(srss.begin(), srss.end(), [rnti](const srs_info& pdu) { return pdu.crnti == rnti; });
  }
};

/// Verifies that the SRS scheduler discards the periodic SRS resources that exceed the SRS PDUs of a slot, and keeps
/// scheduling the resources registered first.
TEST_F(srs_scheduler_full_slot_test, srs_resources_beyond_slot_capacity_are_discarded)
{
  sched_log_spy.reset_counters();
  for (unsigned i = 0; i != NOF_UES; ++i) {
    add_ue(PERIOD, to_du_ue_index(i), ue_rnti(i), SRS_OFFSET);
  }
  // The discarded resource is reported once, not once per slot of the SRS slot wheel.
  ASSERT_EQ(sched_log_spy.get_error_counter(), 1U);

  const unsigned period_slots      = static_cast<unsigned>(PERIOD);
  bool           observed_srs_slot = false;
  for (unsigned sl_cnt = 0; sl_cnt != res_grid.ring_size() * 2; ++sl_cnt) {
    srs_sched.run_slot(res_grid);
    if (sl_cnt >= SCHEDULER_MAX_K2) {
      const auto& srss = res_grid[0].result_reader().ul().srss();
      if (current_sl_tx.count() % period_slots == SRS_OFFSET) {
        ASSERT_EQ(srss.size(), MAX_SRS_PDUS_PER_SLOT);
        for (const srs_info& pdu : srss) {
          ASSERT_NE(pdu.crnti, ue_rnti(NOF_UES - 1)) << "the resource beyond the slot capacity was scheduled";
        }
        observed_srs_slot = true;
      } else {
        ASSERT_TRUE(srss.empty());
      }
    }
    slot_indication(++current_sl_tx);
  }
  ASSERT_TRUE(observed_srs_slot);
}

/// Verifies that a positioning request for a UE of another cell is discarded when 2 of its periodic SRS resources fall
/// in the same slot, as it would take more than one of the SRS PDUs kept for these measurements.
TEST_F(srs_scheduler_full_slot_test, neighbor_ue_positioning_with_2_srs_resources_in_one_slot_is_discarded)
{
  // Same slot every 20 slots: offset 0 with period 10, and offset 10 with period 20.
  srs_resource_list srs_cfg = make_neighbor_ue_srs_cfg(PERIOD, SRS_OFFSET);
  srs_cfg.push_back(make_neighbor_ue_srs_cfg(srs_periodicity::sl20, 10).front());
  srs_cfg.back().id = static_cast<srs_res_id>(1);

  constexpr rnti_t pos_rnti = rnti_t::MIN_RESERVED_RNTI;
  sched_log_spy.reset_counters();
  srs_sched.handle_positioning_measurement_request(
      make_positioning_cell_request(pos_rnti, std::nullopt, to_du_cell_index(0), srs_cfg));
  ASSERT_EQ(sched_log_spy.get_error_counter(), 0U);
  ASSERT_EQ(sched_log_spy.get_warning_counter(), 1U);

  for (unsigned sl_cnt = 0; sl_cnt != res_grid.ring_size() * 2; ++sl_cnt) {
    srs_sched.run_slot(res_grid);
    ASSERT_EQ(nof_srs_pdus(pos_rnti), 0U) << "the discarded positioning request was scheduled";
    slot_indication(++current_sl_tx);
  }
}

/// Verifies that a positioning request for a UE of another cell is accepted when its periodic SRS resources fall in
/// different slots.
TEST_F(srs_scheduler_full_slot_test, neighbor_ue_positioning_with_srs_resources_in_different_slots_is_scheduled)
{
  // Offset 0 with period 10, and offset 5 with period 20, never share a slot.
  constexpr auto     second_period = srs_periodicity::sl20;
  constexpr uint16_t second_offset = 5;
  srs_resource_list  srs_cfg       = make_neighbor_ue_srs_cfg(PERIOD, SRS_OFFSET);
  srs_cfg.push_back(make_neighbor_ue_srs_cfg(second_period, second_offset).front());
  srs_cfg.back().id = static_cast<srs_res_id>(1);

  constexpr rnti_t pos_rnti = rnti_t::MIN_RESERVED_RNTI;
  sched_log_spy.reset_counters();
  srs_sched.handle_positioning_measurement_request(
      make_positioning_cell_request(pos_rnti, std::nullopt, to_du_cell_index(0), srs_cfg));
  ASSERT_EQ(sched_log_spy.get_error_counter(), 0U);
  ASSERT_EQ(sched_log_spy.get_warning_counter(), 0U);

  // Each resource is scheduled in its own slots, and in no other slot.
  const unsigned period_slots        = static_cast<unsigned>(PERIOD);
  const unsigned second_period_slots = static_cast<unsigned>(second_period);
  bool           observed_first      = false;
  bool           observed_second     = false;
  for (unsigned sl_cnt = 0; sl_cnt != res_grid.ring_size() * 2; ++sl_cnt) {
    srs_sched.run_slot(res_grid);
    if (sl_cnt >= SCHEDULER_MAX_K2) {
      const bool first_slot  = current_sl_tx.count() % period_slots == SRS_OFFSET;
      const bool second_slot = current_sl_tx.count() % second_period_slots == second_offset;
      ASSERT_EQ(nof_srs_pdus(pos_rnti), first_slot or second_slot ? 1U : 0U) << fmt::format("slot={}", current_sl_tx);
      observed_first |= first_slot;
      observed_second |= second_slot;
    }
    slot_indication(++current_sl_tx);
  }
  ASSERT_TRUE(observed_first);
  ASSERT_TRUE(observed_second);
}

/// Verifies that a positioning measurement for a UE of another cell with periodic and non-periodic SRS resources
/// schedules the periodic one, and that stopping it removes that resource and skips the non-periodic one.
TEST_F(srs_scheduler_full_slot_test, neighbor_ue_positioning_with_non_periodic_srs_resource_is_stopped)
{
  srs_resource_list srs_cfg = make_neighbor_ue_srs_cfg(PERIOD, SRS_OFFSET);
  srs_cfg.push_back(srs_cfg.front());
  srs_cfg.back().id = static_cast<srs_res_id>(1);
  srs_cfg.back().periodicity_and_offset.reset();

  constexpr rnti_t pos_rnti = rnti_t::MIN_RESERVED_RNTI;
  sched_log_spy.reset_counters();
  srs_sched.handle_positioning_measurement_request(
      make_positioning_cell_request(pos_rnti, std::nullopt, to_du_cell_index(0), srs_cfg));
  ASSERT_EQ(sched_log_spy.get_error_counter(), 0U);
  ASSERT_EQ(sched_log_spy.get_warning_counter(), 0U);

  unsigned nof_pos_pdus = 0;
  for (unsigned sl_cnt = 0; sl_cnt != res_grid.ring_size() * 2; ++sl_cnt) {
    srs_sched.run_slot(res_grid);
    nof_pos_pdus += nof_srs_pdus(pos_rnti);
    slot_indication(++current_sl_tx);
  }
  ASSERT_GT(nof_pos_pdus, 0U);

  srs_sched.handle_positioning_measurement_stop(pos_rnti);
  ASSERT_EQ(sched_log_spy.get_error_counter(), 0U);
  ASSERT_EQ(sched_log_spy.get_warning_counter(), 0U);

  // The slots of the resource grid that were allocated before the stop may still hold the SRS PDU.
  for (unsigned sl_cnt = 0; sl_cnt != res_grid.ring_size() * 3; ++sl_cnt) {
    srs_sched.run_slot(res_grid);
    if (sl_cnt >= res_grid.ring_size()) {
      ASSERT_EQ(nof_srs_pdus(pos_rnti), 0U) << "the stopped positioning measurement was scheduled";
    }
    slot_indication(++current_sl_tx);
  }
}

/// Verifies that a positioning request for a UE of another cell is discarded when its SRS lands on full slots, and
/// that the SRS of the cell's UEs is still scheduled.
TEST_F(srs_scheduler_full_slot_test, neighbor_ue_positioning_on_full_slots_is_discarded)
{
  for (unsigned i = 0; i != MAX_SRS_PDUS_PER_SLOT; ++i) {
    add_ue(PERIOD, to_du_ue_index(i), ue_rnti(i), SRS_OFFSET);
  }

  constexpr rnti_t pos_rnti = rnti_t::MIN_RESERVED_RNTI;
  sched_log_spy.reset_counters();
  srs_sched.handle_positioning_measurement_request(make_positioning_cell_request(
      pos_rnti, std::nullopt, to_du_cell_index(0), make_neighbor_ue_srs_cfg(PERIOD, SRS_OFFSET)));
  // One error for the resource that does not fit, and one warning for the discarded request.
  ASSERT_EQ(sched_log_spy.get_error_counter(), 1U);
  ASSERT_EQ(sched_log_spy.get_warning_counter(), 1U);

  const unsigned period_slots = static_cast<unsigned>(PERIOD);
  for (unsigned sl_cnt = 0; sl_cnt != res_grid.ring_size() * 2; ++sl_cnt) {
    srs_sched.run_slot(res_grid);
    if (sl_cnt >= SCHEDULER_MAX_K2 and current_sl_tx.count() % period_slots == SRS_OFFSET) {
      ASSERT_EQ(res_grid[0].result_reader().ul().srss().size(), MAX_SRS_PDUS_PER_SLOT);
      ASSERT_EQ(nof_srs_pdus(pos_rnti), 0U) << "the discarded positioning request was scheduled";
    }
    slot_indication(++current_sl_tx);
  }

  // Stopping the discarded measurement leaves the SRS of the cell's UEs in place, and finds no measurement to stop.
  sched_log_spy.reset_counters();
  srs_sched.handle_positioning_measurement_stop(pos_rnti);
  ASSERT_EQ(sched_log_spy.get_error_counter(), 0U);
  ASSERT_EQ(sched_log_spy.get_warning_counter(), 1U);
  for (unsigned sl_cnt = 0; sl_cnt != period_slots * 2; ++sl_cnt) {
    srs_sched.run_slot(res_grid);
    if (current_sl_tx.count() % period_slots == SRS_OFFSET) {
      ASSERT_EQ(res_grid[0].result_reader().ul().srss().size(), MAX_SRS_PDUS_PER_SLOT);
    }
    slot_indication(++current_sl_tx);
  }
}

/// Verifies that an SRS resource whose slots are full only in some periods is added to none of its slots. A neighbor UE
/// with twice the period of the cell's UEs fills every other SRS slot of the offset, starting from the second one, so
/// that the first slot of the resource is free and the second is full.
TEST_F(srs_scheduler_full_slot_test, srs_resource_is_not_added_to_its_free_slots_when_others_are_full)
{
  constexpr unsigned nof_cell_ues = MAX_SRS_PDUS_PER_SLOT - 1;
  for (unsigned i = 0; i != nof_cell_ues; ++i) {
    add_ue(PERIOD, to_du_ue_index(i), ue_rnti(i), SRS_OFFSET);
  }

  // The neighbor UE fills the slots of the offset in odd SRS periods.
  constexpr rnti_t   pos_rnti   = rnti_t::MIN_RESERVED_RNTI;
  constexpr auto     pos_period = srs_periodicity::sl20;
  constexpr uint16_t pos_offset = SRS_OFFSET + static_cast<uint16_t>(PERIOD);
  srs_sched.handle_positioning_measurement_request(make_positioning_cell_request(
      pos_rnti, std::nullopt, to_du_cell_index(0), make_neighbor_ue_srs_cfg(pos_period, pos_offset)));

  // This UE fits in the slots of even SRS periods only, so it gets no SRS.
  const rnti_t last_ue_rnti = ue_rnti(nof_cell_ues);
  sched_log_spy.reset_counters();
  add_ue(PERIOD, to_du_ue_index(nof_cell_ues), last_ue_rnti, SRS_OFFSET);
  ASSERT_EQ(sched_log_spy.get_error_counter(), 1U);

  const unsigned period_slots     = static_cast<unsigned>(PERIOD);
  const unsigned pos_period_slots = static_cast<unsigned>(pos_period);
  bool           observed_full    = false;
  bool           observed_free    = false;
  for (unsigned sl_cnt = 0; sl_cnt != res_grid.ring_size() * 2; ++sl_cnt) {
    srs_sched.run_slot(res_grid);
    if (sl_cnt >= SCHEDULER_MAX_K2 and current_sl_tx.count() % period_slots == SRS_OFFSET) {
      ASSERT_EQ(nof_srs_pdus(last_ue_rnti), 0U) << "the SRS resource was added to some of its slots only";
      if (current_sl_tx.count() % pos_period_slots == pos_offset) {
        ASSERT_EQ(nof_srs_pdus(pos_rnti), 1U);
        ASSERT_EQ(res_grid[0].result_reader().ul().srss().size(), MAX_SRS_PDUS_PER_SLOT);
        observed_full = true;
      } else {
        ASSERT_EQ(res_grid[0].result_reader().ul().srss().size(), nof_cell_ues);
        observed_free = true;
      }
    }
    slot_indication(++current_sl_tx);
  }
  ASSERT_TRUE(observed_full);
  ASSERT_TRUE(observed_free);

  // Removing the UE whose SRS was discarded leaves the other SRS resources in place, and reports the missing resource
  // once.
  sched_log_spy.reset_counters();
  srs_sched.rem_ue(ues[to_du_ue_index(nof_cell_ues)].get_pcell().cfg());
  ASSERT_EQ(sched_log_spy.get_error_counter(), 0U);
  ASSERT_EQ(sched_log_spy.get_warning_counter(), 1U);
  for (unsigned sl_cnt = 0; sl_cnt != pos_period_slots * 2; ++sl_cnt) {
    srs_sched.run_slot(res_grid);
    if (current_sl_tx.count() % period_slots == SRS_OFFSET) {
      const bool pos_slot = current_sl_tx.count() % pos_period_slots == pos_offset;
      ASSERT_EQ(res_grid[0].result_reader().ul().srss().size(), nof_cell_ues + (pos_slot ? 1U : 0U));
    }
    slot_indication(++current_sl_tx);
  }
}

/// Fixture for a periodic SRS occasion in an NTN cell configured with a cell-specific K-offset and no k_mac. The UE
/// derives the occasion from its SRS resource configuration (TS 38.214, Section 6.2.1), so the K-offset it applies to
/// granted transmissions leaves it where it is.
class srs_scheduler_ntn_koffset_test : public ::testing::Test, public srs_sched_test_bench
{
protected:
  static constexpr unsigned KOFFSET_MS = 5;
  static constexpr auto     PERIOD     = srs_periodicity::sl20;

  srs_scheduler_ntn_koffset_test() : srs_sched_test_bench({false, PERIOD}, /*k_mac_ms=*/0, KOFFSET_MS) {}
};

/// Verifies that the cell-specific K-offset leaves the periodic SRS occasion at its configured offset.
TEST_F(srs_scheduler_ntn_koffset_test, periodic_srs_is_not_shifted_by_the_cell_specific_koffset)
{
  add_ue(PERIOD);

  ASSERT_GT(cell_cfg.ntn_cs_koffset, 0U);
  ASSERT_EQ(cell_cfg.ntn_k_mac_slots, 0U);

  const unsigned period_slots = static_cast<unsigned>(PERIOD);
  ASSERT_NE(cell_cfg.ntn_cs_koffset % period_slots, 0U)
      << "the K-offset must be able to move the occasion, or the test cannot tell the two apart";

  const unsigned expected_offset       = get_offset() % period_slots;
  bool           observed_periodic_srs = false;

  for (unsigned sl_cnt = 0; sl_cnt != res_grid.ring_size() * 2; ++sl_cnt) {
    srs_sched.run_slot(res_grid);
    if (sl_cnt >= SCHEDULER_MAX_K2) {
      if (current_sl_tx.count() % period_slots == expected_offset) {
        ASSERT_EQ(res_grid[0].result_reader().ul().srss().size(), 1) << "SRS moved off its configured offset";
        observed_periodic_srs = true;
      } else {
        ASSERT_TRUE(res_grid[0].result_reader().ul().srss().empty()) << "SRS was moved by the cell-specific K-offset";
      }
    }
    slot_indication(++current_sl_tx);
  }
  ASSERT_TRUE(observed_periodic_srs);
}

TEST_P(srs_scheduler_tester, test_different_periods)
{
  OCUDU_TEST_REQUIREMENTS("MVP-FUNC-PHY-16-3");

  const auto srs_period_uint = static_cast<unsigned>(GetParam().period);

  const auto add_ue_slot = test_rng::uniform_int<unsigned>(0, res_grid.ring_size());
  // Check at the allocation for at least 4 the size of the resource grid.
  const unsigned nof_slots_to_test = add_ue_slot + std::max(srs_period_uint * 4, res_grid.ring_size() * 4);

  for (unsigned sl_cnt = 0; sl_cnt < nof_slots_to_test + add_ue_slot; ++sl_cnt) {
    // Add the UE at the specified slot.
    if (sl_cnt == add_ue_slot) {
      add_ue(GetParam().period);
    }

    srs_sched.run_slot(res_grid);
    // Only check the results once the UE has been added, and after SCHEDULER_MAX_K2 slots have elapsed since then.
    // Slots closer than that to UE creation are deliberately skipped by the SRS scheduler, as UL grants for them may
    // already have been scheduled before the UE (and its SRS resource) existed.
    if (sl_cnt >= add_ue_slot + SCHEDULER_MAX_K2) {
      if (not ues.empty() and (current_sl_tx - get_offset()).count() % srs_period_uint == 0) {
        ASSERT_EQ(1, res_grid[0].result_reader().ul().srss().size());
        expected<bool, std::string> pdu_test = test_srs_pdu(res_grid[0].result_reader().ul().srss().front());
        ASSERT_TRUE(pdu_test.has_value()) << pdu_test.error();
      } else {
        ASSERT_TRUE(res_grid[0].result_reader().ul().srss().empty());
      }
    }

    // Update the slot indicator.
    slot_indication(++current_sl_tx);
  }
}

INSTANTIATE_TEST_SUITE_P(test_srs_scheduler_for_different_periods,
                         srs_scheduler_tester,
                         testing::Values(srs_test_params{.is_tdd = false, .period = srs_periodicity::sl1},
                                         srs_test_params{.is_tdd = false, .period = srs_periodicity::sl2},
                                         srs_test_params{.is_tdd = false, .period = srs_periodicity::sl4},
                                         srs_test_params{.is_tdd = false, .period = srs_periodicity::sl5},
                                         srs_test_params{.is_tdd = false, .period = srs_periodicity::sl8},
                                         srs_test_params{.is_tdd = false, .period = srs_periodicity::sl10},
                                         srs_test_params{.is_tdd = false, .period = srs_periodicity::sl20},
                                         srs_test_params{.is_tdd = false, .period = srs_periodicity::sl40},
                                         srs_test_params{.is_tdd = false, .period = srs_periodicity::sl80},
                                         srs_test_params{.is_tdd = true, .period = srs_periodicity::sl10},
                                         srs_test_params{.is_tdd = true, .period = srs_periodicity::sl20},
                                         srs_test_params{.is_tdd = true, .period = srs_periodicity::sl40},
                                         srs_test_params{.is_tdd = true, .period = srs_periodicity::sl80},
                                         srs_test_params{.is_tdd = true, .period = srs_periodicity::sl160},
                                         srs_test_params{.is_tdd = true, .period = srs_periodicity::sl320},
                                         srs_test_params{.is_tdd = true, .period = srs_periodicity::sl640}));

class srs_positioning_scheduler_test : public srs_sched_test_bench, public ::testing::Test
{
public:
  srs_positioning_scheduler_test() : srs_sched_test_bench(srs_test_params{true, srs_periodicity::sl20})
  {
    OCUDU_TEST_REQUIREMENTS("MVP-FUNC-POS-16-3-a", "MVP-FUNC-POS-16-3-b");
  }

  const srs_info* next_srs_info(rnti_t rnti, unsigned max_slots = 0)
  {
    max_slots = max_slots == 0 ? static_cast<unsigned>(srs_period) * 2 : max_slots;

    for (unsigned sl_cnt = 0; sl_cnt < max_slots; ++sl_cnt) {
      this->srs_sched.run_slot(this->res_grid);

      if (not res_grid[0].result_reader().ul().srss().empty()) {
        EXPECT_EQ(res_grid[0].result_reader().ul().srss().size(), 1);
        EXPECT_TRUE(res_grid[0].result_reader().ul().srss()[0].normalized_channel_iq_matrix_requested);
        if (res_grid[0].result_reader().ul().srss()[0].crnti == rnti) {
          const auto* ret = res_grid[0].result_reader().ul().srss().data();
          slot_indication(++current_sl_tx);
          return ret;
        }
      }

      // Update the slot indicator.
      slot_indication(++current_sl_tx);
    }

    return nullptr;
  }

  const srs_periodicity srs_period = srs_periodicity::sl20;
};

TEST_F(srs_positioning_scheduler_test, when_connected_ue_positioning_is_requested_then_srs_pdu_contains_request)
{
  add_ue(srs_period);
  constexpr rnti_t rnti = to_rnti(0x4601);

  auto is_positioning_being_requested = [&]() -> bool {
    const auto* pdu = this->next_srs_info(rnti);
    report_fatal_error_if_not(pdu != nullptr, "No SRS scheduled");
    return pdu->positioning_report_requested;
  };

  // Positioning not requested.
  ASSERT_FALSE(is_positioning_being_requested());

  // Positioning requested.
  const srs_resource_list ue_srs_res = get_ue_srs_res_list(0);
  this->srs_sched.handle_positioning_measurement_request(
      make_positioning_cell_request(rnti, to_du_ue_index(0), to_du_cell_index(0), ue_srs_res));
  ASSERT_TRUE(is_positioning_being_requested());

  // Positioning stops being requested.
  this->srs_sched.handle_positioning_measurement_stop(rnti);
  ASSERT_FALSE(is_positioning_being_requested());
}

TEST_F(srs_positioning_scheduler_test, when_neighbor_cell_ue_positioning_is_requested_then_srs_pdu_contains_request)
{
  constexpr rnti_t pos_rnti = rnti_t::MIN_RESERVED_RNTI;

  // Initiate Positioning measurement.
  sched_ue_creation_request_message dummy_ue_req = create_sched_ue_creation_request_for_srs_cfg(
      cfg_mng.get_default_ue_config_request(), srs_period, cell_cfg.params.tdd_cfg);
  const ue_rrm_config&    dummy_rrm  = dummy_ue_req.cfg.cells.value().front().ded->rrm;
  const srs_resource_list ue_srs_res = make_srs_res_list(*cell_srs, *dummy_rrm.srs);
  this->srs_sched.handle_positioning_measurement_request(
      make_positioning_cell_request(pos_rnti, std::nullopt, to_du_cell_index(0), ue_srs_res));

  // Positioning is being requested.
  const auto* pdu = this->next_srs_info(pos_rnti);
  ASSERT_NE(pdu, nullptr);
  ASSERT_TRUE(pdu->positioning_report_requested);

  // Stop positioning.
  this->srs_sched.handle_positioning_measurement_stop(pos_rnti);

  // Positioning stops being requested.
  // Note: given that some SRS were already scheduled in the grid, we have a transition period where SRSs are scheduled
  // but without positioning.
  constexpr unsigned max_pdu_count = 6;
  unsigned           count         = 0;
  for (; count != max_pdu_count; ++count) {
    pdu = this->next_srs_info(pos_rnti);
    if (pdu != nullptr) {
      ASSERT_FALSE(pdu->positioning_report_requested);
    } else {
      break;
    }
  }
  ASSERT_LT(count, max_pdu_count);
}

TEST_F(srs_positioning_scheduler_test,
       when_positioning_of_one_ue_starts_or_stops_then_srs_pdus_of_other_ues_keep_their_flag)
{
  constexpr rnti_t rnti_a = to_rnti(0x4601);
  constexpr rnti_t rnti_b = to_rnti(0x4602);
  add_ue(srs_period, to_du_ue_index(0), rnti_a);
  add_ue(srs_period, to_du_ue_index(1), rnti_b);
  const srs_resource_list srs_res_a = get_ue_srs_res_list(0);
  const srs_resource_list srs_res_b = get_ue_srs_res_list(1);

  // Runs the scheduler and returns the positioning flags seen on the SRS PDUs of each UE.
  auto run_slots = [this](unsigned nof_slots) {
    std::vector<bool> flags_a;
    std::vector<bool> flags_b;
    for (unsigned i = 0; i != nof_slots; ++i) {
      this->srs_sched.run_slot(this->res_grid);
      for (const auto& pdu : res_grid[0].result_reader().ul().srss()) {
        if (pdu.crnti == rnti_a) {
          flags_a.push_back(pdu.positioning_report_requested);
        } else if (pdu.crnti == rnti_b) {
          flags_b.push_back(pdu.positioning_report_requested);
        }
      }
      slot_indication(++current_sl_tx);
    }
    return std::make_pair(flags_a, flags_b);
  };
  const unsigned nof_slots = static_cast<unsigned>(srs_period) * 4;

  // Measuring UE A does not flag the SRS of UE B.
  srs_sched.handle_positioning_measurement_request(
      make_positioning_cell_request(rnti_a, to_du_ue_index(0), to_du_cell_index(0), srs_res_a));
  auto [flags_a, flags_b] = run_slots(nof_slots);
  ASSERT_FALSE(flags_a.empty());
  ASSERT_FALSE(flags_b.empty());
  EXPECT_TRUE(std::all_of(flags_a.begin(), flags_a.end(), [](bool f) { return f; }));
  EXPECT_TRUE(std::none_of(flags_b.begin(), flags_b.end(), [](bool f) { return f; }));

  // Starting UE B and stopping UE A does not clear the flag of the SRS already scheduled for UE B.
  srs_sched.handle_positioning_measurement_request(
      make_positioning_cell_request(rnti_b, to_du_ue_index(1), to_du_cell_index(0), srs_res_b));
  srs_sched.handle_positioning_measurement_stop(rnti_a);
  std::tie(flags_a, flags_b) = run_slots(nof_slots);
  ASSERT_FALSE(flags_b.empty());
  EXPECT_TRUE(std::all_of(flags_b.begin(), flags_b.end(), [](bool f) { return f; }));
  EXPECT_TRUE(std::none_of(flags_a.begin(), flags_a.end(), [](bool f) { return f; }));
}

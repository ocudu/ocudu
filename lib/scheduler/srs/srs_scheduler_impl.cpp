// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "srs_scheduler_impl.h"
#include "../cell/resource_grid.h"
#include "ocudu/ocudulog/ocudulog.h"
#include "ocudu/ran/srs/srs_bandwidth_configuration.h"
#include "ocudu/scheduler/sched_consts.h"
#include <numeric>

using namespace ocudu;

// Checks if 2 periodic SRS resources of the SRS configuration fall in the same slot.
static bool has_periodic_srs_resources_in_same_slot(const srs_config& srs_cfg)
{
  const auto& res_list = srs_cfg.srs_res_list;
  for (auto res_it = res_list.begin(); res_it != res_list.end(); ++res_it) {
    if (not res_it->periodicity_and_offset.has_value()) {
      continue;
    }
    for (auto other_it = std::next(res_it); other_it != res_list.end(); ++other_it) {
      if (not other_it->periodicity_and_offset.has_value()) {
        continue;
      }
      const auto& res   = res_it->periodicity_and_offset.value();
      const auto& other = other_it->periodicity_and_offset.value();
      // Two resources with periods P1, P2 and offsets O1, O2 share a slot if and only if O1 = O2 mod gcd(P1, P2).
      const unsigned period_gcd = std::gcd(static_cast<unsigned>(res.period), static_cast<unsigned>(other.period));
      if (res.offset % period_gcd == other.offset % period_gcd) {
        return true;
      }
    }
  }
  return false;
}

// Helper to generate an SRS info PDU for a given SRS resource.
static srs_info create_srs_pdu(rnti_t                          rnti,
                               const bwp_configuration&        ul_bwp_cfg,
                               const srs_config::srs_resource& srs_res_cfg,
                               bool                            pos_meas_requested)
{
  srs_info pdu;
  pdu.crnti             = rnti;
  pdu.bwp_cfg           = &ul_bwp_cfg;
  pdu.nof_antenna_ports = static_cast<uint8_t>(srs_res_cfg.nof_ports);

  const unsigned nof_symbs_per_slot = get_nsymb_per_slot(ul_bwp_cfg.cp);
  const unsigned starting_symb      = nof_symbs_per_slot - srs_res_cfg.res_mapping.start_pos - 1;
  pdu.symbols.set(starting_symb, starting_symb + static_cast<unsigned>(srs_res_cfg.res_mapping.nof_symb));
  pdu.nof_repetitions = srs_res_cfg.res_mapping.rept_factor;

  pdu.config_index         = srs_res_cfg.freq_hop.c_srs;
  pdu.sequence_id          = srs_res_cfg.sequence_id;
  pdu.bw_index             = srs_res_cfg.freq_hop.b_srs;
  pdu.tx_comb              = srs_res_cfg.tx_comb.size;
  pdu.comb_offset          = srs_res_cfg.tx_comb.tx_comb_offset;
  pdu.cyclic_shift         = srs_res_cfg.tx_comb.tx_comb_cyclic_shift;
  pdu.freq_position        = srs_res_cfg.freq_domain_pos;
  pdu.freq_shift           = srs_res_cfg.freq_domain_shift;
  pdu.freq_hopping         = srs_res_cfg.freq_hop.b_hop;
  pdu.group_or_seq_hopping = srs_res_cfg.grp_or_seq_hop;
  pdu.resource_type        = srs_res_cfg.res_type;

  pdu.t_srs_period = srs_res_cfg.periodicity_and_offset.value().period;
  pdu.t_offset     = srs_res_cfg.periodicity_and_offset.value().offset;

  pdu.normalized_channel_iq_matrix_requested = true;
  pdu.positioning_report_requested           = pos_meas_requested;

  return pdu;
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

srs_scheduler_impl::srs_scheduler_impl(const cell_configuration& cell_cfg_, ue_cell_repository& ue_cell_db_) :
  cell_cfg(cell_cfg_), ue_cell_db(ue_cell_db_), logger(ocudulog::fetch_basic_logger("SCHED"))
{
  // Max size of the SRS resource slot wheel, dimensioned based on the maximum SRS periods.
  periodic_srs_slot_wheel.resize(static_cast<unsigned>(srs_periodicity::sl2560));

  // Pre-reserve space for the UEs that will be added.
  updated_ues.reserve(cell_cfg.max_nof_ue_contexts);
}

srs_scheduler_impl::~srs_scheduler_impl() = default;

/////////////////////          Public functions        ////////////////////////////

void srs_scheduler_impl::run_slot(cell_resource_allocator& cell_alloc)
{
  // Initial allocation: we allocate opportunities all over the grid.
  schedule_updated_ues_srs(cell_alloc);

  // Only allocate in the farthest slot in the grid. The allocation in the first slots of the grid has been completed by
  // the previous function.
  schedule_slot_srs(cell_alloc[cell_alloc.max_ul_slot_alloc_delay]);
}

void srs_scheduler_impl::stop()
{
  updated_ues.clear();
  for (auto& sl : periodic_srs_slot_wheel) {
    sl.clear();
  }
  pending_pos_requests.clear();
}

void srs_scheduler_impl::add_ue(const ue_cell_configuration& ue_cfg)
{
  add_ue_to_grid(ue_cfg, false);
}

void srs_scheduler_impl::add_ue_to_grid(const ue_cell_configuration& ue_cfg, bool is_reconf)
{
  if (ue_cfg.init_bwp().ul.ded() == nullptr or not ue_cfg.init_bwp().ul.ded()->srs_cfg.has_value()) {
    return;
  }
  const srs_config& srs_cfg = ue_cfg.init_bwp().ul.ded()->srs_cfg.value();

  auto get_srs_res_with_id = [&srs_cfg](unsigned srs_res_id) {
    return std::find_if(
        srs_cfg.srs_res_list.begin(),
        srs_cfg.srs_res_list.end(),
        [srs_res_id](const srs_config::srs_resource& srs_res) { return srs_res.id.ue_res_id == srs_res_id; });
  };

  for (const auto& srs_res_set : srs_cfg.srs_res_set_list) {
    // This scheduler is only for periodic SRS resources.
    if (not std::holds_alternative<srs_config::srs_resource_set::periodic_resource_type>(srs_res_set.res_type)) {
      continue;
    }

    for (const auto& srs_res_id : srs_res_set.srs_res_id_list) {
      const auto* srs_res = get_srs_res_with_id(srs_res_id);

      if (srs_res == srs_cfg.srs_res_list.end()) {
        logger.error("rnti={} SRS resource set id={} has an invalid SRS resource ID {}",
                     ue_cfg.crnti,
                     fmt::underlying(srs_res_set.id),
                     fmt::underlying(srs_res_id));
        continue;
      }
      // We assume that a periodic SRS resource set only contains periodic SRS resources. This has been checked in the
      // scheduler configuration validator.
      ocudu_sanity_check(srs_res->periodicity_and_offset.has_value(),
                         "rnti={}: Periodicity and offset not set for SRS resource ID={}",
                         ue_cfg.crnti,
                         fmt::underlying(srs_res->id.ue_res_id));
      // If the resource cannot be added, add_resource() logs it and the UE has no periodic SRS for this resource.
      (void)add_resource(ue_cfg.crnti,
                         srs_res->periodicity_and_offset.value().period,
                         srs_res->periodicity_and_offset.value().offset,
                         srs_res->id.ue_res_id);
    }
  }

  // Register the UE in the list of recently configured UEs.
  // Note: We skip this step during RRC Reconfiguration because it would involve cancelling already scheduled SRSs
  // in the grid. While we don't fully support this feature, we leave the old SRSs in the grid. The worst that
  // can happen is some misdetected SRSs for a short period of time.
  if (not is_reconf) {
    updated_ues.push_back({ue_cfg.crnti, ue_update::type_t::new_ue});
  }
}

void srs_scheduler_impl::rem_ue(const ue_cell_configuration& ue_cfg)
{
  if (ue_cfg.init_bwp().ul.ded() == nullptr or not ue_cfg.init_bwp().ul.ded()->srs_cfg.has_value()) {
    return;
  }
  const srs_config& srs_cfg = ue_cfg.init_bwp().ul.ded()->srs_cfg.value();

  auto get_srs_res_with_id = [&srs_cfg](unsigned srs_res_id) {
    return std::find_if(
        srs_cfg.srs_res_list.begin(),
        srs_cfg.srs_res_list.end(),
        [srs_res_id](const srs_config::srs_resource& srs_res) { return srs_res.id.ue_res_id == srs_res_id; });
  };

  for (const auto& srs_res_set : srs_cfg.srs_res_set_list) {
    if (not std::holds_alternative<srs_config::srs_resource_set::periodic_resource_type>(srs_res_set.res_type)) {
      continue;
    }

    for (const auto& srs_res_id : srs_res_set.srs_res_id_list) {
      const auto* srs_res = get_srs_res_with_id(srs_res_id);

      if (srs_res == srs_cfg.srs_res_list.end()) {
        logger.error("rnti={} SRS resource set id={} has an invalid SRS resource ID {}",
                     ue_cfg.crnti,
                     fmt::underlying(srs_res_set.id),
                     fmt::underlying(srs_res_id));
        continue;
      }
      // We assume that a periodic SRS resource set only contains periodic SRS resources. This has been checked in the
      // scheduler configuration validator.
      ocudu_sanity_check(srs_res->periodicity_and_offset.has_value(),
                         "rnti={}: Periodicity and offset not set for SRS resource ID={}",
                         ue_cfg.crnti,
                         fmt::underlying(srs_res->id.ue_res_id));
      rem_resource(ue_cfg.crnti,
                   srs_res->periodicity_and_offset.value().period,
                   srs_res->periodicity_and_offset.value().offset,
                   srs_res->id.ue_res_id);
    }
  }
}

void srs_scheduler_impl::reconf_ue(const ue_cell_configuration& new_ue_cfg, const ue_cell_configuration& old_ue_cfg)
{
  if (new_ue_cfg.init_bwp().ul.ded() != nullptr and old_ue_cfg.init_bwp().ul.ded() != nullptr and
      new_ue_cfg.init_bwp().ul.ded()->srs_cfg.has_value() and old_ue_cfg.init_bwp().ul.ded()->srs_cfg.has_value()) {
    // Both old and new UE config have SRS config.
    const auto& new_srs_cfg = new_ue_cfg.init_bwp().ul.ded()->srs_cfg.value();
    const auto& old_srs_cfg = old_ue_cfg.init_bwp().ul.ded()->srs_cfg.value();

    if (new_srs_cfg.srs_res_set_list == old_srs_cfg.srs_res_set_list and
        new_srs_cfg.srs_res_list == old_srs_cfg.srs_res_list) {
      // Nothing changed.
      return;
    }
  }

  rem_ue(old_ue_cfg);
  add_ue_to_grid(new_ue_cfg, true);
}

void srs_scheduler_impl::handle_positioning_measurement_request(
    const positioning_measurement_request::cell_info& cell_req)
{
  ocudu_assert(cell_req.cell_index == cell_cfg.cell_index,
               "Received positioning request for wrong cell: expected {}, got {}",
               cell_cfg.cell_index,
               cell_req.cell_index);

  // Ensure uniqueness of RNTI in the \c pending_pos_requests.
  if (std::any_of(pending_pos_requests.begin(),
                  pending_pos_requests.end(),
                  [&cell_req](const positioning_measurement_request::cell_info& prev_req) {
                    return prev_req.pos_rnti == cell_req.pos_rnti;
                  })) {
    // Avoid more than one positioning request per C-RNTI.
    logger.info("rnti={}: Positioning measurement request discarded. Cause: A previous request with the same RNTI is "
                "currently active",
                cell_req.pos_rnti);
    return;
  }

  if (cell_req.ue_index.has_value()) {
    // It is a positioning request for a connected UE.
    const ue_cell* ue_cc = ue_cell_db.find(cell_req.ue_index.value());
    if (ue_cc == nullptr) {
      logger.warning("ue={}: Positioning measurement request discarded. Cause: Non-existent UE",
                     cell_req.ue_index.value());
      return;
    }
    if (ue_cc->rnti() != cell_req.pos_rnti) {
      logger.warning("ue={}: Positioning measurement request discarded. Cause: Incorrect C-RNTI",
                     cell_req.ue_index.value());
      return;
    }
    ocudu_sanity_check(ue_cc->is_pcell(), "The SRS of a UE is only scheduled in its PCell");
    const auto* ul_cfg = ue_cc->cfg().init_bwp().ul.ded();

    if (ul_cfg == nullptr or not ul_cfg->srs_cfg.has_value()) {
      logger.warning("ue={}: Positioning measurement request discarded. Cause: UE has no configured SRS config",
                     cell_req.ue_index.value());
      return;
    }

    // Register positioning request.
    updated_ues.push_back({cell_req.pos_rnti, ue_update::type_t::positioning_request});
    pending_pos_requests.push_back(cell_req);
  } else {
    // It is a positioning measurement for a UE of another cell.
    ocudu_assert(not is_crnti(cell_req.pos_rnti),
                 "UEs of neighbor cells should be represented by RNTIs in the reserved range");

    // The scheduler keeps MAX_SRS_POS_PDUS_PER_SLOT SRS PDUs per slot for these measurements, one per reserved RNTI of
    // the MAC. A request with 2 periodic SRS resources in the same slot would take the PDUs kept for another request.
    if (has_periodic_srs_resources_in_same_slot(cell_req.srs_to_measure)) {
      logger.warning("rnti={}: Positioning measurement request discarded. Cause: More than one periodic SRS resource "
                     "to measure in the same slot",
                     cell_req.pos_rnti);
      return;
    }

    // Add SRS config to slot wheel.
    bool res_added = false;
    for (auto res_it  = cell_req.srs_to_measure.srs_res_list.begin(),
              res_end = cell_req.srs_to_measure.srs_res_list.end();
         res_it != res_end;
         ++res_it) {
      if (not res_it->periodicity_and_offset.has_value()) {
        // Only periodic SRSs are handled at the moment in this scheduler.
        continue;
      }
      if (not add_resource(cell_req.pos_rnti,
                           res_it->periodicity_and_offset.value().period,
                           res_it->periodicity_and_offset.value().offset,
                           res_it->id.ue_res_id)) {
        // Remove the resources of this request that were already added, so that the request leaves no trace.
        for (auto added_it = cell_req.srs_to_measure.srs_res_list.begin(); added_it != res_it; ++added_it) {
          if (added_it->periodicity_and_offset.has_value()) {
            rem_resource(cell_req.pos_rnti,
                         added_it->periodicity_and_offset.value().period,
                         added_it->periodicity_and_offset.value().offset,
                         added_it->id.ue_res_id);
          }
        }
        logger.warning("rnti={}: Positioning measurement request discarded. Cause: The SRS to measure does not fit "
                       "in the SRS slot wheel",
                       cell_req.pos_rnti);
        return;
      }
      res_added = true;
      logger.debug("rnti={}: neighbor cell UE's SRS for positioning added to SRS scheduler", cell_req.pos_rnti);
    }
    ocudu_assert(res_added, "Invalid positioning measurement request for rnti={}", cell_req.pos_rnti);

    // Register positioning request.
    pending_pos_requests.push_back(cell_req);
    updated_ues.push_back({cell_req.pos_rnti, ue_update::type_t::positioning_request});
  }

  return;
}

void srs_scheduler_impl::handle_positioning_measurement_stop(rnti_t pos_rnti)
{
  auto it = std::find_if(
      pending_pos_requests.begin(),
      pending_pos_requests.end(),
      [pos_rnti](const positioning_measurement_request::cell_info& prev_req) { return prev_req.pos_rnti == pos_rnti; });
  if (it == pending_pos_requests.end()) {
    logger.warning("rnti={}: Positioning measurement could not be stopped. Cause: No matching positioning procedure "
                   "for the same RNTI",
                   pos_rnti);
    return;
  }

  if (not it->ue_index.has_value()) {
    // Case of positioning for a neighbor cell UE.
    for (const auto& srs_res : it->srs_to_measure.srs_res_list) {
      if (not srs_res.periodicity_and_offset.has_value()) {
        // Only the periodic SRS resources were added to the slot wheel.
        continue;
      }
      rem_resource(it->pos_rnti,
                   srs_res.periodicity_and_offset.value().period,
                   srs_res.periodicity_and_offset.value().offset,
                   srs_res.id.ue_res_id);
    }
  }

  // Update allocated SRSs.
  updated_ues.push_back({pos_rnti, ue_update::type_t::positioning_stop});

  // Remove positioning request from pending list.
  pending_pos_requests.erase(it);
}

/////////////////////          Private functions        ////////////////////////////

void srs_scheduler_impl::schedule_slot_srs(ocudu::cell_slot_resource_allocator& slot_alloc)
{
  // For the provided slot, check if there are any pending SRS resources to allocate, and allocate them.
  auto& slot_srss = periodic_srs_slot_wheel[slot_alloc.slot.count() % periodic_srs_slot_wheel.size()];
  for (auto srs_info_it : slot_srss) {
    allocate_srs_opportunity(slot_alloc, srs_info_it);
  }
}

void srs_scheduler_impl::schedule_updated_ues_srs(cell_resource_allocator& cell_alloc)
{
  if (not updated_ues.empty()) {
    // Schedule SRS up to the farthest slot.
    for (unsigned n = 0; n != cell_alloc.max_ul_slot_alloc_delay; ++n) {
      cell_slot_resource_allocator& slot_alloc = cell_alloc[n];
      auto& slot_srss = periodic_srs_slot_wheel[(cell_alloc.slot_tx() + n).count() % periodic_srs_slot_wheel.size()];

      // Positioning was requested/stopped. Set positioning flag for already allocated PDUs in the grid.
      for (const ue_update& ue_upd : updated_ues) {
        if (ue_upd.type == ue_update::type_t::positioning_stop or
            ue_upd.type == ue_update::type_t::positioning_request) {
          for (auto& pdu : slot_alloc.result_builder().ul().srss()) {
            // Several positioning measurements can run at the same time, so only the PDUs of this RNTI change.
            if (pdu.crnti == ue_upd.rnti) {
              pdu.positioning_report_requested = ue_upd.type == ue_update::type_t::positioning_request;
            }
          }
        }
      }

      // Note: Allocations in slots closer than SCHEDULER_MAX_K2 are skipped, as UL grants for them may already have
      // been scheduled in a previous slot_indication call (PUSCH k2 can be as large as SCHEDULER_MAX_K2), before this
      // SRS resource existed. Allocating into them now would risk a resource collision with those already-committed
      // grants.
      if (n < SCHEDULER_MAX_K2) {
        continue;
      }

      // For all the periodic SRS info element at this slot, allocate only those that belong to the UE updated_ues.
      for (const periodic_srs_info& srs : slot_srss) {
        auto ue_it =
            std::find_if(updated_ues.begin(), updated_ues.end(), [&srs](const auto& u) { return u.rnti == srs.rnti; });
        if (ue_it == updated_ues.end()) {
          continue;
        }
        if (ue_it->type == ue_update::type_t::new_ue) {
          // New UE was created. Add SRS PDUs to the grid.
          allocate_srs_opportunity(slot_alloc, srs);
        } else if (ue_it->type == ue_update::type_t::positioning_request and not is_crnti(ue_it->rnti)) {
          // It is an SRS positioning request for a neighbor cell. Allocate SRS opportunities in the grid.
          allocate_srs_opportunity(slot_alloc, srs);
        }
      }
    }

    // Clear the list of updated UEs.
    updated_ues.clear();
  }
}

bool srs_scheduler_impl::allocate_srs_opportunity(cell_slot_resource_allocator& slot_alloc,
                                                  const periodic_srs_info&      srs_opportunity) const
{
  slot_point sl_srs = slot_alloc.slot;

  if (slot_alloc.result_builder().ul().srss().full()) {
    logger.warning("cell={} c-rnti={}: SRS resource id={} cannot be allocated for slot={}. Cause: SRS list is full",
                   cell_cfg.cell_index,
                   srs_opportunity.rnti,
                   fmt::underlying(srs_opportunity.srs_res_id),
                   sl_srs);
    return false;
  }

  // Check if there is a pending positioning request.
  const positioning_measurement_request::cell_info* pos_req = nullptr;
  for (const auto& pending_req : pending_pos_requests) {
    if (pending_req.pos_rnti == srs_opportunity.rnti) {
      pos_req = &pending_req;
      break;
    }
  }

  span<const srs_config::srs_resource> srs_res_list;
  if (is_crnti(srs_opportunity.rnti)) {
    // SRS of UE connected to the cell.

    // Fetch UE cell.
    const ue_cell* ue_cc = get_ue_cell(srs_opportunity.rnti);
    if (ue_cc == nullptr) {
      logger.error("cell={} c-rnti={}: UE for which SRS is being scheduled was not found",
                   cell_cfg.cell_index,
                   srs_opportunity.rnti);
      return false;
    }

    if (not ue_cc->is_ul_enabled(sl_srs)) {
      logger.warning("cell={} c-rnti={}: slot={} for SRS resource id={} is being scheduled is not UL enabled",
                     cell_cfg.cell_index,
                     srs_opportunity.rnti,
                     sl_srs,
                     fmt::underlying(srs_opportunity.srs_res_id));
      return false;
    }

    srs_res_list = ue_cc->cfg().init_bwp().ul.ded()->srs_cfg.value().srs_res_list;

  } else {
    // SRS for UE of neighbor cell.
    ocudu_assert(pos_req != nullptr, "Positioning SRS requested for invalid C-RNTI");
    srs_res_list = pos_req->srs_to_measure.srs_res_list;
  }

  // Retrieve the SRS resource ID from the UE dedicated config.
  const srs_config::srs_resource* srs_res =
      std::find_if(srs_res_list.begin(), srs_res_list.end(), [&srs_opportunity](const srs_config::srs_resource& s) {
        return s.id.ue_res_id == srs_opportunity.srs_res_id;
      });

  if (srs_res == srs_res_list.end()) {
    logger.warning("cell={} c-rnti={}: SRS resource id={} cannot be allocated for slot={}. Cause: SRS resource not "
                   "found in UE ded. config",
                   cell_cfg.cell_index,
                   srs_opportunity.rnti,
                   fmt::underlying(srs_opportunity.srs_res_id),
                   sl_srs);
    return false;
  }

  const bwp_configuration& ul_bwp_cfg         = cell_cfg.params.ul_cfg_common.init_ul_bwp.generic_params;
  const unsigned           nof_symbs_per_slot = get_nsymb_per_slot(ul_bwp_cfg.cp);
  const unsigned           starting_symb      = nof_symbs_per_slot - srs_res->res_mapping.start_pos - 1;
  // Fill only the RBs actually used by the SRS resource; this avoids the SRS symbols spuriously colliding with the
  // common PUCCH resources located at the edges of the UL BWP.
  // Note: We do not check for collisions because SRSs of multiple UEs can use the same RBs and symbols.
  const std::optional<srs_configuration> srs_bw_cfg =
      srs_configuration_get(srs_res->freq_hop.c_srs, srs_res->freq_hop.b_srs);
  ocudu_assert(srs_bw_cfg.has_value(), "Invalid SRS bandwidth configuration");
  const crb_interval srs_crbs{srs_res->freq_domain_shift, srs_res->freq_domain_shift + srs_bw_cfg.value().m_srs};
  const grant_info   srs_grant{
      ul_bwp_cfg.scs,
      ofdm_symbol_range{starting_symb, starting_symb + static_cast<unsigned>(srs_res->res_mapping.nof_symb)},
      srs_crbs};
  slot_alloc.ul_res_grid.fill(srs_grant);

  // Add SRS PDU into results.
  [[maybe_unused]] const srs_info* pdu = slot_alloc.result_builder().ul().srss().emplace_back(
      create_srs_pdu(srs_opportunity.rnti, ul_bwp_cfg, *srs_res, pos_req != nullptr));
  ocudu_assert(pdu != nullptr, "c-rnti={}: Failed to allocate SRS PDU", srs_opportunity.rnti);

  return true;
}

bool srs_scheduler_impl::add_resource(rnti_t                 crnti,
                                      srs_periodicity        res_period,
                                      unsigned               res_offset,
                                      srs_config::srs_res_id res_id)
{
  // The resource takes one element in each slot of the periodic SRS slot wheel that it maps to.
  auto srs_period = static_cast<unsigned>(res_period);
  // The wheel is indexed by DL slot, the SRS period/offset by UE UL slot.
  const unsigned wheel_start = cell_cfg.ue_ul_to_dl_slot_offset(res_offset, srs_period);
  const unsigned wheel_size  = periodic_srs_slot_wheel.size();

  // The resource is added to all its slots or to none, so that it is either always or never scheduled. Check all the
  // slots first.
  for (unsigned wheel_offset = wheel_start; wheel_offset < wheel_size; wheel_offset += srs_period) {
    const auto& slot_wheel = periodic_srs_slot_wheel[wheel_offset];

    if (std::any_of(slot_wheel.begin(), slot_wheel.end(), [crnti, res_id](const auto& r) {
          return r.rnti == crnti and r.srs_res_id == res_id;
        })) {
      logger.error("rnti={}: SRS resource id={} with period={} and offset={} already exists in the SRS slot wheel",
                   crnti,
                   fmt::underlying(res_id),
                   fmt::underlying(res_period),
                   res_offset);
      return false;
    }
    if (slot_wheel.full()) {
      // Not expected: the cell's UEs all use the cell's SRS period, so a slot holds the resources of a single offset,
      // which the SRS resource manager caps at MAX_SRS_PDUS_PER_SLOT - MAX_SRS_POS_PDUS_PER_SLOT. Positioning
      // measurements of UEs of other cells add at most MAX_SRS_POS_PDUS_PER_SLOT, as the MAC has that many reserved
      // RNTIs per cell and each request has at most one periodic SRS resource per slot. If this happens, one of these
      // limits is broken.
      logger.error("rnti={}: SRS resource id={} with period={} and offset={} discarded. Cause: The SRS slot wheel is "
                   "full at slot index {}",
                   crnti,
                   fmt::underlying(res_id),
                   fmt::underlying(res_period),
                   res_offset,
                   wheel_offset);
      return false;
    }
  }

  for (unsigned wheel_offset = wheel_start; wheel_offset < wheel_size; wheel_offset += srs_period) {
    periodic_srs_slot_wheel[wheel_offset].push_back(periodic_srs_info{crnti, res_id});
  }
  return true;
}

void srs_scheduler_impl::rem_resource(rnti_t                 crnti,
                                      srs_periodicity        res_period,
                                      unsigned               res_offset,
                                      srs_config::srs_res_id res_id)
{
  // For each offset in the periodic SRS slot wheel. The registration was shifted by k_mac in add_resource().
  auto           srs_period     = static_cast<unsigned>(res_period);
  const unsigned wheel_start    = cell_cfg.ue_ul_to_dl_slot_offset(res_offset, srs_period);
  unsigned       nof_slots      = 0;
  unsigned       nof_slots_miss = 0;
  for (unsigned wheel_offset = wheel_start, wheel_size = periodic_srs_slot_wheel.size(); wheel_offset < wheel_size;
       wheel_offset += srs_period) {
    auto& slot_wheel = periodic_srs_slot_wheel[wheel_offset];
    ++nof_slots;

    // Check if the UE-SRS resource element is still in the slot wheel.
    auto* it = std::find_if(slot_wheel.begin(), slot_wheel.end(), [crnti, res_id](const auto& r) {
      return r.rnti == crnti and r.srs_res_id == res_id;
    });

    if (it == slot_wheel.end()) {
      ++nof_slots_miss;
      continue;
    }

    // Overwrite the resource with the last element and drop the last one, to avoid an O(N) removal.
    *it = slot_wheel.back();
    slot_wheel.pop_back();
  }

  if (nof_slots_miss == nof_slots) {
    // The resource was never added, e.g. because add_resource() discarded it.
    logger.warning("rnti={}: No SRS resource id={} with period={} and offset={} found in the SRS slot wheel during "
                   "removal",
                   crnti,
                   fmt::underlying(res_id),
                   fmt::underlying(res_period),
                   res_offset);
  } else if (nof_slots_miss != 0) {
    // add_resource() adds a resource to all its slots or to none, so the wheel is inconsistent.
    logger.error("rnti={}: SRS resource id={} with period={} and offset={} missing from {} of its {} slots in the SRS "
                 "slot wheel during removal",
                 crnti,
                 fmt::underlying(res_id),
                 fmt::underlying(res_period),
                 res_offset,
                 nof_slots_miss,
                 nof_slots);
  }
}

/////////////////////          Helper functions        ////////////////////////////

const ue_cell* srs_scheduler_impl::get_ue_cell(rnti_t rnti) const
{
  return ue_cell_db.find_by_rnti(rnti);
}

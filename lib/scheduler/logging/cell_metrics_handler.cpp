// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "cell_metrics_handler.h"
#include "../config/cell_configuration.h"
#include "../uci_scheduling/uci_indication_selector.h"
#include "ocudu/ocudulog/ocudulog.h"
#include "ocudu/ran/prach/rach_config_common.h"
#include "ocudu/ran/resource_allocation/rb_bitmap.h"
#include "ocudu/ran/slot_point.h"
#include "ocudu/scheduler/result/sched_result.h"
#include "ocudu/scheduler/scheduler_rach_handler.h"
#include <algorithm>
#include <cmath>

using namespace ocudu;

namespace {

class null_metrics_notifier final : public scheduler_cell_metrics_notifier
{
private:
  scheduler_cell_metrics& get_next() override { return null_report; }

  void commit(scheduler_cell_metrics& report) override
  {
    // do nothing
    null_report.ue_metrics.clear();
    null_report.events.clear();
  }
  bool is_sched_report_required(slot_point_extended sl_tx) const override { return false; }

  scheduler_cell_metrics null_report{};
};

} // namespace

static null_metrics_notifier null_notifier;

cell_metrics_handler::cell_metrics_handler(
    const cell_configuration&                                                      cell_cfg_,
    const std::optional<sched_cell_configuration_request_message::metrics_config>& metrics_cfg) :
  notifier(metrics_cfg.has_value() and metrics_cfg->notifier != nullptr ? *metrics_cfg->notifier : null_notifier),
  cell_cfg(cell_cfg_),
  report_ue_metrics(not metrics_cfg.has_value() or metrics_cfg->report_ue_metrics),
  nof_slots_per_sf(get_nof_slots_per_subframe(cell_cfg.scs_common()))
{
  if (not enabled()) {
    return;
  }

  // Pre-reserve space.
  // Note: The metrics of a UE are addressed by DU UE index, which is not bounded by the number of UE contexts of the
  // cell, so the range of indexes is reserved separately.
  ues.reserve(cell_cfg.max_nof_ue_contexts, MAX_NOF_DU_UES);
  rnti_to_ue_index_lookup.reserve(cell_cfg.max_nof_ue_contexts);
  slices.reserve(MAX_NOF_RAN_SLICE_IDS, MAX_NOF_RAN_SLICE_IDS);
  removed_slices.reserve(MAX_NOF_RAN_SLICE_IDS);
  const unsigned pre_reserved_event_capacity =
      std::min(3U * cell_cfg.max_nof_ue_contexts, metrics_cfg->max_ue_events_per_report);
  pending_events.reserve(pre_reserved_event_capacity);
  unsigned tdd_period_slots = cell_cfg.is_tdd() ? nof_slots_per_tdd_period(*cell_cfg.params.tdd_cfg) : 0U;
  ul_prbs_used_per_tdd_slot_idx.resize(tdd_period_slots);
  dl_prbs_used_per_tdd_slot_idx.resize(tdd_period_slots);
  const auto ssb_indexes = cell_cfg.params.ssb_cfg.ssb_beams.transmitted_indexes();
  prach_preambles_per_ssb.resize(ssb_indexes.empty() ? 0U : ssb_indexes.back() + 1U);
}

cell_metrics_handler::~cell_metrics_handler() {}

bool cell_metrics_handler::enabled() const
{
  return &notifier != &null_notifier;
}

void cell_metrics_handler::handle_slice_creation(ran_slice_id_t                          slice_id,
                                                 const std::optional<rrm_policy_member>& member)
{
  if (not enabled()) {
    return;
  }

  slice_metric_context ctx;
  ctx.slice_id = slice_id;
  ctx.member   = member;
  slices.emplace(slice_id, ctx);
}

void cell_metrics_handler::handle_slice_removal(ran_slice_id_t slice_id)
{
  if (not enabled() or not slices.contains(slice_id)) {
    return;
  }

  // The capacity of the list is reserved, so slices removed beyond it in a report period are not reported.
  const slice_metric_context& s = slices[slice_id];
  if (removed_slices.size() < removed_slices.capacity()) {
    removed_slices.push_back(s.report());
  }
  slices.erase(slice_id);
}

void cell_metrics_handler::handle_slice_active_ues(ran_slice_id_t slice_id, unsigned nof_dl_ues, unsigned nof_ul_ues)
{
  if (not enabled() or not slices.contains(slice_id)) {
    return;
  }

  slice_metric_context& s = slices[slice_id];
  s.nof_active_ues_dl_sum += nof_dl_ues;
  s.nof_active_ues_ul_sum += nof_ul_ues;
  ++s.nof_active_ue_samples;
  s.max_active_ues_dl = std::max(s.max_active_ues_dl, nof_dl_ues);
  s.max_active_ues_ul = std::max(s.max_active_ues_ul, nof_ul_ues);
}

scheduler_slice_metrics cell_metrics_handler::slice_metric_context::report() const
{
  scheduler_slice_metrics r;
  r.slice_id            = slice_id.value();
  r.member              = member;
  r.tot_pdsch_prbs_used = tot_pdsch_prbs_used;
  r.tot_pusch_prbs_used = tot_pusch_prbs_used;
  r.max_active_ues_dl   = max_active_ues_dl;
  r.max_active_ues_ul   = max_active_ues_ul;
  if (nof_active_ue_samples > 0) {
    r.mean_active_ues_dl = static_cast<float>(nof_active_ues_dl_sum) / nof_active_ue_samples;
    r.mean_active_ues_ul = static_cast<float>(nof_active_ues_ul_sum) / nof_active_ue_samples;
  }
  return r;
}

cell_metrics_handler::slice_metric_context* cell_metrics_handler::find_slice(std::optional<uint8_t> ran_slice_id)
{
  if (not ran_slice_id.has_value() or not slices.contains(ran_slice_id_t{*ran_slice_id})) {
    return nullptr;
  }
  return &slices[ran_slice_id_t{*ran_slice_id}];
}

void cell_metrics_handler::handle_ue_creation(du_ue_index_t ue_index, rnti_t rnti, pci_t pcell_pci)
{
  if (not enabled()) {
    return;
  }

  ues.emplace(ue_index);
  ues[ue_index].rnti     = rnti;
  ues[ue_index].ue_index = ue_index;
  ues[ue_index].pci      = pcell_pci;
  rnti_to_ue_index_lookup.emplace(rnti, ue_index);

  if (pending_events.size() < pending_events.capacity()) {
    pending_events.push_back(
        scheduler_cell_event{last_slot_tx.without_hyper_sfn(), rnti, scheduler_cell_event::event_type::ue_add});
  } else {
    data.filtered_events_counter++;
  }
}

void cell_metrics_handler::handle_ue_reconfiguration(du_ue_index_t ue_index)
{
  if (not enabled()) {
    return;
  }
  if (pending_events.size() < pending_events.capacity()) {
    pending_events.push_back(scheduler_cell_event{
        last_slot_tx.without_hyper_sfn(), ues[ue_index].rnti, scheduler_cell_event::event_type::ue_reconf});
  } else {
    data.filtered_events_counter++;
  }
}

void cell_metrics_handler::handle_ue_deletion(du_ue_index_t ue_index)
{
  if (not enabled()) {
    return;
  }
  if (ues.contains(ue_index)) {
    ue_metric_context& ue   = ues[ue_index];
    const rnti_t       rnti = ue.rnti;

    if (pending_events.size() < pending_events.capacity()) {
      pending_events.push_back(
          scheduler_cell_event{last_slot_tx.without_hyper_sfn(), rnti, scheduler_cell_event::event_type::ue_rem});
    } else {
      data.filtered_events_counter++;
    }

    // Keep the UE context until the next periodic report so that the metrics accumulated since the last report (e.g.
    // CRC KOs) are reported instead of discarded on removal. The RNTI lookup is freed immediately so that it can be
    // reused by a new UE.
    rnti_to_ue_index_lookup.erase(rnti);
    ue.pending_removal = true;
  }
}

void cell_metrics_handler::handle_rach_indication(const rach_indication_message& msg)
{
  if (not enabled()) {
    return;
  }
  const rach_config_common& rach_cfg  = *cell_cfg.init_bwp.ul.rach_common();
  const unsigned            slot_diff = last_slot_tx.valid() ? last_slot_tx.without_hyper_sfn() - msg.slot_rx : 0;
  for (const auto& occ : msg.occasions) {
    data.total_prach_preambles += occ.preambles.size();
    data.sum_prach_delay_slots += slot_diff * occ.preambles.size();
    for (const auto& preamble : occ.preambles) {
      if (ra_helper::is_msga_cb_preamble(rach_cfg, static_cast<uint8_t>(preamble.preamble_id))) {
        ++data.two_step_prachs_detected;
      }
    }
  }
}

void cell_metrics_handler::handle_prach_ssb(ssb_id_t ssb_index, unsigned nof_preambles)
{
  if (not enabled()) {
    return;
  }
  if (ssb_index.value() < prach_preambles_per_ssb.size()) {
    prach_preambles_per_ssb[ssb_index.value()] += nof_preambles;
  }
}

void cell_metrics_handler::handle_msg3_crc_indication(const ul_crc_pdu_indication& crc_pdu)
{
  if (not enabled()) {
    return;
  }

  if (crc_pdu.tb_crc_success) {
    data.nof_msg3_ok++;
  } else {
    data.nof_msg3_nok++;
  }
}

void cell_metrics_handler::handle_msg3_dtx()
{
  if (not enabled()) {
    return;
  }
  data.nof_msg3_dtx++;
}

void cell_metrics_handler::handle_conres_timer_expired()
{
  if (not enabled()) {
    return;
  }
  data.nof_conres_timer_expired++;
}

void cell_metrics_handler::handle_conres_ce_never_acked()
{
  if (not enabled()) {
    return;
  }
  data.nof_conres_ce_never_acked++;
}

void cell_metrics_handler::handle_crc_indication(slot_point                   sl_rx,
                                                 const ul_crc_pdu_indication& crc_pdu,
                                                 units::bytes                 tbs)
{
  if (not enabled()) {
    return;
  }
  if (ues.contains(crc_pdu.ue_index)) {
    auto& u = ues[crc_pdu.ue_index];
    u.data.count_crc_acks += crc_pdu.tb_crc_success ? 1 : 0;
    ++u.data.count_crc_pdus;
    if (crc_pdu.ul_sinr_dB.has_value()) {
      ++u.data.nof_pusch_snr_reports;
      u.data.sum_pusch_snrs += crc_pdu.ul_sinr_dB.value();
    }
    if (crc_pdu.ul_rsrp_dBFS.has_value()) {
      ++u.data.nof_pusch_rsrp_reports;
      u.data.sum_pusch_rsrp += crc_pdu.ul_rsrp_dBFS.value();
    }
    if (crc_pdu.tb_crc_success) {
      u.data.sum_ul_tb_bytes += tbs.value();
    }
    if (crc_pdu.time_advance_offset.has_value()) {
      u.data.ta.update(crc_pdu.time_advance_offset.value().to_seconds());
      u.data.pusch_ta.update(crc_pdu.time_advance_offset.value().to_seconds());
    }
    u.data.sum_crc_delay_slots += last_slot_tx.without_hyper_sfn() - sl_rx;
    u.data.max_crc_delay_slots =
        std::max(static_cast<unsigned>(last_slot_tx.without_hyper_sfn() - sl_rx), u.data.max_crc_delay_slots);
  }
}

void cell_metrics_handler::handle_srs_indication(const srs_indication::srs_indication_pdu& srs_pdu, unsigned ri)
{
  if (not enabled()) {
    return;
  }
  if (ues.contains(srs_pdu.ue_index)) {
    auto& u = ues[srs_pdu.ue_index];
    if (srs_pdu.time_advance_offset.has_value()) {
      u.data.ta.update(srs_pdu.time_advance_offset.value().to_seconds());
      u.data.srs_ta.update(srs_pdu.time_advance_offset.value().to_seconds());
      u.data.ul_ri.update(ri);
    }
  }
}

void cell_metrics_handler::handle_pucch_sinr(ue_metric_context& u, float sinr)
{
  ++u.data.nof_pucch_snr_reports;
  u.data.sum_pucch_snrs += sinr;
}

void cell_metrics_handler::handle_csi_report(ue_metric_context& u, const csi_report_data& csi)
{
  // Add new CQI and RI observations if they are available in the CSI report.
  if (csi.first_tb_wideband_cqi.has_value()) {
    u.data.cqi.update(csi.first_tb_wideband_cqi->value());
  }
  if (csi.ri.has_value()) {
    u.data.dl_ri.update(csi.ri->value());
  }
}

void cell_metrics_handler::handle_uci_with_harq_ack(du_ue_index_t ue_index, slot_point sl_rx, bool pucch)
{
  if (ues.contains(ue_index)) {
    auto& u    = ues[ue_index];
    auto  diff = last_slot_tx.without_hyper_sfn() - sl_rx;
    if (pucch) {
      u.data.sum_pucch_harq_delay_slots += diff;
      u.data.max_pucch_harq_delay_slots = std::max(static_cast<unsigned>(diff), u.data.max_pucch_harq_delay_slots);
      ++u.data.count_pucch_harq_pdus;
    } else {
      u.data.sum_pusch_harq_delay_slots += diff;
      u.data.max_pusch_harq_delay_slots = std::max(static_cast<unsigned>(diff), u.data.max_pusch_harq_delay_slots);
      ++u.data.count_pusch_harq_pdus;
    }
  }
}

void cell_metrics_handler::handle_dl_harq_ack(du_ue_index_t ue_index, bool ack, units::bytes tbs)
{
  if (ues.contains(ue_index)) {
    auto& u = ues[ue_index];
    u.data.count_uci_harq_acks += ack ? 1 : 0;
    ++u.data.count_uci_harqs;
    if (ack) {
      u.data.sum_dl_tb_bytes += tbs.value();
    }
  }
}

void cell_metrics_handler::handle_harq_timeout(du_ue_index_t ue_index, bool is_dl)
{
  if (ues.contains(ue_index)) {
    auto& u = ues[ue_index];
    if (is_dl) {
      ++u.data.count_uci_harqs;
    } else {
      ++u.data.count_crc_pdus;
    }
  }
}

void cell_metrics_handler::handle_uci_pdu_indication(du_ue_index_t ue_index, const uci_action& action)
{
  if (not enabled()) {
    return;
  }
  if (ues.contains(ue_index)) {
    auto& u = ues[ue_index];

    if (action.ul_sinr_dB.has_value()) {
      handle_pucch_sinr(u, *action.ul_sinr_dB);
    }

    if (action.time_advance_offset.has_value()) {
      u.data.ta.update(action.time_advance_offset->to_seconds());
      u.data.pucch_ta.update(action.time_advance_offset->to_seconds());
    }

    if (not action.uci_valid and not action.harq_ack_bits.empty()) {
      switch (action.type) {
        case uci_action::pdu_type::pucch_f0f1:
          ++u.data.nof_pucch_f0f1_invalid_harqs;
          break;
        case uci_action::pdu_type::pucch_f2f3f4:
          ++u.data.nof_pucch_f2f3f4_invalid_harqs;
          break;
        default:
          ++u.data.nof_pusch_invalid_harqs;
      }
    }

    if (action.csi.has_value()) {
      if (action.csi->valid) {
        handle_csi_report(u, action.csi.value());
      } else {
        if (action.type == uci_action::pdu_type::pucch_f2f3f4) {
          ++u.data.nof_pucch_f2f3f4_invalid_csis;
        } else {
          ++u.data.nof_pusch_invalid_csis;
        }
      }
    }
  }
}

void cell_metrics_handler::handle_sr_indication(du_ue_index_t ue_index, slot_point sr_slot)
{
  if (ues.contains(ue_index)) {
    auto& u = ues[ue_index];
    if (not u.oldest_unserved_sr_slot.valid()) {
      // Note: We only count the oldest unserved SR.
      u.oldest_unserved_sr_slot = sr_slot;
    }
    ++u.data.count_sr;
  }
}

void cell_metrics_handler::handle_ul_bsr_indication(const ul_bsr_indication_message& bsr)
{
  if (not enabled()) {
    return;
  }
  if (ues.contains(bsr.ue_index)) {
    auto& u = ues[bsr.ue_index];

    // Store last BSR.
    u.last_bsr = 0;
    // TODO: Handle different BSR formats.
    for (unsigned i = 0; i != bsr.reported_lcgs.size(); ++i) {
      u.last_bsr += bsr.reported_lcgs[i].nof_bytes;
    }
  }
}

void cell_metrics_handler::handle_ul_phr_indication(const ul_phr_indication_message& phr_ind)
{
  if (not enabled()) {
    return;
  }
  if (ues.contains(phr_ind.ue_index)) {
    auto& u = ues[phr_ind.ue_index];

    // Store last PHR.
    if (not phr_ind.phr.get_phr().empty()) {
      // Log the floor of the average of the PH interval. Integer division would round the negative averages up
      // instead, so that [-1, 0) dB would read 0 like [0, 1) dB.
      const interval<int> rg = phr_ind.phr.get_phr().front().ph;
      u.last_phr             = static_cast<int>(std::floor(0.5F * static_cast<float>(rg.start() + rg.stop())));
      auto diff              = last_slot_tx.without_hyper_sfn() - phr_ind.slot_rx;
      u.data.sum_ul_ce_delay_slots += diff;
      u.data.max_ul_ce_delay_slots = std::max(static_cast<unsigned>(diff), u.data.max_ul_ce_delay_slots);
      ++u.data.nof_ul_ces;
    }
  }
}

void cell_metrics_handler::handle_dl_buffer_state_indication(const dl_buffer_state_indication_message& dl_bs)
{
  if (not enabled()) {
    return;
  }
  if (ues.contains(dl_bs.ue_index)) {
    auto& u = ues[dl_bs.ue_index];

    if (dl_bs.lcid == LCID_SRB0 or dl_bs.lcid == LCID_SRB1) {
      if ((u.last_dl_bs[dl_bs.lcid] > 0) != (dl_bs.bs > 0)) {
        slot_point& oldest_bo_slot = u.oldest_positive_dl_bo_slot[dl_bs.lcid];
        if (dl_bs.bs > 0) {
          // Edge trigger from 0 -> positive.
          oldest_bo_slot = last_slot_tx.without_hyper_sfn();
        } else {
          // Edge trigger from positive -> 0.
          // Save latency and reset count.
          const unsigned flush_delay_slots = last_slot_tx.without_hyper_sfn() - oldest_bo_slot;
          if (dl_bs.lcid == LCID_SRB0) {
            u.data.max_dl_lcid0_flush_delay_slots = flush_delay_slots;
          } else {
            u.data.max_dl_lcid1_flush_delay_slots = flush_delay_slots;
          }
          oldest_bo_slot.clear();
        }
      }
    }

    // Store last DL buffer state.
    u.last_dl_bs[dl_bs.lcid] = dl_bs.bs;
  }
}

void cell_metrics_handler::handle_error_indication()
{
  ++data.error_indication_counter;
}

void cell_metrics_handler::handle_late_dl_harqs()
{
  ++data.nof_failed_pdsch_allocs_late_harqs;
}

void cell_metrics_handler::handle_late_ul_harqs()
{
  ++data.nof_failed_pusch_allocs_late_harqs;
}

void cell_metrics_handler::report_metrics()
{
  auto next_report = notifier.get_builder();

  // In microseconds, since a report may span less than a subframe, e.g. one slot when reports are late.
  const std::chrono::microseconds report_period{data.nof_slots * 1000U / last_slot_tx.nof_slots_per_subframe()};
  for (ue_metric_context& ue : ues) {
    // Compute statistics of the UE metrics and push the result to the report. This includes the final report of UEs
    // that were removed during this report period.
    next_report->ue_metrics.push_back(ue.compute_report(report_period, nof_slots_per_sf));
  }
  next_report->report_ue_metrics = report_ue_metrics;
  // Now that their final metrics have been reported, erase the UEs that were removed during this report period.
  for (auto it = ues.begin(); it != ues.end();) {
    if (it->pending_removal) {
      it = ues.erase(it);
    } else {
      ++it;
    }
  }
  next_report->events.swap(pending_events);
  for (slice_metric_context& s : slices) {
    next_report->slice_metrics.push_back(s.report());
    s.tot_pdsch_prbs_used   = 0;
    s.tot_pusch_prbs_used   = 0;
    s.nof_active_ues_dl_sum = 0;
    s.nof_active_ues_ul_sum = 0;
    s.nof_active_ue_samples = 0;
    s.max_active_ues_dl     = 0;
    s.max_active_ues_ul     = 0;
  }
  next_report->slice_metrics.insert(next_report->slice_metrics.end(), removed_slices.begin(), removed_slices.end());
  removed_slices.clear();

  next_report->nci = cell_cfg.nci;
  next_report->pci = cell_cfg.params.pci;
  // The window of slots for a report should be [start, stop) = [last_slot_tx + 1 - period, last_slot_tx + 1).
  // e.g. if the report period is 10, and we are at slot 0.9 (the last slot of the report), then the start slot is
  // 0.9 + 0.1 - 1.0 == 0.
  next_report->slot                  = last_slot_tx.without_hyper_sfn() + 1 - data.nof_slots;
  next_report->nof_slots             = data.nof_slots;
  next_report->nof_error_indications = data.error_indication_counter;
  next_report->average_decision_latency =
      next_report->nof_slots > 0 ? data.decision_latency_sum / next_report->nof_slots : std::chrono::microseconds{0};
  next_report->max_decision_latency               = data.max_decision_latency;
  next_report->max_decision_latency_slot          = data.max_decision_latency_slot;
  next_report->latency_histogram                  = data.decision_latency_hist;
  next_report->nof_prbs                           = cell_cfg.nof_dl_prbs; // TODO: to be removed from the report.
  next_report->nof_dl_slots                       = data.nof_dl_slots;
  next_report->nof_ul_slots                       = data.nof_ul_slots;
  next_report->total_prach_preambles              = data.total_prach_preambles;
  next_report->two_step_prachs_detected           = data.two_step_prachs_detected;
  next_report->dl_grants_count                    = data.nof_ue_pdsch_grants;
  next_report->ul_grants_count                    = data.nof_ue_pusch_grants;
  next_report->failed_dl_pdcch                    = data.failed_dl_pdcch;
  next_report->failed_ul_pdcch                    = data.failed_ul_pdcch;
  next_report->failed_common_dl_pdcch             = data.failed_common_dl_pdcch;
  next_report->failed_common_ul_pdcch             = data.failed_common_ul_pdcch;
  next_report->nof_failed_uci_allocs              = data.nof_failed_uci_allocs;
  next_report->failed_fallback_uci_allocs         = data.failed_fallback_uci_allocs;
  next_report->nof_msg3_ok                        = data.nof_msg3_ok;
  next_report->nof_msg3_nok                       = data.nof_msg3_nok;
  next_report->nof_msg3_dtx                       = data.nof_msg3_dtx;
  next_report->nof_conres_timer_expired           = data.nof_conres_timer_expired;
  next_report->nof_conres_ce_never_acked          = data.nof_conres_ce_never_acked;
  next_report->avg_prach_delay_slots              = data.total_prach_preambles > 0
                                                        ? std::optional{static_cast<float>(data.sum_prach_delay_slots) /
                                                           static_cast<float>(data.total_prach_preambles)}
                                                        : std::nullopt;
  next_report->nof_failed_pdsch_allocs_late_harqs = data.nof_failed_pdsch_allocs_late_harqs;
  next_report->nof_failed_pusch_allocs_late_harqs = data.nof_failed_pusch_allocs_late_harqs;
  next_report->nof_filtered_events                = data.filtered_events_counter;
  next_report->prach_preambles_per_ssb.assign(prach_preambles_per_ssb.begin(), prach_preambles_per_ssb.end());
  // Note: PUCCH is only allocated on full UL slots.
  next_report->pucch_tot_rb_usage_avg =
      data.nof_ul_slots > 0 ? static_cast<float>(data.pucch_rbs_used) / data.nof_ul_slots : 0;
  if (cell_cfg.is_tdd()) {
    const float nof_tdd_periods_per_metric_report =
        static_cast<float>(next_report->nof_slots) /
        static_cast<float>(nof_slots_per_tdd_period(*cell_cfg.params.tdd_cfg));

    for (unsigned rb_count : ul_prbs_used_per_tdd_slot_idx) {
      const auto avg_nof_rbs =
          static_cast<unsigned>(std::round(static_cast<float>(rb_count) / nof_tdd_periods_per_metric_report));
      next_report->pusch_prbs_used_per_tdd_slot_idx.push_back(avg_nof_rbs);
    }

    for (unsigned rb_count : dl_prbs_used_per_tdd_slot_idx) {
      const auto avg_nof_rbs =
          static_cast<unsigned>(std::round(static_cast<float>(rb_count) / nof_tdd_periods_per_metric_report));
      next_report->pdsch_prbs_used_per_tdd_slot_idx.push_back(avg_nof_rbs);
    }
  }
  // Reset cell-wide metric counters.
  data = {};
  std::fill(prach_preambles_per_ssb.begin(), prach_preambles_per_ssb.end(), 0U);

  // Clear the PRB vectors for the next report.
  for (unsigned& rb_count : ul_prbs_used_per_tdd_slot_idx) {
    rb_count = 0;
  }
  for (unsigned& rb_count : dl_prbs_used_per_tdd_slot_idx) {
    rb_count = 0;
  }

  // Report all UE metrics in a batch.
  // Note: next_report will be reset afterwards. However, we prefer to first commit before fetching a new report.
  next_report.reset();
}

void cell_metrics_handler::handle_slot_result(slot_point_extended       sl_tx,
                                              sched_slot_result_reader  slot_result,
                                              std::chrono::microseconds slot_decision_latency)
{
  if (OCUDU_UNLIKELY(not last_slot_tx.valid())) {
    data.nof_slots = 1;
  } else {
    data.nof_slots += sl_tx - last_slot_tx;
  }
  last_slot_tx = sl_tx;

  const auto dl_result = slot_result.dl();
  const auto ul_result = slot_result.ul();

  data.nof_ue_pdsch_grants += dl_result.ue_grants().size();
  for (const dl_msg_alloc& dl_grant : dl_result.ue_grants()) {
    auto it = rnti_to_ue_index_lookup.find(dl_grant.pdsch_cfg.rnti);
    if (it == rnti_to_ue_index_lookup.end()) {
      // UE not found.
      continue;
    }
    ue_metric_context& u = ues[it->second];
    for (const auto& cw : dl_grant.pdsch_cfg.codewords) {
      u.data.dl_mcs += cw.mcs_index.value();
      ++u.data.nof_dl_cws;
    }

    const unsigned grant_prbs = dl_grant.pdsch_cfg.rbs.nof_vrbs();
    u.data.tot_dl_prbs_used += grant_prbs;
    if (slice_metric_context* s = find_slice(dl_grant.context.ran_slice_id); s != nullptr) {
      s->tot_pdsch_prbs_used += grant_prbs;
    }
    if (not dl_prbs_used_per_tdd_slot_idx.empty()) {
      dl_prbs_used_per_tdd_slot_idx[last_slot_tx.count() % dl_prbs_used_per_tdd_slot_idx.size()] += grant_prbs;
    }
    u.last_dl_olla = dl_grant.context.olla_offset;
    if (u.data.last_pdsch_slot.valid()) {
      u.data.max_pdsch_distance_slots =
          std::max(static_cast<unsigned>(last_slot_tx.without_hyper_sfn() - u.data.last_pdsch_slot),
                   u.data.max_pdsch_distance_slots);
    }
    u.data.last_pdsch_slot = last_slot_tx.without_hyper_sfn();
  }

  data.nof_ue_pusch_grants += ul_result.puschs().size();
  for (const ul_sched_info& ul_grant : ul_result.puschs()) {
    auto it = rnti_to_ue_index_lookup.find(ul_grant.pusch_cfg.rnti);
    if (it == rnti_to_ue_index_lookup.end()) {
      // UE not found.
      continue;
    }
    const unsigned grant_prbs = ul_grant.pusch_cfg.rbs.nof_vrbs();
    ues[it->second].data.tot_ul_prbs_used += grant_prbs;
    if (slice_metric_context* s = find_slice(ul_grant.context.ran_slice_id); s != nullptr) {
      s->tot_pusch_prbs_used += grant_prbs;
    }
    if (not ul_prbs_used_per_tdd_slot_idx.empty()) {
      ul_prbs_used_per_tdd_slot_idx[last_slot_tx.count() % ul_prbs_used_per_tdd_slot_idx.size()] += grant_prbs;
    }
    ue_metric_context& u = ues[it->second];
    u.data.ul_mcs += ul_grant.pusch_cfg.mcs_index.value();
    u.last_ul_olla = ul_grant.context.olla_offset;
    if (u.oldest_unserved_sr_slot.valid()) {
      unsigned sr_to_pusch_delay = last_slot_tx.without_hyper_sfn() - u.oldest_unserved_sr_slot;
      u.data.sum_sr_to_pusch_delay_slots += sr_to_pusch_delay;
      u.data.max_sr_to_pusch_delay_slots = std::max(sr_to_pusch_delay, u.data.max_sr_to_pusch_delay_slots);
      u.oldest_unserved_sr_slot.clear();
      u.data.count_handled_sr++;
    }
    ++u.data.nof_puschs;
    if (u.data.last_pusch_slot.valid()) {
      u.data.max_pusch_distance_slots =
          std::max(static_cast<unsigned>(last_slot_tx.without_hyper_sfn() - u.data.last_pusch_slot),
                   u.data.max_pusch_distance_slots);
    }
    u.data.last_pusch_slot = last_slot_tx.without_hyper_sfn();
  }

  // PUCCH resource usage.
  prb_bitmap pucch_prbs(cell_cfg.nof_ul_prbs);
  for (const auto& pucch : ul_result.pucchs()) {
    // Mark the PRBs used by this PUCCH.
    const prb_interval prbs = pucch.grant_prbs();
    pucch_prbs.fill(prbs.start(), prbs.stop());
    if (pucch.res->second_hop_prb.has_value()) {
      pucch_prbs.fill(*pucch.res->second_hop_prb, *pucch.res->second_hop_prb + prbs.length());
    }
  }
  data.pucch_rbs_used += pucch_prbs.count();

  // Count DL and UL slots.
  data.nof_dl_slots += dl_result.nof_dl_symbols() > 0;
  data.nof_ul_slots += ul_result.nof_ul_symbols() > 0;

  // Process latency.
  data.decision_latency_sum += slot_decision_latency;
  if (data.max_decision_latency < slot_decision_latency) {
    data.max_decision_latency      = slot_decision_latency;
    data.max_decision_latency_slot = last_slot_tx.without_hyper_sfn();
  }
  unsigned bin_idx = slot_decision_latency.count() / scheduler_cell_metrics::nof_usec_per_bin;
  bin_idx          = std::min(bin_idx, scheduler_cell_metrics::latency_hist_bins - 1);
  ++data.decision_latency_hist[bin_idx];

  // Failed allocation attempts.
  const failed_alloc_attempts& attempts = slot_result.failed_attempts();
  data.failed_dl_pdcch += attempts.dl_pdcch;
  data.failed_ul_pdcch += attempts.ul_pdcch;
  data.failed_common_dl_pdcch += attempts.common_dl_pdcch;
  data.failed_common_ul_pdcch += attempts.common_ul_pdcch;
  data.nof_failed_uci_allocs += attempts.uci;
  data.failed_fallback_uci_allocs += attempts.fallback_uci_allocs;
}

void cell_metrics_handler::handle_skipped_slot(slot_point_extended sl_tx)
{
  // A skipped slot scheduled nothing and took no time to decide.
  static const sched_result empty_result{};
  push_result(sl_tx, sched_slot_result_reader{empty_result}, std::chrono::microseconds{0});
}

void cell_metrics_handler::push_result(slot_point_extended       sl_tx,
                                       sched_slot_result_reader  slot_result,
                                       std::chrono::microseconds slot_decision_latency)
{
  if (not enabled()) {
    return;
  }

  handle_slot_result(sl_tx, slot_result, slot_decision_latency);

  if (notifier.is_sched_report_required(sl_tx)) {
    // Prepare report and forward it to the notifier.
    report_metrics();
  }
}

void cell_metrics_handler::handle_cell_deactivation()
{
  // Commit whatever is pending for the report.
  report_metrics();
  last_slot_tx = {};
}

scheduler_ue_metrics
cell_metrics_handler::ue_metric_context::compute_report(std::chrono::microseconds metric_report_period,
                                                        unsigned                  slots_per_sf)
{
  auto convert_slots_to_ms = [slots_per_sf](unsigned slots) {
    return static_cast<float>(slots) / static_cast<float>(slots_per_sf);
  };
  // A report spans no slots when the cell is deactivated right after a periodic report.
  auto convert_bytes_to_kbps = [metric_report_period](uint64_t nof_bytes) {
    return metric_report_period.count() > 0 ? static_cast<double>(nof_bytes * 8U * 1000U) / metric_report_period.count()
                                            : 0.0;
  };
  scheduler_ue_metrics ret{};
  ret.ue_index            = ue_index;
  ret.pci                 = pci;
  ret.rnti                = rnti;
  ret.cqi_stats           = data.cqi;
  ret.dl_ri_stats         = data.dl_ri;
  uint8_t mcs             = data.nof_dl_cws > 0 ? std::round(static_cast<float>(data.dl_mcs) / data.nof_dl_cws) : 0;
  ret.dl_mcs              = sch_mcs_index{mcs};
  mcs                     = data.nof_puschs > 0 ? std::round(static_cast<float>(data.ul_mcs) / data.nof_puschs) : 0;
  ret.ul_mcs              = sch_mcs_index{mcs};
  ret.tot_pdsch_prbs_used = data.tot_dl_prbs_used;
  ret.tot_pusch_prbs_used = data.tot_ul_prbs_used;
  ret.dl_brate_kbps       = convert_bytes_to_kbps(data.sum_dl_tb_bytes);
  ret.ul_brate_kbps       = convert_bytes_to_kbps(data.sum_ul_tb_bytes);
  ret.dl_nof_ok           = data.count_uci_harq_acks;
  ret.dl_nof_nok          = data.count_uci_harqs - data.count_uci_harq_acks;
  ret.ul_nof_ok           = data.count_crc_acks;
  ret.ul_nof_nok          = data.count_crc_pdus - data.count_crc_acks;
  ret.pusch_snr_db        = data.nof_pusch_snr_reports > 0 ? data.sum_pusch_snrs / data.nof_pusch_snr_reports : 0;
  ret.pusch_rsrp_db       = data.nof_pusch_rsrp_reports > 0 ? data.sum_pusch_rsrp / data.nof_pusch_rsrp_reports
                                                            : -std::numeric_limits<float>::infinity();
  ret.ul_ri_stats         = data.ul_ri;
  ret.pucch_snr_db        = data.nof_pucch_snr_reports > 0 ? data.sum_pucch_snrs / data.nof_pucch_snr_reports : 0;
  ret.last_dl_olla        = last_dl_olla;
  ret.last_ul_olla        = last_ul_olla;
  ret.bsr                 = last_bsr;
  ret.sr_count            = data.count_sr;
  ret.dl_bs               = 0;
  for (const unsigned value : last_dl_bs) {
    ret.dl_bs += value;
  }
  ret.ta_stats                       = data.ta;
  ret.pusch_ta_stats                 = data.pusch_ta;
  ret.pucch_ta_stats                 = data.pucch_ta;
  ret.srs_ta_stats                   = data.srs_ta;
  ret.last_phr                       = last_phr;
  ret.max_pdsch_distance_ms          = convert_slots_to_ms(data.max_pdsch_distance_slots);
  ret.max_pusch_distance_ms          = convert_slots_to_ms(data.max_pusch_distance_slots);
  ret.nof_pucch_f0f1_invalid_harqs   = data.nof_pucch_f0f1_invalid_harqs;
  ret.nof_pucch_f2f3f4_invalid_harqs = data.nof_pucch_f2f3f4_invalid_harqs;
  ret.nof_pucch_f2f3f4_invalid_harqs = data.nof_pucch_f2f3f4_invalid_harqs;
  ret.nof_pucch_f2f3f4_invalid_csis  = data.nof_pucch_f2f3f4_invalid_csis;
  ret.nof_pusch_invalid_harqs        = data.nof_pusch_invalid_harqs;
  ret.nof_pusch_invalid_csis         = data.nof_pusch_invalid_csis;
  if (data.nof_ul_ces > 0) {
    ret.avg_ce_delay_ms = convert_slots_to_ms(data.sum_ul_ce_delay_slots) / static_cast<float>(data.nof_ul_ces);
    ret.max_ce_delay_ms = convert_slots_to_ms(data.max_ul_ce_delay_slots);
  }
  if (data.count_crc_pdus > 0) {
    ret.avg_crc_delay_ms = convert_slots_to_ms(data.sum_crc_delay_slots) / static_cast<float>(data.count_crc_pdus);
    ret.max_crc_delay_ms = convert_slots_to_ms(data.max_crc_delay_slots);
  }
  if (data.count_pusch_harq_pdus > 0) {
    ret.avg_pusch_harq_delay_ms =
        convert_slots_to_ms(data.sum_pusch_harq_delay_slots) / static_cast<float>(data.count_pusch_harq_pdus);
    ret.max_pusch_harq_delay_ms = convert_slots_to_ms(data.max_pusch_harq_delay_slots);
  }
  if (data.count_pucch_harq_pdus > 0) {
    ret.avg_pucch_harq_delay_ms =
        convert_slots_to_ms(data.sum_pucch_harq_delay_slots) / static_cast<float>(data.count_pucch_harq_pdus);
    ret.max_pucch_harq_delay_ms = convert_slots_to_ms(data.max_pucch_harq_delay_slots);
  }
  if (data.count_handled_sr > 0) {
    ret.avg_sr_to_pusch_delay_ms =
        convert_slots_to_ms(data.sum_sr_to_pusch_delay_slots) / static_cast<float>(data.count_handled_sr);
    ret.max_sr_to_pusch_delay_ms = convert_slots_to_ms(data.max_sr_to_pusch_delay_slots);
  }
  if (data.max_dl_lcid0_flush_delay_slots > 0) {
    ret.max_dl_lcid0_flush_delay_ms = convert_slots_to_ms(data.max_dl_lcid0_flush_delay_slots);
  }
  if (data.max_dl_lcid1_flush_delay_slots > 0) {
    ret.max_dl_lcid1_flush_delay_ms = convert_slots_to_ms(data.max_dl_lcid1_flush_delay_slots);
  }

  // Reset UE stats metrics on every report.
  reset();

  return ret;
}

void cell_metrics_handler::ue_metric_context::reset()
{
  // Note: for BSR and CQI we just keep the last without resetting the value at every slot.
  data = {};
}

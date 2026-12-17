// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "uci_cell_decoder.h"
#include "ocudu/ran/csi_report/csi_report_on_pucch_helpers.h"
#include "ocudu/ran/csi_report/csi_report_on_pusch_helpers.h"
#include "ocudu/ran/ntn_cell_params.h"
#include "ocudu/scheduler/resource_grid_util.h"
#include "ocudu/scheduler/result/pucch_info.h"
#include "ocudu/scheduler/result/pusch_info.h"

using namespace ocudu;

/// \brief Size, in number of slots, of the ring buffer used to store the pending UCIs to be decoded. This size
/// should account for potential latencies in the PHY in forwarding the decoded UCI to the MAC.
static size_t get_ring_size(const sched_cell_configuration_request_message& cell_cfg)
{
  const unsigned ntn_ul_alloc_delay_slots =
      get_ntn_ul_alloc_delay_slots(cell_cfg.ran.ntn_params, cell_cfg.ran.dl_cfg_common.init_dl_bwp.generic_params.scs);

  // Estimation of the time it takes the UL lower-layers to process and forward CRC/UCI indications.
  // Note: The size of this ring has to be larger than that of the test mode internal buffer.
  static constexpr unsigned MAX_UL_PHY_DELAY = 80;
  // Note: The history ring size has to be a multiple of the TDD frame size in slots.
  // Number of slots managed by this container.
  return get_allocator_ring_size_gt_min(get_max_slot_ul_alloc_delay(ntn_ul_alloc_delay_slots) + MAX_UL_PHY_DELAY);
}

uci_cell_decoder::uci_cell_decoder(const sched_cell_configuration_request_message& cell_cfg,
                                   const du_rnti_table&                            rnti_table_,
                                   rlf_detector&                                   rlf_hdlr_) :
  rnti_table(rnti_table_),
  cell_index(cell_cfg.cell_index),
  aperiodic_csi_report(cell_cfg.ran.init_bwp.csi.has_value() and cell_cfg.ran.init_bwp.csi->enable_aperiodic_report),
  rlf_handler(rlf_hdlr_),
  logger(ocudulog::fetch_basic_logger("MAC")),
  expected_uci_report_grid(get_ring_size(cell_cfg))
{
}

static auto convert_mac_harq_bits_to_sched_harq_values(bool harq_status,
                                                       const bounded_bitset<uci_constants::MAX_NOF_HARQ_BITS>& payload)
{
  harq_ack_report_list harqs(payload.size(),
                             harq_status ? mac_harq_ack_report_status::nack : mac_harq_ack_report_status::dtx);
  if (harq_status) {
    for (unsigned i = 0, e = harqs.size(); i != e; ++i) {
      if (payload.test(i)) {
        harqs[i] = ocudu::mac_harq_ack_report_status::ack;
      }
    }
  }
  return harqs;
}

/// Discards a CSI report whose payload contents, chosen by the UE, are not valid for its CSI report configuration.
static csi_report_data discard_invalid_csi_payload(ocudulog::basic_logger&        logger,
                                                   du_cell_index_t                cell_index,
                                                   const uci_indication::uci_pdu& uci_pdu)
{
  logger.info("cell={} ue={} rnti={}: Discarding CSI report. Cause: CSI payload not valid for its CSI report config.",
              cell_index,
              uci_pdu.ue_index,
              uci_pdu.crnti);
  return csi_report_data{.valid = false};
}

static std::optional<csi_report_data> decode_csi_bits(const mac_uci_pdu::pucch_f2_or_f3_or_f4_type& pucch,
                                                      const csi_report_configuration&               csi_rep_cfg,
                                                      ocudulog::basic_logger&                       logger,
                                                      du_cell_index_t                               cell_index,
                                                      const uci_indication::uci_pdu&                uci_pdu)
{
  // The payload contents are chosen by the UE. Discard the report if they are not valid for the CSI report config.
  if (not validate_pucch_csi_payload(pucch.csi_part1_info->payload, csi_rep_cfg)) {
    return discard_invalid_csi_payload(logger, cell_index, uci_pdu);
  }

  // TODO: Handle CSI part 2.
  return csi_report_unpack_pucch(pucch.csi_part1_info->payload, csi_rep_cfg);
}

/// Returns true if a CSI Part 2 report is expected on PUSCH for the given CSI report configuration.
static bool is_csi_part2_expected(const csi_report_configuration& csi_rep_cfg)
{
  return get_csi_report_pusch_size(csi_rep_cfg).part2_max_size.value() != 0;
}

static std::optional<csi_report_data> decode_csi_bits(const mac_uci_pdu::pusch_type&  pusch,
                                                      const csi_report_configuration& csi_rep_cfg,
                                                      bool                            is_aperiodic,
                                                      ocudulog::basic_logger&         logger,
                                                      du_cell_index_t                 cell_index,
                                                      const uci_indication::uci_pdu&  uci_pdu)
{
  if (not is_aperiodic) {
    // The payload contents are chosen by the UE. Discard the report if they are not valid for the CSI report config.
    if (not validate_pucch_csi_payload(pusch.csi_part1_info->payload, csi_rep_cfg)) {
      return discard_invalid_csi_payload(logger, cell_index, uci_pdu);
    }

    // TODO: Handle CSI part 2.
    return csi_report_unpack_pucch(pusch.csi_part1_info->payload, csi_rep_cfg);
  }

  // The PHY does not report a CSI Part 2 payload if the field is not multiplexed in the PUSCH or if its detection
  // failed - e.g. the short block detector may declare DTX for a small CSI Part 2 payload even when CSI Part 1 is
  // correctly detected. Discard the report if CSI Part 2 is expected but not available, as its fields (PMI, LI) cannot
  // be recovered.
  const bool has_csi_part2 = pusch.csi_part2_info.has_value() and pusch.csi_part2_info->is_valid;
  if (not has_csi_part2 and is_csi_part2_expected(csi_rep_cfg)) {
    return csi_report_data{.valid = false};
  }

  // CSI Part 2 is unpacked as an empty report if it is not present.
  const csi_report_packed  no_csi_part2;
  const csi_report_packed& csi2_bits = has_csi_part2 ? pusch.csi_part2_info->payload : no_csi_part2;

  // The payload contents are chosen by the UE. Discard the report if they are not valid for the CSI report config.
  if (not validate_pusch_csi_payload(pusch.csi_part1_info->payload, csi2_bits, csi_rep_cfg)) {
    return discard_invalid_csi_payload(logger, cell_index, uci_pdu);
  }

  return csi_report_unpack_pusch(pusch.csi_part1_info->payload, csi2_bits, csi_rep_cfg);
}

static bool grid_access_required(const mac_uci_indication_message& msg)
{
  return std::any_of(msg.ucis.begin(), msg.ucis.end(), [](const mac_uci_pdu& pdu) {
    if (const auto* puschuci = std::get_if<mac_uci_pdu::pusch_type>(&pdu.pdu)) {
      return puschuci->csi_part1_info.has_value() and puschuci->csi_part1_info->is_valid;
    }
    if (const auto* f2uci = std::get_if<mac_uci_pdu::pucch_f2_or_f3_or_f4_type>(&pdu.pdu)) {
      return f2uci->csi_part1_info.has_value() and f2uci->csi_part1_info->is_valid;
    }
    return false;
  });
}

uci_indication uci_cell_decoder::decode_uci(const mac_uci_indication_message& msg)
{
  // Convert MAC UCI indication to OCUDU scheduler UCI indication.
  uci_indication ind{};
  ind.slot_rx    = msg.sl_rx;
  ind.cell_index = cell_index;

  // Acquire shared (reader) access to the ring entry holding the expected UCI report configs for this slot. Multiple
  // PHY worker threads may decode the same slot's UCIs concurrently, so reader access is shared. An empty handle means
  // the slot-indication writer wrapped around the ring and caught up with this reader (or the slot was never stored),
  // i.e. the ring buffer overflowed; the CSI report configs cannot be read and the associated CSI reports are
  // discarded.
  spmc_slot_ring<slot_ucis>::reader slot_ucis_rd;
  if (grid_access_required(msg)) {
    slot_ucis_rd = expected_uci_report_grid.read(msg.sl_rx.count());
    if (slot_ucis_rd == nullptr) {
      logger.warning("cell={}: Discarding CSI reports for slot_rx={}. Cause: UCI report ring buffer overflow.",
                     cell_index,
                     msg.sl_rx);
    }
  }

  for (const auto& mac_uci : msg.ucis) {
    uci_indication::uci_pdu& uci_pdu = ind.ucis.emplace_back();
    uci_pdu.crnti                    = mac_uci.rnti;
    uci_pdu.ue_index                 = rnti_table[mac_uci.rnti];
    if (uci_pdu.ue_index == INVALID_DU_UE_INDEX) {
      ind.ucis.pop_back();
      logger.info("rnti={}: Discarding UCI PDU. Cause: No UE with provided RNTI exists.", uci_pdu.crnti);
      continue;
    }

    if (const auto* pucch_f0f1 = std::get_if<mac_uci_pdu::pucch_f0_or_f1_type>(&mac_uci.pdu)) {
      uci_indication::uci_pdu::uci_pucch_f0_or_f1_pdu pdu{};

      pdu.ul_sinr_dB          = pucch_f0f1->ul_sinr_dB;
      pdu.time_advance_offset = pucch_f0f1->time_advance_offset;
      pdu.sr_detected         = false;
      if (pucch_f0f1->sr_info.has_value()) {
        pdu.sr_detected = pucch_f0f1->sr_info.value().detected;
      }
      if (pucch_f0f1->harq_info.has_value()) {
        // NOTES:
        // - We report to the scheduler only the UCI HARQ-ACKs that contain either an ACK or NACK; we ignore the
        // UCIs with DTX. In that case, the scheduler will not receive the notification and the HARQ will eventually
        // retransmit the packet.
        // - This is to handle the case of simultaneous SR + HARQ UCI, for which we receive 2 UCI PDUs from the PHY,
        // 1 for SR + HARQ, 1 for HARQ only; note that only the SR + HARQ UCI is filled by the UE, meaning that we
        // expect the received HARQ-only UCI to be DTX. If reported to the scheduler, the UCI with HARQ-ACK only would
        // be erroneously treated as a NACK (as the scheduler only accepts ACK or NACK).

        // NOTE: There is a potential error that need to be handled below, which occurs when there's the 2-bit report
        // {DTX, (N)ACK}; if this were reported, we would skip the first bit (i.e. DTX) and report the second (i.e.
        // (N)ACK). Since in the scheduler the HARQ-ACK bits for a given UCI are processed in sequence, the
        // notification of the second bit of {DTX, (N)ACK} would be seen by the scheduler as the first bit of the
        // expected 2-bit reporting. To prevent this, we assume that PUCCH Format 0 or 1 UCI is valid if none of the 1
        // or 2 bits report is DTX (not detected).

        const auto& harq_pdus = pucch_f0f1->harq_info.value().harqs;
        pdu.harqs.resize(harq_pdus.size());
        for (unsigned i = 0, e = pdu.harqs.size(); i != e; ++i) {
          switch (harq_pdus[i]) {
            case uci_pucch_f0_or_f1_harq_values::ack:
              pdu.harqs[i] = mac_harq_ack_report_status::ack;
              break;
            case uci_pucch_f0_or_f1_harq_values::nack:
              pdu.harqs[i] = mac_harq_ack_report_status::nack;
              break;
            default:
              pdu.harqs[i] = mac_harq_ack_report_status::dtx;
          }

          // Report ACK for RLF detection purposes.
          rlf_handler.handle_ack(uci_pdu.ue_index, cell_index, pdu.harqs[i] == mac_harq_ack_report_status::ack);
        }
      }
      uci_pdu.pdu.emplace<uci_indication::uci_pdu::uci_pucch_f0_or_f1_pdu>(pdu);
    } else if (const auto* pusch = std::get_if<mac_uci_pdu::pusch_type>(&mac_uci.pdu)) {
      auto& pdu = uci_pdu.pdu.emplace<uci_indication::uci_pdu::uci_pusch_pdu>();
      if (pusch->harq_info.has_value()) {
        pdu.harqs =
            convert_mac_harq_bits_to_sched_harq_values(pusch->harq_info.value().is_valid, pusch->harq_info->payload);

        // Report ACK for RLF detection purposes.
        for (mac_harq_ack_report_status harq : pdu.harqs) {
          rlf_handler.handle_ack(uci_pdu.ue_index, cell_index, harq == mac_harq_ack_report_status::ack);
        }
      }

      if (pusch->csi_part1_info.has_value()) {
        if (pusch->csi_part1_info->is_valid and slot_ucis_rd != nullptr) {
          // Decode CSI bits given the CSI report config previously stored in the grid.
          // Search for CSI report config with matching RNTI.
          for (const auto& expected_slot_uci : *slot_ucis_rd) {
            if (expected_slot_uci.rnti == uci_pdu.crnti) {
              pdu.csi = decode_csi_bits(
                  *pusch, expected_slot_uci.csi_rep_cfg, aperiodic_csi_report, logger, cell_index, uci_pdu);
              break;
            }
          }
          if (not pdu.csi.has_value()) {
            logger.warning("cell={} ue={} rnti={}: Discarding CSI report. Cause: Unable to find CSI report config.",
                           cell_index,
                           uci_pdu.ue_index,
                           uci_pdu.crnti);
          }
        } else if (not pusch->csi_part1_info->is_valid) {
          pdu.csi = csi_report_data{.valid = false};
        }

        // NOTE: The RLF detection based on CSI is used when the UE only transmits PUCCHs; if the UE transmit PUSCHs,
        // the RLF detection will be based on the PUSCH CRC. However, if the PUSCH UCI has a correctly decoded CSI, we
        // need to reset the CSI KOs counter.
        if (pusch->csi_part1_info->is_valid) {
          rlf_handler.handle_csi(uci_pdu.ue_index, cell_index, true);
        }
      }

    } else if (const auto* pucch_f2f3f4 = std::get_if<mac_uci_pdu::pucch_f2_or_f3_or_f4_type>(&mac_uci.pdu)) {
      auto& pdu = uci_pdu.pdu.emplace<uci_indication::uci_pdu::uci_pucch_f2_or_f3_or_f4_pdu>();

      pdu.ul_sinr_dB          = pucch_f2f3f4->ul_sinr_dB;
      pdu.time_advance_offset = pucch_f2f3f4->time_advance_offset;
      if (pucch_f2f3f4->sr_info.has_value()) {
        pdu.sr_info = pucch_f2f3f4->sr_info.value();
      }
      if (pucch_f2f3f4->harq_info.has_value()) {
        pdu.harqs = convert_mac_harq_bits_to_sched_harq_values(pucch_f2f3f4->harq_info.value().is_valid,
                                                               pucch_f2f3f4->harq_info->payload);

        // Report ACK for RLF detection purposes.
        for (mac_harq_ack_report_status harq_st : pdu.harqs) {
          rlf_handler.handle_ack(uci_pdu.ue_index, cell_index, harq_st == mac_harq_ack_report_status::ack);
        }
      }

      // Check if the UCI has been correctly decoded.
      if (pucch_f2f3f4->csi_part1_info.has_value()) {
        if (pucch_f2f3f4->csi_part1_info->is_valid and slot_ucis_rd != nullptr) {
          // Decode CSI bits given the CSI report config previously stored in the grid.
          // Search for CSI report config with matching RNTI.
          for (const auto& expected_slot_uci : *slot_ucis_rd) {
            if (expected_slot_uci.rnti == uci_pdu.crnti) {
              pdu.csi = decode_csi_bits(*pucch_f2f3f4, expected_slot_uci.csi_rep_cfg, logger, cell_index, uci_pdu);
              break;
            }
          }
          if (not pdu.csi.has_value()) {
            logger.warning("cell={} ue={} rnti={}: Discarding CSI report. Cause: Unable to find CSI report config.",
                           cell_index,
                           uci_pdu.ue_index,
                           uci_pdu.crnti);
          }
        } else if (not pucch_f2f3f4->csi_part1_info->is_valid) {
          pdu.csi = csi_report_data{.valid = false};
        }

        // We consider any status other than "crc_pass" as non-decoded CSI.
        rlf_handler.handle_csi(uci_pdu.ue_index, cell_index, pucch_f2f3f4->csi_part1_info->is_valid);
      }
    }
  }

  return ind;
}

static bool uci_storage_required(span<const pucch_info> scheduled_pucchs, pdu_span<ul_sched_info> scheduled_puschs)
{
  return std::any_of(scheduled_pucchs.begin(),
                     scheduled_pucchs.end(),
                     [](const pucch_info& pucch) { return pucch.csi_rep_cfg.has_value(); }) or
         std::any_of(scheduled_puschs.begin(), scheduled_puschs.end(), [](const ul_sched_info& pusch) {
           return pusch.uci.has_value() and pusch.uci->csi.has_value();
         });
}

void uci_cell_decoder::store_uci(slot_point              uci_sl,
                                 span<const pucch_info>  scheduled_pucchs,
                                 pdu_span<ul_sched_info> scheduled_puschs)
{
  if (not uci_storage_required(scheduled_pucchs, scheduled_puschs)) {
    // Early exit.
    return;
  }

  // Acquire exclusive (writer) access to the ring entry.
  auto slot_ucis_wr = expected_uci_report_grid.write(uci_sl.count());
  if (slot_ucis_wr == nullptr) {
    logger.warning("cell={}: Skipping storage of expected UCIs for slot={}. Cause: UCI report ring buffer overflow.",
                   cell_index,
                   uci_sl);
    return;
  }

  slot_ucis& slot_ucis_data = *slot_ucis_wr;
  slot_ucis_data.clear();

  for (const pucch_info& pucch : scheduled_pucchs) {
    if (pucch.csi_rep_cfg.has_value()) {
      uci_context& uci_ctx = slot_ucis_data.emplace_back();
      uci_ctx.rnti         = pucch.crnti;
      uci_ctx.csi_rep_cfg  = *pucch.csi_rep_cfg;
    }
  }
  for (const ul_sched_info& pusch : scheduled_puschs) {
    if (pusch.uci.has_value() and pusch.uci->csi.has_value()) {
      uci_context& uci_ctx = slot_ucis_data.emplace_back();
      uci_ctx.rnti         = pusch.pusch_cfg.rnti;
      uci_ctx.csi_rep_cfg  = pusch.uci->csi->csi_rep_cfg;
    }
  }
}

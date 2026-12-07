// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "pdcp_entity_tx.h"
#include "ocudu/instrumentation/traces/tracy_profiler.h"
#include "ocudu/instrumentation/traces/up_traces.h"
#include "ocudu/ran/pdcp/pdcp_pdu_size.h"
#include "ocudu/rohc/rohc_compressor.h"
#include "ocudu/rohc/rohc_factory.h"
#include "ocudu/security/security_engine_factory.h"
#include "ocudu/support/bit_encoding.h"
#include "ocudu/support/executors/execution_context_description.h"
#include "ocudu/support/ocudu_assert.h"
#include <algorithm>

using namespace ocudu;

pdcp_entity_tx::pdcp_entity_tx(uint32_t                        ue_index,
                               rb_id_t                         rb_id_,
                               pdcp_tx_config                  cfg_,
                               pdcp_tx_lower_notifier&         lower_dn_,
                               pdcp_tx_upper_control_notifier& upper_cn_,
                               timer_factory                   ue_ctrl_timer_factory_,
                               task_executor&                  ue_dl_executor_,
                               task_executor&                  crypto_executor_,
                               uint32_t                        max_nof_crypto_workers_,
                               const rohc::rohc_factory&       rohc_comp_factory_,
                               pdcp_metrics_aggregator&        metrics_agg_) :
  pdcp_entity_tx_rx_base(rb_id_, cfg_.rb_type, cfg_.rlc_mode, cfg_.sn_size),
  logger("PDCP", {ue_index, rb_id_, "DL"}),
  cfg(cfg_),
  lower_dn(lower_dn_),
  upper_cn(upper_cn_),
  ue_ctrl_timer_factory(ue_ctrl_timer_factory_),
  ue_dl_executor(ue_dl_executor_),
  crypto_executor(crypto_executor_),
  max_nof_crypto_workers(max_nof_crypto_workers_),
  rohc_comp_factory(rohc_comp_factory_),
  tx_window(cfg.rb_type, cfg.rlc_mode, cfg.sn_size, logger),
  metrics(metrics_agg_.get_metrics_period().count()),
  metrics_agg(metrics_agg_)
{
  if (metrics_agg.get_metrics_period().count()) {
    metrics_timer = ue_ctrl_timer_factory.create_timer();
    metrics_timer.set(std::chrono::milliseconds(metrics_agg.get_metrics_period().count()), [this]() {
      if (stopped) {
        return;
      }
      metrics_agg.push_tx_metrics(metrics.get_metrics_and_reset());
      metrics_timer.run();
    });
    metrics_timer.run();
  }

  // Validate configuration
  if (is_srb()) {
    if (cfg.sn_size != pdcp_sn_size::size12bits) {
      report_error("PDCP SRB with invalid sn_size. {}", cfg);
    }
    if (is_um()) {
      report_error("PDCP SRB cannot be used with RLC UM. {}", cfg);
    }
    if (cfg.discard_timer != pdcp_discard_timer::infinity) {
      logger.log_error("Invalid SRB config with discard_timer={}", cfg.discard_timer);
    }
    if (cfg.header_compression.has_value()) {
      report_error("ROHC not allowed for SRBs. {}", cfg);
    }
  } else {
    if (!cfg.discard_timer.has_value()) {
      logger.log_error("Invalid DRB config, discard_timer is not configured");
    }
    if (cfg.header_compression.has_value()) {
      const auto& header_compression = *cfg.header_compression;
      if (header_compression.rohc_type == rohc_type_t::uplink_only_rohc) {
        for (auto profile : all_rohc_profiles) {
          if (profile != rohc_profile::profile0x0006 && header_compression.profiles.is_profile_enabled(profile)) {
            logger.log_error(
                "Invalid ROHC profile for {}. profiles={}", header_compression.rohc_type, header_compression.profiles);
            break;
          }
        }
      }
    }
  }

  logger.log_info("PDCP configured. {}", cfg);

  discard_timer           = ue_ctrl_timer_factory.create_timer();
  crypto_reordering_timer = ue_ctrl_timer_factory.create_timer();

  crypto_reordering_timer.set(std::chrono::milliseconds{pdcp_tx_crypto_reordering_timeout_ms},
                              [this]() { crypto_reordering_timeout(); });

  data_forwarding_timer = ue_ctrl_timer_factory.create_timer();
  data_forwarding_timer.set(std::chrono::milliseconds{pdcp_tx_data_forwarding_timeout_ms},
                            [this]() { data_forwarding_timeout(); });

  // Populate null security engines
  sec_engine_pool.reserve(max_nof_crypto_workers);
  for (uint32_t i = 0; i < max_nof_crypto_workers; i++) {
    std::unique_ptr<security::security_engine_tx> null_engine;
    sec_engine_pool.push_back(std::move(null_engine));
  }

  // Create ROHC compressor if needed.
  init_header_compression();
}

pdcp_entity_tx::~pdcp_entity_tx()
{
  stop();
}

void pdcp_entity_tx::stop()
{
  if (not stopped) {
    stopped = true;
    tx_window.clear(); // discard all SDUs
    if (cfg.discard_timer.has_value()) {
      discard_timer.stop();
    }
    crypto_reordering_timer.stop();
    data_forwarding_timer.stop();
    metrics_timer.stop();
    token_mngr.stop();
    logger.log_debug("Stopped PDCP entity");
  }
}

void pdcp_entity_tx::notify_pdu_processing_stopped()
{
  if (not stopped) {
    token_mngr.stop();
    logger.log_debug("Stopped PDCP entity PDU processing");
  }
}

void pdcp_entity_tx::restart_pdu_processing()
{
  if (not stopped) {
    token_mngr.start();
    logger.log_debug("Started PDCP entity PDU processing");
  }
}

void pdcp_entity_tx::begin_buffering()
{
  buffering = true;
  logger.log_debug("Begin SDU buffering");
}

void pdcp_entity_tx::end_buffering()
{
  logger.log_debug("End SDU buffering");
  buffering = false;
  while (not sdu_buffer.empty()) {
    byte_buffer buf = std::move(sdu_buffer.top());
    sdu_buffer.pop();
    handle_sdu_impl(std::move(buf));
  }
}

bool pdcp_entity_tx::suspend()
{
  if (suspended) {
    logger.log_error("PDCP entity received a suspend request, but it is already suspended");
    return false;
  }

  if (not buffering) {
    logger.log_error("PDCP entity received a suspend request, but it is not buffering");
    return false;
  }

  st = {0, 0, 0, 0, 0};
  tx_window.clear(); // discard all SDUs
  if (cfg.discard_timer.has_value()) {
    discard_timer.stop();
  }

  suspended = true;
  return true;
}

bool pdcp_entity_tx::resume()
{
  if (not suspended) {
    logger.log_error("PDCP entity received a resume request, but it was not suspended");
    return false;
  }

  if (not buffering) {
    logger.log_error("PDCP entity received a resume request, but it is not buffering");
    return false;
  }

  suspended        = false;
  resume_requested = false;
  return true;
}

manual_event_flag& pdcp_entity_tx::crypto_awaitable()
{
  return token_mngr.get_awaitable();
}

void pdcp_entity_tx::handle_sdu(byte_buffer buf)
{
  metrics.add_sdus(1, buf.length());
  handle_sdu_impl(std::move(buf));
}

void pdcp_entity_tx::handle_sdu_impl(byte_buffer buf)
{
  logger.log_debug(buf.begin(), buf.end(), "TX SDU. sdu_len={}", buf.length());

  // Drop SDU if too large.
  if (OCUDU_UNLIKELY(drop_sdu_if_stopped())) {
    return;
  }

  // Drop SDU if too large.
  if (OCUDU_UNLIKELY(drop_oversized_sdu(buf))) {
    return;
  }

  if (suspended && not resume_requested) {
    logger.log_debug("Activity detected while suspended. Requesting resume");
    resume_requested = true;
    upper_cn.on_resume_required();
  }

  if (target_forwarding) {
    buffer_regular_sdu_while_forwarding(std::move(buf));
    return;
  }

  handle_sdu_common(std::move(buf), std::nullopt);
}

void pdcp_entity_tx::handle_forwarded_sdu(byte_buffer buf, std::optional<uint32_t> forward_sn)
{
  metrics.add_sdus(1, buf.length());
  handle_forwarded_sdu_impl(std::move(buf), forward_sn);
}

void pdcp_entity_tx::handle_forwarded_sdu_impl(byte_buffer buf, std::optional<uint32_t> forward_sn)
{
  if (not forward_sn) {
    logger.log_debug(buf.begin(), buf.end(), "TX forwarded SDU. node=tgt sdu_len={}", buf.length());
  } else {
    logger.log_debug(buf.begin(), buf.end(), "TX forwarded SDU. node=tgt sdu_len={} sn={}", buf.length(), *forward_sn);
  }

  // Drop SDU if too large.
  if (OCUDU_UNLIKELY(drop_sdu_if_stopped())) {
    return;
  }

  // Drop SDU if too large.
  if (OCUDU_UNLIKELY(drop_oversized_sdu(buf))) {
    return;
  }

  // Forwarding finished, drop any incoming PDUs.
  if (!target_forwarding) {
    return;
  }

  // Target forwarding either PDCP state or desired buffer size have not arrived.
  // Buffer forwarded SDU.
  if (not has_all(target_fwd_st, target_forwarding_st::pdcp_state_rx | target_forwarding_st::desired_bs_rx)) {
    buffer_forwarded_sdu(std::move(buf), forward_sn);
    return;
  }

  if (forward_sn.has_value()) {
    expected<uint32_t> fwd_count = estimate_forwarded_sdu_count(*forward_sn);
    if (!fwd_count.has_value()) {
      logger.log_warning(
          "Dropping forwarded SDU. Cause COUNT larger then TX_NEXT. sn={} tx_next={}", *forward_sn, st.tx_next);
      metrics.add_lost_sdus(1);
      return;
    }
    uint32_t pdu_count = fwd_count.value();
    logger.log_debug("Forwarding SDU with estimated count={}", pdu_count);

    // Update the PDCP state to the first forwarded SDU.
    if (not fwd_state_updated) {
      st.tx_next_ack     = pdu_count;
      st.tx_trans        = pdu_count;
      st.tx_trans_crypto = pdu_count;
      st.tx_reord_crypto = pdu_count;
      fwd_state_updated  = true;
      logger.log_debug("Updated PDCP from forwarded SDU. st=[{}]", st);
    }
    handle_sdu_common(std::move(buf), pdu_count);
  } else {
    logger.log_debug("Forwarding SDU without COUNT");
    handle_sdu_common(std::move(buf), std::nullopt);
  }
}

void pdcp_entity_tx::handle_sdu_common(byte_buffer buf, std::optional<uint32_t> fwd_count)
{
  if (buffering) {
    buffer_regular_sdu(std::move(buf));
    return;
  }

  trace_point                           tx_tp           = up_tracer.now();
  std::chrono::steady_clock::time_point time_of_arrival = std::chrono::steady_clock::now();

  if (!is_srb()) {
    auto drop_reason = check_early_drop(buf);
    if (drop_reason != early_drop_reason::no_drop) {
      if (warn_on_drop_count == 0) {
        // Log only at the start of a drop burst.
        if (cfg.custom.warn_on_drop) {
          logger.log_warning("Dropping SDU. Cause: {}", drop_reason);
        } else {
          logger.log_info("Dropping SDU. Cause: {}", drop_reason);
        }
      }
      warn_on_drop_count++;
      metrics.add_lost_sdus(1);
      return;
    }
    if (warn_on_drop_count != 0) {
      if (cfg.custom.warn_on_drop) {
        logger.log_warning("Drop burst finished. nof_sdus={}", warn_on_drop_count);
      } else {
        logger.log_info("Drop burst finished. nof_sdus={}", warn_on_drop_count);
      }
      warn_on_drop_count = 0;
    }
  }

  /// If this is a forwarded SDU with SN, we need to use the provided COUNT.
  /// Otherwise, use the next available SN.
  uint32_t pdu_count;
  if (not fwd_count.has_value()) {
    pdu_count = st.tx_next;
  } else {
    pdu_count = *fwd_count;
  }

  // The PDCP is not allowed to use the same COUNT value more than once for a given security key,
  // see TS 38.331, section 5.3.1.2. To avoid this, we notify the RRC once we exceed a "maximum"
  // COUNT. It is then the RRC's responsibility to refresh the keys. We continue transmitting until
  // we reached a maximum hard COUNT, after which we simply refuse to TX any further.
  if (st.tx_next >= cfg.custom.max_count.hard) {
    if (!max_count_overflow) {
      logger.log_error("Reached maximum count, refusing to transmit further. count={}", st.tx_next);
      metrics.add_lost_sdus(1);
      upper_cn.on_protocol_failure();
      max_count_overflow = true;
    }
    return;
  }
  if (st.tx_next >= cfg.custom.max_count.notify) {
    if (!max_count_notified) {
      logger.log_warning("Approaching count wrap-around, notifying RRC. count={}", st.tx_next);
      upper_cn.on_max_count_reached();
      max_count_notified = true;
    }
  }

  // Forwarding is enabled. Forward the SDU target gNB and return.
  if (forward_dn) {
    forward_dn->on_new_pdu(std::move(buf), std::nullopt);
    logger.log_info("TX forwarded SDU. node=src");
    return;
  }

  // Wrap SDU with meta information.
  pdcp_tx_window_sdu_info sdu_info = {
      .sdu                   = {}, // we will store a copy of the SDU here later if required.
      .count                 = pdu_count,
      .time_of_arrival       = time_of_arrival,
      .tick_point_of_arrival = {}, // set later only for finite discard timer
  };

  // Start discard timer, if required.
  if (cfg.discard_timer.has_value()) {
    // Only start for finite durations and if not running already.
    if (cfg.discard_timer.value() != pdcp_discard_timer::infinity) {
      // Start the discard timer if not running.
      // Keep tick point of arrival for discard timer optimizations.
      sdu_info.tick_point_of_arrival = discard_timer.now();
      if (not discard_timer.is_running()) {
        discard_timer.set(std::chrono::milliseconds(static_cast<unsigned>(cfg.discard_timer.value())),
                          [this]() { discard_callback(); });
        discard_timer.run();
      }
    }

    // For AM DRBs, we need also to copy the SDU buffer into the tx_window
    // for a possible data recovery procedure.
    if (is_am() && !is_srb()) {
      expected<byte_buffer> sdu_copy = buf.deep_copy();
      if (not sdu_copy.has_value()) {
        logger.log_error("Unable to deep copy SDU");
        metrics.add_lost_sdus(1);
        upper_cn.on_protocol_failure();
        return;
      }
      sdu_info.sdu = std::move(sdu_copy.value());
    }
  }

  // Add SDU info into TX window; determine the SDU length from original buffer.
  tx_window.add_sdu(std::move(sdu_info), buf.length());
  logger.log_debug("Added to tx window. count={} discard_timer={}", pdu_count, cfg.discard_timer);

  // Perform header compression if required.
  if (!apply_header_compression(buf)) {
    // Compression failed.
    return;
  }

  // Prepare header
  pdcp_data_pdu_header hdr = {};
  hdr.sn                   = SN(pdu_count);

  // Pack header
  if (!prepend_data_pdu_header(buf, hdr)) {
    logger.log_error("Could not add PDU header, dropping SDU and notifying RRC. count={} {}", st.tx_next, st);
    metrics.add_lost_sdus(1);
    upper_cn.on_protocol_failure();
    return;
  }

  /// Prepare buffer info struct to pass to crypto executor.
  pdcp_tx_buffer_info buf_info{
      .is_retx = false,
      .retx_id = retransmit_id,
      .count   = pdu_count,
      .buf     = std::move(buf),
      .token   = pdcp_crypto_token(token_mngr),
  };

  // Increment TX_NEXT. We do this before passing the SDU+Header
  // to the crypto executor, so that the reordering function has the updated state.
  // This only done for regular SDUs, not forwarded SDUs.
  if (not fwd_count.has_value()) {
    st.tx_next++;
  }

  // Apply security in crypto executor
  auto fn = [this, buf_info = std::move(buf_info)]() mutable { apply_security(std::move(buf_info)); };
  if (not crypto_executor.execute(std::move(fn))) {
    logger.log_warning("Dropped PDU, crypto executor queue is full. st={}", st);
    metrics.add_lost_sdus(1);
  }

  up_tracer << trace_event{"pdcp_tx_pdu", tx_tp};
}
void pdcp_entity_tx::apply_reordering(pdcp_tx_buffer_info buf_info)
{
  if (OCUDU_UNLIKELY(stopped)) {
    logger.log_debug("Dropping security protected PDU. Entity is stopped");
    return;
  }

  // Forwarding enabled already. Drop PDU, it is being forwarded to the target already.
  if (forward_dn) {
    logger.log_debug("Dropping security protected PDU. Entity is forwarding. count={}", buf_info.count);
    return;
  }

  // Drop PDU if its out of date due to retransmissions.
  if (buf_info.retx_id != retransmit_id) {
    logger.log_debug(
        "Dropping PDU, PDU out of date due to retransmissions. count={} st={} old_retx_id={} new_retx_id={}",
        buf_info.count,
        st,
        buf_info.retx_id,
        retransmit_id);
    return;
  }

  // Drop PDU if TX window has advanced and COUNT is no longer inside the TX window.
  if (buf_info.count < st.tx_next_ack) {
    logger.log_info("Dropping PDU, COUNT no longer inside TX window. count={} st={}", buf_info.count, st);
    return;
  }

  // Drop PDU if PDU is inside window, but we already got a transmission notification for it.
  if (buf_info.count < st.tx_trans) {
    logger.log_error(
        "Dropping PDU, already got transmission notification for this COUNT. count={} st={}", buf_info.count, st);
    return;
  }

  // Sanity check if we have SDU in window.
  if (not tx_window.has_sn(buf_info.count)) {
    logger.log_error("Dropping PDU, SDU does not exist in TX window. count={} st={}", buf_info.count, st);
    return;
  }

  // Store protected PDU in TX window.
  tx_window[buf_info.count].pdu = std::move(buf_info.buf);
  if (buf_info.count != st.tx_trans_crypto) {
    logger.log_debug("Buffered PDU and awaiting reordering. count={} st={}", buf_info.count, st);
  }

  // Deliver in order PDUs and break at first missing PDU. Skip any discarded PDUs.
  for (uint32_t count = st.tx_trans_crypto; count < st.tx_next; count++) {
    // Skip any PDUs that were already discarded.
    if (!tx_window.has_sn(count)) {
      st.tx_trans_crypto = count + 1;
      continue;
    }

    // Break at first missing PDU.
    if (tx_window[count].pdu.empty()) {
      break;
    }

    // Deliver the PDU.
    pdcp_tx_pdu_info pdu_info{
        .pdu = std::move(tx_window[count].pdu), .count = count, .sdu_toa = tx_window[count].sdu_info.time_of_arrival};
    write_data_pdu_to_lower_layers(std::move(pdu_info), buf_info.is_retx);
    st.tx_trans_crypto = count + 1;

    // Automatically trigger delivery notifications when using test mode.
    if (cfg.custom.test_mode) {
      handle_transmit_notification(SN(count));
    }
  }
  remove_submitted_srb_sdus();

  // Handle reordering timers
  if (crypto_reordering_timer.is_running() and st.tx_trans_crypto >= st.tx_reord_crypto) {
    crypto_reordering_timer.stop();
    logger.log_debug("Stopped t-Reordering.", st);
  }
  if (not crypto_reordering_timer.is_running() and st.tx_trans_crypto < st.tx_next) {
    st.tx_reord_crypto = st.tx_next;
    crypto_reordering_timer.run();
    logger.log_debug("Started t-Reordering.");
  }
}

void pdcp_entity_tx::reestablish(security::sec_128_as_config sec_cfg)
{
  logger.log_debug("Reestablishing PDCP. st={}", st);
  // - for UM DRBs and AM DRBs, reset the ROHC protocol for uplink and start with an IR state in U-mode (as
  //   defined in RFC 3095 [8] and RFC 4815 [9]) if drb-ContinueROHC is not configured in TS 38.331 [3];
  init_header_compression();

  // - for UM DRBs and AM DRBs, reset the EHC protocol for uplink if drb-ContinueEHC-UL is not configured in
  //   TS 38.331 [3];
  //   Header compression not supported yet (TODO).

  // - for UM DRBs and SRBs, set TX_NEXT to the initial value;
  // - for SRBs, discard all stored PDCP SDUs and PDCP PDUs;
  if (is_srb() || is_um()) {
    reset(); // While not explicitly stated in the spec,
             // there is no point in storing PDCP UM PDUs.
             // They cannot be RETXed and RLC already discarded them.
             // Also, this avoids having multiple discard timers
             // associated with the with the same COUNT.
  }

  // - apply the ciphering algorithm and key provided by upper layers during the PDCP entity re-establishment
  //   procedure;
  // - apply the integrity protection algorithm and key provided by upper layers during the PDCP entity re-
  //   establishment procedure;
  configure_security(sec_cfg, integrity_enabled, ciphering_enabled);

  // - for UM DRBs, for each PDCP SDU already associated with a PDCP SN but for which a corresponding PDU has
  //   not previously been submitted to lower layers, and;
  // - for AM DRBs for Uu interface whose PDCP entities were suspended, from the first PDCP SDU for which the
  //   successful delivery of the corresponding PDCP Data PDU has not been confirmed by lower layers, for each
  //   PDCP SDU already associated with a PDCP SN:
  //   - consider the PDCP SDUs as received from upper layer;
  //   - perform transmission of the PDCP SDUs in ascending order of the COUNT value associated to the PDCP
  //     SDU prior to the PDCP re-establishment without restarting the discardTimer, as specified in clause 5.2.1;
  //
  //  For UM DRBs, when SDUs are associated with a PDCP SN they are immediately pushed to the lower-layer.
  //  As such, there is nothing to do here.
  //  For AM DRBs, PDCP entity suspension is not supported yet (TODO).

  // - for AM DRBs whose PDCP entities were not suspended, from the first PDCP SDU for which the successful
  //   delivery of the corresponding PDCP Data PDU has not been confirmed by lower layers, perform retransmission
  //   or transmission of all the PDCP SDUs already associated with PDCP SNs in ascending order of the COUNT
  //   values associated to the PDCP SDU prior to the PDCP entity re-establishment as specified below:
  //   - perform header compression of the PDCP SDU using ROHC as specified in the clause 5.7.4 and/or using
  //     EHC as specified in the clause 5.12.4;
  //   - perform integrity protection and ciphering of the PDCP SDU using the COUNT value associated with this
  //     PDCP SDU as specified in the clause 5.9 and 5.8;
  //   - submit the resulting PDCP Data PDU to lower layer, as specified in clause 5.2.1.
  if (is_am()) {
    retransmit_all_pdus();
  }
  logger.log_info("Reestablished PDCP. st={}", st);
}

void pdcp_entity_tx::write_data_pdu_to_lower_layers(pdcp_tx_pdu_info&& pdu_info, bool is_retx)
{
  logger.log_info(pdu_info.pdu.begin(),
                  pdu_info.pdu.end(),
                  "TX PDU. type=data pdu_len={} sn={} count={} is_retx={}",
                  pdu_info.pdu.length(),
                  SN(pdu_info.count),
                  pdu_info.count,
                  is_retx);
  metrics.add_pdus(1, pdu_info.pdu.length());
  auto sdu_latency_ns =
      std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - pdu_info.sdu_toa);
  metrics.add_pdu_latency_ns(sdu_latency_ns.count());
  lower_dn.on_new_pdu(std::move(pdu_info.pdu), is_retx);
}

void pdcp_entity_tx::write_control_pdu_to_lower_layers(byte_buffer buf)
{
  logger.log_info(buf.begin(), buf.end(), "TX PDU. type=ctrl pdu_len={}", buf.length());
  metrics.add_pdus(1, buf.length());
  lower_dn.on_new_pdu(std::move(buf), /* is_retx = */ false);
}

void pdcp_entity_tx::handle_status_report(byte_buffer_chain status)
{
  auto status_buffer = byte_buffer::create(status.begin(), status.end());
  if (!status_buffer.has_value()) {
    logger.log_warning("Unable to allocate byte_buffer for status report");
    return;
  }

  byte_buffer buf = std::move(status_buffer.value());
  bit_decoder dec(buf);

  // Unpack and check PDU header.
  uint32_t dc = 0;
  dec.unpack(dc, 1);
  if (dc != to_number(pdcp_dc_field::control)) {
    logger.log_error(buf.begin(),
                     buf.end(),
                     "Invalid D/C field in status report. dc={} expected_dc={}",
                     dc,
                     to_number(pdcp_dc_field::control));
    return;
  }
  uint32_t cpt = 0;
  dec.unpack(cpt, 3);
  if (cpt != to_number(pdcp_control_pdu_type::status_report)) {
    logger.log_error(buf.begin(),
                     buf.end(),
                     "Invalid CPT field in status report. cpt={} expected_cpt={}",
                     cpt,
                     to_number(pdcp_control_pdu_type::status_report));
    return;
  }
  uint32_t reserved = 0;
  dec.unpack(reserved, 4);
  if (reserved != 0) {
    logger.log_warning(
        buf.begin(), buf.end(), "Ignoring status report because reserved bits are set. reserved={:#x}", reserved);
    return;
  }

  // Unpack FMC field.
  uint32_t fmc = 0;
  dec.unpack(fmc, 32);
  logger.log_info("Status report. fmc={}", fmc);

  // Validate FMC field.
  if (fmc > st.tx_next) {
    logger.log_error("Invalid status report, FMC > TX_NEXT. st={} fmc={}", st, fmc);
    upper_cn.on_protocol_failure();
    return;
  }

  // Validate bitmap length.
  // > If FMC == TX_NEXT, bitmap must be zero length.
  unsigned bitmap_length = buf.length() - 5;
  if (fmc == st.tx_next && bitmap_length != 0) {
    logger.log_error("Invalid status report, bitmap non-zero for equal FMC and TX_NEXT. st={} fmc={} bitmap_length={}",
                     st,
                     fmc,
                     bitmap_length);
    upper_cn.on_protocol_failure();
  }

  // > Compute how many bytes the bitmap length can have in the maximum case.
  uint32_t delta                   = st.tx_next - fmc - 1;
  uint32_t max_possible_bithlength = (delta + 7) / 8; // round up division by 8.
  if (bitmap_length > max_possible_bithlength) {
    logger.log_error("Invalid status report, bitmap length too large. tx_next={} fmc={} bitmap_length={}",
                     st.tx_next,
                     fmc,
                     bitmap_length);
    upper_cn.on_protocol_failure();
    return;
  }

  // Validate tail of bitmap.
  if (bitmap_length != 0) {
    uint8_t bitlength_without_padding = delta % 8;
    uint8_t tail                      = buf.back();
    uint8_t res                       = (tail << bitlength_without_padding);
    if (res) {
      logger.log_error("Invalid status report, bits set in padding of bitmap. tx_next={} fmc={} tail={:b} "
                       "bitlength={}",
                       st.tx_next,
                       fmc,
                       tail,
                       bitlength_without_padding);
      upper_cn.on_protocol_failure();
      return;
    }
  }

  if (fmc < st.tx_next_ack) {
    // Do not return if FMC < TX_NEXT_ACK.
    // Perhaps the PDCP status PDU arrived out-of-order and PDUs were acked in the meanttime.
    logger.log_warning("Invalid status report, FMC < TX_NEXT_ACK. fmc={} st={}", fmc, st);
  }

  // Discard any SDU with COUNT < FMC.
  for (uint32_t count = st.tx_next_ack; count < fmc; count++) {
    discard_pdu(count);
  }

  // Evaluate bitmap: discard any SDU with the bit in the bitmap set to 1.
  unsigned bit = 0;
  while (dec.unpack(bit, 1)) {
    fmc++;
    // Bit == 0: PDCP SDU with COUNT = (FMC + bit position) modulo 2^32 is missing.
    // Bit == 1: PDCP SDU with COUNT = (FMC + bit position) modulo 2^32 is correctly received.
    if (bit == 1) {
      discard_pdu(fmc);
    }
  }
}

void pdcp_entity_tx::consume_rohc_feedback(byte_buffer_chain rohc_feedback)
{
  if (rohc_comp == nullptr) {
    logger.log_error("Received ROHC feedback but no compressor is configured. {}", st);
    return;
  }

  auto feedback_buffer = byte_buffer::create(rohc_feedback.begin(), rohc_feedback.end());
  if (!feedback_buffer.has_value()) {
    logger.log_warning("Unable to allocate byte_buffer for ROHC feedback");
    return;
  }

  byte_buffer buf = std::move(feedback_buffer.value());
  bit_decoder dec(buf);

  // Unpack and check PDU header.
  uint32_t dc = 0;
  dec.unpack(dc, 1);
  if (dc != to_number(pdcp_dc_field::control)) {
    logger.log_error(buf.begin(),
                     buf.end(),
                     "Invalid D/C field in ROHC feedback. dc={} expected_dc={}",
                     dc,
                     to_number(pdcp_dc_field::control));
    return;
  }
  uint32_t cpt = 0;
  dec.unpack(cpt, 3);
  if (cpt != to_number(pdcp_control_pdu_type::interspersed_rohc_feedback)) {
    logger.log_error(buf.begin(),
                     buf.end(),
                     "Invalid CPT field in ROHC feedback. cpt={} expected_cpt={}",
                     cpt,
                     to_number(pdcp_control_pdu_type::interspersed_rohc_feedback));
    return;
  }
  uint32_t reserved = 0;
  dec.unpack(reserved, 4);
  if (reserved != 0) {
    logger.log_warning(
        buf.begin(), buf.end(), "Ignoring ROHC feedback because reserved bits are set. reserved={:#x}", reserved);
    return;
  }

  // Remove header and handle the ROHC feedback.
  buf.trim_head(1);

  size_t buf_len = buf.length();
  if (!rohc_comp->handle_feedback(std::move(buf))) {
    logger.log_warning("Failed to handle ROHC feedback. buf_len={}", buf_len);
  } else {
    logger.log_debug("Handled ROHC feedback. buf_len={}", buf_len);
  }
}

void pdcp_entity_tx::forward_rohc_feedback(byte_buffer rohc_feedback)
{
  logger.log_debug(rohc_feedback.begin(), rohc_feedback.end(), "TX ROHC feedback. len={}", rohc_feedback.length());

  // Pack header
  if (!prepend_control_pdu_header(rohc_feedback, pdcp_control_pdu_type::interspersed_rohc_feedback)) {
    logger.log_error("Could not add PDU header to ROHC feedback. {}", st);
    upper_cn.on_protocol_failure();
    return;
  }

  // Forward to lower layers.
  write_control_pdu_to_lower_layers(std::move(rohc_feedback));
}

/*
 * Ciphering and Integrity Protection Helpers
 */
void pdcp_entity_tx::apply_security(pdcp_tx_buffer_info buf_info)

{
  OCUDU_ZONE_SCOPED_NC("pdcp_tx::apply_security", tracy::Color::LightSeaGreen);
  auto     pre      = std::chrono::steady_clock::now();
  uint32_t tx_count = buf_info.count;

  // Apply deciphering and integrity check
  security::security_status status = apply_ciphering_and_integrity_protection(buf_info.buf, tx_count);

  if (not is_success(status)) {
    auto handle_failure = [this, status = status, count = tx_count, token = std::move(buf_info.token)]() {
      switch (status) {
        case security::security_status::integrity_failure:
          logger.log_warning("Applying integrity failed, dropping PDU. count={}", count);
          upper_cn.on_protocol_failure();
          break;
        case security::security_status::ciphering_failure:
          logger.log_warning("Applying ciphering failed, dropping PDU. count={}", count);
          upper_cn.on_protocol_failure();
          break;
        case security::security_status::buffer_failure:
          logger.log_error("Buffer error when ciphering and applying integrity, dropping PDU. count={}", count);
          upper_cn.on_protocol_failure();
          break;
        case security::security_status::engine_failure:
          logger.log_error("Engine error when ciphering and applying integrity, dropping PDU. count={}", count);
          upper_cn.on_protocol_failure();
          break;
        case security::security_status::success:
        case security::security_status::success_unprotected:
          logger.log_error("Unexpected error handling, dropping PDU. count={} status={}", count, status);
          upper_cn.on_protocol_failure();
          break;
      }
    };
    if (not ue_dl_executor.execute(std::move(handle_failure))) {
      logger.log_warning(
          "Dropped PDU with security error, UE executor queue is full. count={} status={}", tx_count, status);
    }
    return;
  }
  logger.log_debug(buf_info.buf.begin(), buf_info.buf.end(), "Security applied. count={}", tx_count);

  pdcp_tx_buffer_info pdu_info{.is_retx = buf_info.is_retx,
                               .retx_id = buf_info.retx_id,
                               .count   = tx_count,
                               .buf     = std::move(buf_info.buf),
                               .token   = std::move(buf_info.token)};

  auto post           = std::chrono::steady_clock::now();
  auto sdu_latency_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(post - pre);
  metrics.add_crypto_processing_latency(sdu_latency_ns.count());

  // apply reordering in UE executor
  auto fn = [this, pdu_info = std::move(pdu_info)]() mutable { apply_reordering(std::move(pdu_info)); };
  if (not ue_dl_executor.execute(std::move(fn))) {
    if (cfg.custom.warn_on_drop) {
      logger.log_warning("Dropped PDU, UE executor queue is full. count={}", tx_count);
    } else {
      logger.log_debug("Dropped PDU, UE executor queue is full. count={}", tx_count);
    }
  }
}

security::security_status pdcp_entity_tx::apply_ciphering_and_integrity_protection(byte_buffer& buf, uint32_t count)
{
  // obtain the thread-specific ID of the worker
  uint32_t worker_idx = execution_context::get_current_worker_index();

  if (worker_idx >= max_nof_crypto_workers) {
    ocudu_assertion_failure("Worker index exceeds number of crypto workers. worker_idx={} max_nof_crypto_workers={}",
                            worker_idx,
                            max_nof_crypto_workers);
    logger.log_error("Worker index exceeds number of crypto workers. worker_idx={} max_nof_crypto_workers={}",
                     worker_idx,
                     max_nof_crypto_workers);
    return security::security_status::engine_failure;
  }

  logger.log_debug("Using sec_engine with worker_idx={}. count={} pdu_len={}", worker_idx, count, buf.length());

  security::security_engine_tx* sec_engine = sec_engine_pool[worker_idx].get();
  if (sec_engine == nullptr) {
    // Security is not configured. Append zero MAC-I for SRBs, error for DRBs.
    if (is_srb()) {
      security::sec_mac mac = {};
      if (not buf.append(mac)) {
        logger.log_warning("Failed to append MAC-I to PDU. count={}", count);
        return security::security_status::buffer_failure;
      }
      return security::security_status::success_unprotected;
    }
    logger.log_error("Empty engine for DRB bearer. count={}", count);
    return security::security_status::engine_failure;
  }

  // TS 38.323, section 5.8: Ciphering
  // The data unit that is ciphered is the MAC-I and the
  // data part of the PDCP Data PDU except the
  // SDAP header and the SDAP Control PDU if included in the PDCP SDU.

  // TS 38.323, section 5.9: Integrity protection
  // The data unit that is integrity protected is the PDU header
  // and the data part of the PDU before ciphering.

  unsigned                  hdr_size = cfg.sn_size == pdcp_sn_size::size12bits ? 2 : 3;
  security::security_status status   = sec_engine->encrypt_and_protect_integrity(buf, hdr_size, count);
  if (not is_success(status)) {
    logger.log_warning("Failed to apply security on PDU. count={} status={}", count, status);
  }
  return status;
}

void pdcp_entity_tx::init_header_compression()
{
  if (cfg.header_compression.has_value() && cfg.header_compression->rohc_type == rohc_type_t::rohc) {
    rohc_comp = rohc_comp_factory.create_rohc_compressor(*cfg.header_compression);
    if (rohc_comp == nullptr) {
      logger.log_error("Failed to create ROHC compressor. {}", cfg);
    }
  }
}

bool pdcp_entity_tx::apply_header_compression(byte_buffer& buf)
{
  if (rohc_comp == nullptr) {
    return true;
  }
  // TODO: skip SDAP header if present
  buf = rohc_comp->compress(std::move(buf));
  if (buf.empty()) {
    logger.log_error("Header compression failed, dropping SDU and notifying RRC. {}", st);
    metrics.add_lost_sdus(1);
    upper_cn.on_protocol_failure();
    return false;
  }
  return true;
}

/*
 * Security configuration
 */
void pdcp_entity_tx::configure_security(security::sec_128_as_config sec_cfg,
                                        security::integrity_enabled integrity_enabled_,
                                        security::ciphering_enabled ciphering_enabled_)
{
  ocudu_assert((is_srb() && sec_cfg.domain == security::sec_domain::rrc) ||
                   (!is_srb() && sec_cfg.domain == security::sec_domain::up),
               "Invalid PDCP TX sec_domain={} for {} in {}",
               sec_cfg.domain,
               rb_type,
               rb_id);
  ocudu_assert(integrity_enabled_ != security::integrity_enabled::smc_transition,
               "Invalid PDCP TX integrity={} for {} in {}",
               integrity_enabled_,
               rb_type,
               rb_id);
  // The 'NULL' integrity protection algorithm (nia0) is used only for SRBs and for the UE in limited service mode,
  // see TS 33.501 [11] and when used for SRBs, integrity protection is disabled for DRBs. In case the ′NULL'
  // integrity protection algorithm is used, 'NULL' ciphering algorithm is also used.
  // Ref: TS 38.331 Sec. 5.3.1.2
  //
  // From TS 33.501 Sec. 6.7.3.6: UEs that are in limited service mode (LSM) and that cannot be authenticated (...)
  // may still be allowed to establish emergency session by sending the emergency registration request message. (...)
  if ((sec_cfg.integ_algo == security::integrity_algorithm::nia0) &&
      (!is_srb() || sec_cfg.cipher_algo != security::ciphering_algorithm::nea0)) {
    logger.log_error("Integrity algorithm NIA0 is only permitted for SRBs configured with NEA0. is_srb={} NIA{} NEA{}",
                     is_srb(),
                     sec_cfg.integ_algo,
                     sec_cfg.cipher_algo);
  }

  // Evaluate and store integrity indication
  if (integrity_enabled_ != security::integrity_enabled::off) {
    if (!sec_cfg.k_128_int.has_value()) {
      logger.log_error("Cannot enable integrity protection: Integrity key is not configured.");
      return;
    }
    if (!sec_cfg.integ_algo.has_value()) {
      logger.log_error("Cannot enable integrity protection: Integrity algorithm is not configured.");
      return;
    }
  } else {
    ocudu_assert(!is_srb(), "Integrity protection cannot be disabled for SRBs.");
  }
  integrity_enabled = integrity_enabled_;

  // Evaluate and store ciphering indication
  ciphering_enabled = ciphering_enabled_;

  auto direction = cfg.direction == pdcp_security_direction::uplink ? security::security_direction::uplink
                                                                    : security::security_direction::downlink;
  // Remove previous security engines
  sec_engine_pool.clear();
  sec_engine_pool.reserve(max_nof_crypto_workers);

  // Populate new security engines
  for (uint32_t i = 0; i < max_nof_crypto_workers; i++) {
    std::unique_ptr<security::security_engine_tx> sec_engine = create_security_engine_tx(
        security_engine_creation_message{sec_cfg, bearer_id, direction, integrity_enabled, ciphering_enabled});
    sec_engine_pool.push_back(std::move(sec_engine));
  }

  logger.log_info("Security configured: NIA{} ({}) NEA{} ({}) domain={}",
                  sec_cfg.integ_algo,
                  integrity_enabled,
                  sec_cfg.cipher_algo,
                  ciphering_enabled,
                  sec_cfg.domain);
  if (sec_cfg.k_128_int.has_value()) {
    logger.log_info("128 K_int: {}", sec_cfg.k_128_int.value());
  }
  logger.log_info("128 K_enc: {}", sec_cfg.k_128_enc);
}

/*
 * Status report and data recovery
 */
void pdcp_entity_tx::send_status_report()
{
  if (cfg.status_report_required) {
    logger.log_info("Status report triggered.");
    byte_buffer status_report = status_provider->compile_status_report();
    write_control_pdu_to_lower_layers(std::move(status_report));
  } else {
    logger.log_warning("Status report triggered but not configured.");
  }
}

void pdcp_entity_tx::data_recovery()
{
  ocudu_assert(!is_srb() && cfg.rlc_mode == pdcp_rlc_mode::am, "Invalid bearer type for data recovery.");
  logger.log_info("Data recovery requested.");

  /*
   * TS 38.323 Sec. 5.4.1:
   * [...] the receiving PDCP entity shall trigger a PDCP status report when:
   * [...] -upper layer requests a PDCP data recovery; [...]
   */
  if (cfg.status_report_required) {
    send_status_report();
  }
  retransmit_all_pdus();
}

void pdcp_entity_tx::reset_count()
{
  reset();
  logger.log_info("Reset PDCP TX COUNT. {}", st);
}

void pdcp_entity_tx::reset()
{
  st = {0, 0, 0, 0, 0};
  tx_window.clear();
  if (cfg.discard_timer.has_value()) {
    discard_timer.stop();
  }
  logger.log_debug("Entity was reset. {}", st);
}

void pdcp_entity_tx::retransmit_all_pdus()
{
  if (!cfg.discard_timer.has_value()) {
    logger.log_debug("Cannot retransmit. No discard timer configured.");
    return;
  }
  if (!is_am()) {
    logger.log_error("Cannot retransmit. Not an AM bearer.");
    return;
  }

  // Since we are retransmitting, rewind tx_trans to tx_next_ack
  st.tx_trans = st.tx_next_ack;

  // Also rewind tx_trans_pending to tx_next_ack. Any PDUs pending
  // transmission will be dropped, as the retransmit ID will no longer match.
  st.tx_trans_crypto = st.tx_next_ack;
  retransmit_id++;

  for (uint32_t count = st.tx_next_ack; count < st.tx_next; count++) {
    if (tx_window.has_sn(count)) {
      pdcp_tx_window_element& window_elem = tx_window[count];

      // Create a copy of the SDU buffer that is stored in the TX window
      auto exp_buf_copy = window_elem.sdu_info.sdu.deep_copy();
      if (not exp_buf_copy.has_value()) {
        logger.log_error(
            "Could not deep copy SDU for retransmission, dropping SDU and notifying RRC. count={} {}", count, st);
        metrics.add_lost_sdus(1);
        upper_cn.on_protocol_failure();
        return;
      }

      byte_buffer buf = std::move(exp_buf_copy.value());

      // Perform header compression if required.
      if (!apply_header_compression(buf)) {
        // Compression failed.
        return;
      }

      // Prepare header
      pdcp_data_pdu_header hdr = {};
      hdr.sn                   = SN(count);

      // Pack header
      if (!prepend_data_pdu_header(buf, hdr)) {
        logger.log_error("Could not add PDU header, dropping SDU and notifying RRC. count={} {}", count, st);
        metrics.add_lost_sdus(1);
        upper_cn.on_protocol_failure();
        return;
      }

      /// Prepare buffer info struct to pass to crypto executor.
      pdcp_tx_buffer_info buf_info{.is_retx = true,
                                   .retx_id = retransmit_id,
                                   .count   = count,
                                   .buf     = std::move(buf),
                                   .token   = pdcp_crypto_token(token_mngr)};

      auto fn = [this, buf_info = std::move(buf_info)]() mutable { apply_security(std::move(buf_info)); };
      if (not crypto_executor.execute(std::move(fn))) {
        logger.log_warning("Dropped PDU, crypto executor queue is full. st={}", st);
        metrics.add_lost_sdus(1);
      }
    }
  }
}

/*
 * Notification Helpers
 */
void pdcp_entity_tx::handle_transmit_notification(uint32_t notif_sn)
{
  if (OCUDU_UNLIKELY(stopped)) {
    logger.log_debug("Dropping transmit notification. Entity is stopped");
    return;
  }

  handle_transmit_notification_impl(notif_sn, false);
}

void pdcp_entity_tx::handle_transmit_notification_impl(uint32_t notif_sn, bool is_retx)
{
  logger.log_debug("Handling transmit notification for notif_sn={} is_retx={}", notif_sn, is_retx);
  if (notif_sn >= pdcp_sn_cardinality(cfg.sn_size)) {
    logger.log_error(
        "Invalid transmit notification for notif_sn={} exceeds sn_size={}. is_retx={}", notif_sn, cfg.sn_size, is_retx);
    return;
  }
  uint32_t notif_count = notification_count_estimation(notif_sn);
  if (notif_count < st.tx_next && notif_count >= st.tx_trans_crypto) {
    // Filter (outdated) notifications that have a valid count value but were not yet encrypted/transmitted in current
    // (re)transmission cycle, i.e. after reestablishment.
    logger.log_info("Dropped outdated transmit notification after reestablishment. notif_sn={} notif_count={} {}",
                    notif_sn,
                    notif_count,
                    st);
    return;
  }
  if (notif_count < st.tx_trans) {
    logger.log_info("Invalid notification SN, notif_count is too low. notif_sn={} notif_count={} is_retx={} {}",
                    notif_sn,
                    notif_count,
                    is_retx,
                    st);
    return;
  }
  if (notif_count >= st.tx_next) {
    logger.log_error("Invalid notification SN, notif_count is too high. notif_sn={} notif_count={} is_retx={} {}",
                     notif_sn,
                     notif_count,
                     is_retx,
                     st);
    return;
  }
  st.tx_trans = notif_count + 1;
  logger.log_debug("Updated tx_trans. {}", st);

  // Stop discard timers if required
  if (!cfg.discard_timer.has_value()) {
    return;
  }

  if (is_um()) {
    stop_discard_timer(notif_count);
  }
}

void pdcp_entity_tx::handle_delivery_notification(uint32_t notif_sn)
{
  if (OCUDU_UNLIKELY(stopped)) {
    logger.log_debug("Dropping delivery notification. Entity is stopped");
    return;
  }

  handle_delivery_notification_impl(notif_sn, false);
}

void pdcp_entity_tx::handle_delivery_notification_impl(uint32_t notif_sn, bool is_retx)
{
  logger.log_debug("Handling delivery notification for notif_sn={} is_retx={}", notif_sn, is_retx);
  if (notif_sn >= pdcp_sn_cardinality(cfg.sn_size)) {
    logger.log_error(
        "Invalid delivery notification for notif_sn={} exceeds sn_size={}. is_retx={}", notif_sn, cfg.sn_size, is_retx);
    return;
  }
  uint32_t notif_count = notification_count_estimation(notif_sn);
  if (notif_count >= st.tx_next) {
    logger.log_error("Got notification for invalid COUNT. notif_count={} is_retx={} {}", notif_count, is_retx, st);
    return;
  }

  // Stop discard timers if required
  if (!cfg.discard_timer.has_value()) {
    return;
  }

  if (is_am()) {
    stop_discard_timer(notif_count);
  } else {
    logger.log_error(
        "Ignored unexpected PDU delivery notification in UM bearer. notif_sn={} is_retx={}", notif_sn, is_retx);
  }
}

void pdcp_entity_tx::handle_retransmit_notification(uint32_t notif_sn)
{
  if (OCUDU_UNLIKELY(stopped)) {
    logger.log_debug("Dropping retransmit notification. Entity is stopped");
    return;
  }

  if (OCUDU_UNLIKELY(is_srb())) {
    logger.log_error("Ignored unexpected PDU retransmit notification in SRB. notif_sn={}", notif_sn);
    return;
  }
  if (OCUDU_UNLIKELY(is_um())) {
    logger.log_error("Ignored unexpected PDU retransmit notification in UM bearer. notif_sn={}", notif_sn);
    return;
  }

  handle_transmit_notification_impl(notif_sn, true);
}

void pdcp_entity_tx::handle_delivery_retransmitted_notification(uint32_t notif_sn)
{
  if (OCUDU_UNLIKELY(stopped)) {
    logger.log_debug("Dropping delivery retransmitted notification. Entity is stopped");
    return;
  }

  if (OCUDU_UNLIKELY(is_srb())) {
    logger.log_error("Ignored unexpected PDU delivery retransmitted notification in SRB. notif_sn={}", notif_sn);
    return;
  }
  if (OCUDU_UNLIKELY(is_um())) {
    logger.log_error("Ignored unexpected PDU delivery retransmitted notification in UM bearer. notif_sn={}", notif_sn);
    return;
  }

  handle_delivery_notification_impl(notif_sn, true);
}

void pdcp_entity_tx::handle_desired_buffer_size_notification(uint32_t desired_bs)
{
  if (OCUDU_UNLIKELY(stopped)) {
    logger.log_debug("Dropping desired buffer size notification. Entity is stopped");
    return;
  }
  logger.log_debug("Got desired buffer size notification. bs={}", desired_bs);
  desired_buffer_size = desired_bs;

  if (!target_forwarding) {
    return;
  }
  target_fwd_st |= target_forwarding_st::desired_bs_rx;
  if (has_all(target_fwd_st, target_forwarding_st::pdcp_state_rx | target_forwarding_st::desired_bs_rx)) {
    /// Now that we have the state set correctly, we can flush the forward buffer.
    while (not forward_buffer.empty()) {
      forward_sdu_info fwd = std::move(forward_buffer.top());
      forward_buffer.pop();
      handle_forwarded_sdu_impl(std::move(fwd.buf), fwd.sn);
    }
  }

  if (!has_all(target_fwd_st,
               target_forwarding_st::pdcp_state_rx | target_forwarding_st::desired_bs_rx |
                   target_forwarding_st::end_marker_rx)) {
    return;
  }

  target_forwarding = false;
  target_fwd_st     = target_forwarding_st::none;
  /// Finished forwarding. Flush buffer for NG-U PDUs.
  while (not sdu_while_forwarding_buffer.empty()) {
    byte_buffer buf = std::move(sdu_while_forwarding_buffer.top());
    sdu_while_forwarding_buffer.pop();
    handle_sdu_impl(std::move(buf));
  }
}

uint32_t pdcp_entity_tx::notification_count_estimation(uint32_t notification_sn) const
{
  // Get lower edge of the window. If discard timer is enabled, use the lower edge of the tx_window, i.e. TX_NEXT_ACK.
  // If discard timer is not configured, use TX_TRANS as lower edge of window.
  uint32_t tx_lower;
  if (cfg.discard_timer.has_value()) {
    tx_lower = st.tx_next_ack;
  } else {
    tx_lower = st.tx_trans;
  }

  /*
   * Calculate NOTIFICATION_COUNT. This is adapted from TS 38.331 Sec. 5.2.2 "Receive operation" of the Rx side.
   *
   * - if NOTIFICATION_SN < SN(TX_LOWER) – Window_Size:
   *   - NOTIFICATION_HFN = HFN(TX_LOWER) + 1.
   * - else if NOTIFICATION_SN >= SN(TX_LOWER) + Window_Size:
   *   - NOTIFICATION_HFN = HFN(TX_LOWER) – 1.
   * - else:
   *   - NOTIFICATION_HFN = HFN(TX_LOWER);
   * - NOTIFICATION_COUNT = [NOTIFICATION_HFN, NOTIFICATION_SN].
   */
  uint32_t notification_hfn;
  if ((int64_t)notification_sn < (int64_t)SN(tx_lower) - (int64_t)window_size) {
    notification_hfn = HFN(tx_lower) + 1;
  } else if (notification_sn >= SN(tx_lower) + window_size) {
    notification_hfn = HFN(tx_lower) - 1;
  } else {
    notification_hfn = HFN(tx_lower);
  }
  return COUNT(notification_hfn, notification_sn);
}

/*
 * PDU Helpers
 */
bool pdcp_entity_tx::prepend_data_pdu_header(byte_buffer& buf, const pdcp_data_pdu_header& hdr) const
{
  // Sanity check: 18-bit SN not allowed for SRBs
  ocudu_assert(
      !(is_srb() && cfg.sn_size == pdcp_sn_size::size18bits), "Invalid SN size for SRB. sn_size={}", cfg.sn_size);

  unsigned hdr_len = cfg.sn_size == pdcp_sn_size::size12bits ? 2 : 3;
  auto     view    = buf.reserve_prepend(cfg.sn_size == pdcp_sn_size::size12bits ? 2 : 3);
  if (view.length() != hdr_len) {
    logger.log_error("Not enough space to write header. sn_size={}", cfg.sn_size);
    return false;
  }

  byte_buffer::iterator hdr_writer = buf.begin();
  if (hdr_writer == buf.end()) {
    logger.log_error("Not enough space to write header. sn_size={}", cfg.sn_size);
  }

  // Set D/C if required
  if (is_srb()) {
    // No D/C bit field.
    *hdr_writer = 0x00;
  } else {
    // D/C bit field (1).
    *hdr_writer = 0x80;
  }

  // Add SN
  switch (cfg.sn_size) {
    case pdcp_sn_size::size12bits:
      *hdr_writer |= (hdr.sn & 0x00000f00U) >> 8U;
      hdr_writer++;
      if (hdr_writer == buf.end()) {
        logger.log_error("Not enough space to write header. sn_size={}", cfg.sn_size);
      }
      *hdr_writer = hdr.sn & 0x000000ffU;
      break;
    case pdcp_sn_size::size18bits:
      *hdr_writer |= (hdr.sn & 0x00030000U) >> 16U;
      hdr_writer++;
      if (hdr_writer == buf.end()) {
        logger.log_error("Not enough space to write header. sn_size={}", cfg.sn_size);
      }
      *hdr_writer = (hdr.sn & 0x0000ff00U) >> 8U;
      hdr_writer++;
      if (hdr_writer == buf.end()) {
        logger.log_error("Not enough space to write header. sn_size={}", cfg.sn_size);
      }
      *hdr_writer = hdr.sn & 0x000000ffU;
      break;
    default:
      logger.log_error("Invalid sn_size={}", cfg.sn_size);
      return false;
  }
  return true;
}

bool pdcp_entity_tx::prepend_control_pdu_header(byte_buffer& buf, pdcp_control_pdu_type cpt) const
{
  constexpr size_t hdr_len = 1;
  auto             view    = buf.reserve_prepend(hdr_len);
  if (view.length() != hdr_len) {
    logger.log_error("Not enough space to write control PDU header.");
    return false;
  }

  byte_buffer::iterator hdr_writer = buf.begin();
  if (hdr_writer == buf.end()) {
    logger.log_error("Not enough space to write control PDU header.");
    return false;
  }

  // D/C bit field (1).
  *hdr_writer = (to_number(pdcp_dc_field::control) & 0x1) << 7;

  // PDU type
  *hdr_writer |= (to_number(cpt) & 0x3) << 4;

  return true;
}

uint32_t pdcp_entity_tx::get_pdu_size(const byte_buffer& sdu) const
{
  return pdcp_data_header_size(sn_size) + sdu.length() +
         (integrity_enabled == security::integrity_enabled::off ? 0 : 4);
}

/*
 * Timers
 */
void pdcp_entity_tx::stop_discard_timer(uint32_t highest_count)
{
  if (!cfg.discard_timer.has_value()) {
    logger.log_debug("Cannot stop discard timers. No discard timer configured. highest_count={}", highest_count);
    return;
  }

  // Transmission or delivery notification arrived for a COUNT that is outside of the TX_WINDOW.
  // This can happen if the notification arrived after the discard timer has expired.
  if (highest_count < st.tx_next_ack || highest_count >= st.tx_next) {
    logger.log_debug("Cannot stop discard timers. highest_count={} is outside tx_window. {}", highest_count, st);
    return;
  }
  logger.log_debug("Stopping discard timers. highest_count={}", highest_count);

  // Get oldest PDU time of arrival.
  if (not tx_window.has_sn(st.tx_next_ack)) {
    logger.log_error(
        "Trying to stop discard timers, but TX_NEXT_ACK not in TX window. highest_count={} st={} tx_window_size={}",
        highest_count,
        st,
        tx_window.get_nof_sdus());
    return;
  }

  // Stop discard timers and update TX_NEXT_ACK to oldest element in tx_window
  discard_timer.stop();
  while (st.tx_next_ack <= highest_count) {
    if (tx_window.has_sn(st.tx_next_ack)) {
      tx_window.remove_sdu(st.tx_next_ack);
      logger.log_debug("Stopped discard timer. count={}", st.tx_next_ack);
    }
    st.tx_next_ack++;
  }

  // Skip COUNTs that were never inserted into the tx_window.
  while (st.tx_next_ack < st.tx_next && !tx_window.has_sn(st.tx_next_ack)) {
    st.tx_next_ack++;
  }

  // Update TX_TRANS if it falls out of the tx_window
  st.tx_trans = std::max(st.tx_trans, st.tx_next_ack);

  // Restart discard timer if requrired.
  if (cfg.discard_timer.value() == pdcp_discard_timer::infinity) {
    return;
  }

  // There are still old PDUs, restart discard timer.
  if (st.tx_next_ack != st.tx_next) {
    auto& window_elem = tx_window[st.tx_next_ack];
    ocudu_assert(window_elem.sdu_info.tick_point_of_arrival.has_value(),
                 "Cannot update discard timer for SDU without arrival time. count={}",
                 window_elem.sdu_info.count);
    std::chrono::milliseconds new_timeout =
        compute_next_discard_timeout(window_elem.sdu_info.tick_point_of_arrival.value());
    logger.log_debug("Restarted discard timer. new_timeout={} {}", new_timeout, st);
    discard_timer.set(new_timeout, [this]() { discard_callback(); });
    discard_timer.run();
  }
}

void pdcp_entity_tx::discard_pdu(uint32_t count)
{
  if (!cfg.discard_timer.has_value()) {
    logger.log_debug("Cannot discard PDU. No discard timer configured. count={}", count);
    return;
  }
  if (count < st.tx_next_ack || count >= st.tx_next) {
    logger.log_warning("Cannot discard PDU. The PDU is outside tx_window. count={} {}", count, st);
    return;
  }
  if (!tx_window.has_sn(count)) {
    logger.log_warning("Cannot discard PDU. The PDU is missing in tx_window. count={} {}", count, st);
    return;
  }
  logger.log_debug("Discarding PDU. count={}", count);

  // Notify lower layers of the discard. It's the RLC to actually discard, if no segment was transmitted yet.
  lower_dn.on_discard_pdu(SN(count));

  tx_window.remove_sdu(count);

  // Update TX_NEXT_ACK to oldest element in tx_window
  while (st.tx_next_ack < st.tx_next && !tx_window.has_sn(st.tx_next_ack)) {
    st.tx_next_ack++;
  }

  // Update TX_TRANS if it falls out of the tx_window
  st.tx_trans = std::max(st.tx_trans, st.tx_next_ack);
}

// Discard Timer Callback (discardTimer)
void pdcp_entity_tx::discard_callback()
{
  if (stopped) {
    logger.log_debug("Discard timer expired after bearer was stopped. st={}", st);
    return;
  }
  logger.log_debug("Discard timer expired. st={}", st);

  // Add discard to metrics.
  metrics.add_discard_timouts(1);

  // Sanity check oldest PDU.
  if (not tx_window.has_sn(st.tx_next_ack)) {
    logger.log_error("Discard timer expired, but oldest PDU not in TX window. st={}", st);
    return;
  }

  // Discard all PDUs that match the discard timer tick.
  pdcp_tx_window_element& oldest_window_elem = tx_window[st.tx_next_ack];
  ocudu_assert(oldest_window_elem.sdu_info.tick_point_of_arrival.has_value(),
               "Cannot determine oldest time point in discard callback: SDU without arrival time. count={}",
               oldest_window_elem.sdu_info.count);
  tick_point_t oldest_timepoint = oldest_window_elem.sdu_info.tick_point_of_arrival.value();
  do {
    discard_pdu(st.tx_next_ack); // this updates st.tx_next_ack to the oldest PDU still in the window.
    if (not tx_window.has_sn(st.tx_next_ack)) {
      logger.log_debug("Finished discard callback. There are no new PDUs. st={}", st);
      break;
    }
    pdcp_tx_window_element& window_elem = tx_window[st.tx_next_ack];
    ocudu_assert(window_elem.sdu_info.tick_point_of_arrival.has_value(),
                 "Cannot update discard timer for SDU without arrival time. count={}",
                 window_elem.sdu_info.count);
    if (window_elem.sdu_info.tick_point_of_arrival != oldest_timepoint) {
      // Restart timeout for any pending SDUs.
      std::chrono::milliseconds new_timeout = compute_next_discard_timeout(oldest_timepoint);
      logger.log_debug("Finished discard callback. There are new PDUs with a new discard timer. new_timeout={}, st={}",
                       new_timeout,
                       st);
      discard_timer.set(new_timeout, [this]() { discard_callback(); });
      discard_timer.run();
      break;
    }
  } while (st.tx_next_ack != st.tx_next);
}

// Crypto reordering timeout
void pdcp_entity_tx::crypto_reordering_timeout()
{
  if (stopped) {
    logger.log_debug("Crypto reordering timer expired after bearer was stopped. timeout={} st={}",
                     pdcp_tx_crypto_reordering_timeout_ms,
                     st);
    return;
  }

  if (cfg.custom.warn_on_drop) {
    logger.log_warning("Crypto reordering timer expired. timeout={} st={}", pdcp_tx_crypto_reordering_timeout_ms, st);
  } else {
    logger.log_debug("Crypto reordering timer expired. timeout={} st={}", pdcp_tx_crypto_reordering_timeout_ms, st);
  }

  // Advance the TX_TRANS_CRYPTO to TX_REORD_CRYPTO.
  // Deliver all processed PDUs up until TX_REORD_CRYPTO.
  // Skip any PDUs that were already discarded.
  while (st.tx_trans_crypto < st.tx_reord_crypto) {
    if (!tx_window.has_sn(st.tx_trans_crypto) || tx_window[st.tx_trans_crypto].pdu.empty()) {
      logger.log_debug("Dropping SDU. count={}", st.tx_trans_crypto);
    } else {
      // Deliver the PDU.
      pdcp_tx_pdu_info pdu_info{.pdu     = std::move(tx_window[st.tx_trans_crypto].pdu),
                                .count   = st.tx_trans_crypto,
                                .sdu_toa = tx_window[st.tx_trans_crypto].sdu_info.time_of_arrival};
      write_data_pdu_to_lower_layers(std::move(pdu_info), false);
    }
    st.tx_trans_crypto = st.tx_trans_crypto + 1;
  }

  // Deliver in order PDUs and break at first missing PDU. Skip any discarded PDUs.
  for (uint32_t count = st.tx_trans_crypto; count < st.tx_next; count++) {
    // Skip any PDUs that were already discarded.
    if (!tx_window.has_sn(count)) {
      st.tx_trans_crypto = count + 1;
      continue;
    }

    // Break at first missing PDU.
    if (tx_window[count].pdu.empty()) {
      break;
    }

    // Deliver the PDU.
    pdcp_tx_pdu_info pdu_info{
        .pdu = std::move(tx_window[count].pdu), .count = count, .sdu_toa = tx_window[count].sdu_info.time_of_arrival};
    write_data_pdu_to_lower_layers(std::move(pdu_info), false);
    st.tx_trans_crypto = count + 1;

    // Automatically trigger delivery notifications when using test mode.
    if (cfg.custom.test_mode) {
      handle_transmit_notification(SN(count));
    }
  }

  remove_submitted_srb_sdus();

  // Update TX_CRYPTO_REORD to TX_NEXT if there are still PDUs that need to be processed.
  if (st.tx_trans_crypto < st.tx_next) {
    logger.log_debug("Updating tx_trans_crypto to tx_next. {}", st);
    st.tx_reord_crypto = st.tx_next;
    crypto_reordering_timer.run();
  }
}

void pdcp_entity_tx::data_forwarding_timeout()
{
  if (stopped) {
    logger.log_error("t-DataForwarding timer expired after bearer was stopped. timeout={}",
                     pdcp_tx_data_forwarding_timeout_ms);
    return;
  }
  if (!target_forwarding) {
    return;
  }
  logger.log_info("t-DataForwarding timer expired. timeout={}", pdcp_tx_data_forwarding_timeout_ms);

  if (has_all(target_fwd_st, target_forwarding_st::desired_bs_rx | target_forwarding_st::pdcp_state_rx)) {
    // Both PDCP state and desired buffer size received: flush forwarded SDUs normally.
    while (not forward_buffer.empty()) {
      forward_sdu_info fwd = std::move(forward_buffer.top());
      forward_buffer.pop();
      handle_forwarded_sdu_impl(std::move(fwd.buf), fwd.sn);
    }
  } else {
    // PDCP state or desired buffer size not yet received: forwarded SDUs cannot be transmitted.
    logger.log_warning("t-DataForwarding: dropping {} buffered forwarding SDUs. timeout={}",
                       forward_buffer.size(),
                       pdcp_tx_data_forwarding_timeout_ms);
    while (not forward_buffer.empty()) {
      forward_buffer.pop();
      metrics.add_lost_sdus(1);
    }
  }

  // In any case: stop target forwarding and flush NG-U SDU buffer immediately.
  target_forwarding = false;
  target_fwd_st     = target_forwarding_st::none;
  while (not sdu_while_forwarding_buffer.empty()) {
    byte_buffer buf = std::move(sdu_while_forwarding_buffer.top());
    sdu_while_forwarding_buffer.pop();
    handle_sdu_impl(std::move(buf));
  }
}

void pdcp_entity_tx::remove_submitted_srb_sdus()
{
  // Only AM DRBs retransmit stored PDCP SDUs (TS 38.323 section 5.1.2 and 5.5). An SRB has no use for an SDU after its
  // PDU is submitted to lower layers.
  if (!is_srb()) {
    return;
  }
  while (st.tx_next_ack < st.tx_trans_crypto) {
    tx_window.remove_sdu(st.tx_next_ack);
    st.tx_next_ack++;
  }

  // Update TX_TRANS if it falls out of the tx_window
  st.tx_trans = std::max(st.tx_trans, st.tx_next_ack);
}

pdcp_entity_tx::early_drop_reason pdcp_entity_tx::check_early_drop(const byte_buffer& buf)
{
  if (desired_buffer_size == 0) {
    return early_drop_reason::zero_dbs;
  }
  uint32_t pdu_size            = get_pdu_size(buf);
  uint32_t updated_buffer_size = tx_window.get_pdu_bytes(integrity_enabled) + pdu_size;
  if (updated_buffer_size > desired_buffer_size) {
    return early_drop_reason::full_rlc_queue;
  }
  if ((st.tx_next - st.tx_next_ack) >= (window_size - 1)) {
    return early_drop_reason::full_window;
  }

  return early_drop_reason::no_drop;
}

std::chrono::milliseconds pdcp_entity_tx::compute_next_discard_timeout(tick_point_t oldest_pdu_arrival_tick_point)
{
  ocudu_assert(cfg.discard_timer.value() != pdcp_discard_timer::infinity,
               "Cannot compute next discard timeout with discard_timer={}",
               cfg.discard_timer);
  tick_point_t now = discard_timer.now();

  unsigned expire_at_tick_point =
      std::max(oldest_pdu_arrival_tick_point + static_cast<unsigned>(cfg.discard_timer.value()), now);
  return std::chrono::milliseconds{expire_at_tick_point - now};
}

void pdcp_entity_tx::buffer_regular_sdu(byte_buffer buf)
{
  if (not sdu_buffer.try_push(std::move(buf))) {
    if (cfg.custom.warn_on_drop) {
      logger.log_warning("Dropping SDU. SDU buffer is full");
    } else {
      logger.log_debug("Dropping SDU. SDU buffer is full");
    }
    metrics.add_lost_sdus(1);
    return;
  }
}

void pdcp_entity_tx::buffer_regular_sdu_while_forwarding(byte_buffer buf)
{
  bool was_empty = sdu_while_forwarding_buffer.empty();
  if (not sdu_while_forwarding_buffer.try_push(std::move(buf))) {
    if (cfg.custom.warn_on_drop) {
      logger.log_warning("Dropping SDU. SDU buffer is full");
    } else {
      logger.log_debug("Dropping SDU. SDU buffer is full");
    }
    metrics.add_lost_sdus(1);
    return;
  }
  if (was_empty && not data_forwarding_timer.is_running()) {
    data_forwarding_timer.run();
    logger.log_info("Started t-DataForwarding. timeout_ms={}", pdcp_tx_data_forwarding_timeout_ms);
  }
}

void pdcp_entity_tx::buffer_forwarded_sdu(byte_buffer buf, std::optional<uint32_t> sn)
{
  if (not sn) {
    logger.log_debug(buf.begin(), buf.end(), "Buffering forwarded SDU. sdu_len={}", buf.length());
  } else {
    logger.log_debug(buf.begin(), buf.end(), "Buffering forwarded SDU. sdu_len={} sn={}", buf.length(), *sn);
  }

  if (not forward_buffer.try_push(forward_sdu_info{std::move(buf), sn})) {
    if (cfg.custom.warn_on_drop) {
      logger.log_warning("Dropping forwarded SDU. SDU buffer is full");
    } else {
      logger.log_debug("Dropping forwarded SDU. SDU buffer is full");
    }
    metrics.add_lost_sdus(1);
    return;
  }
}

expected<uint32_t> pdcp_entity_tx::estimate_forwarded_sdu_count(uint32_t sn)
{
  uint32_t rcvd_hfn;
  uint32_t rcvd_count;
  if ((int64_t)sn < (int64_t)SN(st.tx_next) - (int64_t)window_size) {
    rcvd_hfn = HFN(st.tx_next) + 1;
  } else if (sn >= SN(st.tx_next) + window_size) {
    uint32_t hfn = HFN(st.tx_next);
    if (hfn == 0) {
      return make_unexpected(default_error_t{});
    }
    rcvd_hfn = hfn - 1;
  } else {
    rcvd_hfn = HFN(st.tx_next);
  }
  rcvd_count = COUNT(rcvd_hfn, sn);
  if (rcvd_count >= st.tx_next) {
    return make_unexpected(default_error_t{});
  }
  return rcvd_count;
}

pdcp_count_info pdcp_entity_tx::get_count() const
{
  pdcp_count_info count_info;
  uint32_t        count = st.tx_next;
  count_info.sn         = SN(count);
  count_info.hfn        = HFN(count);
  logger.log_info("Getting PDCP COUNT info. hfn={} sn={}", count_info.hfn, count_info.sn);
  return count_info;
}

void pdcp_entity_tx::set_count(pdcp_count_info count_info)
{
  uint32_t count = COUNT(count_info.hfn, count_info.sn);

  if (!target_forwarding) {
    logger.log_warning("Status transfer applied to bearer that is not yet forwarding. st={} count={}", st, count);
    return;
  }

  if (st.tx_next != 0 || st.tx_trans_crypto != 0 || st.tx_reord_crypto != 0 || st.tx_trans != 0 ||
      st.tx_next_ack != 0) {
    logger.log_warning("Status transfer applied to bearer with non-zero state. st={} count={}", st, count);
  }
  st = {count, count, count, count, count};
  logger.log_info("Setted PDCP TX state. {}", st);

  target_fwd_st |= target_forwarding_st::pdcp_state_rx;

  /// Received the desired buffer state and the the PDCP state.
  /// We can start forwarding SDUs to the lower layers.
  if (has_all(target_fwd_st, target_forwarding_st::pdcp_state_rx | target_forwarding_st::desired_bs_rx)) {
    /// Now that we have the state set correctly, we can flush the forward buffer.
    while (not forward_buffer.empty()) {
      forward_sdu_info fwd = std::move(forward_buffer.top());
      forward_buffer.pop();
      handle_forwarded_sdu_impl(std::move(fwd.buf), fwd.sn);
    }
  }

  /// If end-marker already received, we can flush new SDUs too.
  if (!has_all(target_fwd_st,
               target_forwarding_st::pdcp_state_rx | target_forwarding_st::desired_bs_rx |
                   target_forwarding_st::end_marker_rx)) {
    // No end-marker yet, we are done.
    return;
  }

  target_forwarding = false;
  target_fwd_st     = target_forwarding_st::none;
  /// Finished forwarding. Flush buffer for NG-U PDUs.
  while (not sdu_while_forwarding_buffer.empty()) {
    byte_buffer buf = std::move(sdu_while_forwarding_buffer.top());
    sdu_while_forwarding_buffer.pop();
    handle_sdu_impl(std::move(buf));
  }
}

void pdcp_entity_tx::start_source_dl_forwarding(pdcp_tx_forward_notifier* tx_forward_)
{
  forward_dn = tx_forward_;
  for (uint32_t count = st.tx_next_ack; count < st.tx_next; ++count) {
    // Forward each stored SDU.
    if (tx_window.has_sn(count) && !tx_window[count].sdu_info.sdu.empty()) {
      forward_dn->on_new_pdu(std::move(tx_window[count].sdu_info.sdu), SN(tx_window[count].sdu_info.count));
      logger.log_info("TX forwarded SDU. node=src count={}", count);
    }
  }
  logger.log_info("DL forwarding started. node=src st={}", st);
}

void pdcp_entity_tx::stop_source_dl_forwarding()
{
  if (!forward_dn) {
    logger.log_info("Request to stop source forwarding received, but forwarding is not enabled.");
    return;
  }
  forward_dn->on_forwarding_stopped();
}

void pdcp_entity_tx::start_target_dl_forwarding()
{
  target_forwarding = true;
}

void pdcp_entity_tx::stop_target_dl_forwarding()
{
  if (!target_forwarding) {
    return;
  }

  data_forwarding_timer.stop();

  target_fwd_st |= target_forwarding_st::end_marker_rx;

  if (!has_all(target_fwd_st,
               target_forwarding_st::desired_bs_rx | target_forwarding_st::pdcp_state_rx |
                   target_forwarding_st::end_marker_rx)) {
    // We have not received all messages needed to stop forwarding.
    return;
  }

  /// We recevied desired buffer state, the PDCP state and the end-marker.
  /// We can stop forwarding and flush the buffer.
  target_forwarding = false;
  target_fwd_st     = target_forwarding_st::none;

  /// Flush buffer for NG-U PDUs.
  while (not sdu_while_forwarding_buffer.empty()) {
    byte_buffer buf = std::move(sdu_while_forwarding_buffer.top());
    sdu_while_forwarding_buffer.pop();
    handle_sdu_impl(std::move(buf));
  }
}

bool pdcp_entity_tx::drop_sdu_if_stopped()
{
  if (OCUDU_UNLIKELY(stopped)) {
    if (not cfg.custom.warn_on_drop) {
      logger.log_info("Dropping SDU. Entity is stopped");
    } else {
      logger.log_warning("Dropping SDU. Entity is stopped");
    }
    metrics.add_lost_sdus(1);
    return true;
  }
  return false;
}

bool pdcp_entity_tx::drop_oversized_sdu(const byte_buffer& buf)
{
  if (OCUDU_UNLIKELY(buf.length() > PDCP_SDU_MAX_SIZE)) {
    logger.log_warning(
        "Dropping SDU. Cause: SDU too large. sdu_len={} max_sdu_len={}", buf.length(), PDCP_SDU_MAX_SIZE);
    metrics.add_lost_sdus(1);
    return true;
  }
  return false;
}

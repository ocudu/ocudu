// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "rlc_bearer_logger.h"
#include "rlc_bearer_metrics_collector.h"
#include "rlc_rx_metrics_container.h"
#include "ocudu/pcap/rlc_pcap.h"
#include "ocudu/rlc/rlc_config.h"
#include "ocudu/rlc/rlc_rx.h"
#include <limits>

namespace ocudu {

/// Base class used for receiving RLC bearers.
/// It provides interfaces for the RLC bearers, for the lower layers
class rlc_rx_entity : public rlc_rx_lower_layer_interface
{
protected:
  rlc_rx_entity(gnb_du_id_t                       gnb_du_id,
                du_ue_index_t                     ue_index,
                rb_id_t                           rb_id,
                rlc_rx_upper_layer_data_notifier& upper_dn_,
                rlc_bearer_metrics_collector&     metrics_coll_,
                rlc_pcap&                         pcap_,
                task_executor&                    ue_executor_,
                timer_manager&                    timers) :
    logger("RLC", {gnb_du_id, ue_index, rb_id, "UL"}),
    upper_dn(upper_dn_),
    metrics(metrics_coll_.get_metrics_period().count()),
    pcap(pcap_),
    ue_timer_factory{timers, ue_executor_},
    high_metrics_timer(ue_timer_factory.create_timer()),
    metrics_coll(metrics_coll_)
  {
    if (metrics_coll.get_metrics_period().count()) {
      high_metrics_timer.set(std::chrono::milliseconds(metrics_coll.get_metrics_period().count()), [this]() {
        metrics_coll.push_rx_high_metrics(metrics.get_and_reset_metrics());
        high_metrics_timer.run();
      });
      high_metrics_timer.run();
    }
  }

  /// Validates segment bounds against the 16-bit SO limit. Logs and counts malformed PDUs on failure.
  bool validate_segment_bounds(rlc_si_field si, uint16_t so, size_t payload_len)
  {
    if (si == rlc_si_field::full_sdu) {
      return true;
    }

    // A non-final segment must leave a start offset for the next segment.
    const auto   max_non_final_len = static_cast<size_t>(std::numeric_limits<uint16_t>::max() - so);
    const size_t max_len           = si == rlc_si_field::last_segment ? max_non_final_len + 1 : max_non_final_len;
    if (payload_len <= max_len) {
      return true;
    }
    logger.log_warning("Dropped PDU with invalid segment bounds. si={} so={} payload_len={}", si, so, payload_len);
    metrics.metrics_add_malformed_pdus(1);
    return false;
  }

  rlc_bearer_logger                 logger;
  rlc_rx_upper_layer_data_notifier& upper_dn;
  rlc_rx_metrics_container          metrics;
  rlc_pcap&                         pcap;
  timer_factory                     ue_timer_factory;

  unique_timer high_metrics_timer;

private:
  rlc_bearer_metrics_collector& metrics_coll;

public:
  /// \brief Stops all internal timers.
  ///
  /// This function is inteded to be called upon removal of the bearer before destroying it.
  /// It stops all timers with handlers that may delegate tasks to another executor that could face a deleted object at
  /// a later execution time.
  /// Before this function is called, the adjacent layers should already be disconnected so that no timer is restarted.
  ///
  /// Note: This function shall only be called from ue_executor.
  virtual void stop() = 0;

  rlc_rx_metrics get_metrics() { return metrics.get_metrics(); }
};

} // namespace ocudu

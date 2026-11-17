// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "udp_gateway_metrics.h"
#include "apps/helpers/metrics/helpers.h"
#include "apps/helpers/metrics/metrics_config.h"
#include "apps/helpers/metrics/metrics_helpers.h"
#include "apps/services/remote_control/remote_server_metrics_gateway.h"
#include "external/nlohmann/json.hpp"
#include "ocudu/ocudulog/log_channel.h"
#include "ocudu/support/engineering_notation.h"
#include "ocudu/support/timers.h"

using namespace ocudu;
using namespace app_helpers;

namespace {

/// Returns the bit rate in bps of the given number of bytes transferred during the given period.
double to_bitrate_bps(uint64_t nof_bytes, std::chrono::milliseconds period)
{
  if (period.count() == 0) {
    return 0;
  }
  return static_cast<double>(nof_bytes) * 8 * 1000 / period.count();
}

/// UDP gateway metrics producer, that reports the traffic counted on each socket since the previous report.
class udp_gateway_metrics_producer_impl : public app_services::metrics_producer
{
public:
  udp_gateway_metrics_producer_impl(std::string                                               if_name_,
                                    udp_socket_metrics_source                                 source_,
                                    timer_manager&                                            timers_,
                                    app_services::metrics_notifier<udp_gateway_metrics_impl>& notifier_) :
    if_name(std::move(if_name_)),
    source(std::move(source_)),
    timers(timers_),
    notifier(notifier_),
    last_report_tick(timers.now()),
    // The sockets may already have traffic, which must not be reported as traffic of the first period.
    previous(source())
  {
  }

  void on_new_report_period() override
  {
    const tick_point_t now = timers.now();
    // Each timer tick is one millisecond.
    const std::chrono::milliseconds period{now - last_report_tick};
    last_report_tick = now;

    std::vector<udp_socket_metrics> current = source();
    std::vector<udp_socket_metrics> report  = current;
    // The sockets of an interface are created at startup, so they are listed in the same order on every report.
    for (unsigned i = 0, e = std::min(report.size(), previous.size()); i != e; ++i) {
      report[i].counters = current[i].counters - previous[i].counters;
    }
    previous = std::move(current);

    notifier.on_new_metric(udp_gateway_metrics_impl{if_name, period, std::move(report)});
  }

private:
  const std::string                                         if_name;
  udp_socket_metrics_source                                 source;
  timer_manager&                                            timers;
  app_services::metrics_notifier<udp_gateway_metrics_impl>& notifier;
  /// Timer tick of the previous report.
  tick_point_t last_report_tick;
  /// Counters of the sockets at the previous report.
  std::vector<udp_socket_metrics> previous;
};

/// Log consumer for the UDP gateway metrics, which logs one line per socket.
class udp_gateway_metrics_consumer_log : public app_services::metrics_consumer<udp_gateway_metrics_impl>
{
public:
  explicit udp_gateway_metrics_consumer_log(ocudulog::log_channel& log_chan_) : log_chan(log_chan_) {}

  // See interface for documentation.
  void handle_metric(const udp_gateway_metrics_impl& metric) override
  {
    for (const udp_socket_metrics& socket : metric.sockets) {
      const udp_network_gateway_metrics& m = socket.counters;
      log_chan("UDP metrics: if={} addr={}:{} tx=[nof_pdus={} rate={}bps nof_dropped_pdus={}] rx=[nof_pdus={} "
               "rate={}bps nof_dropped_pdus={}]",
               metric.if_name,
               socket.bind_address,
               socket.bind_port,
               m.nof_tx_pdus,
               float_to_eng_string(to_bitrate_bps(m.nof_tx_bytes, metric.period), 1, false),
               m.nof_tx_dropped_pdus,
               m.nof_rx_pdus,
               float_to_eng_string(to_bitrate_bps(m.nof_rx_bytes, metric.period), 1, false),
               m.nof_rx_dropped_pdus);
    }
  }

private:
  ocudulog::log_channel& log_chan;
};

/// JSON consumer for the UDP gateway metrics.
class udp_gateway_metrics_consumer_json : public app_services::metrics_consumer<udp_gateway_metrics_impl>
{
public:
  explicit udp_gateway_metrics_consumer_json(app_services::remote_server_metrics_gateway& gateway_) : gateway(gateway_)
  {
  }

  // See interface for documentation.
  void handle_metric(const udp_gateway_metrics_impl& metric) override
  {
    nlohmann::json json;
    json["timestamp"]      = get_time_stamp();
    auto& json_udp         = json["udp"];
    json_udp["interface"]  = metric.if_name;
    json_udp["period_ms"]  = metric.period.count();
    nlohmann::json sockets = nlohmann::json::array();
    for (const udp_socket_metrics& socket : metric.sockets) {
      const udp_network_gateway_metrics& m = socket.counters;
      nlohmann::json                     json_socket;
      json_socket["bind_address"] = socket.bind_address;
      json_socket["bind_port"]    = socket.bind_port;
      auto& json_tx               = json_socket["tx"];
      json_tx["nof_pdus"]         = m.nof_tx_pdus;
      json_tx["nof_bytes"]        = m.nof_tx_bytes;
      json_tx["bitrate_bps"]      = to_bitrate_bps(m.nof_tx_bytes, metric.period);
      json_tx["nof_dropped_pdus"] = m.nof_tx_dropped_pdus;
      auto& json_rx               = json_socket["rx"];
      json_rx["nof_pdus"]         = m.nof_rx_pdus;
      json_rx["nof_bytes"]        = m.nof_rx_bytes;
      json_rx["bitrate_bps"]      = to_bitrate_bps(m.nof_rx_bytes, metric.period);
      json_rx["nof_dropped_pdus"] = m.nof_rx_dropped_pdus;
      sockets.push_back(std::move(json_socket));
    }
    json_udp["sockets"] = std::move(sockets);

    gateway.send(json.dump(-1));
  }

private:
  app_services::remote_server_metrics_gateway& gateway;
};

} // namespace

void app_helpers::add_udp_gateway_metrics(app_services::metrics_channel_collection&    metrics_channels,
                                          std::string                                  if_name,
                                          udp_socket_metrics_source                    source,
                                          timer_manager&                               timers,
                                          const metrics_config&                        consumers_cfg,
                                          app_services::remote_server_metrics_gateway* json_gateway)
{
  auto& channel = app_services::make_channel<udp_gateway_metrics_impl>(metrics_channels);
  channel.add_producer(
      std::make_unique<udp_gateway_metrics_producer_impl>(std::move(if_name), std::move(source), timers, channel));

  if (consumers_cfg.enable_log_metrics) {
    channel.add_consumer(std::make_unique<udp_gateway_metrics_consumer_log>(fetch_logger_metrics_log_channel()));
  }

  if (consumers_cfg.enable_json_metrics) {
    report_error_if_not(json_gateway,
                        "Invalid remote server gateway for sending JSON metrics. Check that remote server is enabled");
    channel.add_consumer(std::make_unique<udp_gateway_metrics_consumer_json>(*json_gateway));
  }
}

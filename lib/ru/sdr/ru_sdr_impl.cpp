// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ru_sdr_impl.h"
#include "ocudu/ru/sdr/ru_sdr_factory.h"

using namespace ocudu;

ru_sdr_impl::ru_sdr_impl(const ru_sdr_impl_config& config, const ru_sdr_impl_dependencies& dependencies) :
  are_metrics_enabled(config.are_metrics_enabled),
  radio_metrics_collector(),
  radio_event_logger(dependencies.radio_logger),
  radio_event_dispatcher({&radio_metrics_collector, &radio_event_logger}),
  error_adapter(dependencies.logger, dependencies.error_notifier),
  rx_adapter(dependencies.rx_symbol_handler),
  timing_adapter(dependencies.timing_handler),
  metrics_collector(radio_metrics_collector, config.are_metrics_enabled ? config.nof_sectors : 0),
  controller_config{.srate_MHz = config.srate_MHz, .start_time = config.start_time},
  ru_downlink_hdlr({}),
  ru_uplink_request_hdlr({})
{
}

void ru_sdr_impl::set_lower_phy_sectors(std::vector<std::unique_ptr<lower_phy_sector>> lower_phy_sectors)
{
  phy_sectors = std::move(lower_phy_sectors);

  ocudu_assert(!phy_sectors.empty(), "SDR Radio Unit received an empty list of sectors");

  ocudu_assert(radio, "The radio must be set before the lower PHY sectors.");

  std::vector<lower_phy_controller*> sectors;
  sectors.reserve(phy_sectors.size());
  for (auto& sector : phy_sectors) {
    sectors.push_back(&sector->get_controller());
  }
  radio_unit_controller = create_sdr_ru_controller(controller_config, {.radio = *radio, .sectors = std::move(sectors)});

  ru_downlink_hdlr = ru_lower_phy_downlink_handler_impl([this]() -> std::vector<lower_phy_downlink_handler*> {
    std::vector<lower_phy_downlink_handler*> handlers;
    handlers.reserve(phy_sectors.size());
    for (auto& sector : phy_sectors) {
      handlers.push_back(&sector->get_downlink_handler());
    }
    return handlers;
  }());

  ru_uplink_request_hdlr =
      ru_lower_phy_uplink_request_handler_impl([this]() -> std::vector<lower_phy_uplink_request_handler*> {
        std::vector<lower_phy_uplink_request_handler*> handlers;
        handlers.reserve(phy_sectors.size());
        for (auto& sector : phy_sectors) {
          handlers.push_back(&sector->get_uplink_request_handler());
        }
        return handlers;
      }());
}

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ru_plugin.h"

#ifndef OCUDU_HAS_RU_PLUGIN

#include "ocudu/ru/ru_controller.h"
#include "ocudu/ru/ru_downlink_plane.h"
#include "ocudu/ru/ru_uplink_plane.h"
#include "ocudu/support/cli11_utils.h"
#include <yaml-cpp/yaml.h>

using namespace ocudu;

namespace {

/// Radio Unit controller stub, which only provides the operation controller.
class ru_controller_stub : public ru_controller, private ru_operation_controller
{
public:
  // See interface for documentation.
  ru_operation_controller& get_operation_controller() override { return *this; }

  // See interface for documentation.
  ru_gain_controller* get_gain_controller() override { return nullptr; }

  // See interface for documentation.
  ru_cfo_controller* get_cfo_controller() override { return nullptr; }

  // See interface for documentation.
  ru_center_frequency_controller* get_center_frequency_controller() override { return nullptr; }

  // See interface for documentation.
  ru_tx_time_offset_controller* get_tx_time_offset_controller() override { return nullptr; }

private:
  // See interface for documentation.
  void start() override {}

  // See interface for documentation.
  void stop() override {}
};

/// Radio Unit stub, which neither transmits nor receives, and does not notify any timing event.
class radio_unit_stub : public radio_unit, private ru_downlink_plane_handler, private ru_uplink_plane_handler
{
public:
  // See interface for documentation.
  ru_controller& get_controller() override { return controller; }

  // See interface for documentation.
  ru_downlink_plane_handler& get_downlink_plane_handler() override { return *this; }

  // See interface for documentation.
  ru_uplink_plane_handler& get_uplink_plane_handler() override { return *this; }

  // See interface for documentation.
  ru_metrics_collector* get_metrics_collector() override { return nullptr; }

private:
  // See interface for documentation.
  void handle_dl_data(const resource_grid_context& context, const shared_resource_grid& grid) override {}

  // See interface for documentation.
  void handle_prach_occasion(const prach_buffer_context& context, shared_prach_buffer buffer) override {}

  // See interface for documentation.
  void handle_new_uplink_slot(const resource_grid_context& context, const shared_resource_grid& grid) override {}

  ru_controller_stub controller;
};

/// Name of the configuration section of the Radio Unit plugin stub.
constexpr std::string_view stub_section_name = "ru_plugin_stub";

/// Configuration of the Radio Unit plugin stub, which has no parameters.
class ru_plugin_unit_config_stub : public ru_plugin_unit_config
{
public:
  // See interface for documentation.
  void autoderive_parameters_after_parsing(CLI::App& app, unsigned nof_cells) override {}

  // See interface for documentation.
  bool validate(const du_high_unit_config& du_high_cfg) const override { return true; }

  // See interface for documentation.
  void register_loggers() override {}

  // See interface for documentation.
  bool is_realtime() const override { return true; }

  // See interface for documentation.
  flexible_o_du_unit_config::ru_config get_ru_config() const override { return {}; }

  // See interface for documentation.
  void fill_worker_manager_config(worker_manager_config& config) const override {}

  // See interface for documentation.
  void fill_yaml_schema(YAML::Node& node) const override
  {
    node[std::string(stub_section_name)] = YAML::Node(YAML::NodeType::Map);
  }

  // See interface for documentation.
  std::unique_ptr<radio_unit> create_radio_unit(const flexible_o_du_ru_config&       ru_config,
                                                const flexible_o_du_ru_dependencies& ru_dependencies) const override
  {
    return std::make_unique<radio_unit_stub>();
  }
};

/// Radio Unit plugin stub, which the O-RAN DU uses when no Radio Unit plugin is built in.
class ru_plugin_stub : public ru_plugin
{
public:
  // See interface for documentation.
  std::string_view get_section_name() const override { return stub_section_name; }

  // See interface for documentation.
  void on_parsing_configuration_registration(CLI::App& app) override
  {
    add_subcommand(
        app, std::string(stub_section_name), "Radio Unit plugin stub configuration, whose Radio Unit does nothing")
        ->configurable();
  }

  // See interface for documentation.
  ru_plugin_unit_config& get_unit_config() override { return unit_config; }

private:
  ru_plugin_unit_config_stub unit_config;
};

} // namespace

std::unique_ptr<ru_plugin> ocudu::create_ru_plugin()
{
  return std::make_unique<ru_plugin_stub>();
}

#endif // OCUDU_HAS_RU_PLUGIN

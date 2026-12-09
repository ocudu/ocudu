// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "apps/units/flexible_o_du/split_helpers/flexible_o_du_configs.h"
#include "ocudu/ru/ru.h"
#include <memory>
#include <string_view>

namespace CLI {
class App;
} // namespace CLI

namespace YAML {
class Node;
} // namespace YAML

namespace ocudu {

struct du_high_unit_config;
struct worker_manager_config;

/// \brief Parsed configuration of the Radio Unit plugin.
///
/// Provides the operations that the O-RAN DU applies to the configuration of its Radio Unit, in place of the dedicated
/// functions that the O-RAN DU provides for the configurations of its own Radio Units.
class ru_plugin_unit_config
{
public:
  /// Default destructor.
  virtual ~ru_plugin_unit_config() = default;

  /// Derives the configuration parameters after the parsing.
  virtual void autoderive_parameters_after_parsing(CLI::App& app, unsigned nof_cells) = 0;

  /// Validates the configuration. Returns true on success, otherwise false.
  virtual bool validate(const du_high_unit_config& du_high_cfg) const = 0;

  /// Registers the loggers of the Radio Unit.
  virtual void register_loggers() = 0;

  /// \brief Returns true if the Radio Unit operates in real time.
  ///
  /// Otherwise, the O-RAN DU operates in blocking mode.
  virtual bool is_realtime() const = 0;

  /// Returns the Radio Unit configuration of the flexible O-RAN DU.
  virtual flexible_o_du_unit_config::ru_config get_ru_config() const = 0;

  /// Fills the given worker manager configuration with the workers of the Radio Unit.
  virtual void fill_worker_manager_config(worker_manager_config& config) const = 0;

  /// Writes the configuration into the given YAML node.
  virtual void fill_yaml_schema(YAML::Node& node) const = 0;

  /// \brief Creates the Radio Unit from this configuration.
  ///
  /// It is the counterpart of the functions that create the Radio Units of the O-RAN DU from their configurations.
  virtual std::unique_ptr<radio_unit> create_radio_unit(const flexible_o_du_ru_config&       ru_config,
                                                        const flexible_o_du_ru_dependencies& ru_dependencies) const = 0;
};

/// \brief Radio Unit plugin interface of the flexible O-RAN DU.
///
/// The plugin provides a Radio Unit implementation that is not part of OCUDU. The O-RAN DU selects it when the
/// application configuration contains the configuration section of the plugin.
class ru_plugin
{
public:
  /// Default destructor.
  virtual ~ru_plugin() = default;

  /// Returns the name of the configuration section that selects the Radio Unit of the plugin.
  virtual std::string_view get_section_name() const = 0;

  /// Registers the configuration sections of the plugin.
  virtual void on_parsing_configuration_registration(CLI::App& app) = 0;

  /// Returns the configuration of the plugin, which the parsing fills.
  virtual ru_plugin_unit_config& get_unit_config() = 0;
};

/// \brief Creates the Radio Unit plugin.
///
/// Without a plugin, it returns a stub whose Radio Unit does nothing. A plugin replaces the stub by defining
/// \c OCUDU_HAS_RU_PLUGIN and this function in the \c ocudu_ru_plugin target.
std::unique_ptr<ru_plugin> create_ru_plugin();

} // namespace ocudu

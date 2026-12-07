// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "du_low_config_validator.h"
#include "ocudu/adt/format.h"
#include "ocudu/adt/interval.h"
#include "ocudu/cuda/support/cuda_device.h"
#include "ocudu/phy/upper/channel_processors/prach/prach_detector_phy_validator.h"
#include "ocudu/phy/upper/rx_symbol_printer_configuration.h"
#include <thread>

using namespace ocudu;

static bool validate_upper_phy_threads_appconfig(const du_low_unit_expert_threads_config& config)
{
  static const interval<unsigned, true> max_concurrency_range(0, std::thread::hardware_concurrency());

  bool valid = true;

  if (!max_concurrency_range.contains(config.max_pucch_concurrency)) {
    fmt::print("Maximum PUCCH concurrency (i.e., {}) must be in range {}.\n",
               config.max_pucch_concurrency,
               max_concurrency_range);
    valid = false;
  }

  if ((config.max_pusch_and_srs_concurrency != du_low_unit_expert_threads_config::concurrency_auto) &&
      !max_concurrency_range.contains(config.max_pusch_and_srs_concurrency)) {
    fmt::print("Maximum joint PUSCH and SRS concurrency (i.e., {}) must be in range {}.\n",
               config.max_pusch_and_srs_concurrency,
               max_concurrency_range);
    valid = false;
  }

  if ((config.pdsch_processor_type != "auto") && (config.pdsch_processor_type != "flexible") &&
      (config.pdsch_processor_type != "generic")) {
    fmt::print("Invalid PDSCH processor type. Valid types are: auto, generic and flexible.\n");
    valid = false;
  }

  if (!max_concurrency_range.contains(config.max_pdsch_concurrency)) {
    fmt::print("Maximum PDSCH concurrency (i.e., {}) must be in range {}.\n",
               config.max_pdsch_concurrency,
               max_concurrency_range);
    valid = false;
  }

  return valid;
}

static bool validate_expert_execution_unit_config(const du_low_unit_config& config)
{
  return validate_upper_phy_threads_appconfig(config.expert_execution_cfg.threads);
}

static bool validate_phy_prach_configuration(span<const du_low_prach_validation_config>& prach_cells_config)
{
  for (const auto& prach_cell_cfg : prach_cells_config) {
    error_type<std::string> valid_prach = validate_prach_detector_phy(prach_cell_cfg.format,
                                                                      prach_cell_cfg.prach_scs,
                                                                      prach_cell_cfg.zero_correlation_zone,
                                                                      prach_cell_cfg.nof_prach_ports);
    if (!valid_prach.has_value()) {
      fmt::print("Invalid configuration:\n    {}", valid_prach.error());
      return false;
    }
  }

  return true;
}

/// Validates expert physical layer configuration parameters.
static bool validate_expert_phy_unit_config(const du_low_unit_expert_upper_phy_config& config)
{
  bool valid = true;

  if ((config.pusch_sinr_calc_method != "channel_estimator") &&
      (config.pusch_sinr_calc_method != "post_equalization") && (config.pusch_sinr_calc_method != "evm")) {
    fmt::print(
        "Invalid PUSCH SINR calculation method. Valid types are: channel_estimator, post_equalization and evm.\n");
    valid = false;
  }

  if (config.pusch_decoder_max_iterations == 0) {
    fmt::print("Maximum PUSCH LDPC decoder iterations cannot be zero.\n");
    valid = false;
  }

  return valid;
}

static bool validate_cuda_unit_config(const du_low_unit_cuda_config& config)
{
  if ((config.prach_acceleration_mode != "auto") && (config.prach_acceleration_mode != "enabled") &&
      (config.prach_acceleration_mode != "disabled")) {
    fmt::print("Invalid PRACH acceleration mode. Valid modes are: auto, enabled and disabled.\n");
    return false;
  }

  // A mode that insists on the GPU is refused here rather than further on, so the user reads what
  // stops the acceleration: the build, the runtime, or the absence of a device.
  if (config.prach_acceleration_mode == "enabled") {
    expected<cuda::cuda_device_description, std::string> cuda_device = cuda::get_cuda_device();
    if (!cuda_device.has_value()) {
      fmt::print("PRACH detection acceleration is set to enabled, but {}.\n", cuda_device.error());
      return false;
    }
  }

  return true;
}

static bool validate_log_options(const du_low_unit_logger_config& config, const du_low_prach_validation_config& cell)
{
  const du_low_unit_rx_symbol_trigger_config& app_triggers = config.phy_rx_symbol_printer.triggers;
  rx_symbol_trigger_configuration triggers = {.prach_threshold_rssi_dB = app_triggers.prach_threshold_rssi_dB,
                                              .pusch_on_ko             = app_triggers.pusch_on_ko,
                                              .pusch_threshold_sinr_dB = app_triggers.pusch_threshold_sinr_dB,
                                              .pusch_threshold_iter    = app_triggers.pusch_threshold_iter,
                                              .pucch_on_ko             = app_triggers.pucch_on_ko,
                                              .pucch_threshold_sinr_dB = app_triggers.pucch_threshold_sinr_dB,
                                              .srs_threshold_rsrp_dB   = app_triggers.srs_threshold_rsrp_dB};
  if (!config.phy_rx_symbol_printer.filename.empty() && !triggers.has_prach_trigger() && !triggers.has_grid_trigger()) {
    fmt::print("Requested IQ dump without any trigger, enable at least one of the phy_rx_symbols trigger options.\n");
    return false;
  }

  if (!config.phy_rx_symbol_printer.filename.empty() && config.phy_rx_symbol_printer.port.has_value() &&
      (config.phy_rx_symbol_printer.port.value() >= cell.nof_antennas_ul)) {
    fmt::print("Requested IQ dump from Rx port {}, valid Rx ports are 0-{}.\n",
               config.phy_rx_symbol_printer.port.value(),
               cell.nof_antennas_ul - 1);
    return false;
  }

  return true;
}

bool ocudu::validate_du_low_config(const du_low_unit_config&                  config,
                                   span<const du_low_prach_validation_config> prach_cells_config)
{
  if (!validate_log_options(config.loggers, prach_cells_config.front())) {
    return false;
  }

  if (!validate_expert_phy_unit_config(config.expert_phy_cfg)) {
    return false;
  }

  if (!validate_expert_execution_unit_config(config)) {
    return false;
  }

  if (!validate_phy_prach_configuration(prach_cells_config)) {
    return false;
  }

  if (config.cuda_cfg && !validate_cuda_unit_config(config.cuda_cfg.value())) {
    return false;
  }

  return true;
}

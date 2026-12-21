// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "du_low_config_cli11_schema.h"
#include "apps/helpers/logger/logger_appconfig_cli11_utils.h"
#include "apps/helpers/metrics/metrics_config_cli11_schema.h"
#include "du_low_config.h"
#include "ocudu/adt/expected.h"
#include "ocudu/cuda/support/cuda_device.h"
#include "ocudu/support/cli11_utils.h"
#include "ocudu/support/string_parsing_utils.h"

using namespace ocudu;

static void configure_cli11_log_args(CLI::App& app, du_low_unit_logger_config& log_params)
{
  app_helpers::add_log_option(app, log_params.phy_level, "--phy_level", "PHY log level");
  app_helpers::add_log_option(app, log_params.hal_level, "--hal_level", "HAL log level");

  add_option(app,
             "--broadcast_enabled",
             log_params.broadcast_enabled,
             "Enable logging in the physical and MAC layer of broadcast messages and all PRACH opportunities")
      ->always_capture_default();
  app.add_option("--phy_rx_symbols_filename",
                 log_params.phy_rx_symbol_printer.filename,
                 "Set to a valid file path to print the received symbols.")
      ->always_capture_default();
  app.add_option_function<std::string>(
         "--phy_rx_symbols_port",
         [&log_params](const std::string& value) {
           if (value == "all") {
             log_params.phy_rx_symbol_printer.port = std::nullopt;
           } else {
             log_params.phy_rx_symbol_printer.port = parse_int<unsigned>(value).value();
           }
         },
         "Set to a valid receive port number to dump the IQ symbols from that port only, or set to \"all\" to dump the "
         "IQ symbols from all UL receive ports. Only works if \"phy_rx_symbols_filename\" is set.")
      ->default_str("0")
      ->check(CLI::NonNegativeNumber | CLI::IsMember({"all"}));
  app.add_option(
         "--phy_rx_symbols_prach_threshold_rssi_dB",
         log_params.phy_rx_symbol_printer.triggers.prach_threshold_rssi_dB,
         "Set to a minimum RSSI value in decibels to dump the IQ symbols from all the PRACH ports. Only works if "
         "\"phy_rx_symbols_filename\" is set.")
      ->capture_default_str();
  app.add_option("--phy_rx_symbols_pusch_on_ko",
                 log_params.phy_rx_symbol_printer.triggers.pusch_on_ko,
                 "Set to true to dump the uplink resource grid IQ symbols when a PUSCH CRC check fails. Only works if "
                 "\"phy_rx_symbols_filename\" is set.")
      ->capture_default_str();
  app.add_option(
         "--phy_rx_symbols_pusch_threshold_sinr_dB",
         log_params.phy_rx_symbol_printer.triggers.pusch_threshold_sinr_dB,
         "Set to a SINR threshold in dB to dump the uplink resource grid IQ symbols when the PUSCH SINR is below this "
         "value. Only works if \"phy_rx_symbols_filename\" is set.")
      ->capture_default_str();
  app.add_option("--phy_rx_symbols_pusch_threshold_iter",
                 log_params.phy_rx_symbol_printer.triggers.pusch_threshold_iter,
                 "Minimum number of PUSCH decoder iterations to dump the uplink resource grid IQ symbols. Only works "
                 "if \"phy_rx_symbols_filename\" is set.")
      ->capture_default_str();
  app.add_option("--phy_rx_symbols_pucch_on_ko",
                 log_params.phy_rx_symbol_printer.triggers.pucch_on_ko,
                 "Set to true to dump the uplink resource grid IQ symbols when a PUCCH carrying HARQ-ACK or CSI is not "
                 "received successfully (SR-only occasions are ignored). Only works if \"phy_rx_symbols_filename\" is "
                 "set.")
      ->capture_default_str();
  app.add_option(
         "--phy_rx_symbols_pucch_threshold_sinr_dB",
         log_params.phy_rx_symbol_printer.triggers.pucch_threshold_sinr_dB,
         "Set to a SINR threshold in dB to dump the uplink resource grid IQ symbols when a successfully received PUCCH "
         "has a SINR below this value. Only works if \"phy_rx_symbols_filename\" is set.")
      ->capture_default_str();
  app.add_option(
         "--phy_rx_symbols_srs_threshold_rsrp_dB",
         log_params.phy_rx_symbol_printer.triggers.srs_threshold_rsrp_dB,
         "Set to a RSRP threshold in dB to dump the IQ symbols when the SRS RSRP is above this value. Only works if "
         "\"phy_rx_symbols_filename\" is set.")
      ->capture_default_str();

  add_option(app,
             "--hex_max_size",
             log_params.hex_max_size,
             "Maximum number of bytes to print in hex (zero for no hex dumps, -1 for unlimited bytes)")
      ->capture_default_str()
      ->check(CLI::Range(-1, 1024));
}

static void configure_cli11_trace_args(CLI::App& app, du_low_unit_tracer_config& config)
{
  CLI::App* layers_subcmd = add_subcommand(app, "layers", "Layer basis tracing configuration")->configurable();
  add_option(
      *layers_subcmd, "--phy_enable", config.executor_tracing_enable, "Enable tracing for physical layer executors")
      ->capture_default_str();
}

static void configure_cli11_upper_phy_threads_args(CLI::App& app, du_low_unit_expert_threads_config& config)
{
  auto pdsch_processor_check = [](const std::string& value) -> std::string {
    if ((value == "auto") || (value == "generic") || (value == "flexible")) {
      return {};
    }
    return "Invalid PDSCH processor type. Accepted values [auto,generic,flexible]";
  };

  auto pdsch_cb_batch_length_transform = [](const std::string& value) -> std::string {
    unsigned pdsch_cb_batch_length;
    if ((value == "auto") || (value == "default")) {
      pdsch_cb_batch_length = du_low_unit_expert_threads_config::default_cb_batch_length;
    } else if (value == "synchronous") {
      pdsch_cb_batch_length = du_low_unit_expert_threads_config::synchronous_cb_batch_length;
    } else {
      expected<unsigned, std::string> parsed_int = parse_int<unsigned>(value);
      if (!parsed_int.has_value()) {
        return fmt::format("Invalid PDSCH CB batch size '{}'. Set to auto, synchronous, or an integer number.", value);
      }
      pdsch_cb_batch_length = parsed_int.value();
    }
    return std::to_string(pdsch_cb_batch_length);
  };

  auto concurrency_transform = [](const std::string& value) -> std::string {
    unsigned concurrency;
    if (value == "unlimited") {
      concurrency = du_low_unit_expert_threads_config::concurrency_unlimited;
    } else if (value == "auto") {
      concurrency = du_low_unit_expert_threads_config::concurrency_auto;
    } else {
      expected<unsigned, std::string> parsed_int = parse_int<unsigned>(value);
      if (!parsed_int.has_value()) {
        return fmt::format("Invalid concurrency value '{}'. Set to unlimited, auto, or an integer number.", value);
      }
      concurrency = parsed_int.value();
    }
    return std::to_string(concurrency);
  };

  add_option(
      app, "--pdsch_processor_type", config.pdsch_processor_type, "PDSCH processor type: auto, generic and flexible.")
      ->capture_default_str()
      ->check(pdsch_processor_check);
  add_option(app,
             "--pdsch_cb_batch_length",
             config.pdsch_cb_batch_length,
             "PDSCH flexible processor codeblock-batch size.\n"
             "Set it to 'auto' to adapt the batch length to the number of threads dedicated to downlink processing,\n"
             "set it to 'synchronous' to disable batch-splitting and ensure that TB processing remains within the \n"
             "calling thread without parallelization.")
      ->capture_default_str()
      ->transform(pdsch_cb_batch_length_transform);
  add_option(app,
             "--max_pucch_concurrency",
             config.max_pucch_concurrency,
             "Maximum PUCCH processing concurrency for all cells.\n"
             "Limits the maximum number of threads that can concurrently process Physical Uplink Control Channel\n"
             "(PUCCH). Set it to 'unlimited' for no limit of threads.")
      ->capture_default_str()
      ->transform(concurrency_transform);
  add_option(app,
             "--max_pusch_and_srs_concurrency",
             config.max_pusch_and_srs_concurrency,
             "Maximum PUSCH and SRS processing concurrency for all cells.\n"
             "Limits the maximum number of threads that can concurrently process Physical Uplink Shared Channel \n"
             "(PUSCH) and Sounding Reference Signals (SRS). Set it to 'unlimited' for no limitation, or 'auto' to\n"
             "automatically derive it from the cell bandwidth, number of cells and maximum number of layers. The\n"
             "'auto' value does not depend on the number of main pool threads. If PUSCH and SRS processing does not\n"
             "use all of the main pool threads, set a higher value or 'unlimited'. If hardware acceleration is\n"
             "enabled this parameter is set to the number of the accelerator queues.\n")
      ->capture_default_str()
      ->transform(concurrency_transform);
  add_option(app,
             "--max_pdsch_concurrency",
             config.max_pdsch_concurrency,
             "Maximum concurrency level for PDSCH processing for all cells.\n"
             "Limits the number of threads that can concurrently process Physical Downlink Shared Channel (PDSCH).\n"
             "Set to 'unlimited' for no limitation. If hardware acceleration is enabled, this parameter is set to\n"
             "the number of the accelerator queues.")
      ->capture_default_str()
      ->transform(concurrency_transform);
}

static void configure_cli11_expert_execution_args(CLI::App& app, du_low_unit_expert_execution_config& config)
{
  // Threads section.
  CLI::App* threads_subcmd = add_subcommand(app, "threads", "Threads configuration")->configurable();

  // Upper PHY threads.
  CLI::App* upper_phy_threads_subcmd =
      add_subcommand(*threads_subcmd, "upper_phy", "Upper PHY thread configuration")->configurable();
  configure_cli11_upper_phy_threads_args(*upper_phy_threads_subcmd, config.threads);
}

static void configure_cli11_expert_phy_args(CLI::App& app, du_low_unit_expert_upper_phy_config& expert_phy_params)
{
  auto pusch_sinr_method_check = [](const std::string& value) -> std::string {
    if ((value == "channel_estimator") || (value == "post_equalization") || (value == "evm")) {
      return {};
    }
    return "Invalid PUSCH SINR calculation method. Accepted values [channel_estimator,post_equalization,evm]";
  };
  auto pusch_channel_estimator_fd_strategy_method_check = [](const std::string& value) -> std::string {
    if ((value == "filter") || (value == "mean") || (value == "none")) {
      return {};
    }
    return "Invalid PUSCH channel estimator frequency-domain strategy. Accepted values [filter,mean,none]";
  };
  auto pusch_channel_estimator_td_strategy_method_check = [](const std::string& value) -> std::string {
    if ((value == "average") || (value == "interpolate")) {
      return {};
    }
    return "Invalid PUSCH channel estimator time-domain strategy. Accepted values [average,interpolate]";
  };
  auto pusch_channel_equalizer_algorithm_method_check = [](const std::string& value) -> std::string {
    if ((value == "zf") || (value == "mmse")) {
      return {};
    }
    return "Invalid PUSCH channel equalizer algorithm. Accepted values [zf,mmse]";
  };
  auto fft_type_check = [](const std::string& value) -> std::string {
    if ((value == "auto") || (value == "hwy") || (value.rfind("hwy:", 0) == 0) || (value == "fftw") ||
        (value == "fftw_fast") || (value == "fftw_slow") || (value == "fftz") || (value == "generic")) {
      return {};
    }
    return "Invalid FFT type. Accepted values [auto,hwy,hwy:<arch>,fftw,fftw_fast,fftw_slow,fftz,generic]";
  };

  add_option(app,
             "--max_proc_delay",
             expert_phy_params.max_processing_delay_slots,
             "Maximum allowed DL processing delay in slots.")
      ->capture_default_str()
      ->range(1, 30);
  add_option(app,
             "--prach_th_correction_factor",
             expert_phy_params.prach_th_correction_factor,
             "Correction factor of the PRACH detection threshold")
      ->capture_default_str()
      ->non_negative();
  add_option(app,
             "--pusch_dec_max_iterations",
             expert_phy_params.pusch_decoder_max_iterations,
             "Maximum number of PUSCH LDPC decoder iterations")
      ->capture_default_str()
      ->check(CLI::Number);
  add_option(app,
             "--pusch_dec_enable_early_stop",
             expert_phy_params.pusch_decoder_early_stop,
             "Enables PUSCH LDPC decoder early stop")
      ->capture_default_str();
  add_option(app,
             "--pusch_decoder_force_decoding",
             expert_phy_params.pusch_decoder_force_decoding,
             "Forces PUSCH LDPC decoder to decode always")
      ->capture_default_str();
  add_option(app,
             "--pusch_sinr_calc_method",
             expert_phy_params.pusch_sinr_calc_method,
             "PUSCH SINR calculation method: channel_estimator, post_equalization and evm.")
      ->capture_default_str()
      ->check(pusch_sinr_method_check);
  add_option(app,
             "--pusch_channel_estimator_fd_strategy",
             expert_phy_params.pusch_channel_estimator_fd_strategy,
             "PUSCH channel estimator frequency-domain smoothing strategy: filter, mean and none.")
      ->capture_default_str()
      ->check(pusch_channel_estimator_fd_strategy_method_check);
  add_option(app,
             "--pusch_channel_estimator_td_strategy",
             expert_phy_params.pusch_channel_estimator_td_strategy,
             "PUSCH channel estimator time-domain strategy: average and interpolate.")
      ->capture_default_str()
      ->check(pusch_channel_estimator_td_strategy_method_check);
  add_option(app,
             "--pusch_channel_estimator_cfo_compensation",
             expert_phy_params.pusch_channel_estimator_cfo_compensation,
             "PUSCH channel estimator CFO compensation.")
      ->capture_default_str();
  add_option(app,
             "--pusch_channel_equalizer_algorithm",
             expert_phy_params.pusch_channel_equalizer_algorithm,
             "PUSCH channel equalizer algorithm: zf and mmse.")
      ->capture_default_str()
      ->check(pusch_channel_equalizer_algorithm_method_check);
  add_option(app, "--doa_enabled", expert_phy_params.doa_enabled, "Set to true to enable DOA features (default false).")
      ->capture_default_str();
  add_option(app,
             "--doa_antenna_distance_over_wavelength",
             expert_phy_params.doa_antenna_distance_over_wavelength,
             "Distance between antenna elements, normalized with respect to the wavelength. Only meaningful if "
             "doa_enabled is set to true.")
      ->capture_default_str()
      ->check(CLI::NonNegativeNumber);
  add_option(app,
             "--doa_cross_polarized",
             expert_phy_params.doa_cross_polarized,
             "Cross-polarization flag: set to true if the array elements consist of two collocated antennas with "
             "orthogonal polarizations. Only meaningful if doa_enabled is set to true.")
      ->capture_default_str();
  add_option(app,
             "--max_request_headroom_slots",
             expert_phy_params.nof_slots_request_headroom,
             "Maximum request headroom size in slots.")
      ->capture_default_str()
      ->range(0, 30);
  add_option(app,
             "--allow_request_on_empty_uplink_slot",
             expert_phy_params.allow_request_on_empty_uplink_slot,
             "Generates an uplink request in an uplink slot with no PUCCH/PUSCH/SRS PDUs")
      ->capture_default_str();
  add_option(app,
             "--enable_phy_tap",
             expert_phy_params.enable_phy_tap,
             "Enables or disables the PHY tap plugin if it is present while building the application.")
      ->capture_default_str();
  add_option(app,
             "--phy_tap_arguments",
             expert_phy_params.phy_tap_arguments,
             "PHY tap plugin argument string passed during construction.")
      ->capture_default_str();
  add_option(app,
             "--dft_factory",
             expert_phy_params.dft_processor_type,
             "FFT implementation type: auto, hwy, hwy:<arch>, fftw, fftw_fast, fftw_slow, fftz and generic.")
      ->capture_default_str()
      ->check(fft_type_check);
}

#ifdef DPDK_FOUND
static void configure_cli11_hwacc_pdsch_enc_args(CLI::App& app, std::optional<hwacc_pdsch_appconfig>& config)
{
  config.emplace();

  add_option(app, "--nof_hwacc", config->nof_hwacc, "Number of hardware-accelerated PDSCH encoding functions")
      ->capture_default_str()
      ->range(0, 64);
  add_option(app, "--cb_mode", config->cb_mode, "Operation mode of the PDSCH encoder (CB = true, TB = false [default])")
      ->capture_default_str();
  add_option(app,
             "--max_buffer_size",
             config->max_buffer_size,
             "Maximum supported buffer size in bytes (CB mode will be forced for larger TBs)")
      ->capture_default_str();
  add_option(app,
             "--dedicated_queue",
             config->dedicated_queue,
             "Hardware queue use for the PDSCH encoder (dedicated = true [default], shared = false)")
      ->capture_default_str();
}
static void configure_cli11_hwacc_pusch_dec_args(CLI::App& app, std::optional<hwacc_pusch_appconfig>& config)
{
  config.emplace();

  add_option(app, "--nof_hwacc", config->nof_hwacc, "Number of hardware-accelerated PDSCH encoding functions")
      ->capture_default_str()
      ->range(0, 64);
  add_option(app, "--harq_context_size", config->harq_context_size, "Size of the HARQ context repository")
      ->capture_default_str();
  add_option(
      app, "--force_local_harq", config->force_local_harq, "Force using the host memory to implement the HARQ buffer")
      ->capture_default_str();
  add_option(app,
             "--dedicated_queue",
             config->dedicated_queue,
             "Hardware queue use for the PUSCH decoder (dedicated = true [default], shared = false)")
      ->capture_default_str();
}

static void configure_cli11_bbdev_hwacc_args(CLI::App& app, std::optional<bbdev_appconfig>& config)
{
  auto hwacc_type_check = [](const std::string& value) -> std::string {
    if ((value == "acc100") || (value == "acc200") || (value == "vrb1")) {
      return {};
    }
    return "Invalid BBDEV hardware-accelerator type. Accepted values [acc100,acc200,vrb1]";
  };

  config.emplace();

  add_option(app, "--hwacc_type", config->hwacc_type, "Type of BBDEV hardware-accelerator")
      ->capture_default_str()
      ->check(hwacc_type_check);
  add_option(app, "--id", config->id, "ID of the BBDEV-based hardware-accelerator.")
      ->capture_default_str()
      ->range(0, 65535);

  // (Optional) Hardware-accelerated PDSCH encoding functions configuration.
  CLI::App* hwacc_pdsch_enc_subcmd =
      add_subcommand(app, "pdsch_enc", "Hardware-accelerated PDSCH encoding functions configuration");
  configure_cli11_hwacc_pdsch_enc_args(*hwacc_pdsch_enc_subcmd, config->pdsch_enc);

  // (Optional) Hardware-accelerated PUSCH decoding functions configuration.
  CLI::App* hwacc_pusch_dec_subcmd =
      add_subcommand(app, "pusch_dec", "Hardware-accelerated PUSCH decoding functions configuration");
  configure_cli11_hwacc_pusch_dec_args(*hwacc_pusch_dec_subcmd, config->pusch_dec);

  add_option(app,
             "--msg_mbuf_size",
             config->msg_mbuf_size,
             "Size of the mbufs storing unencoded and unrate-matched messages (in bytes)")
      ->capture_default_str()
      ->range(0, 64000);
  add_option(app,
             "--rm_mbuf_size",
             config->rm_mbuf_size,
             "Size of the mbufs storing encoded and rate-matched messages (in bytes)")
      ->capture_default_str()
      ->range(0, 64000);
  add_option(app, "--nof_mbuf", config->nof_mbuf, "Number of mbufs in the memory pool")->capture_default_str();
}

static void configure_cli11_hal_args(CLI::App& app, std::optional<du_low_unit_hal_config>& config)
{
  config.emplace();

  // (Optional) BBDEV-based hardware-accelerator configuration.
  CLI::App* bbdev_hwacc_subcmd =
      add_subcommand(app, "bbdev_hwacc", "BBDEV-based hardware-acceleration configuration parameters");
  configure_cli11_bbdev_hwacc_args(*bbdev_hwacc_subcmd, config->bbdev_hwacc);
}
#endif

#ifdef DPDK_FOUND
static void manage_hal_optional(CLI::App& app, du_low_unit_config& parsed_cfg)
{
  // Clean the HAL optional.
  if (app.get_subcommand("hal")->count_all() == 0) {
    parsed_cfg.hal_config.reset();

    return;
  }

  const auto& hal = app.get_subcommand("hal");
  if (hal->get_subcommand("bbdev_hwacc")->count_all() == 0) {
    parsed_cfg.hal_config->bbdev_hwacc.reset();
  }
}
#endif

static void configure_cli11_cuda_args(CLI::App& app, std::optional<du_low_unit_cuda_config>& config)
{
  config.emplace();

  auto prach_acceleration_mode_check = [](const std::string& value) -> std::string {
    if ((value == "auto") || (value == "enabled") || (value == "disabled")) {
      return {};
    }
    return "Invalid PRACH acceleration mode. Accepted values [auto,enabled,disabled]";
  };

  add_option(app,
             "--prach_acceleration_mode",
             config->prach_acceleration_mode,
             "PRACH detection acceleration mode: auto, enabled or disabled")
      ->capture_default_str()
      ->check(prach_acceleration_mode_check);
}

static void manage_cuda_optional(CLI::App& app, du_low_unit_config& parsed_cfg)
{
  // Clean the CUDA optional, so that it holds a value only where the configuration carries the
  // section. The section is registered in every build, so this runs in every build as well.
  if (app.get_subcommand("cuda")->count_all() == 0) {
    parsed_cfg.cuda_cfg.reset();
  }
}

static void configure_cli11_metrics_args(CLI::App& app, du_low_unit_metrics_config& metrics_params)
{
  CLI::App* layers_subcmd = add_subcommand(app, "layers", "Layer basis metrics configuration")->configurable();
  add_option(
      *layers_subcmd, "--enable_du_low", metrics_params.enable_du_low, "Enable DU low metrics (upper physical layer)")
      ->capture_default_str();
}

static void configure_cli11_power_calibration_args(CLI::App& app, du_low_unit_config& power_calibration_params)
{
  add_option(app,
             "--dbfs_to_dbm_conversion_factor",
             power_calibration_params.power_calibration.dbfs_to_dbm_conversion_factor,
             "Value in dBm at the antenna connector equivalent to 0 dBFS for a configured rx_gain_dB "
             "of 0 dB. When using an SDR Radio Unit, the configured radio receive gain is subtracted "
             "automatically; for Open Fronthaul, the receive gain applied by the O-RU is not visible to this "
             "application unit and must be accounted for manually.")
      ->check(CLI::Range(-std::numeric_limits<float>::infinity(), 0.0F));
  add_option(app,
             "--db_to_dbfs_conversion_factor",
             power_calibration_params.power_calibration.db_to_dbfs_conversion_factor,
             "Value in dB relative to Full Scale (dBFS) equivalent to 0 dB in normalized units, i.e., as coming from "
             "the physical layer.")
      ->check(CLI::Range(-std::numeric_limits<float>::infinity(), 0.0F));
}

void ocudu::configure_cli11_with_du_low_config_schema(CLI::App& app, du_low_unit_config& parsed_cfg)
{
  // Loggers section.
  CLI::App* log_subcmd = add_subcommand(app, "log", "Logging configuration")->configurable();
  configure_cli11_log_args(*log_subcmd, parsed_cfg.loggers);

  // Tracer section.
  CLI::App* trace_subcmd = add_subcommand(app, "trace", "General tracer configuration")->configurable();
  configure_cli11_trace_args(*trace_subcmd, parsed_cfg.tracer);

  // Expert upper PHY section.
  CLI::App* expert_phy_subcmd =
      add_subcommand(app, "expert_phy", "Expert physical layer configuration")->configurable();
  configure_cli11_expert_phy_args(*expert_phy_subcmd, parsed_cfg.expert_phy_cfg);

  // Expert execution section.
  CLI::App* expert_subcmd = add_subcommand(app, "expert_execution", "Expert execution configuration")->configurable();
  configure_cli11_expert_execution_args(*expert_subcmd, parsed_cfg.expert_execution_cfg);

  // CUDA section. It is present whether or not the host can run CUDA, so a configuration written
  // for a GPU host is still accepted here and the validation names what is missing. The description
  // of the section carries the device, or the reason there is none.
  expected<cuda::cuda_device_description, std::string> cuda_device = cuda::get_cuda_device();
  CLI::App*                                            cuda_subcmd =
      add_subcommand(app,
                     "cuda",
                     fmt::format("CUDA configuration ({})",
                                 cuda_device.has_value() ? cuda_device.value().name : cuda_device.error()))
          ->configurable();
  configure_cli11_cuda_args(*cuda_subcmd, parsed_cfg.cuda_cfg);

#ifdef DPDK_FOUND
  // HAL section.
  CLI::App* hal_subcmd = add_subcommand(app, "hal", "HAL configuration")->configurable();
  configure_cli11_hal_args(*hal_subcmd, parsed_cfg.hal_config);
#endif

  // Metrics section.
  app_helpers::configure_cli11_with_metrics_appconfig_schema(app, parsed_cfg.metrics_cfg.common_metrics_cfg);
  CLI::App* metrics_subcmd = add_subcommand(app, "metrics", "Metrics configuration")->configurable();
  configure_cli11_metrics_args(*metrics_subcmd, parsed_cfg.metrics_cfg);

  // Power calibration section.
  CLI::App* power_calibration_subcmd =
      add_subcommand(app, "power_calibration", "Power calibration configuration")->configurable();
  configure_cli11_power_calibration_args(*power_calibration_subcmd, parsed_cfg);
}

void ocudu::autoderive_du_low_parameters_after_parsing(CLI::App& app, du_low_unit_config& parsed_cfg, duplex_mode mode)
{
  // If max proc delay property is not present in the config, configure the default value.
  CLI::App* expert_cmd = app.get_subcommand("expert_phy");
  if (expert_cmd->count_all() == 0 || expert_cmd->count("--max_proc_delay") == 0) {
    switch (mode) {
      case duplex_mode::TDD:
        parsed_cfg.expert_phy_cfg.max_processing_delay_slots = 5;
        break;
      case duplex_mode::FDD:
        parsed_cfg.expert_phy_cfg.max_processing_delay_slots = 2;
        break;
      default:
        break;
    }
  }

  // If max request headroom slots property is present in the config, do nothing.
  if (expert_cmd->count_all() == 0 || expert_cmd->count("--max_request_headroom_slots") == 0) {
    parsed_cfg.expert_phy_cfg.nof_slots_request_headroom = parsed_cfg.expert_phy_cfg.max_processing_delay_slots;
  }

  manage_cuda_optional(app, parsed_cfg);

#ifdef DPDK_FOUND
  manage_hal_optional(app, parsed_cfg);
#endif
}

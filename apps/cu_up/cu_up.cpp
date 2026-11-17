// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "apps/cu_up/cu_up_appconfig_cli11_schema.h"
#include "apps/cu_up/cu_up_appconfig_validator.h"
#include "apps/helpers/config/config_file_cli11_utils.h"
#include "apps/helpers/config/config_yaml_schema.h"
#include "apps/helpers/e2/e2_config_translators.h"
#include "apps/helpers/f1/f1_gateway_helpers.h"
#include "apps/helpers/f1u/f1u_appconfig.h"
#include "apps/helpers/metrics/metrics_helpers.h"
#include "apps/helpers/network/dtls_config_translators.h"
#include "apps/helpers/network/sctp_config_translators.h"
#include "apps/helpers/network/udp_gateway_metrics.h"
#include "apps/services/app_execution_metrics/executor_metrics_manager.h"
#include "apps/services/app_resource_usage/app_resource_usage.h"
#include "apps/services/application_capabilities.h"
#include "apps/services/application_message_banners.h"
#include "apps/services/application_tracer.h"
#include "apps/services/buffer_pool/buffer_pool_manager.h"
#include "apps/services/cmdline/cmdline_command_dispatcher.h"
#include "apps/services/metrics/metrics_channel.h"
#include "apps/services/metrics/metrics_manager.h"
#include "apps/services/remote_control/remote_server.h"
#include "apps/services/worker_manager/worker_manager.h"
#include "apps/services/worker_manager/worker_manager_config.h"
#include "apps/units/o_cu_up/o_cu_up_application_unit.h"
#include "apps/units/o_cu_up/o_cu_up_unit_config.h"
#include "apps/units/o_cu_up/pcap_factory.h"
#include "cu_up_appconfig.h"
#include "cu_up_appconfig_yaml_writer.h"
#include "ocudu/adt/scope_exit.h"
#include "ocudu/cu_up/cu_up_operation_controller.h"
#include "ocudu/e1ap/gateways/e1_network_client_factory.h"
#include "ocudu/f1u/cu_up/f1u_gateway.h"
#include "ocudu/f1u/split_connector/f1u_five_qi_gw_maps.h"
#include "ocudu/gtpu/gtpu_config.h"
#include "ocudu/gtpu/gtpu_demux_factory.h"
#include "ocudu/gtpu/gtpu_gateway.h"
#include "ocudu/gtpu/gtpu_teid_pool_factory.h"
#include "ocudu/support/backtrace.h"
#include "ocudu/support/config_parsers.h"
#include "ocudu/support/cpu_features.h"
#include "ocudu/support/error_handling.h"
#include "ocudu/support/io/io_broker.h"
#include "ocudu/support/io/io_broker_factory.h"
#include "ocudu/support/io/io_timer_source.h"
#include "ocudu/support/signal_handling.h"
#include "ocudu/support/signal_observer.h"
#include "ocudu/support/sysinfo.h"
#include "ocudu/support/timers.h"
#include "ocudu/support/tracing/event_tracing.h"
#include "ocudu/support/versioning/build_info.h"
#include "ocudu/support/versioning/version.h"
#include <atomic>
#include <thread>

using namespace ocudu;

/// \file
/// \brief Application of a Central Unit User-Plane (CU-UP).
///
/// This application runs a CU-UP with the E1 connection between the CU-CP and CU-UP, NG-U (N3) connection to the UPF
/// and F1-U interface to the DU.
///
/// The app serves an stand-alone CU-UP.

/// Flag that indicates if the application is running or being shutdown.
static std::atomic<bool> is_app_running = {true};

static void populate_cli11_generic_args(CLI::App& app)
{
  fmt::memory_buffer buffer;
  format_to(std::back_inserter(buffer), "OCUDU 5G CU-UP version {} ({})", get_version(), get_build_hash());
  app.set_version_flag("-v,--version", ocudu::to_c_str(buffer));
  app_helpers::add_config_file_option(app);
}

/// Function to call when the application is interrupted.
static void interrupt_signal_handler(int signal)
{
  is_app_running = false;
}

static signal_dispatcher cleanup_signal_dispatcher;

/// Function to call when the application is going to be forcefully shutdown.
static void cleanup_signal_handler(int signal)
{
  cleanup_signal_dispatcher.notify_signal(signal);
  ocudulog::fetch_basic_logger("APP").error("Emergency flush of the logger");
  ocudulog::flush();
}

/// Function to call when an error is reported by the application.
static void app_error_report_handler()
{
  ocudulog::fetch_basic_logger("APP").error("Emergency flush of the logger");
  ocudulog::flush();
}

static void initialize_log(const std::string& filename)
{
  ocudulog::sink* log_sink =
      (filename == "stdout") ? ocudulog::create_stdout_sink() : ocudulog::create_file_sink(filename);
  if (log_sink == nullptr) {
    report_error("Could not create application main log sink.\n");
  }
  ocudulog::set_default_sink(*log_sink);
  ocudulog::init();
}

static void register_app_logs(const cu_up_appconfig& cu_up_cfg, o_cu_up_application_unit& cu_up_app_unit)
{
  const logger_appconfig& log_cfg = cu_up_cfg.log_cfg;
  // Set log-level of app and all non-layer specific components to app level.
  for (const auto& id : {"ALL", "SCTP-GW", "IO-EPOLL", "UDP-GW", "PCAP", "ASN1"}) {
    auto& logger = ocudulog::fetch_basic_logger(id, false);
    logger.set_level(log_cfg.lib_level);
    logger.set_hex_dump_max_size(log_cfg.hex_max_size);
  }

  auto& app_logger = ocudulog::fetch_basic_logger("CU-UP", false);
  app_logger.set_level(ocudulog::basic_levels::info);
  app_services::application_message_banners::log_build_info(app_logger);
  app_logger.set_level(log_cfg.all_level);
  app_logger.set_hex_dump_max_size(log_cfg.hex_max_size);

  {
    auto& logger = ocudulog::fetch_basic_logger("APP", false);
    logger.set_level(log_cfg.all_level);
    logger.set_hex_dump_max_size(log_cfg.hex_max_size);
  }

  auto& config_logger = ocudulog::fetch_basic_logger("CONFIG", false);
  config_logger.set_level(log_cfg.config_level);
  config_logger.set_hex_dump_max_size(log_cfg.hex_max_size);

  // Metrics log channels.
  const app_helpers::metrics_config& metrics_cfg = cu_up_cfg.metrics_cfg.rusage_config.metrics_consumers_cfg;
  app_helpers::initialize_metrics_log_channels(metrics_cfg, log_cfg.hex_max_size);

  // Register units logs.
  cu_up_app_unit.on_loggers_registration();
}

static void fill_cu_worker_manager_config(worker_manager_config& config, const cu_up_appconfig& app_cfg)
{
  config.nof_main_pool_threads     = app_cfg.expert_execution_cfg.threads.main_pool.nof_threads;
  config.main_pool_task_queue_size = app_cfg.expert_execution_cfg.threads.main_pool.task_queue_size;
  config.main_pool_affinity_cfg    = app_cfg.expert_execution_cfg.affinities.main_pool_cpu_cfg;
}

static void autoderive_cu_up_parameters_after_parsing(cu_up_appconfig& cu_up_config, o_cu_up_unit_config& o_cu_up_cfg)
{
  // If no PLMN list is configured, use the default.
  if (o_cu_up_cfg.cu_up_cfg.plmn_list.empty()) {
    o_cu_up_cfg.cu_up_cfg.plmn_list.push_back("00101");
  }
  // If no UPF is configured, we set a default configuration.
  if (o_cu_up_cfg.cu_up_cfg.ngu_cfg.ngu_socket_cfg.empty()) {
    cu_up_unit_ngu_socket_config sock_cfg;
    o_cu_up_cfg.cu_up_cfg.ngu_cfg.ngu_socket_cfg.push_back(sock_cfg);
  }
  // If no F1-U socket configuration is derived, we set a default configuration.
  if (cu_up_config.f1u_cfg.f1u_socket_cfg.empty()) {
    f1u_socket_appconfig sock_cfg;
    cu_up_config.f1u_cfg.f1u_socket_cfg.push_back(sock_cfg);
  }

  // If no E1AP socket configuration is derived, we set a default configuration.
  if (cu_up_config.e1ap_cfg.e1ap_cfgs.empty()) {
    ocuup::e1ap_appconfig sock_cfg;
    cu_up_config.e1ap_cfg.e1ap_cfgs.push_back(sock_cfg);
  }
}

int main(int argc, char** argv)
{
  // Threads inherit the capabilities of their creator, so this runs before any thread exists.
  app_services::raise_permitted_capabilities();

  // Set the application error handler.
  set_error_handler(app_error_report_handler);

  static constexpr std::string_view app_name = "CU-UP";
  app_services::application_message_banners::announce_app_and_version(app_name);

  // Set interrupt and cleanup signal handlers.
  register_interrupt_signal_handler(interrupt_signal_handler);
  register_cleanup_signal_handler(cleanup_signal_handler);

  // Enable backtrace.
  enable_backtrace();

  // Setup and configure config parsing.
  CLI::App app("OCUDU CU-UP application");
  app.config_formatter(create_yaml_config_parser());
  app.allow_config_extras(CLI::config_extras_mode::error);
  // Fill the generic application arguments to parse.
  populate_cli11_generic_args(app);

  // Register the configuration-schema root so the add_* helpers capture the schema as options are declared.
  config::schema_node config_schema_root{"OCUDU 5G CU-UP configuration"};
  app_helpers::register_config_schema(app, config_schema_root, "cu-up");

  // Configure CLI11 with the CU application configuration schema.
  cu_up_appconfig cu_up_cfg;
  configure_cli11_with_cu_appconfig_schema(app, cu_up_cfg);

  auto o_cu_up_app_unit = create_o_cu_up_application_unit("cu-up");
  o_cu_up_app_unit->on_parsing_configuration_registration(app);

  // Set the callback for the app calling all the autoderivation functions.
  app.callback([&app, &cu_up_cfg, &o_cu_up_app_unit]() {
    o_cu_up_app_unit->on_configuration_parameters_autoderivation(app);

    autoderive_cu_up_parameters_after_parsing(cu_up_cfg, o_cu_up_app_unit->get_o_cu_up_unit_config());
  });

  // Parse arguments.
  CLI11_PARSE(app, argc, argv);

  // Dry run mode, exit.
  if (cu_up_cfg.enable_dryrun) {
    return 0;
  }

  if (cu_up_cfg.metrics_cfg.rusage_config.metrics_consumers_cfg.enable_json_metrics &&
      !cu_up_cfg.remote_control_config.enabled) {
    fmt::println("NOTE: No JSON metrics will be generated as the remote server is disabled");
  }

  // Validate appconfig.
  if (!validate_cu_up_appconfig(cu_up_cfg) ||
      !o_cu_up_app_unit->on_configuration_validation(not cu_up_cfg.trace_cfg.filename.empty())) {
    report_error("Invalid configuration detected.\n");
  }

  // Set up logging.
  initialize_log(cu_up_cfg.log_cfg.filename);
  auto log_flusher = make_scope_exit([]() { ocudulog::flush(); });
  register_app_logs(cu_up_cfg, *o_cu_up_app_unit);

  // Check the metrics and metrics consumers.
  ocudulog::basic_logger& cu_up_logger = ocudulog::fetch_basic_logger("CU-UP");
  bool                    metrics_enabled =
      o_cu_up_app_unit->are_metrics_enabled() || cu_up_cfg.metrics_cfg.rusage_config.enable_app_usage;

  if (!metrics_enabled && cu_up_cfg.metrics_cfg.rusage_config.metrics_consumers_cfg.enabled()) {
    cu_up_logger.warning(
        "Logger or JSON metrics output enabled but no metrics will be reported as no layer was enabled");
    fmt::println("Logger or JSON metrics output enabled but no metrics will be reported as no layer was enabled");
  }

  // Log input configuration.
  ocudulog::basic_logger& config_logger = ocudulog::fetch_basic_logger("CONFIG");
  if (config_logger.debug.enabled()) {
    YAML::Node node;
    fill_cu_up_appconfig_in_yaml_schema(node, cu_up_cfg);
    o_cu_up_app_unit->dump_config(node);
    config_logger.debug("CU-UP input configuration (all values): \n{}", YAML::Dump(node));
  } else {
    config_logger.info("CU-UP input configuration (only non-default values): \n{}", app.config_to_str(false, false));
  }

  app_services::application_tracer app_tracer;
  if (not cu_up_cfg.trace_cfg.filename.empty()) {
    app_tracer.enable_tracer(cu_up_cfg.trace_cfg.filename,
                             cu_up_cfg.trace_cfg.max_tracing_events_per_file,
                             cu_up_cfg.trace_cfg.nof_tracing_events_before_severe,
                             cu_up_logger);
  }

  // configure cgroups
  // TODO

  // Setup size of byte buffer pool.
  app_services::buffer_pool_manager buffer_pool_service(cu_up_cfg.buffer_pool_config);

  // Log CPU architecture.
  // TODO

  // Check and log included CPU features and check support by current CPU
  if (cpu_supports_included_features()) {
    cu_up_logger.debug("Required CPU features: {}", get_cpu_feature_info());
  } else {
    // Quit here until we complete selection of the best matching implementation for the current CPU at runtime.
    cu_up_logger.error(
        "The CPU does not support the required CPU features that were configured during compile time: {}",
        get_cpu_feature_info());
    report_error("The CPU does not support the required CPU features that were configured during compile time: {}\n",
                 get_cpu_feature_info());
  }

  // Check some common causes of performance issues and print a warning if required.
  check_cpu_governor(cu_up_logger);
  check_drm_kms_polling(cu_up_logger);

  // Create manager of timers for CU-CP and CU-UP, which will be driven by the system timer slot ticks.
  timer_manager  app_timers{256};
  timer_manager* cu_up_timers = &app_timers;

  app_services::metrics_channel_collection     metrics_configs;
  std::unique_ptr<app_services::remote_server> remote_control_server =
      app_services::create_remote_server(cu_up_cfg.remote_control_config);
  app_services::remote_server_metrics_gateway* remote_server_gateway =
      remote_control_server ? remote_control_server->get_metrics_gateway() : nullptr;

  // Instantiate executor metrics service.
  app_services::executor_metrics_service_and_metrics exec_metrics_service = build_executor_metrics_service(
      metrics_configs, app_timers, cu_up_cfg.metrics_cfg.executors_metrics_cfg, remote_server_gateway);

  // Create worker manager.
  worker_manager_config worker_manager_cfg;
  fill_cu_worker_manager_config(worker_manager_cfg, cu_up_cfg);
  o_cu_up_app_unit->fill_worker_manager_config(worker_manager_cfg);
  worker_manager_cfg.app_timers                    = &app_timers;
  worker_manager_cfg.exec_metrics_channel_registry = exec_metrics_service.channel_registry;
  worker_manager workers{worker_manager_cfg};

  // Create IO broker.
  const auto&                main_pool_cpu_mask = cu_up_cfg.expert_execution_cfg.affinities.main_pool_cpu_cfg.mask;
  io_broker_config           io_broker_cfg(os_thread_realtime_priority::min() + 5, main_pool_cpu_mask);
  std::unique_ptr<io_broker> epoll_broker = create_io_broker(io_broker_type::epoll, io_broker_cfg);

  // Create time source that ticks the timers.
  std::optional<io_timer_source> time_source(
      std::in_place_t{}, app_timers, *epoll_broker, workers.get_timer_source_executor(), std::chrono::milliseconds{1});

  // Create layer specific PCAPs.
  auto on_pcap_close = make_scope_exit([&cu_up_logger]() { cu_up_logger.info("PCAP files successfully closed."); });
  o_cu_up_dlt_pcaps cu_up_dlt_pcaps = create_o_cu_up_dlt_pcaps(
      o_cu_up_app_unit->get_o_cu_up_unit_config(), workers.get_cu_up_pcap_executors(), cleanup_signal_dispatcher);
  auto on_pcap_close_init = make_scope_exit([&cu_up_logger]() { cu_up_logger.info("Closing PCAP files..."); });

  // Create F1-U GW.

  // Create F1-U TEID allocator (CU-UP)
  gtpu_allocator_creation_request cu_f1u_alloc_msg = {
      .max_nof_teids = o_cu_up_app_unit->get_o_cu_up_unit_config().cu_up_cfg.max_nof_ues * MAX_NOF_PDU_SESSIONS,
      .teid_release_linger_time = GTPU_DEFAULT_TEID_RELEASE_LINGER_TIME,
      .timers                   = *cu_up_timers};
  std::unique_ptr<gtpu_teid_pool> cu_f1u_teid_allocator = create_gtpu_allocator(cu_f1u_alloc_msg);

  // > Create GTP-U Demux.
  gtpu_demux_creation_request cu_f1u_gtpu_msg = {.cfg = gtpu_demux_cfg_t{.lif  = gtpu_logical_interface::f1u_cu_up,
                                                                         .name = "CU-NR-U-DEMUX",
                                                                         .warn_on_drop = true,
                                                                         .test_mode    = false,
                                                                         .queue_size   = DEFAULT_GTPU_DEMUX_QUEUE_SIZE,
                                                                         .batch_size   = DEFAULT_GTPU_DEMUX_BATCH_SIZE},
                                                 .teid_linger_checker = *cu_f1u_teid_allocator,
                                                 .gtpu_pcap           = *cu_up_dlt_pcaps.f1u,
                                                 .rate_limiter        = nullptr};

  std::unique_ptr<gtpu_demux> cu_f1u_gtpu_demux = create_gtpu_demux(cu_f1u_gtpu_msg);
  // > Create UDP gateway(s).
  gtpu_gateway_maps f1u_gw_maps;
  for (const f1u_socket_appconfig& sock_cfg : cu_up_cfg.f1u_cfg.f1u_socket_cfg) {
    std::unique_ptr<gtpu_gateway> cu_f1u_gw = create_f1u_gtpu_gateway(
        f1u_gateway_config{.sock_cfg     = sock_cfg,
                           .sockets_cfg  = cu_up_cfg.f1u_cfg,
                           .if_name      = "CU-F1-U",
                           .warn_on_drop = o_cu_up_app_unit->get_o_cu_up_unit_config().cu_up_cfg.warn_on_drop},
        f1u_gateway_dependencies{.broker         = *epoll_broker,
                                 .io_tx_executor = workers.get_cu_up_executor_mapper().io_ul_executor(),
                                 .io_rx_executor = workers.get_cu_up_executor_mapper().f1u_rx_executor()});

    f1u_gw_maps.add_gtpu_gateway(sock_cfg.sst, sock_cfg.sd, sock_cfg.five_qi, std::move(cu_f1u_gw));
  }
  std::unique_ptr<f1u_cu_up_udp_gateway> cu_f1u_conn =
      create_f1u_cu_up_split_gateway(f1u_cu_up_split_gateway_config{.gw_maps   = f1u_gw_maps,
                                                                    .demux     = *cu_f1u_gtpu_demux,
                                                                    .pcap      = *cu_up_dlt_pcaps.f1u,
                                                                    .peer_port = cu_up_cfg.f1u_cfg.peer_port},
                                     f1u_cu_up_split_gateway_dependencies{});

  if (const cu_up_unit_metrics_config& cu_up_metrics_cfg =
          o_cu_up_app_unit->get_o_cu_up_unit_config().cu_up_cfg.metrics;
      cu_up_metrics_cfg.layers_cfg.enable_udp_f1u) {
    app_helpers::add_udp_gateway_metrics(
        metrics_configs,
        "F1-U",
        [&f1u_conn = *cu_f1u_conn]() { return f1u_conn.get_socket_metrics(); },
        app_timers,
        cu_up_metrics_cfg.common_metrics_cfg,
        remote_server_gateway);
  }

  // Instantiate E1 client gateway(s).
  std::vector<std::unique_ptr<ocuup::e1_connection_client>> e1_gws;
  for (const auto& e1_cfg : cu_up_cfg.e1ap_cfg.e1ap_cfgs) {
    // > Create E1 config.
    sctp_network_connector_config e1_sctp{};
    e1_sctp.if_name           = "E1";
    e1_sctp.dest_name         = "CU-CP";
    e1_sctp.connect_addresses = e1_cfg.cu_cp_addresses;
    e1_sctp.connect_port      = E1AP_PORT;
    e1_sctp.ppid              = E1AP_PPID;
    e1_sctp.bind_addresses    = e1_cfg.bind_addresses;
    fill_sctp_network_gateway_config_socket_params(e1_sctp, e1_cfg.sctp);
    if (e1_cfg.dtls.enabled) {
      e1_sctp.dtls_cfg.emplace();
      fill_dtls_network_gateway_config_params(*e1_sctp.dtls_cfg, e1_cfg.dtls);
    }
    // > Create E1 gateway.
    std::unique_ptr<ocuup::e1_connection_client> e1_gw = create_e1_gateway_client(e1_cu_up_sctp_gateway_config{
        e1_sctp, *epoll_broker, workers.get_cu_up_executor_mapper().e1_rx_executor(), *cu_up_dlt_pcaps.e1ap});
    e1_gws.push_back(std::move(e1_gw));
  }

  // Instantiate E2AP client gateway.
  std::unique_ptr<e2_connection_client> e2_gw_cu_up = create_e2_gateway_client(
      generate_e2_client_gateway_config(o_cu_up_app_unit->get_o_cu_up_unit_config().e2_cfg.base_config,
                                        *epoll_broker,
                                        workers.get_cu_up_executor_mapper().e2_rx_executor(),
                                        *cu_up_dlt_pcaps.e2ap,
                                        E2_UP_PPID));

  // Create app-level resource usage service and metrics.
  auto app_resource_usage_service = app_services::build_app_resource_usage_service(
      metrics_configs, cu_up_cfg.metrics_cfg.rusage_config, cu_up_logger, remote_server_gateway);

  buffer_pool_service.add_metrics_to_metrics_service(
      metrics_configs, cu_up_cfg.buffer_pool_config.metrics_config, remote_server_gateway);

  // TODO: Create console helper object for commands and metrics printing.

  // Create and start O-CU-UP.
  o_cu_up_unit_dependencies o_cuup_unit_deps{.workers                = workers,
                                             .e2_gw                  = *e2_gw_cu_up,
                                             .remote_metrics_gateway = remote_server_gateway,
                                             .e1ap_conn_client       = {},
                                             .f1u_teid_allocator     = *cu_f1u_teid_allocator,
                                             .f1u_gateway            = *cu_f1u_conn,
                                             .ngu_gtpu_pcap          = *cu_up_dlt_pcaps.ngu,
                                             .xnu_gtpu_pcap          = *cu_up_dlt_pcaps.xnu,
                                             .timers                 = app_timers,
                                             .io_brk                 = *epoll_broker};

  for (const auto& e1_gw : e1_gws) {
    o_cuup_unit_deps.e1ap_conn_client.push_back(e1_gw.get());
  }

  auto o_cuup_unit = o_cu_up_app_unit->create_o_cu_up_unit(o_cuup_unit_deps);
  for (auto& metric : o_cuup_unit.metrics) {
    metrics_configs.push_back(std::move(metric));
  }
  app_services::metrics_manager metrics_mngr(
      ocudulog::fetch_basic_logger("CU-UP"),
      workers.get_metrics_executor(),
      std::move(metrics_configs),
      app_timers,
      std::chrono::milliseconds(cu_up_cfg.metrics_cfg.metrics_service_cfg.app_usage_report_period));

  if (remote_control_server) {
    remote_control_server->get_operation_controller().start();
  }

  o_cuup_unit.unit->get_operation_controller().start();

  metrics_mngr.start();

  {
    app_services::application_message_banners app_banner(
        app_name,
        cu_up_cfg.log_cfg.filename == "stdout" ? std::string_view() : cu_up_cfg.log_cfg.filename,
        ocudulog::fetch_basic_logger("CU-UP"),
        cu_up_cfg.log_cfg.all_level,
        cu_up_cfg.log_cfg.flush_app_banner);

    auto exec_metrics_session = exec_metrics_service.service
                                    ? exec_metrics_service.service->create_session(workers.get_metrics_executor())
                                    : app_services::app_executor_metrics_service::create_dummy_session();

    while (is_app_running) {
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
  }

  // Reject remote commands, but keep the metrics flowing until all the units have stopped.
  if (remote_control_server) {
    remote_control_server->get_operation_controller().reject_commands();
  }

  // Stop O-CU-UP activity.
  o_cuup_unit.unit->get_operation_controller().stop();

  // Stop metrics manager.
  metrics_mngr.stop();

  // Stop remote control server.
  if (remote_control_server) {
    remote_control_server->get_operation_controller().stop();
  }

  return 0;
}

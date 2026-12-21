// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "du_high_config_cli11_schema.h"
#include "apps/helpers/logger/logger_appconfig_cli11_utils.h"
#include "apps/helpers/metrics/metrics_config_cli11_schema.h"
#include "apps/helpers/ntn/ntn_config_cli11_schema.h"
#include "du_high_config.h"
#include "ntn/du_high_ntn_config_cli11_schema.h"
#include "ocudu/adt/format.h"
#include "ocudu/adt/ranges/transform.h"
#include "ocudu/ran/antenna_topology.h"
#include "ocudu/ran/csi_report/csi_report_configuration.h"
#include "ocudu/ran/drx_config.h"
#include "ocudu/ran/du_types.h"
#include "ocudu/ran/duplex_mode.h"
#include "ocudu/ran/prach/ra_helper.h"
#include "ocudu/ran/prs/prs_constants.h"
#include "ocudu/ran/pucch/pucch_mapping.h"
#include "ocudu/ran/slot_point_extended.h"
#include "ocudu/scheduler/config/scheduler_expert_config.h"
#include "ocudu/scheduler/sched_consts.h"
#include "ocudu/support/cli11_utils.h"
#include "ocudu/support/config_parsers.h"
#include "ocudu/support/format/fmt_to_c_str.h"
#include "ocudu/support/string_parsing_utils.h"
#include "CLI/CLI11.hpp"
#include <charconv>
#include <cmath>
#include <memory>

using namespace ocudu;

static expected<uint32_t, std::string> parse_32bit_mask_input(std::string_view value)
{
  if (value.empty()) {
    return make_unexpected("Input is empty");
  }

  const char* first               = value.data();
  const char* last                = value.data() + value.size();
  unsigned    base                = 10;
  unsigned    expected_nof_digits = 0;

  // Detect prefix and adjust first pointer and base.
  if (value.size() >= 2 && value[0] == '0') {
    char format = std::tolower(value[1]);
    if (format == 'x') {
      base = 16;
      first += 2; // Skip 0x.
      expected_nof_digits = 8;
    } else if (format == 'b') {
      base = 2;
      first += 2; // Skip 0b.
      expected_nof_digits = 32;
    }
  }

  if ((last - first) != expected_nof_digits) {
    return make_unexpected(base == 16 ? "hex string must be exactly 8 characters (32 bits)"
                                      : "binary string must be exactly 32 characters (32 bits)");
  }

  uint32_t result;
  auto [ptr, ec] = std::from_chars(first, last, result, base);

  if (ec == std::errc::invalid_argument) {
    return make_unexpected("Not a number");
  }
  if (ec == std::errc::result_out_of_range) {
    return make_unexpected("Number too large for type");
  }
  // Strict check: Ensure the whole string was consumed.
  if (ptr != last) {
    return make_unexpected("Invalid characters in string");
  }
  return result;
}

/// Returns a default capture function for vectors of integers.
template <typename Integer>
static std::function<std::string()> get_vector_default_function(span<const Integer> value)
{
  static_assert(std::is_integral_v<Integer>, "Invalid Integer");

  return [value]() -> std::string {
    if (value.empty()) {
      return {};
    }

    fmt::memory_buffer buffer;
    fmt::format_to(std::back_inserter(buffer), "[");
    for (unsigned i = 0, e = value.size() - 1; i != e; ++i) {
      fmt::format_to(std::back_inserter(buffer), "{},", value[i]);
    }
    fmt::format_to(std::back_inserter(buffer), "{}]", value.back());

    return to_c_str(buffer);
  };
}

static void configure_cli11_log_args(CLI::App& app, du_high_unit_logger_config& log_params)
{
  app_helpers::add_log_option(app, log_params.mac_level, "--mac_level", "MAC log level");
  app_helpers::add_log_option(app, log_params.rlc_level, "--rlc_level", "RLC log level");
  app_helpers::add_log_option(app, log_params.f1ap_level, "--f1ap_level", "F1AP log level");
  app_helpers::add_log_option(app, log_params.f1u_level, "--f1u_level", "F1-U log level");
  app_helpers::add_log_option(app, log_params.gtpu_level, "--gtpu_level", "GTPU log level");
  app_helpers::add_log_option(app, log_params.ntn_level, "--ntn_level", "NTN log level");
  app_helpers::add_log_option(app, log_params.du_level, "--du_level", "Log level for the DU");

  add_option(app,
             "--hex_max_size",
             log_params.hex_max_size,
             "Maximum number of bytes to print in hex (zero for no hex dumps, -1 for unlimited bytes)")
      ->capture_default_str()
      ->range(-1, 1024);
  add_option(app,
             "--broadcast_enabled",
             log_params.broadcast_enabled,
             "Enable logging in the physical and MAC layer of broadcast messages and all PRACH opportunities")
      ->always_capture_default();
  add_option(app, "--f1ap_json_enabled", log_params.f1ap_json_enabled, "Enable JSON logging of F1AP PDUs")
      ->always_capture_default();
  add_option(app,
             "--high_latency_diagnostics_enabled",
             log_params.high_latency_diagnostics_enabled,
             "Log performance diagnostics when high computational latencies are detected")
      ->always_capture_default();
}

static void configure_cli11_trace_args(CLI::App& app, du_high_unit_tracer_config& config)
{
  CLI::App* layers_subcmd =
      add_subcommand(app, "layers", "Layer basis execution tracing configuration")->configurable();
  add_option(
      *layers_subcmd, "--du_high_enable", config.executor_tracing_enabled, "Enable tracing for DU-high executors")
      ->capture_default_str();

  CLI::App* schedtrace_subcmd = add_subcommand(app, "schedtrace", "MAC scheduler event and decision tracing");
  add_option(*schedtrace_subcmd,
             "--enabled",
             config.schedtrace.enabled,
             "Enable schedtrace for tracing MAC scheduler events and decisions")
      ->capture_default_str();
  add_option(*schedtrace_subcmd,
             "--path",
             config.schedtrace.path,
             "Directory where schedtrace files will be stored. One file is generated per cell.")
      ->capture_default_str();
  add_option(*schedtrace_subcmd,
             "--flush_period_ms",
             config.schedtrace.flush_period_ms,
             "Periodicity in milliseconds at which schedtrace file writing takes place")
      ->capture_default_str();
}

static void configure_cli11_expert_execution_args(CLI::App& app, du_high_unit_expert_execution_config& config)
{
  CLI::App* queues_subcmd = add_subcommand(app, "queues", "Task executor queue parameters")->configurable();
  add_option(*queues_subcmd,
             "--du_ue_data_executor_queue_size",
             config.du_queue_cfg.ue_data_executor_queue_size,
             "DU's UE executor task queue size for PDU processing")
      ->capture_default_str();
}

static void configure_cli11_pdcch_common_args(CLI::App& app, pdcch_common_unit_config& common_params)
{
  add_option(app, "--coreset0_index", common_params.coreset0_index, "CORESET#0 index")
      ->capture_default_str()
      ->range(0, 15);

  add_option(app,
             "--ss1_n_candidates",
             common_params.ss1_n_candidates,
             "Number of PDCCH candidates per aggregation level for SearchSpace#1. Default: {0, 0, 2, 0, 0}")
      ->default_function(get_vector_default_function(span<const uint8_t>(common_params.ss1_n_candidates)))
      ->capture_default_str()
      ->enum_values({0, 1, 2, 3, 4, 5, 6, 8});

  add_option(app, "--ss0_index", common_params.ss0_index, "SearchSpace#0 index")->capture_default_str()->range(0, 15);

  add_option(app,
             "--max_coreset0_duration",
             common_params.max_coreset0_duration,
             "Maximum CORESET#0 duration in OFDM symbols to consider when deriving CORESET#0 index")
      ->capture_default_str()
      ->range(1, 3);
}

static void configure_cli11_pdcch_dedicated_args(CLI::App& app, pdcch_dedicated_unit_config& ded_params)
{
  add_option(app,
             "--coreset1_rb_start",
             ded_params.coreset1_rb_start,
             "Starting Common Resource Block (CRB) number for CORESET 1 relative to CRB 0. Default: CRB0")
      ->capture_default_str()
      ->range(0, 275);

  add_option(app,
             "--coreset1_l_crb",
             ded_params.coreset1_l_crb,
             "Length of CORESET 1 in number of CRBs. Default: Across entire BW of cell")
      ->capture_default_str()
      ->range(0, 275);

  add_option(app,
             "--coreset1_duration",
             ded_params.coreset1_duration,
             "Duration of CORESET#1 in number of OFDM symbols. Default: the CORESET#0 duration")
      ->capture_default_str()
      ->range(1, 3);

  add_option(app,
             "--ss2_n_candidates",
             ded_params.ss2_n_candidates,
             "Number of PDCCH candidates per aggregation level for SearchSpace#2. Default: {0, 0, 0, 0, 0} i.e. "
             "auto-compute nof. candidates")
      ->default_function(get_vector_default_function(span<const uint8_t>(ded_params.ss2_n_candidates)))
      ->capture_default_str()
      ->enum_values({0, 1, 2, 3, 4, 5, 6, 8});

  add_option(app,
             "--dci_format_0_1_and_1_1",
             ded_params.dci_format_0_1_and_1_1,
             "Use the non-fallback DCI formats 0_1/1_1 (true) or the fallback formats 0_0/1_0 (false) in UE dedicated "
             "SearchSpace#2")
      ->capture_default_str();
  add_option_function<std::string>(
      app,
      "--ss2_type",
      [&ded_params](const std::string& value) {
        ded_params.ss2_type = (value == "common") ? search_space_configuration::type_t::common
                                                  : search_space_configuration::type_t::ue_dedicated;
      },
      "SearchSpace type for UE dedicated SearchSpace#2")
      ->default_str("ue_dedicated")
      ->check(CLI::IsMember({"common", "ue_dedicated"}, CLI::ignore_case));
  add_option(app,
             "--al_cqi_offset",
             ded_params.al_cqi_offset,
             "Offset to apply to the CQI value used in the PDCCH aggregation level calculation.")
      ->capture_default_str()
      ->range(-15.0f, 15.0f);
}

static void configure_cli11_pdcch_args(CLI::App& app, du_high_unit_pdcch_config& pdcch_params)
{
  // PDCCH Common configuration.
  CLI::App* pdcch_common_subcmd = add_subcommand(app, "common", "PDCCH Common configuration parameters");
  configure_cli11_pdcch_common_args(*pdcch_common_subcmd, pdcch_params.common);

  // PDCCH Dedicated configuration.
  CLI::App* pdcch_dedicated_subcmd = add_subcommand(app, "dedicated", "PDCCH Dedicated configuration parameters");
  configure_cli11_pdcch_dedicated_args(*pdcch_dedicated_subcmd, pdcch_params.dedicated);
}

static void configure_cli11_pdsch_args(CLI::App& app, du_high_unit_pdsch_config& pdsch_params)
{
  add_option(app, "--min_ue_mcs", pdsch_params.min_ue_mcs, "Minimum UE MCS")->capture_default_str()->range(0, 28);
  add_option(app, "--max_ue_mcs", pdsch_params.max_ue_mcs, "Maximum UE MCS")->capture_default_str()->range(0, 28);
  add_option(app, "--fixed_rar_mcs", pdsch_params.fixed_rar_mcs, "Fixed RAR MCS")->capture_default_str()->range(0, 28);
  add_option(app, "--fixed_sib1_mcs", pdsch_params.fixed_sib1_mcs, "Fixed SIB1 MCS")
      ->capture_default_str()
      ->range(0, 28);
  add_option_function<std::string>(
      app,
      "--harq_feedback_disabled",
      [&pdsch_params](const std::string& value) {
        uint32_t harq_feedback_disabled;
        if (value == "false") {
          harq_feedback_disabled = 0x00000000;
        } else if (value == "true") {
          // Note: Keep four HARQ processes with feedback enabled.
          harq_feedback_disabled = 0x0fffffff;
        } else {
          harq_feedback_disabled = parse_32bit_mask_input(value).value();
        }
        for (unsigned i = 0; i != MAX_NOF_HARQS; ++i) {
          pdsch_params.harq_feedback_disabled.set(i, (harq_feedback_disabled >> (31 - i)) & 1);
        }
      },
      "Disable DL HARQ Feedback (only for NTN cells).\n"
      "If set to true, applies the mask 0x0fffffff and disables HARQ feedback for all except the first four HARQs\n."
      "If set to a string, it must be a 32-bit bitmap (0x… or 0b…) of the HARQ processes to disable.\n"
      "The bit set to 1 indicates HARQ processes with disabled DL HARQ feedback and the bit set to 0,\n"
      "identify HARQ processes with enabled DL HARQ feedback."
      "The leftmost bit corresponds to HARQ process ID 0; bits for unconfigured HARQ process IDs are ignored.\n")
      ->default_str("false")
      ->check(CLI::IsMember({"true", "false"}) | CLI::Validator(
                                                     [](const std::string& str) -> std::string {
                                                       auto result = parse_32bit_mask_input(str);
                                                       return result.has_value() ? "" : result.error();
                                                     },
                                                     "32_bitmask_validator"));
  add_option(app,
             "--nof_harqs",
             pdsch_params.nof_harqs,
             "Number of DL HARQ processes. The value 32 is applied only for NTN cells when supported by the UE; "
             "otherwise, it defaults to 16.")
      ->capture_default_str()
      ->enum_values({2, 4, 6, 8, 10, 12, 16, 32});
  add_option(app,
             "--max_nof_harq_retxs",
             pdsch_params.max_nof_harq_retxs,
             "Maximum number of times a DL HARQ can be retransmitted, before it gets discarded.")
      ->capture_default_str()
      ->range(0, 64);
  add_option(app,
             "--harq_retx_timeout",
             pdsch_params.harq_retx_timeout,
             "Maximum time, in milliseconds, between a HARQ NACK and the scheduler allocating the respective "
             "HARQ for retransmission. If this timeout is exceeded, the HARQ process is discarded.")
      ->capture_default_str()
      ->range(10, 500);
  add_option(app,
             "--max_consecutive_kos",
             pdsch_params.max_consecutive_kos,
             "Maximum number of HARQ-ACK consecutive KOs before an Radio Link Failure is reported")
      ->capture_default_str();
  add_option(app, "--rv_sequence", pdsch_params.rv_sequence, "Redundancy version sequence for PDSCH (e.g. [0 2 3 1])")
      ->capture_default_str()
      ->enum_values({0, 1, 2, 3});
  add_option_function<std::string>(
      app,
      "--mcs_table",
      [&pdsch_params](const std::string& value) {
        if (value == "qam64") {
          pdsch_params.mcs_table = pdsch_mcs_table::qam64;
        } else if (value == "qam256") {
          pdsch_params.mcs_table = pdsch_mcs_table::qam256;
        } else if (value == "qam64lowse") {
          pdsch_params.mcs_table = pdsch_mcs_table::qam64LowSe;
        } else {
          report_fatal_error("PDSCH mcs_table={} not in {{qam64,qam256,qam64lowse}}.", value);
        }
      },
      "MCS table to use PDSCH")
      ->default_str("qam256")
      ->check(CLI::IsMember({"qam64", "qam256", "qam64lowse"}, CLI::ignore_case));
  add_option(app,
             "--max_nof_rep",
             pdsch_params.max_nof_rep,
             "Maximum number of PDSCH repetitions offered in the dedicated Rel-16 TDRA list of supporting UEs. Value "
             "1 disables dynamic PDSCH repetitions.")
      ->capture_default_str()
      ->check(CLI::IsMember({1, 2, 3, 4, 5, 6, 7, 8, 16}));
  add_option(app,
             "--cqi_rep_threshold",
             pdsch_params.cqi_rep_threshold,
             "CQI threshold below which the scheduler uses PDSCH repetitions for supporting UEs. Value 0 disables "
             "CQI-triggered repetitions.")
      ->capture_default_str()
      ->check(CLI::Range(0.0F, 15.0F));
  add_option(app, "--min_rb_size", pdsch_params.min_rb_size, "Minimum RB size for UE PDSCH resource allocation")
      ->capture_default_str()
      ->range(1U, (unsigned)MAX_NOF_PRBS);
  add_option(app, "--max_rb_size", pdsch_params.max_rb_size, "Maximum RB size for UE PDSCH resource allocation")
      ->capture_default_str()
      ->range(1U, (unsigned)MAX_NOF_PRBS);
  add_option(app, "--start_rb", pdsch_params.start_rb, "Start RB for resource allocation of UE PDSCHs")
      ->capture_default_str()
      ->range(0U, (unsigned)MAX_NOF_PRBS);
  add_option(app, "--end_rb", pdsch_params.end_rb, "End RB for resource allocation of UE PDSCHs")
      ->capture_default_str()
      ->range(0U, (unsigned)MAX_NOF_PRBS);
  add_option(app,
             "--max_pdschs_per_slot",
             pdsch_params.max_pdschs_per_slot,
             "Maximum number of PDSCH grants per slot, including SIB, RAR, Paging and UE data grants.")
      ->capture_default_str()
      ->range(1U, (unsigned)MAX_PDSCH_PDUS_PER_SLOT);
  add_option(app,
             "--max_alloc_attempts",
             pdsch_params.max_pdcch_alloc_attempts_per_slot,
             "Maximum number of DL or UL PDCCH grant allocation attempts per slot before scheduler skips the slot")
      ->capture_default_str()
      ->range(1U, (unsigned)std::max(MAX_DL_PDCCH_PDUS_PER_SLOT, MAX_UL_PDCCH_PDUS_PER_SLOT));
  add_option(app,
             "--olla_cqi_inc_step",
             pdsch_params.olla_cqi_inc,
             "Outer-loop link adaptation (OLLA) increment value. The value 0 means that OLLA is disabled")
      ->capture_default_str()
      ->range(0.0, 1.0);
  add_option(app,
             "--olla_target_bler",
             pdsch_params.olla_target_bler,
             "Target DL BLER set in Outer-loop link adaptation (OLLA) algorithm")
      ->capture_default_str()
      ->range(0.0, 0.5);
  add_option(app,
             "--olla_max_cqi_offset",
             pdsch_params.olla_max_cqi_offset,
             "Maximum offset that the Outer-loop link adaptation (OLLA) can apply to CQI")
      ->capture_default_str()
      ->positive();
  add_option_function<std::string>(
      app,
      "--dc_offset",
      [&pdsch_params](const std::string& value) {
        if (value == "undetermined") {
          pdsch_params.dc_offset = dc_offset_t::undetermined;
        } else if (value == "outside") {
          pdsch_params.dc_offset = dc_offset_t::outside;
        } else if (value == "center") {
          pdsch_params.dc_offset = dc_offset_t::center;
        } else {
          const auto dc_offset = parse_int<int>(value);

          report_fatal_error_if_not(dc_offset.has_value(),
                                    fmt::format("Invalid --dc_offset value '" + value + "'").c_str());

          pdsch_params.dc_offset = static_cast<dc_offset_t>(dc_offset.value());
        }
      },
      "Direct Current (DC) Offset in number of subcarriers, using the common SCS as reference for carrier spacing, "
      "and the center of the gNB DL carrier as DC offset value 0. The user can additionally set \"outside\" to "
      "define that the DC offset falls outside the DL carrier or \"undetermined\" in the case the DC offset is "
      "unknown.")
      ->capture_default_str()
      ->check(CLI::Range(static_cast<int>(dc_offset_t::min), static_cast<int>(dc_offset_t::max)) |
              CLI::IsMember({"outside", "undetermined", "center"}));
  add_option<uint8_t>(app,
                      "--harq_la_cqi_drop_threshold",
                      pdsch_params.harq_la_cqi_drop_threshold,
                      "Link Adaptation (LA) threshold for drop in CQI of the first HARQ transmission above which HARQ "
                      "retransmissions are cancelled. Set this value to 0 to disable this feature")
      ->default_function([values = pdsch_params.harq_la_cqi_drop_threshold]() { return std::to_string(values); })
      ->capture_default_str()
      ->range(0, 15);
  add_option(app,
             "--harq_la_ri_drop_threshold",
             pdsch_params.harq_la_ri_drop_threshold,
             "Link Adaptation (LA) threshold for drop in nof. layers of the first HARQ transmission above which "
             "HARQ retransmission is cancelled. Set this value to 0 to disable this feature")
      ->default_function([values = pdsch_params.harq_la_ri_drop_threshold]() { return std::to_string(values); })
      ->capture_default_str()
      ->range(0, 4);
  add_option(app, "--dmrs_additional_position", pdsch_params.dmrs_add_pos, "PDSCH DMRS additional position")
      ->capture_default_str()
      ->range(0, 3);
  add_option(app,
             "--interleaving_bundle_size",
             pdsch_params.interleaving_bundle_size,
             "PDSCH interleaving bundle size. Valid values: [0, 2, 4]")
      ->capture_default_str()
      ->enum_values({0, 2, 4});
  add_option(app,
             "--resource_allocation",
             pdsch_params.res_alloc,
             "PDSCH frequency domain resource allocation type for UE-dedicated search spaces")
      ->default_str("type1")
      ->transform(CLI::CheckedTransformer(
          std::map<std::string, resource_allocation>{{"type0", resource_allocation::type_0},
                                                     {"type1", resource_allocation::type_1},
                                                     {"dynamic_switch", resource_allocation::dynamic_switch}},
          CLI::ignore_case));
  add_option(app, "--rbg_size", pdsch_params.rbg_sz, "PDSCH RBG size configuration for resource allocation type 0")
      ->default_str("config1")
      ->transform(CLI::CheckedTransformer(
          std::map<std::string, rbg_size>{{"config1", rbg_size::config1}, {"config2", rbg_size::config2}},
          CLI::ignore_case));
  add_option(app,
             "--max_rank",
             pdsch_params.max_rank,
             "Maximum number of PDSCH "
             "transmission layers. The actual maximum is limited by the number of DL antennas.")
      ->capture_default_str()
      ->non_negative();
  add_option(app,
             "--enable_csi_rs_pdsch_multiplexing",
             pdsch_params.enable_csi_rs_pdsch_multiplexing,
             "Enable multiplexing of CSI-RS and PDSCH")
      ->capture_default_str();
}

static void configure_cli11_du_rlc_args(CLI::App& app, du_high_unit_rlc_config& rlc_cfg)
{
  add_option(app, "--drb_rx_window_seg_size", rlc_cfg.drb_rx_window_seg_size, "DRB RX window segment size")
      ->capture_default_str();
  add_option(
      app, "--drb_rx_window_seg_pool_size", rlc_cfg.drb_rx_window_seg_pool_size, "DRB RX window segment pool size")
      ->capture_default_str();

  add_option(app, "--drb_tx_window_seg_size", rlc_cfg.drb_tx_window_seg_size, "DRB TX window segment size")
      ->capture_default_str();
  add_option(
      app, "--drb_tx_window_seg_pool_size", rlc_cfg.drb_tx_window_seg_pool_size, "DRB TX window segment pool size")
      ->capture_default_str();

  add_option(app, "--srb_rx_window_seg_size", rlc_cfg.srb_rx_window_seg_size, "SRB RX window segment size")
      ->capture_default_str();
  add_option(
      app, "--srb_rx_window_seg_pool_size", rlc_cfg.srb_rx_window_seg_pool_size, "SRB RX window segment pool size")
      ->capture_default_str();

  add_option(app, "--srb_tx_window_seg_size", rlc_cfg.srb_tx_window_seg_size, "SRB TX window segment size")
      ->capture_default_str();
  add_option(
      app, "--srb_tx_window_seg_pool_size", rlc_cfg.srb_tx_window_seg_pool_size, "SRB TX window segment pool size")
      ->capture_default_str();

  add_option(app, "--pdu_recycler_size", rlc_cfg.pdu_recycler_size, "PDU recycler queue size")->capture_default_str();
}

static void configure_cli11_du_args(CLI::App& app, du_high_unit_config& du_high_params)
{
  add_option(app,
             "--warn_on_drop",
             du_high_params.warn_on_drop,
             "Log a warning for dropped packets in F1-U, RLC and MAC due to full queues")
      ->capture_default_str();

  CLI::App* rlc_subcmd = add_subcommand(app, "rlc", "RLC configuration")->configurable();
  configure_cli11_du_rlc_args(*rlc_subcmd, du_high_params.rlc_cfg);
}

static void configure_cli11_mac_bsr_args(CLI::App& app, mac_bsr_unit_config& bsr_params)
{
  add_option(app,
             "--periodic_bsr_timer",
             bsr_params.periodic_bsr_timer,
             "Periodic Buffer Status Report Timer value in nof. subframes. Value 0 equates to infinity")
      ->capture_default_str()
      ->enum_values({1, 5, 10, 16, 20, 32, 40, 64, 80, 128, 160, 320, 640, 1280, 2560, 0});
  add_option(app,
             "--retx_bsr_timer",
             bsr_params.retx_bsr_timer,
             "Retransmission Buffer Status Report Timer value in nof. subframes")
      ->capture_default_str()
      ->enum_values({10, 20, 40, 80, 160, 320, 640, 1280, 2560, 5120, 10240});
  add_option(
      app, "--lc_sr_delay_timer", bsr_params.lc_sr_delay_timer, "Logical Channel SR delay timer in nof. subframes")
      ->capture_default_str()
      ->enum_values({20, 40, 64, 128, 512, 1024, 2560});
}

static void configure_cli11_mac_phr_args(CLI::App& app, mac_phr_unit_config& phr_params)
{
  add_option(app, "--phr_prohibit_timer", phr_params.phr_prohib_timer, "PHR prohibit timer in nof. subframes")
      ->capture_default_str()
      ->enum_values({0, 10, 20, 50, 100, 200, 500, 1000});
}

static void configure_cli11_mac_sr_args(CLI::App& app, mac_sr_unit_config& sr_params)
{
  add_option(app, "--sr_trans_max", sr_params.sr_trans_max, "Maximum number of SR transmissions")
      ->capture_default_str()
      ->enum_values({4, 8, 16, 32, 64});
  add_option(app, "--sr_prohibit_timer", sr_params.sr_prohibit_timer, "Timer for SR transmission on PUCCH in ms")
      ->enum_values({1, 2, 4, 8, 16, 32, 64, 128, 192, 256, 320, 384, 448, 512, 576, 640, 1082});
}

static void configure_cli11_mac_cell_group_args(CLI::App& app, du_high_unit_mac_cell_group_config& mcg_params)
{
  // BSR configuration.
  CLI::App* bsr_subcmd = add_subcommand(app, "bsr_cfg", "Buffer status report configuration parameters");
  configure_cli11_mac_bsr_args(*bsr_subcmd, mcg_params.bsr_cfg);
  CLI::App* phr_subcmd = add_subcommand(app, "phr_cfg", "Power Headroom report configuration parameters");
  configure_cli11_mac_phr_args(*phr_subcmd, mcg_params.phr_cfg);
  CLI::App* sr_subcmd = add_subcommand(app, "sr_cfg", "Scheduling Request configuration parameters");
  configure_cli11_mac_sr_args(*sr_subcmd, mcg_params.sr_cfg);
}

static void configure_cli11_ref_beam_args(CLI::App& app, du_high_unit_ref_beam_config& beam_params)
{
  add_option(app,
             "--ref_beam_id",
             beam_params.ref_beam_id,
             "Cell reference beam identifier. Used for broadcast signals such as SSB.")
      ->capture_default_str();
  add_option(app, "--i_panel", beam_params.i_panel, "Index of the antenna panel that forms the beam")
      ->capture_default_str();
  add_option(app, "--i_pol", beam_params.i_pol, "Polarization index of the beam")->capture_default_str()->range(0, 1);
  add_option(app,
             "--i_beam_dim1",
             beam_params.i_beam_dim1,
             "First dimension index of the beam. Valid values are (0, ..., O1*N1 - 1)")
      ->capture_default_str();
  add_option(app,
             "--i_beam_dim2",
             beam_params.i_beam_dim2,
             "Second dimension index of the beam. Valid values are (0, ..., O2*N2 - 1)")
      ->capture_default_str();
}

static void configure_cli11_ssb_beam_args(CLI::App& app, du_high_unit_ssb_beam_config& beam_params)
{
  add_option(app, "--ssb_index", beam_params.ssb_index, "Index of the SSB candidate within the SSB burst")
      ->capture_default_str()
      ->range(0, static_cast<int>(MAX_NOF_SSB_CANDIDATES - 1));
  add_option(app, "--ref_beam_id", beam_params.ref_beam_id, "Identifier of the beam that carries the SSB candidate");
}

static void configure_cli11_ssb_args(CLI::App& app, du_high_unit_ssb_config& ssb_params)
{
  add_option_object_list<du_high_unit_ssb_beam_config>(
      app,
      "--beams",
      ssb_params.beams,
      configure_cli11_ssb_beam_args,
      "Transmitted SSB candidates and the beam assigned to each of them. The beam parameters left unset are derived "
      "from the range of possible parameters given the antenna topology of the cell");
  add_option(app, "--ssb_period", ssb_params.ssb_period_msec, "Period of SSB scheduling in milliseconds")
      ->capture_default_str()
      ->enum_values({5, 10, 20});
  add_option(app, "--ssb_block_power_dbm", ssb_params.ssb_block_power, "SS_PBCH_power_block in dBm")
      ->capture_default_str()
      ->range(-60, 50);
  add_option_enum<ssb_pss_to_sss_epre>(
      app,
      "--pss_to_sss_epre_db",
      ssb_params.pss_to_sss_epre,
      {0, 3},
      [](int value) { return value == 0 ? ssb_pss_to_sss_epre::dB_0 : ssb_pss_to_sss_epre::dB_3; },
      "SSB PSS to SSS EPRE ratio in dB {0, 3}");
}

static void configure_cli11_tdd_ul_dl_pattern_args(CLI::App& app, tdd_ul_dl_pattern_unit_config& pattern_params)
{
  add_option(app,
             "--dl_ul_tx_period",
             pattern_params.dl_ul_period_slots,
             "TDD pattern periodicity in slots. The combination of this value and the chosen numerology must lead"
             " to a TDD periodicity of 0.5, 0.625, 1, 1.25, 2, 2.5, 3, 4, 5 or 10 milliseconds.")
      ->capture_default_str()
      ->range(2, 80);
  add_option(app, "--nof_dl_slots", pattern_params.nof_dl_slots, "TDD pattern nof. consecutive full DL slots")
      ->capture_default_str()
      ->range(0, 80);
  add_option(app,
             "--nof_dl_symbols",
             pattern_params.nof_dl_symbols,
             "TDD pattern nof. DL symbols at the beginning of the slot following full DL slots")
      ->capture_default_str()
      ->range(0, 13);
  add_option(app, "--nof_ul_slots", pattern_params.nof_ul_slots, "TDD pattern nof. consecutive full UL slots")
      ->capture_default_str()
      ->range(0, 80);
  add_option(app,
             "--nof_ul_symbols",
             pattern_params.nof_ul_symbols,
             "TDD pattern nof. UL symbols at the end of the slot preceding the first full UL slot")
      ->capture_default_str()
      ->range(0, 13);
}

static void configure_cli11_tdd_ul_dl_args(CLI::App& app, du_high_unit_tdd_ul_dl_config& tdd_ul_dl_params)
{
  configure_cli11_tdd_ul_dl_pattern_args(app, tdd_ul_dl_params.pattern1);
  // TDD pattern 2.
  // NOTE: As the pattern2 can be configured in the common cell and not in the cell, use a different variable to parse
  // the cell pattern 2 property. If the pattern 2 is present for the cell, update the cell pattern 2 value, otherwise
  // do nothing (this will cause that the cell pattern 2 value equals than the common cell TDD pattern 2). CLI11 needs
  // that the life of the variable last longer than the call of callback function. Therefore, the pattern2_cfg variable
  // needs to be static.
  static tdd_ul_dl_pattern_unit_config pattern2_cfg;
  CLI::App*                            pattern2_sub_cmd =
      add_subcommand(app, "pattern2", "TDD UL DL pattern2 configuration parameters")->configurable();
  configure_cli11_tdd_ul_dl_pattern_args(*pattern2_sub_cmd, pattern2_cfg);
  auto tdd_pattern2_verify_callback = [&]() {
    CLI::App* sub_cmd = app.get_subcommand("pattern2");
    if (sub_cmd->count() != 0) {
      tdd_ul_dl_params.pattern2.emplace(pattern2_cfg);
    }
    if (!tdd_ul_dl_params.pattern2.has_value()) {
      pattern2_sub_cmd->disabled();
    }
  };
  pattern2_sub_cmd->parse_complete_callback(tdd_pattern2_verify_callback);
}

static void configure_cli11_paging_args(CLI::App& app, du_high_unit_paging_config& pg_params)
{
  add_option(app, "--pg_search_space_id", pg_params.paging_search_space_id, "SearchSpace to use for Paging")
      ->capture_default_str()
      ->enum_values({0, 1});
  add_option(
      app, "--default_pg_cycle_in_rf", pg_params.default_paging_cycle, "Default Paging cycle in nof. Radio Frames")
      ->capture_default_str()
      ->enum_values({32, 64, 128, 256});
  add_option_function<std::string>(
      app,
      "--nof_pf_per_paging_cycle",
      [&pg_params](const std::string& value) {
        if (value == "oneT") {
          pg_params.nof_pf = pcch_config::nof_pf_per_drx_cycle::oneT;
        } else if (value == "halfT") {
          pg_params.nof_pf = pcch_config::nof_pf_per_drx_cycle::halfT;
        } else if (value == "quarterT") {
          pg_params.nof_pf = pcch_config::nof_pf_per_drx_cycle::quarterT;
        } else if (value == "oneEighthT") {
          pg_params.nof_pf = pcch_config::nof_pf_per_drx_cycle::oneEighthT;
        } else if (value == "oneSixteethT") {
          pg_params.nof_pf = pcch_config::nof_pf_per_drx_cycle::oneSixteethT;
        }
      },
      "Number of paging frames per DRX cycle {oneT, halfT, quarterT, oneEighthT, oneSixteethT}. Default: oneT")
      ->check(CLI::IsMember({"oneT", "halfT", "quarterT", "oneEighthT", "oneSixteethT"}, CLI::ignore_case));
  add_option(app, "--pf_offset", pg_params.pf_offset, "Paging frame offset")->capture_default_str();
  add_option(app, "--nof_po_per_pf", pg_params.nof_po_per_pf, "Number of paging occasions per paging frame")
      ->capture_default_str()
      ->enum_values({1, 2, 4});
  add_option(app, "--edrx_enabled", pg_params.edrx_enabled, "Enable eDRX")->capture_default_str();
}

static void configure_cli11_csi_args(CLI::App& app, du_high_unit_csi_config& csi_params)
{
  add_option(app, "--csi_rs_enabled", csi_params.csi_rs_enabled, "Enable CSI-RS resources and CSI reporting")
      ->capture_default_str();
  add_option(app, "--csi_rs_period", csi_params.csi_rs_period_msec, "CSI-RS period in milliseconds")
      ->capture_default_str()
      ->enum_values({10, 20, 40, 80});
  add_option_function<std::string>(
      app,
      "--report_type",
      [&csi_params](const std::string& value) {
        csi_params.report_type = value == "periodic" ? csi_report_type::periodic : csi_report_type::aperiodic;
      },
      "Type of CSI reporting configuration to use")
      ->default_str("periodic")
      ->check(CLI::IsMember({"periodic", "aperiodic"}, CLI::ignore_case));
  add_option(app,
             "--type2_codebook_enabled",
             csi_params.type2_codebook_enabled,
             "Enable Type-II CSI reporting for the UEs that support the Type-II codebook")
      ->capture_default_str();
  add_option(app,
             "--meas_csi_rs_slot_offset",
             csi_params.meas_csi_slot_offset,
             "Slot offset of first CSI-RS resource used for measurement")
      ->capture_default_str();
  add_option(app,
             "--tracking_csi_rs_slot_offset",
             csi_params.tracking_csi_slot_offset,
             "Slot offset of first CSI-RS resource used for tracking")
      ->capture_default_str();
  add_option(app, "--zp_csi_rs_slot_offset", csi_params.zp_csi_slot_offset, "Slot offset of the ZP CSI-RS resources")
      ->capture_default_str();
  add_option(app,
             "--pwr_ctrl_offset",
             csi_params.pwr_ctrl_offset,
             "powerControlOffset, Power offset of PDSCH RE to NZP CSI-RS RE in dB")
      ->capture_default_str()
      ->range(-8, 15);
}

static void configure_cli11_prs_resource_args(CLI::App& app, du_high_unit_prs_resource_config& prs_res_params)
{
  add_option(app, "--sequence_id", prs_res_params.sequence_id, "Sequence ID seeding the PRS sequence generation")
      ->capture_default_str()
      ->range(0U, prs_constants::MAX_SEQUENCE_ID);
  add_option(app, "--re_offset", prs_res_params.re_offset, "RE offset (comb offset) of the PRS resource")
      ->capture_default_str()
      ->range(0, 11);
  add_option(app,
             "--slot_offset",
             prs_res_params.slot_offset,
             "Slot offset of the PRS resource, relative to the slot offset of the PRS resource set")
      ->capture_default_str()
      ->range(0U, prs_constants::MAX_RES_SLOT_OFFSET);
  add_option(
      app, "--symbol_offset", prs_res_params.symbol_offset, "First OFDM symbol of the PRS resource within the slot")
      ->capture_default_str()
      ->range(0, 12);
}

static void configure_cli11_prs_resource_set_args(CLI::App& app, du_high_unit_prs_resource_set_config& res_set_params)
{
  add_option(app, "--comb_size", res_set_params.comb_size, "Comb size of the PRS resource set")
      ->capture_default_str()
      ->enum_values(prs_constants::VALID_COMB_SIZES);
  add_option(app, "--nof_symbols", res_set_params.nof_symbols, "Number of OFDM symbols of each PRS resource")
      ->capture_default_str()
      ->enum_values(prs_constants::VALID_NOF_SYMBOLS);
  add_option(app, "--periodicity_slots", res_set_params.periodicity_slots, "PRS resource set periodicity, in slots")
      ->capture_default_str()
      ->enum_values(prs_constants::VALID_PERIODICITIES);
  add_option(app, "--slot_offset", res_set_params.slot_offset, "Slot offset of the PRS resource set within the period")
      ->capture_default_str()
      ->range(0U, prs_constants::MAX_PERIODICITY_SLOTS - 1);
  add_option(app,
             "--repetition_factor",
             res_set_params.repetition_factor,
             "Number of consecutive repetitions of each PRS resource within a period")
      ->capture_default_str()
      ->enum_values(prs_constants::VALID_REPETITION_FACTORS);
  add_option(app, "--time_gap", res_set_params.time_gap, "Slot gap between repetitions of a PRS resource")
      ->capture_default_str()
      ->enum_values(prs_constants::VALID_TIME_GAPS);
  add_option(app,
             "--bandwidth_prbs",
             res_set_params.bandwidth_prbs,
             "PRS bandwidth, in PRBs. If not set, the cell bandwidth is used")
      ->capture_default_str()
      ->range(prs_constants::MIN_PRBS, prs_constants::MAX_PRBS)
      ->multiple_of(prs_constants::PRB_GRANULARITY);
  add_option(app, "--start_prb", res_set_params.start_prb, "Start PRB of the PRS resource set, relative to Point A")
      ->capture_default_str()
      ->range(0U, prs_constants::MAX_START_PRB);
  add_option(app,
             "--power_offset_db",
             res_set_params.power_offset_db,
             "Transmission power offset of the PRS resource set, in dB")
      ->capture_default_str()
      ->range(prs_constants::MIN_POWER_OFFSET_DB, prs_constants::MAX_POWER_OFFSET_DB);

  // PRS resources of the resource set.
  add_option_object_list<du_high_unit_prs_resource_config>(app,
                                                           "--resources",
                                                           res_set_params.resources,
                                                           configure_cli11_prs_resource_args,
                                                           "PRS resources of the PRS resource set");
}

static void configure_cli11_prs_args(CLI::App& app, du_high_unit_prs_config& prs_params)
{
  // PRS resource sets of the cell. DL-PRS is transmitted if, and only if, at least one resource set is configured.
  add_option_object_list<du_high_unit_prs_resource_set_config>(app,
                                                               "--resource_sets",
                                                               prs_params.resource_sets,
                                                               configure_cli11_prs_resource_set_args,
                                                               "PRS resource sets of the cell");
}

static void configure_cli11_qos_aware_policy_args(CLI::App& app, time_qos_scheduler_config& expert_params)
{
  add_option_function<std::string>(
      app,
      "--combine_function",
      [&expert_params](const std::string& value) {
        if (value == "gbr_prioritized") {
          expert_params.combine_function = time_qos_scheduler_config::combine_function_type::gbr_prioritized;
        } else if (value == "geometric_mean") {
          expert_params.combine_function = time_qos_scheduler_config::combine_function_type::geometric_mean;
        } else {
          report_fatal_error("Invalid QoS weight combining function {}", value);
        }
      },
      "QoS-aware scheduler policy weight combining function")
      ->default_str("gbr_prioritized")
      ->check(CLI::IsMember({"gbr_prioritized", "geometric_mean"}, CLI::ignore_case));
  add_option(app,
             "--pf_fairness_coeff",
             expert_params.pf_fairness_coeff,
             "Fairness Coefficient to use in Proportional Fair (PF) weight")
      ->capture_default_str();
  add_option(app,
             "--prio_enabled",
             expert_params.priority_enabled,
             "Whether to take into account the QoS Flow priority in QoS-aware scheduling")
      ->capture_default_str();
  add_option(app,
             "--pdb_enabled",
             expert_params.pdb_enabled,
             "Whether to take into account the QoS Flow Packet Delay Budget (PDB) in QoS-aware scheduling")
      ->capture_default_str();
  add_option(app,
             "--gbr_enabled",
             expert_params.gbr_enabled,
             "Whether to take into account the QoS Flow Guaranteed Bit Rate (GBR) in QoS-aware scheduling")
      ->capture_default_str();
}

static void configure_cli11_scheduler_policy_args(CLI::App& app, std::optional<scheduler_policy_config>& policy_cfg)
{
  static time_qos_scheduler_config qos_cfg;
  CLI::App*                        qos_sched_cfg_subcmd =
      add_subcommand(app, "qos_sched", "Time-domain QoS-aware policy configuration")->configurable();
  configure_cli11_qos_aware_policy_args(*qos_sched_cfg_subcmd, qos_cfg);
  auto qos_sched_verify_callback = [&]() {
    CLI::App* qos_sched_sub_cmd = app.get_subcommand("qos_sched");
    if (qos_sched_sub_cmd->count() != 0) {
      policy_cfg = qos_cfg;
    }
  };
  qos_sched_cfg_subcmd->parse_complete_callback(qos_sched_verify_callback);

  CLI::App* rr_sched_cfg_subcmd =
      add_subcommand(app, "rr_sched", "Time-domain Round-robin policy configuration")->configurable();
  rr_sched_cfg_subcmd->parse_complete_callback([&]() {
    CLI::App* rr_sched_sub_cmd = app.get_subcommand("rr_sched");
    if (rr_sched_sub_cmd->count() != 0) {
      policy_cfg = time_rr_scheduler_config{};
    }
  });
}

static void configure_cli11_ta_control_args(CLI::App& app, du_high_unit_ta_sched_control_config& ta_params)
{
  add_option(app,
             "--ta_measurement_slot_period",
             ta_params.ta_measurement_slot_period,
             "Measurements periodicity in number of slots over which the new Timing Advance Command is computed")
      ->capture_default_str();
  add_option(app,
             "--ta_measurement_slot_prohibit_period",
             ta_params.ta_measurement_slot_prohibit_period,
             "Delay in number of slots between issuing the TA_CMD and starting TA measurements.")
      ->capture_default_str()
      ->range(0, 10000);
  add_option(app,
             "--ta_cmd_offset_threshold",
             ta_params.ta_cmd_offset_threshold,
             "Timing Advance Command (T_A) offset threshold above which Timing Advance Command is triggered. If set to "
             "less than zero, issuing of TA Command is disabled")
      ->capture_default_str()
      ->range(-1, 31);
  add_option(app, "--ta_target", ta_params.ta_target, "Timing Advance target in units of TA")
      ->capture_default_str()
      ->range(-30.0, 30.0);
  add_option(app,
             "--ta_update_measurement_ul_sinr_threshold",
             ta_params.ta_update_measurement_ul_sinr_threshold,
             "UL SINR threshold (in dB) above which reported N_TA update measurement is considered valid")
      ->capture_default_str();
  add_option(app,
             "--ta_outlier_detection_zscore_threshold",
             ta_params.ta_outlier_detection_zscore_threshold,
             "Z-score threshold for outlier detection in N_TA measurements. Controls the sensitivity of the outlier "
             "detection algorithm. A lower value makes the filter more aggressive (rejects more measurements), while a "
             "higher value makes it more permissive. Typical values range from 1.5 to 3.0. Setting to 0.0 disables "
             "outlier detection.")
      ->capture_default_str()
      ->range(0.0, 5.0);
}

static void configure_cli11_scheduler_args(CLI::App& app, du_high_unit_scheduler_config& sched_params)
{
  add_option(app,
             "--nof_preselected_newtx_ues",
             sched_params.nof_preselected_newtx_ues,
             "Number of UEs pre-selected for potential newTx allocations in a slot. The scheduling policy will only be "
             "applied to the pre-selected UEs.")
      ->capture_default_str()
      ->range(1U, (unsigned)MAX_NOF_DU_UES);

  add_option(app, "--paging_mcs_index", sched_params.paging_mcs_index, "MCS index used for Paging PDSCH.")
      ->capture_default_str()
      ->range(0U, 28U);

  add_option(app, "--paging_dci_aggr_lev", sched_params.paging_dci_aggr_lev, "Aggregation level for Paging DCI.")
      ->capture_default_str()
      ->enum_values({1U, 2U, 4U, 8U, 16U});

  add_option(app,
             "--max_paging_retries",
             sched_params.max_paging_retries,
             "Maximum number of times a paging message is retransmitted before being dropped.")
      ->capture_default_str()
      ->range(1U, 10U);

  CLI::App* policy_cfg_cmd =
      add_subcommand(app, "policy", "Scheduler policy configuration. By default, time-domain QoS-aware policy is used.")
          ->configurable();
  configure_cli11_scheduler_policy_args(*policy_cfg_cmd, sched_params.policy_cfg);
}

static void configure_cli11_drx_args(CLI::App& app, du_high_unit_drx_config& drx_params)
{
  auto to_uint = [](std::chrono::milliseconds msec) -> unsigned { return msec.count(); };

  add_option(app,
             "--on_duration_timer",
             drx_params.on_duration_timer,
             "Minimum duration in milliseconds that the UE stays in active mode, when DRX is configured.")
      ->capture_default_str()
      ->check(CLI::IsMember(views::transform(drx_helper::valid_on_duration_timer_values(), to_uint)));
  add_option(app,
             "--inactivity_timer",
             drx_params.inactivity_timer,
             "Duration in milliseconds that the UE stays active after PDCCH reception, when DRX is configured.")
      ->capture_default_str()
      ->check(CLI::IsMember(views::transform(drx_helper::valid_inactivity_timer_values(), to_uint)));
  add_option(app,
             "--retx_timer_dl",
             drx_params.retx_timer_dl,
             "Maximum duration in slots until a DL ReTX is received by the UE, when DRX is configured.")
      ->capture_default_str()
      ->check(CLI::IsMember(drx_helper::valid_retx_timer_values()));
  add_option(app,
             "--retx_timer_ul",
             drx_params.retx_timer_ul,
             "Maximum duration in slots until a grant for UL ReTX is received by the UE, when DRX is configured.")
      ->capture_default_str()
      ->check(CLI::IsMember(drx_helper::valid_retx_timer_values()));
  add_option(app,
             "--long_cycle",
             drx_params.long_cycle,
             "Duration in milliseconds between UE DRX long cycles. The value 0 is used to disable DRX")
      ->capture_default_str()
      ->check(CLI::IsMember(views::transform(drx_helper::valid_long_cycle_values(), to_uint)) | CLI::IsMember({0}));
}

static void configure_cli11_ul_common_args(CLI::App& app, du_high_unit_ul_common_config& ul_common_params)
{
  add_option(app, "--p_max", ul_common_params.p_max, "Maximum transmit power allowed in this serving cell")
      ->capture_default_str()
      ->range(-30, 23);
  add_option(app,
             "--max_pucchs_per_slot",
             ul_common_params.max_pucchs_per_slot,
             "Maximum number of PUCCH grants that can be allocated per slot")
      ->capture_default_str()
      ->range(1U, static_cast<unsigned>(MAX_PUCCH_PDUS_PER_SLOT));
  add_option(app,
             "--max_ul_grants_per_slot",
             ul_common_params.max_ul_grants_per_slot,
             "Maximum number of UL grants that can be allocated per slot")
      ->capture_default_str()
      ->range(1U, (unsigned)(MAX_PUSCH_PDUS_PER_SLOT + MAX_PUCCH_PDUS_PER_SLOT));
  add_option(app,
             "--min_pucch_pusch_prb_distance",
             ul_common_params.min_pucch_pusch_prb_distance,
             "Minimum PRB distance between PUCCH and UE-dedicated PUSCH grants")
      ->capture_default_str()
      ->range(0U, (unsigned)MAX_NOF_PRBS / 2U);
  add_option(app,
             "--freq_shift_7p5khz",
             ul_common_params.freq_shift_7p5khz,
             "Enable UL frequency shift of 7.5 kHz (TS 38.211, Section 6.3.3.2) for LTE/NR coexistence on FDD bands")
      ->capture_default_str();
}

static void configure_cli11_pusch_args(CLI::App& app, du_high_unit_pusch_config& pusch_params)
{
  add_option(app, "--min_ue_mcs", pusch_params.min_ue_mcs, "Minimum UE MCS")->capture_default_str()->range(0, 28);
  add_option(app, "--max_ue_mcs", pusch_params.max_ue_mcs, "Maximum UE MCS")->capture_default_str()->range(0, 28);
  add_option_function<std::string>(
      app,
      "--harq_mode_b",
      [&pusch_params](const std::string& value) {
        uint32_t harq_mode_b;
        if (value == "false") {
          harq_mode_b = 0x00000000;
        } else if (value == "true") {
          // Note: Keep four HARQ processes in mode A.
          harq_mode_b = 0x0fffffff;
        } else {
          harq_mode_b = parse_32bit_mask_input(value).value();
        }
        for (unsigned i = 0; i != MAX_NOF_HARQS; ++i) {
          pusch_params.harq_mode_b.set(i, (harq_mode_b >> (31 - i)) & 1);
        }
      },
      "Set HARQ Mode B (only for NTN cells).\n"
      "If set to true, applies the mask 0x0fffffff to set HARQ Mode B for all except the first four HARQ processes.\n"
      "If set to a string, it must be a 32-bit bitmap (0x… or 0b…) indicating which HARQ processes use Mode B.\n"
      "A bit set to 1 indicates HARQ Mode B; a bit set to 0 indicates HARQ Mode A.\n"
      "The leftmost bit corresponds to HARQ process ID 0; bits for unconfigured HARQ process IDs are ignored.\n")
      ->default_str("false")
      ->check(CLI::IsMember({"true", "false"}) | CLI::Validator(
                                                     [](const std::string& str) -> std::string {
                                                       auto result = parse_32bit_mask_input(str);
                                                       return result.has_value() ? "" : result.error();
                                                     },
                                                     "32_bitmask_validator"));
  add_option(app,
             "--nof_harqs",
             pusch_params.nof_harqs,
             "Number of UL HARQ processes. The value 32 is applied only for NTN cells when supported by the UE; "
             "otherwise, it defaults to 16.")
      ->capture_default_str()
      ->enum_values({16, 32});
  add_option(app,
             "--max_nof_harq_retxs",
             pusch_params.max_nof_harq_retxs,
             "Maximum number of times a UL HARQ can be retransmitted, before it gets discarded.")
      ->capture_default_str()
      ->range(0, 64);
  add_option(app,
             "--harq_retx_timeout",
             pusch_params.harq_retx_timeout,
             "Maximum time, in milliseconds, between a CRC=KO and the scheduler allocating the respective "
             "HARQ for retransmission. If this timeout is exceeded, the HARQ process is discarded.")
      ->capture_default_str()
      ->range(10, 500);
  add_option(app,
             "--max_consecutive_kos",
             pusch_params.max_consecutive_kos,
             "Maximum number of CRC consecutive KOs before an Radio Link Failure is reported")
      ->capture_default_str();
  add_option(app, "--rv_sequence", pusch_params.rv_sequence, "Redundancy version sequence for PUSCH (e.g. [0 2 3 1])")
      ->capture_default_str()
      ->enum_values({0, 1, 2, 3});
  add_option_function<std::string>(
      app,
      "--mcs_table",
      [&pusch_params](const std::string& value) {
        if (value == "qam64") {
          pusch_params.mcs_table = pusch_mcs_table::qam64;
        } else if (value == "qam256") {
          pusch_params.mcs_table = pusch_mcs_table::qam256;
        } else if (value == "qam64lowse") {
          pusch_params.mcs_table = pusch_mcs_table::qam64LowSe;
        } else {
          report_fatal_error("PUSCH mcs_table={} not in {{qam64,qam256,qam64lowse}}.", value);
        }
      },
      "MCS table to use PUSCH")
      ->default_str(pusch_mcs_table_to_string(pusch_params.mcs_table))
      ->check(CLI::IsMember({"qam64", "qam256", "qam64lowse"}, CLI::ignore_case));
  add_option(app,
             "--max_rank",
             pusch_params.max_rank,
             "Maximum number of PUSCH transmission layers. The actual maximum is limited by the number of receive "
             "ports and UE capabilities.")
      ->capture_default_str()
      ->range(1, 4);
  add_option(app,
             "--max_nof_rep",
             pusch_params.max_nof_rep,
             "Maximum number of PUSCH repetitions offered in the dedicated Rel-16 TDRA list of supporting UEs. Value "
             "1 disables dynamic PUSCH repetitions.")
      ->capture_default_str()
      ->check(CLI::IsMember({1, 2, 3, 4, 7, 8, 12, 16}));
  add_option(app,
             "--sinr_rep_threshold",
             pusch_params.sinr_rep_threshold,
             "SINR threshold, in dB, below which the scheduler uses PUSCH repetitions for supporting UEs. If not "
             "set, SINR-triggered repetitions are disabled.")
      ->capture_default_str()
      ->check(CLI::Range(-50.0, 50.0));
  add_option(app,
             "--force_rep",
             pusch_params.force_rep,
             "Force PUSCH repetitions for all supporting UEs regardless of the estimated SINR. Intended for testing "
             "in setups without RF impairments, where the SINR never drops below sinr_rep_threshold.")
      ->capture_default_str();
  add_option(app,
             "--msg3_delta_preamble",
             pusch_params.msg3_delta_preamble,
             "msg3-DeltaPreamble, Power offset between msg3 and RACH preamble transmission")
      ->capture_default_str()
      ->range(-1, 6);
  add_option(app,
             "--p0_nominal_with_grant",
             pusch_params.p0_nominal_with_grant,
             "P0 value for PUSCH with grant (except msg3). Value in dBm. Valid values must be multiple of 2 and "
             "within the [-202, 24] interval.  Default: -76")
      ->capture_default_str()
      ->range(-202, 24)
      ->multiple_of(2);
  add_option(app,
             "--p0_nominal_without_grant",
             pusch_params.p0_nominal_without_grant,
             "P0 value for PUSCH without grant. Value in dBm. Valid values must be multiple of 2 and "
             "within the [-202, 24] interval.  Default: -76")
      ->capture_default_str()
      ->range(-202, 24)
      ->multiple_of(2);
  add_option(app,
             "--msg3_delta_power",
             pusch_params.msg3_delta_power,
             "Target power level at the network receiver side, in dBm. Valid values must be multiple of 2 and "
             "within the [-6, 8] interval. Default: 8")
      ->capture_default_str()
      ->range(-6, 8)
      ->multiple_of(2);
  add_option(app, "--max_puschs_per_slot", pusch_params.max_puschs_per_slot, "Maximum number of PUSCH grants per slot")
      ->capture_default_str()
      ->range(1U, (unsigned)MAX_PUSCH_PDUS_PER_SLOT);
  add_option(
      app, "--beta_offset_ack_idx_1", pusch_params.beta_offset_ack_idx_1, "betaOffsetACK-Index1 part of UCI-OnPUSCH")
      ->capture_default_str()
      ->range(0, 31);
  add_option(
      app, "--beta_offset_ack_idx_2", pusch_params.beta_offset_ack_idx_2, "betaOffsetACK-Index2 part of UCI-OnPUSCH")
      ->capture_default_str()
      ->range(0, 31);
  add_option(
      app, "--beta_offset_ack_idx_3", pusch_params.beta_offset_ack_idx_3, "betaOffsetACK-Index3 part of UCI-OnPUSCH")
      ->capture_default_str()
      ->range(0, 31);
  add_option(app,
             "--beta_offset_csi_p1_idx_1",
             pusch_params.beta_offset_csi_p1_idx_1,
             "betaOffsetCSI-Part1-Index1 part of UCI-OnPUSCH")
      ->capture_default_str()
      ->range(0, 31);
  add_option(app,
             "--beta_offset_csi_p1_idx_2",
             pusch_params.beta_offset_csi_p1_idx_2,
             "betaOffsetCSI-Part1-Index2 part of UCI-OnPUSCH")
      ->capture_default_str()
      ->range(0, 31);
  add_option(app,
             "--beta_offset_csi_p2_idx_1",
             pusch_params.beta_offset_csi_p2_idx_1,
             "betaOffsetCSI-Part2-Index1 part of UCI-OnPUSCH")
      ->capture_default_str()
      ->range(0, 31);
  add_option(app,
             "--beta_offset_csi_p2_idx_2",
             pusch_params.beta_offset_csi_p2_idx_2,
             "betaOffsetCSI-Part2-Index2 part of UCI-OnPUSCH")
      ->capture_default_str()
      ->range(0, 31);
  add_option(app, "--min_k2", pusch_params.min_k2, "Minimum value of K2 (difference in slots between PDCCH and PUSCH).")
      ->capture_default_str()
      ->range(1, 4);
  add_option_function<std::string>(
      app,
      "--dc_offset",
      [&pusch_params](const std::string& value) {
        if (value == "undetermined") {
          pusch_params.dc_offset = dc_offset_t::undetermined;
        } else if (value == "outside") {
          pusch_params.dc_offset = dc_offset_t::outside;
        } else if (value == "center") {
          pusch_params.dc_offset = dc_offset_t::center;
        } else {
          const auto dc_offset = parse_int<int>(value);

          report_fatal_error_if_not(dc_offset.has_value(),
                                    fmt::format("Invalid --dc_offset value '" + value + "'").c_str());

          pusch_params.dc_offset = static_cast<dc_offset_t>(dc_offset.value());
        }
      },
      "Direct Current (DC) Offset in number of subcarriers, using the common SCS as reference for carrier spacing, "
      "and the center of the gNB UL carrier as DC offset value 0. The user can additionally set \"outside\" to "
      "define that the DC offset falls outside the UL carrier or \"undetermined\" in the case the DC offset is "
      "unknown.")
      ->capture_default_str()
      ->check(CLI::Range(static_cast<int>(dc_offset_t::min), static_cast<int>(dc_offset_t::max)) |
              CLI::IsMember({"outside", "undetermined", "center"}));
  add_option(app,
             "--olla_snr_inc_step",
             pusch_params.olla_snr_inc,
             "Outer-loop link adaptation (OLLA) increment value. The value 0 means that OLLA is disabled")
      ->capture_default_str()
      ->range(0.0, 1.0);
  add_option(app,
             "--olla_target_bler",
             pusch_params.olla_target_bler,
             "Target UL BLER set in Outer-loop link adaptation (OLLA) algorithm")
      ->capture_default_str()
      ->range(0.0, 0.5);
  add_option(app,
             "--olla_max_snr_offset",
             pusch_params.olla_max_snr_offset,
             "Maximum offset that the Outer-loop link adaptation (OLLA) can apply to the estimated UL SINR")
      ->capture_default_str()
      ->positive();
  add_option(app,
             "--olla_min_pusch_snr",
             pusch_params.olla_min_pusch_snr,
             "Minimum PUSCH SINR in dB below which a CRC is ignored by the Outer-loop link adaptation (OLLA)")
      ->capture_default_str()
      ->range(-30.0, 30.0);
  add_option(app, "--dmrs_additional_position", pusch_params.dmrs_add_pos, "PUSCH DMRS additional position")
      ->capture_default_str()
      ->range(0, 3);
  add_option(app, "--min_rb_size", pusch_params.min_rb_size, "Minimum RB size for UE PUSCH resource allocation")
      ->capture_default_str()
      ->range(1U, (unsigned)MAX_NOF_PRBS);
  add_option(app, "--max_rb_size", pusch_params.max_rb_size, "Maximum RB size for UE PUSCH resource allocation")
      ->capture_default_str()
      ->range(1U, (unsigned)MAX_NOF_PRBS);
  add_option(app, "--start_rb", pusch_params.start_rb, "Start RB for resource allocation of UE PUSCHs")
      ->capture_default_str()
      ->range(0U, (unsigned)MAX_NOF_PRBS);
  add_option(app, "--end_rb", pusch_params.end_rb, "End RB for resource allocation of UE PUSCHs")
      ->capture_default_str()
      ->range(0U, (unsigned)MAX_NOF_PRBS);
  add_option(app,
             "--enable_cl_loop_pw_control",
             pusch_params.enable_closed_loop_pw_control,
             "Enable closed-loop power control for PUSCH")
      ->capture_default_str();
  add_option(app,
             "--enable_phr_bw_adaptation",
             pusch_params.enable_phr_bw_adaptation,
             "Enable bandwidth adaptation to prevent negative PHR")
      ->capture_default_str();
  add_option(app, "--target_sinr", pusch_params.target_pusch_sinr, "Target PUSCH SINR in dB")
      ->capture_default_str()
      ->range(-5.0, 30.0);
  add_option(app,
             "--ref_path_loss",
             pusch_params.path_loss_for_target_pusch_sinr,
             "Reference path-loss for target PUSCH SINR in dB")
      ->capture_default_str()
      ->range(50.0, 120.0);
  add_option(app,
             "--pl_compensation_factor",
             pusch_params.path_loss_compensation_factor,
             "Fractional path-loss compensation factor in PUSCH power control")
      ->capture_default_str()
      ->enum_values({0.4, 0.5, 0.6, 0.7, 0.8, 0.9, 1.0});
  add_option(app,
             "--ema_alpha_cl_pw_control_sinr",
             pusch_params.ema_alpha_cl_pw_control_sinr,
             "Smoothing factor alpha for EMA filter of PUSCH closed-loop power control SINR")
      ->capture_default_str()
      ->check([](const std::string& value) -> std::string {
        const auto alpha = parse_float(value);

        if (!alpha.has_value()) {
          return alpha.error();
        }

        if (*alpha <= 0.0f || *alpha >= 1.0f) {
          return "Must be in the open interval (0, 1)";
        }
        return "";
      });
  add_option(app,
             "--enable_transform_precoding",
             pusch_params.enable_transform_precoding,
             "Enable transform precoding for PUSCH.")
      ->capture_default_str();
}

static void configure_cli11_pucch_args(CLI::App& app, du_high_unit_pucch_config& pucch_params)
{
  // Lambda function to map the argument values to max_pucch_code_rate values.
  auto map_max_code_rate = [](max_pucch_code_rate& max_code_rate) {
    return [&max_code_rate](const std::string& value) {
      if (value == "dot08") {
        max_code_rate = max_pucch_code_rate::dot_08;
      } else if (value == "dot15") {
        max_code_rate = max_pucch_code_rate::dot_15;
      } else if (value == "dot25") {
        max_code_rate = max_pucch_code_rate::dot_25;
      } else if (value == "dot35") {
        max_code_rate = max_pucch_code_rate::dot_35;
      } else if (value == "dot45") {
        max_code_rate = max_pucch_code_rate::dot_45;
      } else if (value == "dot60") {
        max_code_rate = max_pucch_code_rate::dot_60;
      } else if (value == "dot80") {
        max_code_rate = max_pucch_code_rate::dot_80;
      }
    };
  };

  add_option(app,
             "--p0_nominal",
             pucch_params.p0_nominal,
             "Power control parameter P0 for PUCCH transmissions. Value in dBm. Valid values must be multiple of 2 and "
             "within the [-202, 24] interval. Default: -90")
      ->capture_default_str()
      ->range(-202, 24)
      ->multiple_of(2);
  add_option(app,
             "--pucch_resource_common",
             pucch_params.pucch_resource_common,
             "Index of PUCCH resource set for the common configuration")
      ->capture_default_str()
      ->range(0, 15);
  add_option(app, "--sr_period_ms", pucch_params.sr_period_msec, "SR period in msec")
      ->capture_default_str()
      ->enum_values({1.0F, 2.0F, 2.5F, 4.0F, 5.0F, 8.0F, 10.0F, 16.0F, 20.0F, 40.0F, 80.0F});
  add_option_function<std::string>(
      app,
      "--formats",
      [&pucch_params](const std::string& value) {
        if (value == "f0_and_f2") {
          pucch_params.formats = pucch_formats::f0_and_f2;
        } else if (value == "f1_and_f2") {
          pucch_params.formats = pucch_formats::f1_and_f2;
        } else if (value == "f1_and_f3") {
          pucch_params.formats = pucch_formats::f1_and_f3;
        } else if (value == "f1_and_f4") {
          pucch_params.formats = pucch_formats::f1_and_f4;
        }
      },
      "PUCCH formats combination to use. Values: {f0_and_f2, f1_and_f2, f1_and_f3, f1_and_f4}. Default: f1_and_f2")
      ->default_str("f1_and_f2")
      ->check(CLI::IsMember({"f0_and_f2", "f1_and_f2", "f1_and_f3", "f1_and_f4"}, CLI::ignore_case));
  add_option(
      app, "--resource_set_size", pucch_params.res_set_size, "Number of PUCCH resources in each PUCCH resource set")
      ->capture_default_str()
      ->range(1, 8);
  add_option(app,
             "--nof_cell_res_set_configs",
             pucch_params.nof_cell_res_set_configs,
             "Number of PUCCH Resource Set configurations that are available per cell. NOTE: the higher the number of "
             "configurations, the lower the chances UEs have to share the same PUCCH resources for HARQ-ACK.")
      ->capture_default_str()
      ->range(1, 10);
  add_option(app,
             "--nof_cell_sr_res",
             pucch_params.nof_cell_sr_resources,
             "Number of PUCCH F0/F1 resources available per cell for SR")
      ->capture_default_str()
      ->range(1, 100);
  add_option(app,
             "--nof_cell_csi_res",
             pucch_params.nof_cell_csi_resources,
             "Number of PUCCH F2/F3/F4 resources available per cell for CSI")
      ->capture_default_str()
      ->range(0, 100);
  add_option(
      app,
      "--nof_edge_prbs",
      pucch_params.nof_edge_prbs,
      "Number of PRBs at each BWP edge left free before the dedicated PUCCH resources. If not set, the dedicated "
      "resources start after the common PUCCH resources, or at the BWP edges if pucch-ResourceCommon is 15")
      ->capture_default_str()
      ->range(0U, (unsigned)MAX_NOF_PRBS / 2U);
  add_option(app,
             "--f0_intraslot_freq_hop",
             pucch_params.f0_intraslot_freq_hopping,
             "Enable intra-slot frequency hopping for PUCCH F0")
      ->capture_default_str();
  add_option(app, "--f1_enable_occ", pucch_params.f1_enable_occ, "Enable OCC for PUCCH F1")->capture_default_str();
  add_option(app,
             "--f1_nof_cyclic_shifts",
             pucch_params.f1_nof_cyclic_shifts,
             "Number of possible cyclic shifts available for PUCCH F1 resources")
      ->capture_default_str()
      ->enum_values({1, 2, 3, 4, 6, 12});
  add_option(app,
             "--f1_intraslot_freq_hop",
             pucch_params.f1_intraslot_freq_hopping,
             "Enable intra-slot frequency hopping for PUCCH F1")
      ->capture_default_str();
  add_option(app, "--f2_max_nof_rbs", pucch_params.f2_max_nof_rbs, "Max number of RBs for PUCCH F2 resources")
      ->capture_default_str()
      ->range(1, 16);
  add_option(app,
             "--f2_max_payload",
             pucch_params.f2_max_payload_bits,
             "Min required payload capacity in bits for PUCCH F2 resources")
      ->range(4, 40);
  add_option_function<std::string>(
      app,
      "--f2_max_code_rate",
      map_max_code_rate(pucch_params.f2_max_code_rate),
      "PUCCH F2 max code rate {dot08, dot15, dot25, dot35, dot45, dot60, dot80}. Default: dot35")
      ->check(CLI::IsMember({"dot08", "dot15", "dot25", "dot35", "dot45", "dot60", "dot80"}, CLI::ignore_case));
  add_option(app,
             "--f2_intraslot_freq_hop",
             pucch_params.f2_intraslot_freq_hopping,
             "Enable intra-slot frequency hopping for PUCCH F2")
      ->capture_default_str();
  add_option(app, "--f3_max_nof_rbs", pucch_params.f3_max_nof_rbs, "Max number of RBs for PUCCH F3 resources")
      ->capture_default_str()
      ->enum_values({1, 2, 3, 4, 5, 6, 8, 9, 10, 12, 15, 16});
  add_option(app,
             "--f3_max_payload",
             pucch_params.f3_max_payload_bits,
             "Min required payload capacity in bits for PUCCH F3 resources")
      ->range(4, 40);
  add_option_function<std::string>(
      app,
      "--f3_max_code_rate",
      map_max_code_rate(pucch_params.f3_max_code_rate),
      "PUCCH F3 max code rate {dot08, dot15, dot25, dot35, dot45, dot60, dot80}. Default: dot35")
      ->check(CLI::IsMember({"dot08", "dot15", "dot25", "dot35", "dot45", "dot60", "dot80"}, CLI::ignore_case));
  add_option(app,
             "--f3_intraslot_freq_hop",
             pucch_params.f3_intraslot_freq_hopping,
             "Enable intra-slot frequency hopping for PUCCH F3")
      ->capture_default_str();
  add_option(app, "--f3_additional_dmrs", pucch_params.f3_additional_dmrs, "Enable additional DM-RS for PUCCH F3")
      ->capture_default_str();
  add_option(app, "--f3_pi2_bpsk", pucch_params.f3_pi2_bpsk, "Enable pi/2-BPSK modulation for PUCCH F3")
      ->capture_default_str();
  add_option_function<std::string>(
      app,
      "--f4_max_code_rate",
      map_max_code_rate(pucch_params.f4_max_code_rate),
      "PUCCH F4 max code rate {dot08, dot15, dot25, dot35, dot45, dot60, dot80}. Default: dot35")
      ->check(CLI::IsMember({"dot08", "dot15", "dot25", "dot35", "dot45", "dot60", "dot80"}, CLI::ignore_case));
  add_option(app,
             "--f4_intraslot_freq_hop",
             pucch_params.f4_intraslot_freq_hopping,
             "Enable intra-slot frequency hopping for PUCCH F4")
      ->capture_default_str();
  add_option(app, "--f4_additional_dmrs", pucch_params.f4_additional_dmrs, "Enable additional DM-RS for PUCCH F4")
      ->capture_default_str();
  add_option(app, "--f4_pi2_bpsk", pucch_params.f4_pi2_bpsk, "Enable pi/2-BPSK modulation for PUCCH F4")
      ->capture_default_str();
  add_option(app, "--f4_occ_length", pucch_params.f4_occ_length, "OCC length for PUCCH F4")
      ->capture_default_str()
      ->enum_values({2, 4});
  add_option(app, "--f4_enable_occ", pucch_params.f4_enable_occ, "Enable OCC multiplexing for PUCCH F4")
      ->capture_default_str();
  add_option(app,
             "--min_k1",
             pucch_params.min_k1,
             "Minimum value of K1 (difference in slots between PDSCH and HARQ-ACK). Lower k1 values will reduce "
             "latency, but place a stricter requirement on the UE decode latency.")
      ->capture_default_str()
      ->range(1, 4);

  add_option(app,
             "--max_consecutive_kos",
             pucch_params.max_consecutive_kos,
             "Maximum number of consecutive undecoded PUCCH F2 for CSI before an Radio Link Failure is reported")
      ->capture_default_str();
  add_option(app,
             "--sinr_threshold",
             pucch_params.sinr_threshold_dB,
             "SINR threshold in dB below which PUCCH PDUs are always considered invalid. If not set, no SINR-based "
             "filtering is applied.")
      ->capture_default_str()
      ->range(-50.0, 50.0);
  add_option(app,
             "--enable_cl_loop_pw_control",
             pucch_params.enable_closed_loop_pw_control,
             "Enable closed-loop power control for PUCCH")
      ->capture_default_str();
  add_option(app, "--target_sinr_f0", pucch_params.pucch_f0_sinr_target_dB, "Target PUCCH F0 SINR in dB")
      ->capture_default_str()
      ->range(-10.0, 20.0);
  add_option(app, "--target_sinr_f2", pucch_params.pucch_f2_sinr_target_dB, "Target PUCCH F2 SINR in dB")
      ->capture_default_str()
      ->range(-10.0, 20.0);
  add_option(app, "--target_sinr_f3", pucch_params.pucch_f3_sinr_target_dB, "Target PUCCH F3 SINR in dB")
      ->capture_default_str()
      ->range(-15.0, 10.0);
  add_option(app,
             "--ema_alpha_cl_pw_control_sinr",
             pucch_params.ema_alpha_cl_pw_control_sinr,
             "Smoothing factor alpha for EMA filter of PUCCH closed-loop power control SINR")
      ->capture_default_str()
      ->check([](const std::string& value) -> std::string {
        const auto alpha = parse_float(value);

        if (!alpha.has_value()) {
          return alpha.error();
        }

        if (*alpha <= 0.0f || *alpha >= 1.0f) {
          return "Must be in the open interval (0, 1)";
        }
        return "";
      });
  add_option(
      app,
      "--repetition_sinr_thresholds",
      pucch_params.repetition_sinr_thresholds,
      "Thresholds (in dB) used to map UE SINR to PUCCH repetition factor. Up to 3 entries: [max SINR for 2 reps, "
      "max SINR for 4 reps, max SINR for 8 reps]. An empty list disables PUCCH repetition.")
      ->capture_default_str()
      ->expected(0, 3);
  add_option(app,
             "--repetition_factors",
             pucch_params.repetition_factors,
             "Repetition factor configured for each PUCCH resource within a HARQ-ACK PUCCH resource set. Allowed "
             "values: {1, 2, 4, 8}.")
      ->capture_default_str()
      ->enum_values({1, 2, 4, 8});
}

static void configure_cli11_srs_args(CLI::App& app, du_high_unit_srs_config& srs_params)
{
  add_option(app, "--type_enabled", srs_params.srs_type_enabled, "Enable/disable SRS and set resource type")
      ->default_str("disabled")
      ->check(CLI::IsMember({"disabled", "periodic", "aperiodic"}, CLI::ignore_case));
  add_option(app,
             "--period_ms",
             srs_params.srs_period_prohibit_time_ms,
             "SRS period in ms. For aperiodic SRS, it indicates a tentative timing, and should not be interpreted as a "
             "precise period. The SRS period needs to be compatible with the subcarrier spacing")
      ->capture_default_str()
      ->enum_values({1.0F,
                     2.0F,
                     2.5F,
                     4.0F,
                     5.0F,
                     8.0F,
                     10.0F,
                     16.0F,
                     20.0F,
                     32.0F,
                     40.0F,
                     64.0F,
                     80.0F,
                     160.0F,
                     320.0F,
                     640.0F,
                     1280.0F,
                     2560.0F});
  add_option(app,
             "--max_nof_sym_per_slot",
             srs_params.max_nof_symbols_per_slot,
             "Number of symbols for UL slot that are reserved for the SRS cell resources")
      ->capture_default_str()
      ->range(1, 6);
  add_option(app, "--nof_sym_per_resource", srs_params.nof_symbols, "Number of symbols per SRS resource")
      ->capture_default_str()
      ->enum_values({1, 2, 4});
  add_option(app,
             "--c_srs",
             srs_params.c_srs,
             "C_SRS parameter for SRS. If not set, it's computed automatically from the cell parameters")
      ->capture_default_str()
      ->range(0, 63);
  add_option(app,
             "--freq_domain_shift",
             srs_params.freq_domain_shift,
             "SRS frequency domain shift. Only applies if c_srs is set")
      ->capture_default_str()
      ->range(0, 268);
  add_option(app, "--tx_comb", srs_params.tx_comb, "SRS TX comb size")->capture_default_str()->enum_values({2, 4});
  add_option(app,
             "--cyclic_shift_reuse",
             srs_params.cyclic_shift_reuse_factor,
             "SRS cyclic shift reuse factor. It needs to be compatible with the TX comb and number of UL antenna ports")
      ->capture_default_str()
      ->enum_values({1, 2, 3, 4, 6});
  add_option(app,
             "--sequence_id_reuse",
             srs_params.sequence_id_reuse_factor,
             "Enable the reuse of SRS sequence id with the set reuse factor")
      ->capture_default_str()
      ->enum_values({1, 2, 3, 5, 6, 10, 15, 30});
  add_option(app,
             "--p0",
             srs_params.p0,
             "P0 value for SRS. Value in dBm. Valid values must be multiple of 2 and "
             "within the [-202, 24] interval.  Default: -84")
      ->capture_default_str()
      ->range(-202, 24)
      ->multiple_of(2);
}

static void configure_cli11_cg_args(CLI::App& app, du_high_configured_grants& cg_params)
{
  add_option(app,
             "--periodicity_slots",
             cg_params.periodicity_slots,
             "CG periodicity in slots. When absent, Configured Grants are disabled. Valid values for 14-symbol slots: "
             "{1,2,4,5,8,10,16,20,32,40,64,80,128,160,256,320,512,640,1024,1280,2560,5120}")
      ->capture_default_str()
      ->enum_values({1U,  2U,   4U,   5U,   8U,   10U,  16U,  20U,   32U,   40U,   64U,
                     80U, 128U, 160U, 256U, 320U, 512U, 640U, 1024U, 1280U, 2560U, 5120U});
  add_option(app, "--type2", cg_params.type2, "Set the Configured Grant as type 2. When false, type 1 is used.")
      ->capture_default_str();
  add_option(app, "--mcs", cg_params.mcs, "MCS index for the CG PUSCH. Values: {0,...,27}")
      ->capture_default_str()
      ->range(0U, 27U);
  add_option(app,
             "--nof_harq_processes",
             cg_params.nof_harq_processes,
             "Number of HARQ processes for CG transmissions. Values: {1,...,16}")
      ->capture_default_str()
      ->range(1U, 16U);
  add_option(app,
             "--max_nof_cg_rbs",
             cg_params.max_nof_cell_cg_rbs,
             "Maximum number of RBs that can be allocated to CG resources at cell-level. Values: {1,...,275}")
      ->capture_default_str()
      ->range(1U, 275U);
  CLI::Option* grant_size_opt =
      add_option(
          app, "--grant_size", cg_params.grant_size, "CG grant size in bytes. Ignored when requested_bitrate is set.")
          ->capture_default_str()
          ->check(CLI::PositiveNumber);
  CLI::Option* requested_bitrate_opt =
      add_option(app,
                 "--requested_bitrate",
                 cg_params.requested_bitrate,
                 "CG requested bitrate in KBps. When set, grant_size gets ignored. The periodicity does not change "
                 "this bitrate, but it affects the auto-computed grant size per period.")
          ->capture_default_str()
          ->check(CLI::PositiveNumber);
  add_option(app,
             "--sinr_threshold",
             cg_params.sinr_threshold_dB,
             "SINR threshold in dB required for the CG PUSCH to be detected as transmitted. Values: [-30.0, 30.0]")
      ->capture_default_str()
      ->check(CLI::Range(-30.0, 30.0));
  // If the user sets grant_size but not requested_bitrate, drop the default bitrate so that grant_size applies.
  app.parse_complete_callback([grant_size_opt, requested_bitrate_opt, &cg_params]() {
    if (grant_size_opt->count() != 0 and requested_bitrate_opt->count() == 0) {
      cg_params.requested_bitrate.reset();
    }
  });
}

static void configure_cli11_si_sched_info(CLI::App& app, du_high_unit_sib_config::si_sched_info_config& si_sched_info)
{
  add_option(app, "--si_period", si_sched_info.si_period_rf, "SI message scheduling period in radio frames")
      ->capture_default_str()
      ->enum_values({8, 16, 32, 64, 128, 256, 512});
  add_option(app,
             "--sib_mapping",
             si_sched_info.sib_mapping_info,
             "Mapping of SIB types to SI-messages. SIB numbers should not be repeated")
      ->default_function(get_vector_default_function(span<const uint8_t>(si_sched_info.sib_mapping_info)))
      ->capture_default_str()
      ->enum_values({2, 3, 4, 5, 6, 7, 8, 16, 19});
  add_option(
      app, "--si_window_position", si_sched_info.si_window_position, "SI window position of the associated SI-message")
      ->capture_default_str()
      ->range(1, 256);
}

static void configure_cli11_ra_prioritization_info(CLI::App&                                               app,
                                                   du_high_unit_rach_config::ra_prioritization_slice_info& ra_info)
{
  add_option(app,
             "--power_ramp_step_high_priority",
             ra_info.power_ramp_step_high_priority,
             "Power ramping step applied for prioritized random access procedure [dB].")
      ->capture_default_str()
      ->enum_values({0, 2, 4, 6});
  add_option(app,
             "--scaling_factor_bi",
             ra_info.scaling_factor_bi,
             "Scaling factor for backoff indicator (BI) for the prioritized RA procedure.")
      ->capture_default_str()
      ->enum_values({0.0, 0.25, 0.5, 0.75});
  add_option(app, "--nsag_ids", ra_info.nsag_ids, "NSAGs associated with this prioritized RA configuration.");
}

static void configure_cli11_two_step_rach_args(CLI::App& app, du_high_unit_rach_config::two_step_info& two_step_params)
{
  add_option(app,
             "--cb_preambles_per_ssb_per_shared_ro",
             two_step_params.cb_preambles_per_ssb_per_shared_ro,
             "Number of CB preambles per SSB per shared RACH occasion for 2-step RA")
      ->capture_default_str()
      ->range(1, 60);
  add_option(app,
             "--msgA_rsrp_thres_dbm",
             two_step_params.msga_rsrp_thres_dbm,
             "RSRP threshold in dBm above which the UE selects 2-step RA over 4-step RA")
      ->capture_default_str()
      ->range(-156, -29);
  add_option(app,
             "--msgB_response_window_slots",
             two_step_params.msgb_response_window_slots,
             "MsgB response window length in slots")
      ->capture_default_str()
      ->enum_values({1, 2, 4, 8, 10, 20, 40, 80, 160, 320});
  add_option(app,
             "--td_offset",
             two_step_params.td_offset,
             "Time-domain offset in slots from the PRACH slot to the MsgA PUSCH slot")
      ->capture_default_str()
      ->range(1, 32);
  add_option(app,
             "--pusch_td_res_index",
             two_step_params.pusch_td_res_index,
             "Index into the PUSCH-TimeDomainAllocationResource table for MsgA PUSCH scheduling")
      ->capture_default_str();
  add_option(app, "--mcs", two_step_params.mcs, "MCS index for MsgA PUSCH transmission")
      ->capture_default_str()
      ->range(0, 28);
  add_option(
      app, "--nof_prbs_per_msgA_po", two_step_params.nof_prbs_per_msga_po, "Number of PRBs per MsgA PUSCH occasion")
      ->capture_default_str()
      ->range(1, 32);
  add_option(app,
             "--prb_start",
             two_step_params.prb_start,
             "Frequency offset in PRBs of the lowest MsgA PUSCH occasion from PRB 0")
      ->capture_default_str();
  add_option(app, "--po_fdm", two_step_params.po_fdm, "Number of MsgA PUSCH occasions FDMed in one time instance")
      ->capture_default_str()
      ->enum_values({1, 2, 4, 8});
}

static void configure_cli11_prach_args(CLI::App& app, du_high_unit_rach_config& prach_params)
{
  auto to_uint = [](std::chrono::milliseconds msec) -> unsigned { return msec.count(); };

  add_option(app,
             "--prach_config_index",
             prach_params.prach_config_index,
             "PRACH configuration index. If not set, the value is derived, so that the PRACH fits in an UL slot")
      ->capture_default_str()
      ->range(0, 255);
  add_option(
      app,
      "--prach_root_sequence_index",
      prach_params.prach_root_sequence_index,
      "PRACH root sequence index. NOTE: values: [0, 837] for PRACH format 0, 1, 2, 3. [0, 137] for other formats")
      ->capture_default_str()
      ->range(0, 837);
  add_option(app, "--zero_correlation_zone", prach_params.zero_correlation_zone, "Zero correlation zone index")
      ->capture_default_str()
      ->range(0, 15);
  add_option(app, "--fixed_msg3_mcs", prach_params.fixed_msg3_mcs, "Fixed message 3 MCS")
      ->capture_default_str()
      ->range(0, 28);
  add_option(
      app, "--max_msg3_harq_retx", prach_params.max_msg3_harq_retx, "Maximum number of message 3 HARQ retransmissions")
      ->capture_default_str()
      ->range(0, 4);
  add_option(app,
             "--msg3_dtx_sinr_threshold",
             prach_params.msg3_dtx_sinr_threshold,
             "SINR threshold in dB below which a CBRA message 3 CRC KO is considered DTX and its retransmissions are "
             "dropped")
      ->capture_default_str();
  add_option(app,
             "--backoff_indicator_snr_threshold",
             prach_params.backoff_indicator_snr_threshold,
             "SNR threshold in dB below which a detected PRACH preamble is excluded from the RAR and triggers a "
             "Backoff Indicator. Disabled if not set")
      ->capture_default_str();
  add_option(app,
             "--backoff_indicator_max_preambles",
             prach_params.backoff_indicator_max_preambles,
             "Maximum number of preambles accepted per PRACH occasion. Excess preambles (weakest by SNR first) are "
             "excluded from the RAR and trigger a Backoff Indicator")
      ->capture_default_str()
      ->range(1, 64);
  add_option(app,
             "--backoff_indicator_duration_ms",
             prach_params.backoff_indicator_duration_ms,
             "Backoff Indicator duration, in ms, signalled in the RAR when a Backoff Indicator is triggered")
      ->capture_default_str()
      ->check(CLI::IsMember(views::transform(ra_helper::get_backoff_indicator_values(), to_uint)));
  add_option(app,
             "--total_nof_ra_preambles",
             prach_params.total_nof_ra_preambles,
             "Number of different contention-based PRACH preambles per occasion. If less than 64 preambles are used, "
             "the remaining preambles can be used for contention-free PRACHs")
      ->capture_default_str()
      ->range(1, 64);
  add_option(app,
             "--cfra_enabled",
             prach_params.cfra_enabled,
             "Whether to enable Contention-free Random Access (CFRA). If enabled, the total_nof_ra_preambles must be "
             "lower than 64")
      ->capture_default_str();
  add_option(app,
             "--multiplex_uci_on_cf_rar_ul_grant",
             prach_params.multiplex_uci_on_cf_rar_ul_grant,
             "Whether to allow multiplexing pending UCI into Contention-free (CF) RAR UL grants, instead of "
             "restricting the CF RAR UL grants to slots where the UE has no PUCCH.")
      ->capture_default_str();
  add_option(app,
             "--prach_frequency_start",
             prach_params.prach_frequency_start,
             "Frequency offset of the lowest PRACH transmission occasion, in PRBs. When setting it, ensure the PRACH "
             "occasions do not overlap with the PUCCH resources")
      ->capture_default_str()
      ->range(0, 274);
  add_option(app,
             "--preamble_rx_target_pw",
             prach_params.preamble_rx_target_pw,
             "Target power level at the network receiver side, in dBm. Valid values must be multiple of 2 and within "
             "the [-202, -60] interval.")
      ->capture_default_str()
      ->range(-202, -60)
      ->multiple_of(2);
  add_option(app,
             "--preamble_trans_max",
             prach_params.preamble_trans_max,
             "Max number of RA preamble transmissions performed before declaring a failure")
      ->default_function([value = prach_params.preamble_trans_max]() { return std::to_string(value); })
      ->capture_default_str()
      ->enum_values({3, 4, 5, 6, 7, 8, 10, 20, 50, 100, 200});
  add_option(app, "--power_ramping_step_db", prach_params.power_ramping_step_db, "Power ramping steps for PRACH")
      ->default_function([value = prach_params.power_ramping_step_db]() { return std::to_string(value); })
      ->capture_default_str()
      ->enum_values({0, 2, 4, 6});
  add_option(app, "--ports", prach_params.ports, "List of antenna ports")
      ->default_function(get_vector_default_function(span<const uint8_t>(prach_params.ports)))
      ->capture_default_str();
  add_option_function<std::string>(
      app,
      "--nof_ssb_per_ro",
      [&prach_params](const std::string& value) {
        if (value == "1") {
          prach_params.nof_ssb_per_ro = ssb_per_rach_occasions::one;
        } else if (value == "1/2") {
          prach_params.nof_ssb_per_ro = ssb_per_rach_occasions::one_half;
        } else if (value == "1/4") {
          prach_params.nof_ssb_per_ro = ssb_per_rach_occasions::one_forth;
        } else if (value == "1/8") {
          prach_params.nof_ssb_per_ro = ssb_per_rach_occasions::one_eighth;
        }
      },
      "Number of SSBs per RACH occasion")
      ->enum_values({"1/8", "1/4", "1/2", "1"});
  add_option(app,
             "--nof_cb_preambles_per_ssb",
             prach_params.nof_cb_preambles_per_ssb,
             "Number of Contention Based preambles per SSB")
      ->default_function([&value = prach_params.nof_cb_preambles_per_ssb]() { return std::to_string(value); })
      ->range(1, 64);
  add_option(app, "--ra_resp_window", prach_params.ra_resp_window, "RA-Response window length in number of slots.")
      ->capture_default_str()
      ->enum_values({1, 2, 4, 8, 10, 20, 40, 80});
  add_option(app,
             "--nof_prach_guardbands_rbs",
             prach_params.nof_prach_guardbands_rbs,
             "Number of RBs that are used as guardband on each side of the PRACH RBs interval.")
      ->capture_default_str()
      ->range(1U, 10U);
  add_option_object_list<du_high_unit_rach_config::ra_prioritization_slice_info>(
      app,
      "--slice_based_ra_prioritization",
      prach_params.ra_prio_slice_info_list,
      configure_cli11_ra_prioritization_info,
      "List of configurations for slice-based RA prioritization");
  auto      two_step_rach_cfg = std::make_shared<du_high_unit_rach_config::two_step_info>();
  CLI::App* two_step_subcmd =
      add_subcommand(app, "two_step", "Two-step RACH (MsgA/MsgB) configuration")->configurable();
  configure_cli11_two_step_rach_args(*two_step_subcmd, *two_step_rach_cfg);
  two_step_subcmd->parse_complete_callback([&prach_params, two_step_subcmd, cfg = std::move(two_step_rach_cfg)]() {
    if (two_step_subcmd->count() != 0) {
      prach_params.two_step.emplace(*cfg);
    }
  });
}

static void configure_cli11_sib2_config_args(CLI::App& app, du_high_unit_sib_config::sib2_config& sib2_cfg)
{
  add_option(app, "--q_hyst", sib2_cfg.q_hyst, "Hysteresis value for ranking criteria.")
      ->capture_default_str()
      ->enum_values({0, 1, 2, 3, 4, 5, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24});
  add_option(
      app,
      "--thresh_serving_low_p",
      sib2_cfg.thresh_serving_low_p,
      "Rx level threshold used by the UE on the serving cell when reselecting towards a lower priority RAT/frequency.")
      ->capture_default_str()
      ->range(0, 31);
  add_option(app,
             "--cell_reselection_priority",
             sib2_cfg.cell_reselection_priority,
             "Integer part of the cell reselection priority for the frequency of this cell")
      ->capture_default_str()
      ->range(0, 7);
  add_option(app, "--q_rx_lev_min", sib2_cfg.q_rx_lev_min, "Minimum required Rx level in the cell in dBm")
      ->capture_default_str()
      ->range(-140, -44)
      ->multiple_of(2);
  add_option(
      app, "--s_intra_search_p", sib2_cfg.s_intra_search_p, "Rx level threshold for intra frequency measurements in dB")
      ->capture_default_str()
      ->range(0, 62)
      ->multiple_of(2);
  add_option(app, "--t_reselection_nr", sib2_cfg.t_reselection_nr, "Cell reselection timer value in seconds")
      ->capture_default_str()
      ->range(0, 7);
}

static void configure_cli11_intra_freq_neigh_cell_info_args(
    CLI::App&                                                           app,
    du_high_unit_sib_config::sib3_config::intra_freq_neigh_cell_config& neigh_info)
{
  add_option(app, "--pci", neigh_info.pci, "PCI of the neighbour cell")->capture_default_str()->range(0, 1007);
  add_option(app, "--q_offset_cell", neigh_info.q_offset_cell, "Cell-specific offset of the neighbour cell, in dB")
      ->capture_default_str()
      ->enum_values({-24, -22, -20, -18, -16, -14, -12, -10, -8, -6, -5, -4, -3, -2, -1, 0,
                     1,   2,   3,   4,   5,   6,   8,   10,  12, 14, 16, 18, 20, 22, 24});
}

static void configure_cli11_pci_range_args(CLI::App& app, pci_range_config& range)
{
  add_option(app, "--start", range.start, "Range start")->required()->range(0, 1007);
  add_option(app, "--size", range.size, "Range size")
      ->required()
      ->enum_values({1, 4, 8, 12, 16, 24, 32, 48, 64, 84, 96, 128, 168, 252, 504, 1008});
}

static void configure_cli11_sib3_config_args(CLI::App& app, du_high_unit_sib_config::sib3_config& sib3_cfg)
{
  // Intra frequency neighbor cell list.
  add_option_object_list<du_high_unit_sib_config::sib3_config::intra_freq_neigh_cell_config>(
      app,
      "--intra_freq_neigh_cell_list",
      sib3_cfg.intra_freq_neigh_cell_list,
      configure_cli11_intra_freq_neigh_cell_info_args,
      "Intra frequency neighbor cell list");

  // Intra frequency excluded cell list.
  add_option_object_list<pci_range_config>(app,
                                           "--intra_freq_excluded_cell_list",
                                           sib3_cfg.intra_freq_excluded_cell_list,
                                           configure_cli11_pci_range_args,
                                           "Intra frequency excluded cell list");
}

static void configure_cli11_inter_freq_carrier_freq_info_args(
    CLI::App&                                                             app,
    du_high_unit_sib_config::sib4_config::inter_freq_carrier_freq_config& config)
{
  add_option(app, "--arfcn", config.arfcn, "ARFCN");
  add_option_enum<subcarrier_spacing>(
      app,
      "--ssb_scs",
      config.ssb_scs,
      {15, 30, 60, 120, 240},
      [](int value) { return to_subcarrier_spacing(std::to_string(value)); },
      "SSB subcarrier spacing")
      ->capture_default_str();
  add_option(app, "--derive_ssb_index_from_cell", config.derive_ssb_index_from_cell, "Derive SSB index from cell")
      ->capture_default_str();
  add_option(app, "--q_rx_lev_min", config.q_rx_lev_min, "Minimum required Rx level in the cell in dBm")
      ->capture_default_str()
      ->range(-140, -44)
      ->multiple_of(2);
  add_option(app,
             "--thresh_x_high_p",
             config.thresh_x_high_p,
             "Rx level threshold in dB used when reselecting to a higher priority RAT/frequency in dB")
      ->capture_default_str()
      ->range(0, 62)
      ->multiple_of(2);
  add_option(app,
             "--thresh_x_low_p",
             config.thresh_x_low_p,
             "Rx level threshold in dB used when reselecting to a lower priority RAT/frequency in dB")
      ->capture_default_str()
      ->range(0, 62)
      ->multiple_of(2);
  add_option(app,
             "--q_offset_freq",
             config.q_offset_freq,
             "Frequency specific offset in dB for equal priority NR frequencies.")
      ->capture_default_str()
      ->enum_values({-24, -22, -20, -18, -16, -14, -12, -10, -8, -6, -5, -4, -3, -2, -1, 0,
                     1,   2,   3,   4,   5,   6,   8,   10,  12, 14, 16, 18, 20, 22, 24});
}

static void configure_cli11_sib4_config_args(CLI::App& app, du_high_unit_sib_config::sib4_config& sib4_cfg)
{
  // Inter frequency carrier frequency list.
  add_option_object_list<du_high_unit_sib_config::sib4_config::inter_freq_carrier_freq_config>(
      app,
      "--inter_freq_carrier_freq_list",
      sib4_cfg.inter_freq_carrier_freq_list,
      configure_cli11_inter_freq_carrier_freq_info_args,
      "Inter frequency carrier frequency list");
}

static void
configure_cli11_carrier_freq_eutra_args(CLI::App&                                                        app,
                                        du_high_unit_sib_config::sib5_config::carrier_freq_eutra_config& config)
{
  add_option(app, "--earfcn", config.earfcn, "EARFCN");
  add_option(app, "--allowed_meas_bandwidth", config.allowed_meas_bandwidth, "Allowed measurement bandwidth")
      ->capture_default_str()
      ->enum_values({6, 15, 25, 50, 75, 100});
  add_option(
      app, "--presence_antenna_port1", config.presence_antenna_port1, "Whether all neighbor cells use Antenna Port 1")
      ->capture_default_str();
  add_option(app,
             "--cell_reselection_priority",
             config.cell_reselection_priority,
             "Integer part of the cell reselection priority for the frequency of this cell")
      ->capture_default_str()
      ->range(0, 7);
  add_option(app,
             "--thresh_x_high",
             config.thresh_x_high,
             "Rx level threshold in dB used when reselecting to a higher priority RAT/frequency in dB")
      ->capture_default_str()
      ->range(0, 62)
      ->multiple_of(2);
  add_option(app,
             "--thresh_x_low",
             config.thresh_x_low,
             "Rx level threshold in dB used when reselecting to a lower priority RAT/frequency in dB")
      ->capture_default_str()
      ->range(0, 62)
      ->multiple_of(2);
  add_option(app, "--q_rx_lev_min", config.q_rx_lev_min, "Minimum required Rx level in the cell in dBm")
      ->capture_default_str()
      ->range(-140, -44)
      ->multiple_of(2);
  add_option(app, "--q_qual_min", config.q_qual_min, "Minimum required quality level in the cell in dB")
      ->capture_default_str()
      ->range(-34, -3);
  add_option(app,
             "--p_max_eutra",
             config.p_max_eutra,
             "Maximum allowed transmission power in dBm on the (uplink) carrier frequency.")
      ->capture_default_str()
      ->range(-30, 33);
}

static void configure_cli11_sib5_config_args(CLI::App& app, du_high_unit_sib_config::sib5_config& sib5_cfg)
{
  add_option(app, "--t_reselection_eutra", sib5_cfg.t_reselection_eutra, "Cell reselection timer value in seconds")
      ->capture_default_str()
      ->range(0, 7);

  // EUTRA carrier frequency list.
  add_option_object_list<du_high_unit_sib_config::sib5_config::carrier_freq_eutra_config>(
      app,
      "--carrier_freq_list_eutra",
      sib5_cfg.carrier_freq_list_eutra,
      configure_cli11_carrier_freq_eutra_args,
      "EUTRA carrier frequency list");
}

static void configure_cli11_sib16_slice_info_args(CLI::App&                                                 app,
                                                  du_high_unit_sib_config::sib16_config::slice_info_config& slice)
{
  add_option(app, "--nsag_id", slice.nsag_id, "NSAG ID")->capture_default_str()->range(0, 255);
  add_option(app,
             "--allowed",
             slice.allowed,
             "Whether the list of cells in this slice info is allowed (true) or excluded (false)")
      ->capture_default_str();
  add_option(
      app, "--reselection_priority", slice.reselection_priority, "Priority associated with this cell reselection slice")
      ->capture_default_str()
      ->check([](const std::string& value) -> std::string {
        const auto v = parse_float(value);

        if (!v.has_value()) {
          return v.error();
        }

        if (*v < 0.0F || *v > 7.8F) {
          return "Must be within [0, 7.8]";
        }
        float scaled  = *v * 10.0F;
        float rounded = std::round(scaled);
        if (std::fabs(scaled - rounded) > 1e-3F || (static_cast<int>(rounded) % 2 != 0)) {
          return "Must be in steps of 0.2 within [0, 7.8]";
        }
        return "";
      });

  // Slice cell list entries.
  add_option_object_list<pci_range_config>(
      app, "--cells_allowed", slice.cells, configure_cli11_pci_range_args, "Slice cell list entries");
}

static void configure_cli11_sib16_freq_prio_slicing_args(
    CLI::App&                                                            app,
    du_high_unit_sib_config::sib16_config::freq_priority_slicing_config& freq_cfg)
{
  add_option(app,
             "--dl_implicit_carrier_freq",
             freq_cfg.dl_implicit_carrier_freq,
             "DL implicit carrier frequency index for this slicing entry")
      ->capture_default_str()
      ->range(0, 8);

  // Slice info list.
  add_option_object_list<du_high_unit_sib_config::sib16_config::slice_info_config>(
      app,
      "--slice_info_list",
      freq_cfg.slice_info_list,
      configure_cli11_sib16_slice_info_args,
      "Slice info list entries");
}

static void configure_cli11_sib16_config_args(CLI::App& app, du_high_unit_sib_config::sib16_config& sib16_cfg)
{
  add_option_object_list<du_high_unit_sib_config::sib16_config::freq_priority_slicing_config>(
      app,
      "--freq_prio_list_slicing",
      sib16_cfg.freq_prio_list_slicing,
      configure_cli11_sib16_freq_prio_slicing_args,
      "Frequency priority slicing list entries");
}

static void configure_cli11_etws_test_args(CLI::App& app, du_high_unit_sib_config::etws_config::test_config& params)
{
  add_option(app, "--message_id", params.message_id, "ETWS message ID.")->capture_default_str()->range(0, 0xffff);

  add_option(app, "--serial_num", params.serial_num, "ETWS message serial number.")
      ->capture_default_str()
      ->range(0, 0xffff);

  add_option(app, "--warning_type", params.warning_type, "ETWS warning type.")->capture_default_str()->range(0, 0xffff);

  add_option(app, "--data_coding_scheme", params.data_coding_scheme, "ETWS message CBS coding scheme.")
      ->capture_default_str()
      ->range(0, 0xff);

  add_option(app,
             "--warning_message",
             params.warning_message,
             "ETWS warning message. Max. Length and character support depends on the chosen coding scheme.")
      ->capture_default_str();
}

static void configure_cli11_etws_args(CLI::App& app, du_high_unit_sib_config::etws_config& sib_params)
{
  add_option(app,
             "--si_period",
             sib_params.si_period_rf,
             "Scheduling period, in radio frames, of the SI messages carrying SIB6 and SIB7")
      ->capture_default_str()
      ->enum_values({8, 16, 32, 64, 128, 256, 512});

  CLI::App* test_subcmd =
      add_subcommand(app, "test", "Fixed ETWS content that the cell broadcasts from its start, for testing purposes");
  auto test_cfg = std::make_shared<du_high_unit_sib_config::etws_config::test_config>();
  configure_cli11_etws_test_args(*test_subcmd, *test_cfg);
  test_subcmd->parse_complete_callback([&app, &sib_params, test_cfg]() {
    CLI::App* sub_cmd = app.get_subcommand("test");
    if (sub_cmd->count() != 0) {
      sib_params.test.emplace(*test_cfg);
    } else {
      sub_cmd->disabled();
    }
  });
}

static void configure_cli11_cmas_test_args(CLI::App& app, du_high_unit_sib_config::cmas_config::test_config& params)
{
  add_option(app, "--message_id", params.message_id, "CMAS message ID.")->capture_default_str()->range(0, 0xffff);

  add_option(app, "--serial_num", params.serial_num, "CMAS message serial number.")
      ->capture_default_str()
      ->range(0, 0xffff);

  add_option(app, "--data_coding_scheme", params.data_coding_scheme, "CMAS message CBS coding scheme.")
      ->capture_default_str()
      ->range(0, 0xff);

  add_option(app,
             "--warning_message",
             params.warning_message,
             "CMAS warning message. Max. Length and character support depends on the chosen coding scheme.")
      ->capture_default_str();
}

static void configure_cli11_cmas_args(CLI::App& app, du_high_unit_sib_config::cmas_config& sib_params)
{
  add_option(app,
             "--si_period",
             sib_params.si_period_rf,
             "Scheduling period, in radio frames, of the SI message carrying SIB8")
      ->capture_default_str()
      ->enum_values({8, 16, 32, 64, 128, 256, 512});

  CLI::App* test_subcmd =
      add_subcommand(app, "test", "Fixed CMAS content that the cell broadcasts from its start, for testing purposes");
  auto test_cfg = std::make_shared<du_high_unit_sib_config::cmas_config::test_config>();
  configure_cli11_cmas_test_args(*test_subcmd, *test_cfg);
  test_subcmd->parse_complete_callback([&app, &sib_params, test_cfg]() {
    CLI::App* sub_cmd = app.get_subcommand("test");
    if (sub_cmd->count() != 0) {
      sib_params.test.emplace(*test_cfg);
    } else {
      sub_cmd->disabled();
    }
  });
}

static void configure_cli11_sib_args(CLI::App& app, du_high_unit_sib_config& sib_params)
{
  add_option(app,
             "--si_window_length",
             sib_params.si_window_len_slots,
             "The length of the SI scheduling window, in slots. It must be always shorter or equal to the period of "
             "the SI message.")
      ->capture_default_str()
      ->enum_values({5, 10, 20, 40, 80, 160, 320, 640, 1280});

  // SI message scheduling parameters.
  add_option_object_list<du_high_unit_sib_config::si_sched_info_config>(
      app,
      "--si_sched_info",
      sib_params.si_sched_info,
      configure_cli11_si_sched_info,
      "Configures the scheduling for each of the SI-messages broadcast by the gNB");

  CLI::App* sib2_subcmd = add_subcommand(app, "sib2", "SIB2 parameters");
  auto      sib2_cfg    = std::make_shared<du_high_unit_sib_config::sib2_config>();
  configure_cli11_sib2_config_args(*sib2_subcmd, *sib2_cfg);
  sib2_subcmd->parse_complete_callback([&app, &sib_params, sib2_cfg]() {
    CLI::App* sub_cmd = app.get_subcommand("sib2");
    if (sub_cmd->count() != 0) {
      sib_params.sib2_cfg.emplace(*sib2_cfg);
    } else {
      sub_cmd->disabled();
    }
  });

  CLI::App* sib3_subcmd = add_subcommand(app, "sib3", "SIB3 parameters");
  auto      sib3_cfg    = std::make_shared<du_high_unit_sib_config::sib3_config>();
  configure_cli11_sib3_config_args(*sib3_subcmd, *sib3_cfg);
  sib3_subcmd->parse_complete_callback([&app, &sib_params, sib3_cfg]() {
    CLI::App* sub_cmd = app.get_subcommand("sib3");
    if (sub_cmd->count() != 0) {
      sib_params.sib3_cfg.emplace(*sib3_cfg);
    } else {
      sub_cmd->disabled();
    }
  });

  CLI::App* sib4_subcmd = add_subcommand(app, "sib4", "SIB4 parameters");
  auto      sib4_cfg    = std::make_shared<du_high_unit_sib_config::sib4_config>();
  configure_cli11_sib4_config_args(*sib4_subcmd, *sib4_cfg);
  sib4_subcmd->parse_complete_callback([&app, &sib_params, sib4_cfg]() {
    CLI::App* sub_cmd = app.get_subcommand("sib4");
    if (sub_cmd->count() != 0) {
      sib_params.sib4_cfg.emplace(*sib4_cfg);
    } else {
      sub_cmd->disabled();
    }
  });

  CLI::App* sib5_subcmd = add_subcommand(app, "sib5", "SIB5 parameters");
  auto      sib5_cfg    = std::make_shared<du_high_unit_sib_config::sib5_config>();
  configure_cli11_sib5_config_args(*sib5_subcmd, *sib5_cfg);
  sib5_subcmd->parse_complete_callback([&app, &sib_params, sib5_cfg]() {
    CLI::App* sub_cmd = app.get_subcommand("sib5");
    if (sub_cmd->count() != 0) {
      sib_params.sib5_cfg.emplace(*sib5_cfg);
    } else {
      sub_cmd->disabled();
    }
  });

  CLI::App* sib16_subcmd = add_subcommand(app, "sib16", "SIB16 parameters");
  auto      sib16_cfg    = std::make_shared<du_high_unit_sib_config::sib16_config>();
  configure_cli11_sib16_config_args(*sib16_subcmd, *sib16_cfg);
  sib16_subcmd->parse_complete_callback([&app, &sib_params, sib16_cfg]() {
    CLI::App* sub_cmd = app.get_subcommand("sib16");
    if (sub_cmd->count() != 0) {
      sib_params.sib16_cfg.emplace(*sib16_cfg);
    } else {
      sub_cmd->disabled();
    }
  });

  CLI::App* etws_subcmd = add_subcommand(
      app, "etws", "Earthquake and Tsunami Warning System (ETWS) parameters, broadcast over SIB6 and SIB7");
  auto etws_cfg = std::make_shared<du_high_unit_sib_config::etws_config>();
  configure_cli11_etws_args(*etws_subcmd, *etws_cfg);
  etws_subcmd->parse_complete_callback([&app, &sib_params, etws_cfg]() {
    CLI::App* sub_cmd = app.get_subcommand("etws");
    if (sub_cmd->count() != 0) {
      sib_params.etws_cfg.emplace(*etws_cfg);
    } else {
      sub_cmd->disabled();
    }
  });

  CLI::App* cmas_subcmd =
      add_subcommand(app, "cmas", "Commercial Mobile Alert Service (CMAS) parameters, broadcast over SIB8");
  auto cmas_cfg = std::make_shared<du_high_unit_sib_config::cmas_config>();
  configure_cli11_cmas_args(*cmas_subcmd, *cmas_cfg);
  cmas_subcmd->parse_complete_callback([&app, &sib_params, cmas_cfg]() {
    CLI::App* sub_cmd = app.get_subcommand("cmas");
    if (sub_cmd->count() != 0) {
      sib_params.cmas_cfg.emplace(*cmas_cfg);
    } else {
      sub_cmd->disabled();
    }
  });

  add_option(app,
             "--t300",
             sib_params.ue_timers_and_constants.t300,
             "RRC Connection Establishment timer in ms. The timer starts upon transmission of RRCSetupRequest.")
      ->capture_default_str()
      ->enum_values({100, 200, 300, 400, 600, 1000, 1500, 2000});
  add_option(app,
             "--t301",
             sib_params.ue_timers_and_constants.t301,
             "RRC Connection Re-establishment timer in ms. The timer starts upon transmission of "
             "RRCReestablishmentRequest.")
      ->capture_default_str()
      ->enum_values({100, 200, 300, 400, 600, 1000, 1500, 2000});
  add_option(app,
             "--t310",
             sib_params.ue_timers_and_constants.t310,
             "Out-of-sync timer in ms. The timer starts upon detecting physical layer problems for the SpCell i.e. "
             "upon receiving N310 consecutive out-of-sync indications from lower layers.")
      ->capture_default_str()
      ->enum_values({0, 50, 100, 200, 500, 1000, 2000});
  add_option(app,
             "--n310",
             sib_params.ue_timers_and_constants.n310,
             "Out-of-sync counter. The counter is increased upon reception of \"out-of-sync\" from lower layer "
             "while the timer T310 is stopped. Starts the timer T310, when configured value is reached.")
      ->capture_default_str()
      ->enum_values({1, 2, 3, 4, 6, 8, 10, 20});
  add_option(app,
             "--t311",
             sib_params.ue_timers_and_constants.t311,
             "RRC Connection Re-establishment procedure timer in ms. The timer starts upon initiating the RRC "
             "connection re-establishment procedure.")
      ->capture_default_str()
      ->enum_values({1000, 3000, 5000, 10000, 15000, 20000, 30000});
  add_option(app,
             "--n311",
             sib_params.ue_timers_and_constants.n311,
             "In-sync counter. The counter is increased upon reception of the \"in-sync\" from lower layer while "
             "the timer T310 is running. Stops the timer T310, when configured value is reached.")
      ->capture_default_str()
      ->enum_values({1, 2, 3, 4, 5, 6, 8, 10});
  add_option(app,
             "--t319",
             sib_params.ue_timers_and_constants.t319,
             "RRC Connection Resume timer in ms. The timer starts upon transmission of RRCResumeRequest "
             "or RRCResumeRequest1.")
      ->capture_default_str()
      ->enum_values({100, 200, 300, 400, 600, 1000, 1500, 2000});
  add_option(app,
             "--t304",
             sib_params.ue_timers_and_constants.t304,
             "Reconfiguration with sync timer in ms. The timer starts upon reception of an RRCReconfiguration "
             "message including the reconfigurationWithSync (e.g. handover).")
      ->capture_default_str()
      ->enum_values({50, 100, 150, 200, 500, 1000, 2000, 10000});
}

static void configure_cli11_slicing_scheduling_args(CLI::App&                             app,
                                                    du_high_unit_cell_slice_sched_config& slice_sched_params)
{
  add_option(app,
             "--min_prb_policy_ratio",
             slice_sched_params.min_prb_policy_ratio,
             "Minimum percentage of PRBs to be allocated to the slice")
      ->capture_default_str()
      ->range(0U, 100U);
  add_option(app,
             "--max_prb_policy_ratio",
             slice_sched_params.max_prb_policy_ratio,
             "Maximum percentage of PRBs to be allocated to the slice")
      ->capture_default_str()
      ->range(1U, 100U);
  add_option(app,
             "--ded_prb_policy_ratio",
             slice_sched_params.ded_prb_policy_ratio,
             "Dedicated percentage of PRBs to be allocated to the slice")
      ->capture_default_str()
      ->range(1U, 100U);
  add_option(app, "--priority", slice_sched_params.priority, "Slice priority")->capture_default_str()->range(0U, 254U);

  // Scheduler policy configuration.
  CLI::App* policy_cfg_cmd =
      add_subcommand(
          app,
          "policy",
          "Scheduler policy configuration for the slice. If not specified, the policy configured for the cell is used")
          ->configurable();
  configure_cli11_scheduler_policy_args(*policy_cfg_cmd, slice_sched_params.slice_policy_cfg);
}

static void configure_cli11_slicing_args(CLI::App& app, du_high_unit_cell_slice_config& slice_params)
{
  add_option(app, "--sst", slice_params.sst, "Slice Service Type")->capture_default_str()->range(0, 255);
  add_option(app, "--sd", slice_params.sd, "Service Differentiator")->capture_default_str()->range(0, 0xffffff);

  // Scheduling configuration.
  CLI::App* sched_cfg_subcmd = add_subcommand(app, "sched_cfg", "Slice scheduling configuration")->configurable();
  configure_cli11_slicing_scheduling_args(*sched_cfg_subcmd, slice_params.sched_cfg);
}

static void configure_cli11_rlm_args(CLI::App& app, du_high_unit_rlm_config& rlm_params)
{
  auto map_rlm_resource_type = [](rlm_resource_type& res_type) {
    return [&res_type](const std::string& value) {
      if (value == "default_type") {
        res_type = rlm_resource_type::default_type;
      } else if (value == "ssb") {
        res_type = rlm_resource_type::ssb;
      } else if (value == "csi_rs") {
        res_type = rlm_resource_type::csi_rs;
      } else if (value == "ssb_and_csi_rs") {
        res_type = rlm_resource_type::ssb_and_csi_rs;
      }
    };
  };

  add_option_function<std::string>(app,
                                   "--rlm_resource_type",
                                   map_rlm_resource_type(rlm_params.resource_type),
                                   "Radio Link Monitoring resource detection type {default_type, ssb, csi_rs, "
                                   "ssb_and_csi_rs}. Default: default_type")
      ->check(CLI::IsMember({"default_type", "ssb", "csi_rs", "ssb_and_csi_rs"}, CLI::ignore_case));
}

static void configure_cli11_geo_coordinates_normal_args(CLI::App&                                        app,
                                                        du_high_unit_cell_geo_coordinates_normal_config& cfg)
{
  add_option(app, "--latitude", cfg.latitude, "Latitude of the antenna position [degree]")
      ->capture_default_str()
      ->range(-90.0, 90.0);
  add_option(app, "--longitude", cfg.longitude, "Longitude of the antenna position [degree]")
      ->capture_default_str()
      ->range(-180.0, 180.0);
  add_option(app, "--altitude", cfg.altitude, "Altitude of the antenna position [m]")->capture_default_str();
  add_option(app,
             "--uncertainty_semi_major",
             cfg.uncertainty_semi_major,
             "Uncertainty semi-major axis, as an uncertainty code")
      ->capture_default_str()
      ->range(0, 127);
  add_option(app,
             "--uncertainty_semi_minor",
             cfg.uncertainty_semi_minor,
             "Uncertainty semi-minor axis, as an uncertainty code")
      ->capture_default_str()
      ->range(0, 127);
  add_option(app,
             "--orientation_of_major_axis",
             cfg.orientation_of_major_axis,
             "Orientation of the major axis of the uncertainty ellipse [degree]")
      ->capture_default_str()
      ->range(0, 179);
  add_option(app, "--uncertainty_altitude", cfg.uncertainty_altitude, "Uncertainty altitude, as an uncertainty code")
      ->capture_default_str()
      ->range(0, 127);
  add_option(app, "--confidence", cfg.confidence, "Confidence [%]")->capture_default_str()->range(0, 100);
}

static void configure_cli11_geo_coordinates_ha_args(CLI::App& app, du_high_unit_cell_geo_coordinates_ha_config& cfg)
{
  add_option(app, "--latitude", cfg.latitude, "Latitude of the antenna position [degree]")
      ->capture_default_str()
      ->range(-90.0, 90.0);
  add_option(app, "--longitude", cfg.longitude, "Longitude of the antenna position [degree]")
      ->capture_default_str()
      ->range(-180.0, 180.0);
  add_option(app, "--altitude", cfg.altitude, "Altitude of the antenna position [m]")
      ->capture_default_str()
      ->range(-500.0, 10000.0);
  add_option(app,
             "--uncertainty_semi_major",
             cfg.uncertainty_semi_major,
             "Uncertainty semi-major axis, as an uncertainty code")
      ->capture_default_str()
      ->range(0, 255);
  add_option(app,
             "--uncertainty_semi_minor",
             cfg.uncertainty_semi_minor,
             "Uncertainty semi-minor axis, as an uncertainty code")
      ->capture_default_str()
      ->range(0, 255);
  add_option(app,
             "--orientation_of_major_axis",
             cfg.orientation_of_major_axis,
             "Orientation of the major axis of the uncertainty ellipse [degree]")
      ->capture_default_str()
      ->range(0, 179);
  add_option(app, "--horizontal_confidence", cfg.horizontal_confidence, "Horizontal confidence [%]")
      ->capture_default_str()
      ->range(0, 100);
  add_option(app, "--uncertainty_altitude", cfg.uncertainty_altitude, "Uncertainty altitude, as an uncertainty code")
      ->capture_default_str()
      ->range(0, 255);
  add_option(app, "--vertical_confidence", cfg.vertical_confidence, "Vertical confidence [%]")
      ->capture_default_str()
      ->range(0, 100);
}

static void configure_cli11_geo_coordinates_args(CLI::App&                                                app,
                                                 std::optional<du_high_unit_cell_geo_coordinates_config>& geo_cfg)
{
  // This function is called once per cell, and CLI11 needs the parsed config objects to outlive the call (until
  // parsing actually happens). A plain local would dangle by then, and a single static instance would be shared
  // and leak values across cells. Instead, heap-allocate a fresh instance per cell and capture it by value (as a
  // shared_ptr) in the parse_complete_callback below, tying its lifetime to the callback's own (owned by "app"),
  // with no extra pool/container needed.
  auto      normal_cfg    = std::make_shared<du_high_unit_cell_geo_coordinates_normal_config>();
  CLI::App* normal_subcmd = add_subcommand(app, "normal", "Normal-accuracy TRP position");
  configure_cli11_geo_coordinates_normal_args(*normal_subcmd, *normal_cfg);

  auto      ha_cfg = std::make_shared<du_high_unit_cell_geo_coordinates_ha_config>();
  CLI::App* ha_subcmd =
      add_subcommand(app, "high_accuracy", "High-accuracy TRP position, TS 38.473, Section 9.3.1.190");
  configure_cli11_geo_coordinates_ha_args(*ha_subcmd, *ha_cfg);

  // Collapse the two mutually exclusive branches into the variant, failing fast if the user picked zero or both.
  app.parse_complete_callback([&app, &geo_cfg, normal_cfg, ha_cfg]() {
    if (app.count() == 0) {
      // "geo_coordinates" itself was not exercised in this parse.
      return;
    }

    const bool normal_set = app.get_subcommand("normal")->count() != 0;
    const bool ha_set     = app.get_subcommand("high_accuracy")->count() != 0;

    if (normal_set and ha_set) {
      report_error("geo_coordinates: normal and high_accuracy are mutually exclusive.\n");
    }
    if (not normal_set and not ha_set) {
      report_error("geo_coordinates: either normal or high_accuracy must be set.\n");
    }

    geo_cfg = normal_set ? du_high_unit_cell_geo_coordinates_config{*normal_cfg}
                         : du_high_unit_cell_geo_coordinates_config{*ha_cfg};
  });
}

static void
configure_cli11_antenna_orientation_args(CLI::App&                                                    app,
                                         std::optional<du_high_unit_cell_antenna_orientation_config>& orientation_cfg)
{
  // The angles of the LCS to GCS Translation have the range [0, 360) degrees, as per TS 38.473, Section 9.3.1.241.
  const CLI::Validator angle_validator(
      [](const std::string& str) -> std::string {
        double value = 0.0;
        if (not CLI::detail::lexical_cast(str, value) or value < 0.0 or value >= 360.0) {
          return "Value " + str + " not in range [0, 360)";
        }
        return "";
      },
      "[0, 360)");

  // CLI11 parses the values after this function returns. The callback owns the parsed values, one instance per cell.
  auto cfg = std::make_shared<du_high_unit_cell_antenna_orientation_config>();
  add_option(app,
             "--bearing",
             cfg->bearing,
             "Bearing of the array normal, counter-clockwise from geographic North [degree]. For example, an array "
             "that faces East has a bearing of 270")
      ->capture_default_str()
      ->check(angle_validator);
  add_option(app,
             "--downtilt",
             cfg->downtilt,
             "Downtilt of the array normal [degree]. Values below 90 point the normal below the horizon. For example, "
             "an uptilt of 5 degrees is a downtilt of 355")
      ->capture_default_str()
      ->check(angle_validator);
  add_option(app,
             "--slant",
             cfg->slant,
             "Slant of the array around the array normal [degree]. Change the slant by 180 degrees if the reported "
             "angles are mirrored")
      ->capture_default_str()
      ->check(angle_validator);
  add_option(app,
             "--report_zenith_aoa",
             cfg->report_zenith_aoa,
             "Report the TRP angle of arrival of a linear array as the angle to the array axis (Z-AoA). Only an LMF "
             "with Rel-17 support accepts it")
      ->capture_default_str();

  app.parse_complete_callback([&app, &orientation_cfg, cfg]() {
    if (app.count() != 0) {
      orientation_cfg = *cfg;
    }
  });
}

static void configure_cli11_redcap_args(CLI::App& app, du_high_unit_redcap_config& config)
{
  add_option(app, "--enabled", config.enabled, "Enable RedCap broadcast on FR1 cells up to 20 MHz")
      ->capture_default_str();
  add_option(app,
             "--intra_freq_reselection",
             config.intra_freq_reselection,
             "Allow RedCap intra-frequency cell reselection when this cell is barred")
      ->capture_default_str();
  add_option(app, "--cell_barred", config.cell_barred, "Bar this cell for RedCap UEs with one or two Rx branches")
      ->capture_default_str();
}

static void configure_cli11_common_cell_args(CLI::App& app, du_high_unit_base_cell_config& cell_params)
{
  add_option(app, "--pci", cell_params.pci, "Physical Cell ID")->capture_default_str()->range(0, 1007);
  add_option(app,
             "--sector_id",
             cell_params.sector_id,
             "Sector ID (4-14 bits). This value is concatenated with the gNB Id to form the NR Cell Identity "
             "(NCI). If not specified, a unique value for the DU is automatically derived")
      ->capture_default_str()
      ->range(0U, (1U << 14) - 1U);
  add_option(app, "--dl_arfcn", cell_params.dl_f_ref_arfcn, "Downlink ARFCN")->capture_default_str();
  add_auto_enum_option(app, "--band", cell_params.band, "NR band. If not set, it is derived from the DL ARFCN");
  add_option_enum<subcarrier_spacing>(
      app,
      "--common_scs",
      cell_params.common_scs,
      {15, 30, 60, 120, 240},
      [](int value) { return to_subcarrier_spacing(std::to_string(value)); },
      "Cell common subcarrier spacing in kHz")
      ->capture_default_str();
  add_option_enum<bs_channel_bandwidth>(
      app,
      "--channel_bandwidth_MHz",
      cell_params.channel_bw_mhz,
      {5, 10, 15, 20, 25, 30, 40, 50, 60, 70, 80, 90, 100, 200, 400},
      [](int value) { return static_cast<bs_channel_bandwidth>(value); },
      "Channel bandwidth in MHz")
      ->default_val(static_cast<unsigned>(cell_params.channel_bw_mhz));
  add_option(app, "--nof_antennas_ul", cell_params.nof_antennas_ul, "Number of antennas in uplink")
      ->capture_default_str();
  add_option(app, "--nof_antennas_dl", cell_params.nof_antennas_dl, "Number of antennas in downlink")
      ->capture_default_str();
  add_option_function<std::string>(
      app,
      "--tx_ant_topology",
      [&cell_params](const std::string& value) {
        for (antenna_topology topology : all_antenna_topologies) {
          if (value == to_string(topology)) {
            cell_params.tx_ant_topology = topology;
            return;
          }
        }
      },
      "Topology of the downlink antennas. If not set, it is derived from the number of downlink antennas")
      ->enum_values(
          views::transform(all_antenna_topologies, [](antenna_topology topology) { return to_string(topology); }));
  auto plmn_is_valid = [](const std::string& value) -> std::string {
    return plmn_identity::parse(value).has_value() ? "" : "Invalid PLMN format";
  };
  add_option(app, "--plmn", cell_params.plmn, "PLMN identity (MCC followed by MNC)")
      ->capture_default_str()
      ->check(plmn_is_valid)
      ->pattern("^[0-9]{5,6}$")
      ->min_length(5)
      ->max_length(6);
  add_option(app,
             "--additional_plmns",
             cell_params.additional_plmns,
             "PLMNs broadcast by the cell in addition to plmn. A cell broadcasts at most 12 PLMNs")
      ->capture_default_str()
      ->check(plmn_is_valid)
      ->pattern("^[0-9]{5,6}$")
      ->min_length(5)
      ->max_length(6);
  add_option(app, "--tac", cell_params.tac, "Tracking Area Code")->capture_default_str();
  add_option(app,
             "--additional_tacs",
             cell_params.additional_tacs,
             "Additional TACs broadcast by this cell in trackingAreaList. NTN cells only");
  add_option(app, "--enabled", cell_params.enabled, "Automatically activate the cell on startup")
      ->capture_default_str();
  add_option(app, "--cell_barred", cell_params.cell_barred, "MIB cellBarred: if true, UEs cannot camp on this cell")
      ->capture_default_str();
  add_option(app,
             "--eutra_coexistence",
             cell_params.eutra_coexistence,
             "EUTRA coexistence: set to true if cell is deployed in conjunction with EUTRA")
      ->capture_default_str();
  add_option(app,
             "--intra_freq_reselection",
             cell_params.intra_freq_reselection,
             "MIB intraFreqReselection: if true, intra-frequency cell reselection is allowed when cell is barred")
      ->capture_default_str();
  add_option(app,
             "--q_rx_lev_min",
             cell_params.q_rx_lev_min,
             "q-RxLevMin, required minimum received RSRP level for cell selection/re-selection, in dBm")
      ->capture_default_str()
      ->range(-70, -22);
  add_option(app,
             "--q_qual_min",
             cell_params.q_qual_min,
             "q-QualMin, required minimum received RSRQ level for cell selection/re-selection, in dB")
      ->capture_default_str()
      ->range(-43, -12);
  add_option(app,
             "--pcg_p_nr_fr1",
             cell_params.pcg_cfg.p_nr_fr1,
             "p-nr-fr1, maximum total TX power to be used by the UE in this NR cell group across in FR1")
      ->capture_default_str()
      ->range(-30, 23);

  // Geographical coordinates of the cell/TRP antenna.
  CLI::App* geo_coordinates_subcmd = add_subcommand(
      app, "geo_coordinates", "Geographical coordinates of the cell/TRP antenna, TS 38.473, Section 9.3.1.184");
  configure_cli11_geo_coordinates_args(*geo_coordinates_subcmd, cell_params.geo_coordinates_cfg);

  // Orientation of the cell/TRP antenna array.
  CLI::App* antenna_orientation_subcmd =
      add_subcommand(app, "antenna_orientation", "Orientation of the cell/TRP antenna array, TS 38.901, Section 7.1.3");
  configure_cli11_antenna_orientation_args(*antenna_orientation_subcmd, cell_params.antenna_orientation_cfg);

  // MAC Cell group parameters.
  CLI::App* mcg_subcmd = add_subcommand(app, "mac_cell_group", "MAC Cell Group parameters")->configurable();
  configure_cli11_mac_cell_group_args(*mcg_subcmd, cell_params.mcg_cfg);

  // SSB configuration.
  CLI::App* ssb_subcmd = add_subcommand(app, "ssb", "SSB parameters");
  configure_cli11_ssb_args(*ssb_subcmd, cell_params.ssb_cfg);

  add_option_object_list<du_high_unit_ref_beam_config>(app,
                                                       "--ref_beams",
                                                       cell_params.ref_beams,
                                                       configure_cli11_ref_beam_args,
                                                       "List of cell reference beams for broadcasting channels.");

  // SIB configuration.
  CLI::App* sib_subcmd = add_subcommand(app, "sib", "SIB configuration parameters");
  configure_cli11_sib_args(*sib_subcmd, cell_params.sib_cfg);

  // UL common configuration.
  CLI::App* ul_common_subcmd = add_subcommand(app, "ul_common", "UL common parameters");
  configure_cli11_ul_common_args(*ul_common_subcmd, cell_params.ul_common_cfg);

  // PDCCH configuration.
  CLI::App* pdcch_subcmd = add_subcommand(app, "pdcch", "PDCCH parameters");
  configure_cli11_pdcch_args(*pdcch_subcmd, cell_params.pdcch_cfg);

  // PDSCH configuration.
  CLI::App* pdsch_subcmd = add_subcommand(app, "pdsch", "PDSCH parameters");
  configure_cli11_pdsch_args(*pdsch_subcmd, cell_params.pdsch_cfg);

  // PUSCH configuration.
  CLI::App* pusch_subcmd = add_subcommand(app, "pusch", "PUSCH parameters");
  configure_cli11_pusch_args(*pusch_subcmd, cell_params.pusch_cfg);

  // PUCCH configuration.
  CLI::App* pucch_subcmd = add_subcommand(app, "pucch", "PUCCH parameters");
  configure_cli11_pucch_args(*pucch_subcmd, cell_params.pucch_cfg);

  // SRS configuration.
  CLI::App* srs_subcmd = add_subcommand(app, "srs", "SRS parameters");
  configure_cli11_srs_args(*srs_subcmd, cell_params.srs_cfg);

  // Configured Grant configuration.
  CLI::App* cg_subcmd = add_subcommand(app, "cg", "Configured Grant parameters");
  configure_cli11_cg_args(*cg_subcmd, cell_params.cg_cfg);

  // PRACH configuration.
  CLI::App* prach_subcmd = add_subcommand(app, "prach", "PRACH parameters");
  configure_cli11_prach_args(*prach_subcmd, cell_params.prach_cfg);

  // TDD UL DL configuration.
  // NOTE: As the cell TDD pattern can be configured in the common cell and not in the cell, use a different variable
  // to parse the cell TDD property. If the TDD pattern is present for the cell, update the cell TDD pattern value,
  // otherwise do nothing (this will cause that the cell TDD pattern value equals than the common cell TDD pattern).
  // CLI11 needs that the life of the variable last longer than the call of callback function. Therefore, the
  // cell_tdd_pattern variable needs to be static.
  static du_high_unit_tdd_ul_dl_config cell_tdd_pattern;
  CLI::App*                            tdd_ul_dl_subcmd =
      add_subcommand(app, "tdd_ul_dl_cfg", "TDD UL DL configuration parameters")->configurable();
  configure_cli11_tdd_ul_dl_args(*tdd_ul_dl_subcmd, cell_tdd_pattern);
  auto tdd_ul_dl_verify_callback = [&]() {
    CLI::App* tdd_sub_cmd = app.get_subcommand("tdd_ul_dl_cfg");
    if (tdd_sub_cmd->count() != 0) {
      cell_params.tdd_ul_dl_cfg.emplace(cell_tdd_pattern);
    }
    if (!cell_params.tdd_ul_dl_cfg.has_value()) {
      tdd_sub_cmd->disabled();
    }
  };
  tdd_ul_dl_subcmd->parse_complete_callback(tdd_ul_dl_verify_callback);

  // Paging configuration.
  CLI::App* paging_subcmd = add_subcommand(app, "paging", "Paging parameters");
  configure_cli11_paging_args(*paging_subcmd, cell_params.paging_cfg);

  // CSI configuration.
  CLI::App* csi_subcmd = add_subcommand(app, "csi", "CSI-Meas parameters");
  configure_cli11_csi_args(*csi_subcmd, cell_params.csi_cfg);

  // PRS configuration.
  CLI::App* prs_subcmd = add_subcommand(app, "prs", "DL-PRS parameters");
  configure_cli11_prs_args(*prs_subcmd, cell_params.prs_cfg);

  // Scheduler expert configuration.
  CLI::App* sched_cfg_subcmd = add_subcommand(app, "scheduler", "Scheduler parameters");
  configure_cli11_scheduler_args(*sched_cfg_subcmd, cell_params.scheduler_cfg);

  // Scheduler TA configuration.
  CLI::App* ta_sched_cfg_subcmd = add_subcommand(app, "ta", "Time Advance (TA) parameters")->configurable();
  configure_cli11_ta_control_args(*ta_sched_cfg_subcmd, cell_params.ta_cfg);

  CLI::App* drx_subcmd = add_subcommand(app, "drx", "DRX parameters");
  configure_cli11_drx_args(*drx_subcmd, cell_params.drx_cfg);

  // Slicing configuration.
  add_option_object_list<du_high_unit_cell_slice_config>(
      app, "--slicing", cell_params.slice_cfg, configure_cli11_slicing_args, "Network slicing configuration");

  // NTN configuration.
  configure_cli11_cell_ntn_args(app, cell_params.ntn_cfg);

  // Radio Link Monitoring configuration.
  CLI::App* rlm_subcmd = add_subcommand(app, "rlm", "Radio Link Monitoring parameters");
  configure_cli11_rlm_args(*rlm_subcmd, cell_params.rlm_cfg);

  CLI::App* redcap_subcmd = add_subcommand(app, "redcap", "RedCap parameters");
  configure_cli11_redcap_args(*redcap_subcmd, cell_params.redcap_cfg);
}

static void configure_cli11_cells_args(CLI::App& app, du_high_unit_cell_config& cell_params)
{
  configure_cli11_common_cell_args(app, cell_params.cell);
}

static void configure_cli11_test_ue_mode_args(CLI::App& app, du_high_unit_test_mode_ue_config& test_params)
{
  add_option(app, "--rnti", test_params.rnti, "C-RNTI (0x0 if not configured)")
      ->capture_default_str()
      ->range(to_underlying((rnti_t::INVALID_RNTI)), to_underlying(rnti_t::MAX_CRNTI));
  add_option(app, "--nof_ues", test_params.nof_ues, "Number of test UE(s) to create.")
      ->capture_default_str()
      ->range((uint16_t)1, (uint16_t)MAX_NOF_DU_UES);
  add_option(app,
             "--ue_creation_stagger_slots",
             test_params.ue_creation_stagger_slots,
             "Number of slots between consecutive test mode UE creations")
      ->capture_default_str()
      ->range(0U, 10240U);
  add_option(app,
             "--auto_ack_indication_delay",
             test_params.auto_ack_indication_delay,
             "Delay before the UL and DL HARQs are automatically ACKed. This feature should only be used if the UL "
             "PHY is not operational")
      ->capture_default_str();
  add_option(app,
             "--attach_detach_duration_ms",
             test_params.attach_detach_duration_ms,
             "Duration in milliseconds of active traffic after all UEs are established before they are released and "
             "recreated. When set, UEs cycle indefinitely through attach, traffic, and detach. Unset disables cycling.")
      ->capture_default_str()
      ->range(100, 10000);
  add_option(app,
             "--attach_detach_guard_duration_ms",
             test_params.attach_detach_guard_duration_ms,
             "Guard period duration in milliseconds between a release cycle and the next creation cycle.")
      ->capture_default_str()
      ->range(100, 60000);
  add_option(app, "--pdsch_active", test_params.pdsch_active, "PDSCH enabled")->capture_default_str();
  add_option(app, "--pusch_active", test_params.pusch_active, "PUSCH enabled")->capture_default_str();
  add_option(app, "--cqi", test_params.cqi, "Channel Quality Information (CQI) to be forwarded to test UE.")
      ->capture_default_str()
      ->range(1, 15);
  add_option(app, "--ri", test_params.ri, "Rank Indicator (RI) to be forwarded to test UE.")
      ->capture_default_str()
      ->range(1, 4);
  add_option(app, "--pmi", test_params.pmi, "Precoder Matrix Indicator (PMI) to be forwarded to test UE.")
      ->capture_default_str()
      ->range(0, 3);
  add_option(
      app,
      "--i_1_1",
      test_params.i_1_1,
      "Precoder Matrix codebook index \"i_1_1\" to be forwarded to test UE, in the case of more than 2 antennas.")
      ->capture_default_str()
      ->range(0, 7);
  add_option(
      app,
      "--i_1_3",
      test_params.i_1_3,
      "Precoder Matrix codebook index \"i_1_3\" to be forwarded to test UE, in the case of more than 2 antennas.")
      ->capture_default_str()
      ->range(0, 1);
  add_option(app,
             "--i_2",
             test_params.i_2,
             "Precoder Matrix codebook index \"i_2\" to be forwarded to test UE, in the case of more than 2 antennas.")
      ->capture_default_str()
      ->range(0, 3);
}

static void configure_cli11_test_mode_args(CLI::App& app, du_high_unit_test_mode_config& test_params)
{
  CLI::App* test_ue = add_subcommand(app, "test_ue", "automatically created UE for testing purposes");
  configure_cli11_test_ue_mode_args(*test_ue, test_params.test_ue);
}

static void configure_cli11_pcap_args(CLI::App& app, du_high_unit_pcap_config& pcap_params)
{
  add_option(app, "--f1ap_filename", pcap_params.f1ap.filename, "F1AP PCAP file output path")->capture_default_str();
  add_option(app, "--f1ap_enable", pcap_params.f1ap.enabled, "Enable F1AP packet capture")->always_capture_default();
  add_option(app, "--f1u_filename", pcap_params.f1u.filename, "F1-U PCAP file output path")->capture_default_str();
  add_option(app, "--f1u_enable", pcap_params.f1u.enabled, "Enable F1-U packet capture")->always_capture_default();
  add_option(app, "--rlc_filename", pcap_params.rlc.filename, "RLC PCAP file output path")->capture_default_str();
  add_option(app, "--rlc_rb_type", pcap_params.rlc.rb_type, "RLC PCAP RB type (all, srb, drb)")->capture_default_str();
  add_option(app, "--rlc_enable", pcap_params.rlc.enabled, "Enable RLC packet capture")->always_capture_default();
  add_option(app, "--mac_filename", pcap_params.mac.filename, "MAC PCAP file output path")->capture_default_str();
  add_option(app, "--mac_type", pcap_params.mac.type, "MAC PCAP pcap type (dlt or udp)")->capture_default_str();
  add_option(app, "--mac_enable", pcap_params.mac.enabled, "Enable MAC packet capture")->always_capture_default();
}

static void configure_cli11_rlc_am_args(CLI::App& app, du_high_unit_rlc_am_config& rlc_am_params)
{
  CLI::App* rlc_tx_am_subcmd = add_subcommand(app, "tx", "AM TX parameters");
  add_option(*rlc_tx_am_subcmd, "--sn", rlc_am_params.tx.sn_field_length, "RLC AM TX SN size")->capture_default_str();
  add_option(*rlc_tx_am_subcmd, "--t-poll-retransmit", rlc_am_params.tx.t_poll_retx, "RLC AM TX t-PollRetransmit (ms)")
      ->capture_default_str();
  add_option(*rlc_tx_am_subcmd, "--max-retx-threshold", rlc_am_params.tx.max_retx_thresh, "RLC AM max retx threshold")
      ->capture_default_str();
  add_option(*rlc_tx_am_subcmd, "--poll-pdu", rlc_am_params.tx.poll_pdu, "RLC AM TX PollPdu")->capture_default_str();
  add_option(*rlc_tx_am_subcmd, "--poll-byte", rlc_am_params.tx.poll_byte, "RLC AM TX PollByte")->capture_default_str();
  add_option(*rlc_tx_am_subcmd,
             "--max_window",
             rlc_am_params.tx.max_window,
             "Non-standard parameter that limits the tx window size. Can be used for limiting memory usage with "
             "large windows. 0 means no limits other than the SN size (i.e. 2^[sn_size-1]).");
  add_option(*rlc_tx_am_subcmd, "--queue-size", rlc_am_params.tx.queue_size, "RLC AM TX SDU queue size in PDUs")
      ->capture_default_str();
  add_option(*rlc_tx_am_subcmd, "--queue-bytes", rlc_am_params.tx.queue_size_bytes, "RLC AM TX SDU queue size in bytes")
      ->capture_default_str();
  CLI::App* rlc_rx_am_subcmd = add_subcommand(app, "rx", "AM RX parameters");
  add_option(*rlc_rx_am_subcmd, "--sn", rlc_am_params.rx.sn_field_length, "RLC AM RX SN")->capture_default_str();
  add_option(*rlc_rx_am_subcmd, "--t-reassembly", rlc_am_params.rx.t_reassembly, "RLC AM RX t-Reassembly")
      ->capture_default_str();
  add_option(*rlc_rx_am_subcmd, "--t-status-prohibit", rlc_am_params.rx.t_status_prohibit, "RLC AM RX t-StatusProhibit")
      ->capture_default_str();
  add_option(*rlc_rx_am_subcmd, "--max_sn_per_status", rlc_am_params.rx.max_sn_per_status, "RLC AM RX status SN limit")
      ->capture_default_str();
  add_option(*rlc_rx_am_subcmd,
             "--max_nof_stored_segments",
             rlc_am_params.rx.max_nof_stored_segments,
             "RLC AM RX max buffered SDU segments")
      ->capture_default_str();
}

static void configure_cli11_srb_args(CLI::App& app, du_high_unit_srb_config& srb_params)
{
  add_option(app, "--srb_id", srb_params.srb_id, "SRB Id")->capture_default_str()->enum_values({1, 2});
  CLI::App* rlc_subcmd = add_subcommand(app, "rlc", "RLC parameters");
  configure_cli11_rlc_am_args(*rlc_subcmd, srb_params.rlc);

  // MAC section. Setting the triggered_ul_grant delay enables the feature for the
  // SRB (currently only honored for SRB1); the grant size is fixed internally.
  static du_high_unit_srb_triggered_ul_grant_config trig_cfg;
  CLI::App* mac_subcmd = add_subcommand(app, "mac", "MAC scheduler parameters")->configurable();
  CLI::App* trig_ul_subcmd =
      add_subcommand(*mac_subcmd, "triggered_ul_grant", "Proactive UL grant triggered by DL allocation")
          ->configurable();
  add_option(*trig_ul_subcmd, "--delay", trig_cfg.delay, "Minimum delay between DL PDCCH and UL PDCCH in ms.")
      ->capture_default_str()
      ->range(1U, static_cast<unsigned>(SCHEDULER_MAX_TRIG_UL_DELAY.count()));
  trig_ul_subcmd->parse_complete_callback([&srb_params]() { srb_params.mac.triggered_ul_grant.emplace(trig_cfg); });

  // Require RLC configuration.
  app.needs(rlc_subcmd);
}

static void configure_cli11_metrics_layers_args(CLI::App& app, du_high_unit_metrics_layer_config& metrics_params)
{
  add_option(app, "--enable_sched", metrics_params.enable_scheduler, "Enable DU scheduler metrics")
      ->capture_default_str();
  add_option(app, "--enable_sched_ue", metrics_params.enable_scheduler_ue, "Enable DU per-UE scheduler metrics")
      ->capture_default_str();
  add_option(app, "--enable_rlc", metrics_params.enable_rlc, "Enable RLC metrics")->capture_default_str();
  add_option(app, "--enable_mac", metrics_params.enable_mac, "Enable MAC metrics")->capture_default_str();
  add_option(
      app, "--enable_du_proc", metrics_params.enable_du_proc, "Enable DU management and control procedure metrics")
      ->capture_default_str();
  add_option(app,
             "--enable_udp_f1u",
             metrics_params.enable_udp_f1u,
             "Enable UDP traffic metrics of the F1-U sockets (DU side, split F1-U only)")
      ->capture_default_str();
}

static void configure_cli11_metrics_args(CLI::App& app, du_high_unit_metrics_config& metrics_params)
{
  auto* periodicity_subcmd = add_subcommand(app, "periodicity", "Metrics periodicity configuration")->configurable();
  add_option(*periodicity_subcmd,
             "--du_report_period",
             metrics_params.du_report_period,
             "DU statistics report period in milliseconds")
      ->capture_default_str()
      ->range(0U, static_cast<unsigned>(NOF_SUBFRAMES_PER_FRAME * NOF_SFNS * NOF_HYPER_SFNS));

  auto* layers_subcmd = add_subcommand(app, "layers", "Layer basis metrics configuration")->configurable();
  configure_cli11_metrics_layers_args(*layers_subcmd, metrics_params.layers_cfg);
}

static void configure_cli11_rlc_um_args(CLI::App& app, du_high_unit_rlc_um_config& rlc_um_params)
{
  CLI::App* rlc_tx_um_subcmd = add_subcommand(app, "tx", "UM TX parameters");
  add_option(*rlc_tx_um_subcmd, "--sn", rlc_um_params.tx.sn_field_length, "RLC UM TX SN")->capture_default_str();
  add_option(*rlc_tx_um_subcmd, "--queue-size", rlc_um_params.tx.queue_size, "RLC UM TX SDU queue limit in PDUs")
      ->capture_default_str();
  add_option(
      *rlc_tx_um_subcmd, "--queue-bytes", rlc_um_params.tx.queue_size_bytes, "RLC UM TX SDU queue limit in bytes")
      ->capture_default_str();
  CLI::App* rlc_rx_um_subcmd = add_subcommand(app, "rx", "UM TX parameters");
  add_option(*rlc_rx_um_subcmd, "--sn", rlc_um_params.rx.sn_field_length, "RLC UM RX SN")->capture_default_str();
  add_option(*rlc_rx_um_subcmd, "--t-reassembly", rlc_um_params.rx.t_reassembly, "RLC UM t-Reassembly")
      ->capture_default_str();
  add_option(*rlc_rx_um_subcmd,
             "--max_nof_stored_segments",
             rlc_um_params.rx.max_nof_stored_segments,
             "RLC UM RX max buffered SDU segments")
      ->capture_default_str();
}

static void configure_cli11_rlc_args(CLI::App& app, du_high_unit_rlc_bearer_config& rlc_params)
{
  add_option(app, "--mode", rlc_params.mode, "RLC mode")->capture_default_str();

  // UM section.
  CLI::App* rlc_um_subcmd = add_subcommand(app, "um-bidir", "UM parameters");
  configure_cli11_rlc_um_args(*rlc_um_subcmd, rlc_params.um);

  // AM section.
  CLI::App* rlc_am_subcmd = add_subcommand(app, "am", "AM parameters");
  configure_cli11_rlc_am_args(*rlc_am_subcmd, rlc_params.am);
}

static void configure_cli11_f1u_du_args(CLI::App& app, du_high_unit_f1u_du_config& f1u_du_params)
{
  add_option(app, "--backoff_timer", f1u_du_params.t_notify, "F1-U backoff timer (ms)")->capture_default_str();
  add_option(app, "--ul_buffer_size", f1u_du_params.ul_buffer_size, "F1-U handover buffer size")->capture_default_str();
}

static void configure_cli11_qos_args(CLI::App& app, du_high_unit_qos_config& qos_params)
{
  add_option(app, "--five_qi", qos_params.five_qi, "5QI")->capture_default_str()->range(0, 255);

  // RLC section.
  CLI::App* rlc_subcmd = add_subcommand(app, "rlc", "RLC parameters");
  configure_cli11_rlc_args(*rlc_subcmd, qos_params.rlc);

  // F1 section.
  CLI::App* f1u_du_subcmd = add_subcommand(app, "f1u_du", "F1-U parameters at DU side");
  configure_cli11_f1u_du_args(*f1u_du_subcmd, qos_params.f1u_du);

  // MAC section (scheduler-facing parameters per 5QI).
  static du_high_unit_triggered_ul_grant_config trig_cfg;
  CLI::App* mac_subcmd = add_subcommand(app, "mac", "MAC scheduler parameters")->configurable();
  add_option(*mac_subcmd,
             "--allowed_harq_mode",
             qos_params.mac.allowed_harq_mode,
             "Restricts a logical channel of this 5QI to UL grants whose HARQ mode is mode_a or mode_b, as set here. "
             "Unrestricted when unset")
      ->enum_values({"mode_a", "mode_b"});
  add_option(*mac_subcmd,
             "--dl_harq_feedback",
             qos_params.mac.dl_harq_feedback,
             "Restricts a logical channel of this 5QI to DL HARQ processes whose feedback is enabled or disabled, "
             "as set here. Unrestricted when unset")
      ->enum_values({"enabled", "disabled"});
  CLI::App* trig_ul_subcmd =
      add_subcommand(*mac_subcmd, "triggered_ul_grant", "Proactive UL grant triggered by DL allocation")
          ->configurable();
  add_option(*trig_ul_subcmd, "--delay", trig_cfg.delay, "Minimium delay between DL PDCCH and UL PDCCH in ms.")
      ->capture_default_str()
      ->range(1U, static_cast<unsigned>(SCHEDULER_MAX_TRIG_UL_DELAY.count()));
  add_option(*trig_ul_subcmd, "--grant_size", trig_cfg.grant_size, "Injected UL pending bytes to the BSR, max: 1500B.")
      ->capture_default_str()
      ->range(1U, SCHEDULER_MAX_TRIG_GRANT_SIZE.value());
  trig_ul_subcmd->parse_complete_callback([&qos_params]() { qos_params.mac.triggered_ul_grant.emplace(trig_cfg); });

  // Mark the application that these subcommands need to be present.
  app.needs(rlc_subcmd);
  app.needs(f1u_du_subcmd);
}

static void configure_cli11_custom_freq_band_args(CLI::App& app, du_high_unit_custom_band_config& cfg)
{
  add_option(app, "--band_nr", cfg.band_nr, "NR band number")->required();
  add_option(app, "--dl_freq_min", cfg.dl_freq_min, "DL frequency range start in MHz")->required();
  add_option(app, "--dl_freq_max", cfg.dl_freq_max, "DL frequency range end in MHz")->required();
  add_option(app, "--ul_freq_min", cfg.ul_freq_min, "UL frequency range start in MHz (omit for TDD)");
  add_option(app, "--ul_freq_max", cfg.ul_freq_max, "UL frequency range end in MHz (omit for TDD)");
  add_option_function<unsigned>(
      app,
      "--f_raster",
      [&cfg](unsigned val) { cfg.f_raster = band_helper::to_delta_freq_raster(val); },
      "ARFCN raster in kHz")
      ->required()
      ->enum_values({15u, 30u, 60u, 100u, 120u});
  add_option_function<unsigned>(
      app,
      "--ssb_scs",
      [&cfg](unsigned val) { cfg.ssb_scs = to_subcarrier_spacing(std::to_string(val)); },
      "SSB subcarrier spacing in kHz")
      ->required()
      ->enum_values({15u, 30u, 120u, 240u});
  add_option(app, "--ssb_case_c", cfg.ssb_case_c, "SSB pattern case C (true for n77/n78/n79-like TDD)");
  add_option(app, "--min_40mhz_bw", cfg.min_40mhz_bw, "Minimum 40 MHz BW constraint");
  add_option(app, "--delta_gscn", cfg.delta_gscn, "GSCN step for SSB candidate search")->enum_values({1u, 3u, 7u, 16u});
  add_option(app, "--ntn", cfg.ntn, "Non-Terrestrial Network band");
}

void ocudu::configure_cli11_with_du_high_config_schema(CLI::App& app, du_high_parsed_config& parsed_cfg)
{
  add_option(app, "--gnb_id", parsed_cfg.config.gnb_id.id, "gNodeB identifier")->capture_default_str();
  // Adding a default function to display correctly the uint8_t type.
  add_option(app, "--gnb_id_bit_length", parsed_cfg.config.gnb_id.bit_length, "gNodeB identifier length in bits")
      ->default_function([&value = parsed_cfg.config.gnb_id.bit_length]() { return std::to_string(value); })
      ->capture_default_str()
      ->range(22, 32);
  add_option(app, "--gnb_du_id", parsed_cfg.config.gnb_du_id, "gNB-DU Id")
      ->capture_default_str()
      ->range(static_cast<uint64_t>(0U), static_cast<uint64_t>((uint64_t(1) << 36) - 1));

  // Loggers section.
  CLI::App* log_subcmd = add_subcommand(app, "log", "Logging configuration")->configurable();
  configure_cli11_log_args(*log_subcmd, parsed_cfg.config.loggers);

  // Trace section.
  CLI::App* trace_subcmd = add_subcommand(app, "trace", "General tracing configuration")->configurable();
  configure_cli11_trace_args(*trace_subcmd, parsed_cfg.config.tracer);

  // Metrics section.
  CLI::App* metrics_subcmd = add_subcommand(app, "metrics", "Metrics configuration")->configurable();
  configure_cli11_metrics_args(*metrics_subcmd, parsed_cfg.config.metrics);
  app_helpers::configure_cli11_with_metrics_appconfig_schema(app, parsed_cfg.config.metrics.common_metrics_cfg);

  // PCAP section.
  CLI::App* pcap_subcmd = add_subcommand(app, "pcap", "PCAP configuration")->configurable();
  configure_cli11_pcap_args(*pcap_subcmd, parsed_cfg.config.pcaps);

  // Common cell section.
  CLI::App* common_cell_subcmd = add_subcommand(app, "cell_cfg", "Default cell configuration")->configurable();
  configure_cli11_common_cell_args(*common_cell_subcmd, parsed_cfg.common_cell_cfg);
  // Configure the cells to use the common cell parameters once it has been parsed and before parsing the cells.
  common_cell_subcmd->parse_complete_callback([&parsed_cfg, &app]() {
    for (auto& cell : parsed_cfg.config.cells_cfg) {
      cell.cell = parsed_cfg.common_cell_cfg;
    };
    // Run the callback again for the cells if the option callback is already run once.
    if (app.get_option("--cells")->get_callback_run()) {
      app.get_option("--cells")->run_callback();
    }
  });

  // DU section.
  CLI::App* du_subcmd = add_subcommand(app, "du", "DU parameters");
  configure_cli11_du_args(*du_subcmd, parsed_cfg.config);

  // Expert execution section.
  CLI::App* expert_subcmd = add_subcommand(app, "expert_execution", "Expert execution configuration")->configurable();
  configure_cli11_expert_execution_args(*expert_subcmd, parsed_cfg.config.expert_execution_cfg);

  // Global NTN section (shared satellite definitions referenced by satellite_idx in cells).
  CLI::App* global_ntn_subcmd = add_subcommand(app, "ntn", "Global NTN configuration")->configurable();
  configure_cli11_ntn_satellites_args(*global_ntn_subcmd, parsed_cfg.config.ntn_satellites);

  // Cell section.
  add_option_object_list<du_high_unit_cell_config>(
      app,
      "--cells",
      parsed_cfg.config.cells_cfg,
      configure_cli11_cells_args,
      "Sets the cell configuration on a per cell basis, overwriting the default configuration defined by cell_cfg",
      [&parsed_cfg](du_high_unit_cell_config& cell) { cell.cell = parsed_cfg.common_cell_cfg; });

  // QoS section.
  add_option_object_list<du_high_unit_qos_config>(
      app,
      "--qos",
      parsed_cfg.config.qos_cfg,
      configure_cli11_qos_args,
      "Configures RLC and PDCP radio bearers on a per 5QI basis.",
      // The gNB declares --qos in the DU, CU-CP and CU-UP alike, so every unit parses each element and must
      // tolerate the keys owned by the sibling units.
      nullptr,
      object_list_extras::tolerate_unknown);

  // SRB section. Parsed as a plain list; the srb_id-keyed map is built during translation.
  add_option_object_list<du_high_unit_srb_config>(
      app, "--srbs", parsed_cfg.config.srb_cfg, configure_cli11_srb_args, "Configures signaling radio bearers.");

  // Custom frequency bands section.
  add_option_object_list<du_high_unit_custom_band_config>(app,
                                                          "--custom_freq_bands",
                                                          parsed_cfg.config.custom_freq_bands,
                                                          configure_cli11_custom_freq_band_args,
                                                          "User-defined non-standard NR frequency bands");

  // Test mode section.
  CLI::App* test_mode_subcmd = add_subcommand(app, "test_mode", "Test mode configuration")->configurable();
  configure_cli11_test_mode_args(*test_mode_subcmd, parsed_cfg.config.test_mode_cfg);
}

/// \brief Returns the identifier of the cell reference beam holding the given coordinates.
///
/// Appends a reference beam to \c beams if no beam matches the coordinates.
static unsigned get_or_add_ref_beam(std::vector<du_high_unit_ref_beam_config>& beams,
                                    unsigned                                   i_panel,
                                    unsigned                                   i_pol,
                                    unsigned                                   i_beam_dim1,
                                    unsigned                                   i_beam_dim2)
{
  auto it = std::find_if(beams.begin(), beams.end(), [&](const du_high_unit_ref_beam_config& beam) {
    return beam.i_panel == i_panel and beam.i_pol == i_pol and beam.i_beam_dim1 == i_beam_dim1 and
           beam.i_beam_dim2 == i_beam_dim2;
  });
  if (it != beams.end()) {
    return it->ref_beam_id;
  }

  unsigned ref_beam_id = 0;
  for (const du_high_unit_ref_beam_config& beam : beams) {
    ref_beam_id = std::max(ref_beam_id, beam.ref_beam_id + 1);
  }
  beams.push_back({ref_beam_id, i_panel, i_pol, i_beam_dim1, i_beam_dim2});

  return ref_beam_id;
}

/// \brief Assigns a beam to the transmitted SSB candidates that do not configure one.
///
/// The beams sweep the grid that the antenna topology defines, advancing the polarization first, then the first
/// dimension, then the second dimension and last the panel. The beams that the sweep needs are added to the cell.
static void derive_ssb_beams(du_high_unit_base_cell_config& cell_cfg)
{
  const unsigned nof_pol      = get_nof_antenna_polarizations(*cell_cfg.tx_ant_topology);
  const unsigned nof_beams_d1 = get_nof_beams_dim1(*cell_cfg.tx_ant_topology);
  const unsigned nof_beams_d2 = get_nof_beams_dim2(*cell_cfg.tx_ant_topology);

  std::vector<du_high_unit_ssb_beam_config*> sorted_beams;
  sorted_beams.reserve(cell_cfg.ssb_cfg.beams.size());
  for (auto& beam : cell_cfg.ssb_cfg.beams) {
    sorted_beams.push_back(&beam);
  }
  std::sort(sorted_beams.begin(), sorted_beams.end(), [](const auto* lhs, const auto* rhs) {
    return lhs->ssb_index < rhs->ssb_index;
  });

  for (unsigned i = 0, e = sorted_beams.size(); i != e; ++i) {
    if (sorted_beams[i]->ref_beam_id.has_value()) {
      continue;
    }

    // The panel is not wrapped around, so a grid with fewer beams than SSB candidates is rejected by the
    // configuration validator instead of assigning the same beam twice.
    sorted_beams[i]->ref_beam_id = get_or_add_ref_beam(cell_cfg.ref_beams,
                                                       i / (nof_pol * nof_beams_d1 * nof_beams_d2),
                                                       i % nof_pol,
                                                       (i / nof_pol) % nof_beams_d1,
                                                       (i / (nof_pol * nof_beams_d1)) % nof_beams_d2);
  }
}

// Derive the parameters set to "auto"-derived for a cell.
static void derive_cell_auto_params(du_high_unit_base_cell_config& cell_cfg)
{
  // If NR band is not set, derive a valid one from the DL-ARFCN.
  if (not cell_cfg.band.has_value()) {
    cell_cfg.band = band_helper::get_band_from_dl_arfcn(cell_cfg.dl_f_ref_arfcn);
  }
  if (not cell_cfg.scheduler_cfg.policy_cfg.has_value()) {
    cell_cfg.scheduler_cfg.policy_cfg.emplace(time_qos_scheduler_config{});
  }

  // If in TDD mode, and pattern was not set, generate a pattern DDDDDDXUUU.
  const duplex_mode dplx_mode = band_helper::get_duplex_mode(cell_cfg.band.value());
  if (dplx_mode == duplex_mode::TDD and not cell_cfg.tdd_ul_dl_cfg.has_value()) {
    cell_cfg.tdd_ul_dl_cfg.emplace();
    cell_cfg.tdd_ul_dl_cfg->pattern1.dl_ul_period_slots = 10;
    cell_cfg.tdd_ul_dl_cfg->pattern1.nof_dl_slots       = 6;
    cell_cfg.tdd_ul_dl_cfg->pattern1.nof_dl_symbols     = 8;
    cell_cfg.tdd_ul_dl_cfg->pattern1.nof_ul_slots       = 3;
    cell_cfg.tdd_ul_dl_cfg->pattern1.nof_ul_symbols     = 0;
  }

  // If PRACH configuration Index not set, a default one is assigned.
  if (not cell_cfg.prach_cfg.prach_config_index.has_value()) {
    if (band_helper::get_freq_range(cell_cfg.band.value()) == frequency_range::FR2) {
      // FR2 bands, including the FDD FR2-NTN ones, share Table 6.3.3.2-4, TS 38.211.
      cell_cfg.prach_cfg.prach_config_index = 112;
    } else if (band_helper::get_duplex_mode(cell_cfg.band.value()) == duplex_mode::FDD) {
      cell_cfg.prach_cfg.prach_config_index = 16;
    } else {
      // Valid for TDD period of 5 ms. And, PRACH index 159 is well tested.
      cell_cfg.prach_cfg.prach_config_index = 159;
    }
  }

  // If PRACH RA Response Window not set, a default one is assigned.
  if (not cell_cfg.prach_cfg.ra_resp_window.has_value()) {
    cell_cfg.prach_cfg.ra_resp_window = 10U << to_numerology_value(cell_cfg.common_scs);
  }

  // Derive the antenna topology from the number of downlink antennas, if not configured. Every stack component of the
  // cell uses this topology. The configuration validator rejects a cell without topology.
  if (not cell_cfg.tx_ant_topology.has_value()) {
    cell_cfg.tx_ant_topology = get_single_panel_antenna_topology(cell_cfg.nof_antennas_dl);
  }

  // Derive SSB beam parameters, if not manually set.
  if (cell_cfg.tx_ant_topology.has_value()) {
    derive_ssb_beams(cell_cfg);
  }
}

static void derive_auto_params(du_high_unit_config& config)
{
  unsigned next_sector_id = 0;
  for (auto& cell : config.cells_cfg) {
    if (not cell.cell.sector_id.has_value()) {
      // Auto-derive sector ID if not defined.
      cell.cell.sector_id = next_sector_id;
      next_sector_id++;
    } else {
      // If sector ID defined for this cell, recompute the next sector ID.
      next_sector_id = std::max(next_sector_id, cell.cell.sector_id.value() + 1);
    }

    derive_cell_auto_params(cell.cell);
  }
}

static band_helper::custom_band_config to_custom_band_config(const du_high_unit_custom_band_config& src)
{
  // Derive ARFCN step from f_raster and frequency region.
  // delta_F_global: 5 kHz below 3 GHz, 15 kHz for 3-24.5 GHz, 60 kHz for FR2.
  const double f_raster_khz = static_cast<double>(band_helper::delta_freq_raster_to_khz(src.f_raster));
  const double dl_freq_hz   = src.dl_freq_min * 1e6;
  double       delta_f_global_khz;
  if (dl_freq_hz < band_helper::N_REF_OFFSET_3_GHZ_24_5_GHZ) {
    delta_f_global_khz = 5.0;
  } else if (dl_freq_hz < band_helper::N_REF_OFFSET_24_5_GHZ_100_GHZ) {
    delta_f_global_khz = 15.0;
  } else {
    delta_f_global_khz = 60.0;
  }
  const arfcn_t step = arfcn_t(static_cast<uint32_t>(f_raster_khz / delta_f_global_khz));

  const bool is_tdd = !src.ul_freq_min.has_value();

  band_helper::custom_band_config dst;
  dst.band          = uint_to_nr_band(src.band_nr);
  dst.delta_f_rast  = src.f_raster;
  dst.dl_nref_first = band_helper::freq_to_nr_arfcn(src.dl_freq_min * 1e6);
  dst.dl_nref_step  = step;
  dst.dl_nref_last  = band_helper::freq_to_nr_arfcn(src.dl_freq_max * 1e6);
  dst.ul_nref_first = is_tdd ? arfcn_t(0) : band_helper::freq_to_nr_arfcn(*src.ul_freq_min * 1e6);
  dst.ul_nref_step  = is_tdd ? arfcn_t(0) : step;
  dst.ul_nref_last  = is_tdd ? arfcn_t(0) : band_helper::freq_to_nr_arfcn(*src.ul_freq_max * 1e6);
  dst.ssb_scs       = src.ssb_scs;
  dst.ssb_case_c    = src.ssb_case_c;
  dst.min_40mhz_bw  = src.min_40mhz_bw;
  dst.delta_gscn    = src.delta_gscn;
  dst.ntn           = src.ntn;
  return dst;
}

void ocudu::autoderive_du_high_parameters_after_parsing(du_high_unit_config& unit_cfg)
{
  static_vector<band_helper::custom_band_config, band_helper::max_nof_custom_bands> raster_bands;
  for (const auto& cb : unit_cfg.custom_freq_bands) {
    raster_bands.push_back(to_custom_band_config(cb));
  }
  band_helper::register_custom_bands(raster_bands);
  derive_auto_params(unit_cfg);
}

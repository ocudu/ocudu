// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "fapi_to_phy_fastpath_translator.h"
#include "pdu_translators/csi_rs.h"
#include "pdu_translators/pdcch.h"
#include "pdu_translators/pdsch.h"
#include "pdu_translators/prach.h"
#include "pdu_translators/prs.h"
#include "pdu_translators/pucch.h"
#include "pdu_translators/pusch.h"
#include "pdu_translators/srs.h"
#include "pdu_translators/ssb.h"
#include "ocudu/adt/expected.h"
#include "ocudu/adt/format.h"
#include "ocudu/adt/scope_exit.h"
#include "ocudu/fapi/common/error_indication_builder.h"
#include "ocudu/instrumentation/traces/critical_traces.h"
#include "ocudu/instrumentation/traces/du_traces.h"
#include "ocudu/phy/support/resource_grid_pool.h"
#include "ocudu/phy/support/shared_resource_grid.h"
#include "ocudu/phy/upper/channel_processors/prach/prach_detector.h"
#include "ocudu/phy/upper/downlink_processor.h"
#include "ocudu/phy/upper/uplink_pdu_slot_repository.h"
#include "ocudu/phy/upper/uplink_pdu_validator.h"
#include "ocudu/phy/upper/uplink_request_processor.h"
#include "ocudu/ran/cyclic_prefix.h"
#include "ocudu/ran/prach/prach_format_type.h"

using namespace ocudu;
using namespace fapi_adaptor;

namespace {

class error_notifier_dummy : public fapi::error_indication_notifier
{
public:
  void on_error_indication(const fapi::error_indication& msg) override {}
};

} // namespace

/// This dummy object is passed to the constructor of the FAPI-to-PHY translator as a placeholder for the actual error
/// notifier.
static error_notifier_dummy dummy_error_notifier;

fapi_to_phy_fastpath_translator::fapi_to_phy_fastpath_translator(
    const fapi_to_phy_fastpath_translator_config& config,
    fapi_to_phy_fastpath_translator_dependencies  dependencies) :
  sector_id(config.sector_id),
  nof_slots_request_headroom(config.nof_slots_request_headroom),
  allow_request_on_empty_ul_tti(config.allow_request_on_empty_ul_tti),
  logger(dependencies.logger),
  dl_pdu_validator(dependencies.dl_pdu_validator),
  ul_request_processor(dependencies.ul_request_processor),
  ul_pdu_validator(dependencies.ul_pdu_validator),
  ul_pdu_repository(dependencies.ul_pdu_repository),
  slot_controller_mngr(dependencies.dl_processor_pool,
                       dependencies.dl_rg_pool,
                       sector_id,
                       config.nof_slots_request_headroom,
                       logger),
  pm_repo(std::move(dependencies.pm_repo)),
  part2_repo(std::move(dependencies.part2_repo)),
  error_notifier(&dummy_error_notifier),
  scs_common(config.scs_common),
  prach_cfg(config.prach_cfg),
  carrier_cfg(config.carrier_cfg),
  prach_ports(config.prach_ports.begin(), config.prach_ports.end()),
  ntn_k_mac_slots(config.ntn_k_mac_slots)
{
  ocudu_assert(pm_repo, "Invalid precoding codebook repository");
  ocudu_assert(part2_repo, "Invalid UCI Part2 repository");
  ocudu_assert(!prach_ports.empty(), "The PRACH ports must not be empty.");
}

fapi_to_phy_fastpath_translator::slot_based_upper_phy_controller::slot_based_upper_phy_controller(
    downlink_processor_pool& dl_processor_pool,
    resource_grid_pool&      rg_pool,
    slot_point               slot_,
    unsigned                 sector_id,
    ocudulog::basic_logger&  logger) :
  slot(slot_)
{
  resource_grid_context context = {slot_, sector_id};
  // Grab the resource grid.
  shared_resource_grid grid = rg_pool.allocate_resource_grid(slot_);

  // If the resource grid is not valid, all DL transmissions for this slot shall be discarded.
  if (!grid) {
    logger.warning("Could not acquire resource grid for slot={}", slot_);
    dl_processor = {};
    return;
  }

  // Obtain the downlink processor controller associated with the given slot.
  downlink_processor_controller& dl_proc_controller = dl_processor_pool.get_processor_controller(slot);

  // Configure the downlink processor.
  dl_processor = dl_proc_controller.configure_resource_grid(context, std::move(grid));

  // Swap the DL processor with a dummy if it failed to configure the resource grid.
  if (!dl_processor.is_valid()) {
    logger.warning("Could not acquire downlink processor for slot={}", slot_);
    dl_processor = {};
  }
}

fapi_to_phy_fastpath_translator::slot_based_upper_phy_controller&
fapi_to_phy_fastpath_translator::slot_based_upper_phy_controller::operator=(
    fapi_to_phy_fastpath_translator::slot_based_upper_phy_controller&& other)
{
  using std::swap;
  swap(slot, other.slot);
  swap(dl_processor, other.dl_processor);
  return *this;
}

/// Gets a RE pattern from the CSI-RS pattern for a given port.
static re_pattern get_re_pattern_port(const csi_rs_pattern& pattern_all_ports, unsigned i_port)
{
  return re_pattern(pattern_all_ports.rb_begin,
                    pattern_all_ports.rb_end,
                    pattern_all_ports.rb_stride,
                    pattern_all_ports.prb_patterns[i_port].re_mask,
                    pattern_all_ports.prb_patterns[i_port].symbol_mask);
}

/// \brief Returns a list of the RE patterns that carry CSI-RS for the given CSI-RS PDUs.
/// Each element of the list refers to a CSI-RS PDU with the same index.
static static_vector<re_pattern_list, MAX_CSI_RS_PDUS_PER_SLOT>
generate_csi_re_pattern_list(span<const fapi::dl_csi_rs_pdu> csi_rs_pdus, uint16_t cell_bandwidth_prb)
{
  static_vector<re_pattern_list, MAX_CSI_RS_PDUS_PER_SLOT> re_pattern_lst;

  for (const auto& csi_rs_pdu : csi_rs_pdus) {
    csi_rs_pattern pattern;
    get_csi_rs_pattern_from_fapi_pdu(pattern, csi_rs_pdu, cell_bandwidth_prb);

    auto& re_pat = re_pattern_lst.emplace_back();
    for (unsigned port = 0, nof_ports = pattern.prb_patterns.size(); port != nof_ports; ++port) {
      re_pat.merge(get_re_pattern_port(pattern, port));
    }
  }

  return re_pattern_lst;
}

bool fapi_to_phy_fastpath_translator::translate_dl_tti_pdus_to_phy_pdus(const fapi::dl_tti_request& msg)
{
  uint16_t    cell_bandwidth_prb = carrier_cfg.dl_grid_size;
  const auto& csi_re_patterns    = generate_csi_re_pattern_list(msg.csi_rs_pdus, cell_bandwidth_prb);

  for (const auto& csi_rs_pdu : msg.csi_rs_pdus) {
    if (csi_rs_pdu.type != csi_rs_type::CSI_RS_NZP && csi_rs_pdu.type != csi_rs_type::CSI_RS_ZP) {
      logger.warning("Sector#{}: Skipping DL_TTI.request: Only NZP-CSI-RS and ZP-CSI-RS PDU types are supported",
                     sector_id);

      return false;
    }
    // ZP-CSI does not need any further work to do.
    if (csi_rs_pdu.type == csi_rs_type::CSI_RS_ZP) {
      continue;
    }
    nzp_csi_rs_generator::config_t& csi_pdu = dl_pdus.csi_rs.emplace_back();
    convert_csi_rs_fapi_to_phy(csi_pdu, csi_rs_pdu, msg.slot, cell_bandwidth_prb);
    if (error_type<std::string> phy_csi_validator = dl_pdu_validator.is_valid(csi_pdu);
        !phy_csi_validator.has_value()) {
      logger.warning("Sector#{}: Skipping DL_TTI.request: NZP-CSI-RS PDU flagged as invalid by the Upper PHY with "
                     "the following error\n    {}",
                     sector_id,
                     phy_csi_validator.error());

      return false;
    }
  }

  for (const auto& pdcch_pdu : msg.pdcch_pdus) {
    // Create a pdcch_processor::pdu_t for the DCI in the PDCCH PDU.
    pdcch_processor::pdu_t& pdcch = dl_pdus.pdcch.emplace_back();
    convert_pdcch_fapi_to_phy(pdcch, pdcch_pdu, msg.slot, *pm_repo);
    if (error_type<std::string> phy_pdsch_validator = dl_pdu_validator.is_valid(pdcch);
        !phy_pdsch_validator.has_value()) {
      logger.warning("Sector#{}: Skipping DL_TTI.request: DL DCI PDU flagged as invalid by the "
                     "Upper PHY with the following error\n    {}",
                     sector_id,
                     phy_pdsch_validator.error());

      return false;
    }
  }

  for (const auto& pdsch_pdu : msg.pdsch_pdus) {
    pdsch_processor::pdu_t& pdsch = dl_pdus.pdsch.emplace_back();
    convert_pdsch_fapi_to_phy(pdsch, pdsch_pdu, msg.slot, csi_re_patterns, *pm_repo);
    if (error_type<std::string> phy_pdsch_validator = dl_pdu_validator.is_valid(pdsch, cell_bandwidth_prb);
        !phy_pdsch_validator.has_value()) {
      logger.warning("Sector#{}: Skipping DL_TTI.request: PDSCH PDU flagged as invalid by the Upper PHY with the "
                     "following error\n    {}",
                     sector_id,
                     phy_pdsch_validator.error());
      return false;
    }
  }

  for (const auto& ssb_pdu : msg.ssb_pdus) {
    ssb_processor::pdu_t& ssb = dl_pdus.ssb.emplace_back();
    convert_ssb_fapi_to_phy(ssb, ssb_pdu, msg.slot, scs_common);
    if (error_type<std::string> phy_ssb_validator = dl_pdu_validator.is_valid(ssb, cell_bandwidth_prb);
        !phy_ssb_validator.has_value()) {
      logger.warning("Sector#{}: Skipping DL_TTI.request: SSB PDU flagged as invalid by the Upper PHY with the "
                     "following error\n    {}",
                     sector_id,
                     phy_ssb_validator.error());

      return false;
    }
  }

  for (const auto& prs_pdu : msg.prs_pdus) {
    prs_generator_configuration& prs = dl_pdus.prs.emplace_back();
    convert_prs_fapi_to_phy(prs, prs_pdu, msg.slot, *pm_repo);
    if (error_type<std::string> phy_prs_validator = dl_pdu_validator.is_valid(prs); !phy_prs_validator.has_value()) {
      logger.warning("Sector#{}: Skipping DL_TTI.request: PRS PDU flagged as invalid by the Upper PHY with the "
                     "following error\n    {}",
                     sector_id,
                     phy_prs_validator.error());

      return false;
    }
  }

  return true;
}

void fapi_to_phy_fastpath_translator::send_dl_tti_request(const fapi::dl_tti_request& msg)
{
  slot_point  slot(msg.slot);
  slot_point  current_slot = get_current_slot();
  trace_point tp           = l1_dl_tracer.now();

  if (!pdsch_repository.empty()) {
    logger.warning("Sector#{}: Could not process '{}' PDSCH PDUs from the slot '{}'",
                   sector_id,
                   pdsch_repository.pdus.size(),
                   pdsch_repository.slot);
  }

  // Reset the repository.
  pdsch_repository.reset(slot);

  // Release the controller of the previous slot in case that it has not been released before. In case that it
  // already is released, this call will do nothing.
  slot_controller_mngr.release_controller(slot - 1);

  // Ignore messages that do not correspond to the current slot.
  if (!is_message_in_time(msg)) {
    logger.warning(
        "Sector#{}: Real-time failure in FAPI: Received late DL_TTI.request from slot {}", sector_id, msg.slot);
    // Raise out of sync error.
    error_notifier->on_error_indication(
        fapi::build_out_of_sync_error_indication(msg.slot, fapi::message_type_id::dl_tti_request, current_slot));
    general_critical_tracer << instant_trace_event{
        "dl_tti_req_late", instant_trace_event::cpu_scope::global, instant_trace_event::event_criticality::severe};
    return;
  }

  // Ignore FAPI request message when there are no PDUs to process.
  if (msg.empty()) {
    return;
  }

  // Get controller for the current slot.
  slot_based_upper_phy_controller& controller = slot_controller_mngr.get_controller(slot);
  // Check if the controller is valid.
  if (!controller.is_initialized()) {
    logger.warning("Sector#{}: Could not acquire downlink processor for slot {}", sector_id, msg.slot);
    // Raise out of sync error.
    error_notifier->on_error_indication(
        fapi::build_msg_error_indication(msg.slot, fapi::message_type_id::dl_tti_request));

    return;
  }

  // Keep the reused PDU buffer empty between requests.
  auto clear_pdus_on_exit = make_scope_exit([this]() { dl_pdus.clear(); });

  // Translate the downlink PDUs.
  if (!translate_dl_tti_pdus_to_phy_pdus(msg)) {
    // Raise invalid format error.
    error_notifier->on_error_indication(
        fapi::build_msg_error_indication(msg.slot, fapi::message_type_id::dl_tti_request));
    return;
  }

  // Process the PDUs.
  for (const auto& ssb : dl_pdus.ssb) {
    controller->process_ssb(ssb);
  }
  for (const auto& pdcch : dl_pdus.pdcch) {
    controller->process_pdcch(pdcch);
  }
  for (const auto& csi : dl_pdus.csi_rs) {
    controller->process_nzp_csi_rs(csi);
  }
  for (const auto& prs : dl_pdus.prs) {
    controller->process_prs(prs);
  }
  for (const auto& pdsch : dl_pdus.pdsch) {
    pdsch_repository.pdus.push_back(pdsch);
  }

  l1_dl_tracer << trace_event("dl_tti_request", tp);
}

/// Returns true if the given PUCCH PDU is valid, otherwise false.
static error_type<std::string> is_pucch_pdu_valid(const uplink_pdu_validator&                  ul_pdu_validator,
                                                  const uplink_pdu_slot_repository::pucch_pdu& ul_pdu)
{
  return std::visit([&ul_pdu_validator](const auto& config) { return ul_pdu_validator.is_valid(config); },
                    ul_pdu.config);
}

/// Returns a PRACH detector configuration for the given time-domain occasion of the PRACH buffer context.
static prach_detector::configuration get_prach_dectector_config_from(const prach_buffer_context& context,
                                                                     unsigned                    td_occasion)
{
  prach_detector::configuration config;
  config.root_sequence_index   = context.root_sequence_index;
  config.format                = context.format;
  config.restricted_set        = context.restricted_set;
  config.zero_correlation_zone = context.zero_correlation_zone;
  config.start_preamble_index  = context.start_preamble_index;
  config.nof_preamble_indices  = context.nof_preamble_indices;
  config.ra_scs                = to_ra_subcarrier_spacing(context.pusch_scs);
  if (config.format < prach_format_type::three) {
    config.ra_scs = prach_subcarrier_spacing::kHz1_25;
  } else if (config.format == prach_format_type::three) {
    config.ra_scs = prach_subcarrier_spacing::kHz5;
  }
  config.nof_rx_ports = context.ports.size();
  config.td_occasion  = td_occasion;

  return config;
}

/// Validates the time-domain occasions of the given PRACH buffer context.
static error_type<std::string> is_prach_context_valid(const uplink_pdu_validator& ul_pdu_validator,
                                                      const prach_buffer_context& context)
{
  if (context.nof_td_occasions == 0) {
    return make_unexpected("The PRACH PDU has no time-domain occasion.");
  }

  // Long preambles have a single occasion per PRACH slot (TS 38.211 Section 5.3.2).
  if (is_long_preamble(context.format) && (context.nof_td_occasions != 1)) {
    return make_unexpected(fmt::format("Long preamble PRACH PDUs have a single time-domain occasion (i.e., {}).",
                                       context.nof_td_occasions));
  }

  // The short preamble occasions must fit in the slot (TS 38.211 Section 5.3.2).
  if (is_short_preamble(context.format) &&
      (context.start_symbol + context.nof_td_occasions * get_preamble_duration(context.format) > MAX_NSYMB_PER_SLOT)) {
    return make_unexpected(fmt::format("The PRACH PDU time-domain occasions exceed the slot, start_symbol={} "
                                       "nof_td_occasions={} format={}.",
                                       context.start_symbol,
                                       context.nof_td_occasions,
                                       to_string(context.format)));
  }

  // The occasions differ only in td_occasion, which the validator bounds from above, so validating the last occasion
  // covers all of them.
  return ul_pdu_validator.is_valid(get_prach_dectector_config_from(context, context.nof_td_occasions - 1));
}

bool fapi_to_phy_fastpath_translator::translate_ul_tti_pdus_to_phy_pdus(const fapi::ul_tti_request& msg)
{
  for (const auto& prach_pdu : msg.prach_pdus) {
    prach_buffer_context& context = ul_pdus.prach.emplace_back();
    convert_prach_fapi_to_phy(context, prach_pdu, prach_cfg, carrier_cfg, prach_ports, msg.slot, sector_id);
    if (error_type<std::string> phy_prach_validation = is_prach_context_valid(ul_pdu_validator, context);
        !phy_prach_validation.has_value()) {
      logger.warning("Sector#{}: Skipping UL_TTI.request in slot: PRACH PDU flagged as invalid with the following "
                     "error\n    {}",
                     sector_id,
                     phy_prach_validation.error());

      return false;
    }
  }

  for (const auto& pucch_pdu : msg.pucch_pdus) {
    uplink_pdu_slot_repository::pucch_pdu& ul_pdu = ul_pdus.pucch.emplace_back();
    convert_pucch_fapi_to_phy(ul_pdu, pucch_pdu, msg.slot, carrier_cfg.num_rx_ant, ntn_k_mac_slots);
    if (error_type<std::string> phy_pucch_validation = is_pucch_pdu_valid(ul_pdu_validator, ul_pdu);
        !phy_pucch_validation.has_value()) {
      logger.warning("Sector#{}: Skipping UL_TTI.request: PUCCH PDU flagged as invalid by the Upper PHY with the "
                     "following error\n    {}",
                     sector_id,
                     phy_pucch_validation.error());

      return false;
    }
  }

  for (const auto& pusch_pdu : msg.pusch_pdus) {
    // The number of layers must match the number of DM-RS ports, as the PHY derives the layers from the ports.
    if (pusch_pdu.dmrs_ports.count() != pusch_pdu.num_layers) {
      logger.warning("Sector#{}: Skipping UL_TTI.request: PUSCH PDU number of layers (i.e., {}) does not match the "
                     "number of DM-RS ports (i.e., {}).",
                     sector_id,
                     pusch_pdu.num_layers,
                     pusch_pdu.dmrs_ports.count());
      return false;
    }

    uplink_pdu_slot_repository::pusch_pdu& ul_pdu = ul_pdus.pusch.emplace_back();
    if (error_type<std::string> conversion = convert_pusch_fapi_to_phy(
            ul_pdu, pusch_pdu, msg.slot, carrier_cfg.num_rx_ant, *part2_repo, ntn_k_mac_slots);
        !conversion.has_value()) {
      logger.warning("Sector#{}: Skipping UL_TTI.request: invalid PUSCH PDU with the following error\n    {}",
                     sector_id,
                     conversion.error());
      return false;
    }

    // Each FAPI PUSCH PDU carries a single UE. The buffers are not needed for the validation.
    pusch_processor::ue_specific_parameters ue_params = {
        .grant = ul_pdu.ues.front().grant, .rm_buffer = unique_rx_buffer(), .data = {}};
    if (error_type<std::string> phy_pusch_validator = ul_pdu_validator.is_valid(ul_pdu.common, {&ue_params, 1});
        !phy_pusch_validator.has_value()) {
      logger.warning("Sector#{}: Skipping UL_TTI.request: PUSCH PDU flagged as invalid by the Upper PHY with the "
                     "following error\n    {}",
                     sector_id,
                     phy_pusch_validator.error());
      return false;
    }
  }

  for (const auto& srs_pdu : msg.srs_pdus) {
    uplink_pdu_slot_repository::srs_pdu& ul_pdu = ul_pdus.srs.emplace_back();
    convert_srs_fapi_to_phy(ul_pdu, srs_pdu, sector_id, carrier_cfg.num_rx_ant, msg.slot, ntn_k_mac_slots);
    if (error_type<std::string> srs_validation = ul_pdu_validator.is_valid(ul_pdu.config);
        !srs_validation.has_value()) {
      logger.warning("Sector#{}: Skipping UL_TTI.request: SRS PDU flagged as invalid with the following error\n    {}",
                     sector_id,
                     srs_validation.error());
      return false;
    }
  }

  return true;
}

void fapi_to_phy_fastpath_translator::send_ul_tti_request(const fapi::ul_tti_request& msg)
{
  // :TODO: check the messages order. Do this in a different class.
  slot_point  slot(msg.slot);
  slot_point  current_slot = get_current_slot();
  trace_point tp           = l1_ul_tracer.now();

  // Release the controller of the previous slot in case that it has not been released before. In case that it
  // already is released, this call will do nothing.
  slot_controller_mngr.release_controller(slot - 1);

  // Ignore messages that do not correspond to the current slot.
  if (!is_message_in_time(msg)) {
    logger.warning(
        "Sector#{}: Real-time failure in FAPI: Received late UL_TTI.request from slot {}", sector_id, msg.slot);
    // Raise out of sync error.
    error_notifier->on_error_indication(
        fapi::build_out_of_sync_error_indication(msg.slot, fapi::message_type_id::ul_tti_request, current_slot));
    general_critical_tracer << instant_trace_event{
        "ul_tti_req_late", instant_trace_event::cpu_scope::global, instant_trace_event::event_criticality::severe};
    return;
  }

  // No PDUs to process.
  if (msg.empty() && !allow_request_on_empty_ul_tti) {
    return;
  }

  // Obtain the PDU repository for the message slot.
  unique_uplink_pdu_slot_repository ul_pdu_slot_repository = ul_pdu_repository.get_pdu_slot_repository(slot);

  // Verify UL PDU repository is valid.
  if (!ul_pdu_slot_repository.is_valid()) {
    logger.warning("Sector#{}: Real-time failure in FAPI: UL processor is busy for slot {}", sector_id, msg.slot);
    // Raise out of sync error.
    error_notifier->on_error_indication(
        fapi::build_msg_error_indication(msg.slot, fapi::message_type_id::ul_tti_request));
    general_critical_tracer << instant_trace_event{
        "ul_tti_req_busy", instant_trace_event::cpu_scope::global, instant_trace_event::event_criticality::severe};
    return;
  }

  // Keep the reused PDU buffer empty between requests.
  auto clear_pdus_on_exit = make_scope_exit([this]() { ul_pdus.clear(); });

  if (!translate_ul_tti_pdus_to_phy_pdus(msg)) {
    // Raise invalid format error.
    error_notifier->on_error_indication(
        fapi::build_msg_error_indication(msg.slot, fapi::message_type_id::ul_tti_request));
    return;
  }

  // Process the PRACHs.
  for (const auto& context : ul_pdus.prach) {
    ul_request_processor.process_prach_request(context);
  }

  if (!allow_request_on_empty_ul_tti && ul_pdus.pusch.empty() && ul_pdus.pucch.empty() && ul_pdus.srs.empty()) {
    return;
  }

  // Add the PUCCH, PUSCH and SRS PDUs to the repository for later processing.
  for (const auto& pdu : ul_pdus.pusch) {
    ul_pdu_slot_repository->add_pusch_pdu(pdu);
  }
  for (const auto& pdu : ul_pdus.pucch) {
    ul_pdu_slot_repository->add_pucch_pdu(pdu);
  }
  for (const auto& pdu : ul_pdus.srs) {
    ul_pdu_slot_repository->add_srs_pdu(pdu);
  }

  // Release repository and obtain uplink resource grid - it ensures that the uplink processing associated with the
  // slot is ready when the UL request reaches the RU.
  shared_resource_grid ul_rg = ul_pdu_slot_repository.release();

  // Prepare the capture uplink slot context.
  resource_grid_context rg_context;
  rg_context.slot   = slot;
  rg_context.sector = sector_id;

  // Abort UL processing for this slot if the resource grid is not available.
  if (OCUDU_UNLIKELY(!ul_rg)) {
    logger.warning(
        "Sector#{}: Failed to allocate UL resource grid for UL_TTI.request from slot {}", sector_id, msg.slot);
    // Raise out of message transmit error.
    error_notifier->on_error_indication(
        fapi::build_msg_error_indication(msg.slot, fapi::message_type_id::ul_tti_request));
    l1_ul_tracer << instant_trace_event{"ul_tti_failed_grid", instant_trace_event::cpu_scope::global};
    return;
  }

  // Request to capture uplink slot.
  ul_request_processor.process_uplink_slot_request(rg_context, ul_rg);
  l1_ul_tracer << trace_event("ul_tti_request", tp);
}

void fapi_to_phy_fastpath_translator::send_ul_dci_request(const fapi::ul_dci_request& msg)
{
  slot_point  current_slot = get_current_slot();
  trace_point tp           = l1_ul_tracer.now();

  // Ignore messages that do not correspond to the current slot.
  if (!is_message_in_time(msg)) {
    logger.warning(
        "Sector#{}: Real-time failure in FAPI: Received UL_DCI.request message from slot {}", sector_id, msg.slot);
    // Raise invalid sfn error.
    error_notifier->on_error_indication(
        fapi::build_invalid_sfn_error_indication(msg.slot, fapi::message_type_id::ul_dci_request, current_slot));
    general_critical_tracer << instant_trace_event{
        "ul_dci_req_late", instant_trace_event::cpu_scope::global, instant_trace_event::event_criticality::severe};
    return;
  }

  if (msg.pdus.empty()) {
    return;
  }

  static_vector<pdcch_processor::pdu_t, MAX_UL_PDCCH_PDUS_PER_SLOT> pdus;
  for (const auto& pdu : msg.pdus) {
    // Create a pdcch_processor::pdu_t for the DCI in the PDCCH PDU.
    pdcch_processor::pdu_t& pdcch_pdu = pdus.emplace_back();
    convert_pdcch_fapi_to_phy(pdcch_pdu, pdu.pdu, msg.slot, *pm_repo);
    if (!dl_pdu_validator.is_valid(pdcch_pdu)) {
      logger.warning("Sector#{}: Skipping UL_DCI.request: UL DCI PDU flagged as invalid by the Upper PHY", sector_id);
      // Raise invalid format error.
      error_notifier->on_error_indication(fapi::build_msg_ul_dci_error_indication(msg.slot));
      return;
    }
  }

  slot_point                       slot(msg.slot);
  slot_based_upper_phy_controller& controller = slot_controller_mngr.get_controller(slot);
  // Check if the controller is valid.
  if (!controller.is_initialized()) {
    logger.warning("Sector#{}: Could not acquire downlink processor for slot {}", sector_id, msg.slot);
    // Raise out of sync error.
    error_notifier->on_error_indication(fapi::build_msg_ul_dci_error_indication(msg.slot));

    return;
  }
  for (const auto& pdcch_pdu : pdus) {
    controller->process_pdcch(pdcch_pdu);
  }

  l1_ul_tracer << trace_event("ul_dci_request", tp);
}

void fapi_to_phy_fastpath_translator::send_tx_data_request(const fapi::tx_data_request& msg)
{
  slot_point  current_slot = get_current_slot();
  trace_point tp           = l1_dl_tracer.now();

  // Ignore messages that do not correspond to the current slot.
  if (!is_message_in_time(msg)) {
    logger.warning("Sector#{}: Real-time failure in FAPI: Received TX_Data.request from slot {}", sector_id, msg.slot);
    // Raise invalid sfn error.
    error_notifier->on_error_indication(
        fapi::build_invalid_sfn_error_indication(msg.slot, fapi::message_type_id::tx_data_request, current_slot));
    general_critical_tracer << instant_trace_event{
        "tx_data_req_late", instant_trace_event::cpu_scope::global, instant_trace_event::event_criticality::severe};

    pdsch_repository.clear();

    return;
  }

  // One TX_DATA.request per slot carries a TB for each codeword of every stored PDSCH PDU.
  unsigned expected_tb_count = 0;
  for (const auto& pdu : pdsch_repository.pdus) {
    expected_tb_count += pdu.codewords.size();
  }
  if (msg.pdus.size() != expected_tb_count) {
    logger.warning("Sector#{}: Invalid TX_Data.request. Message contains '{}' payload PDUs but expected '{}'",
                   sector_id,
                   msg.pdus.size(),
                   expected_tb_count);
    // Raise invalid format error.
    error_notifier->on_error_indication(fapi::build_msg_tx_error_indication(msg.slot));

    pdsch_repository.clear();

    return;
  }

  // Check that the slot of the TX_Data.request matches the slot of the PDSCH PDUs stored.
  slot_point slot(msg.slot);
  if (slot != pdsch_repository.slot) {
    logger.warning(
        "Sector#{}: Received a TX_Data.request message for slot '{}' that does not match slot '{}' of the previous "
        "DL_TTI.request message",
        sector_id,
        slot,
        pdsch_repository.slot);

    pdsch_repository.clear();

    return;
  }

  // Message with no PDUs.
  if (msg.pdus.empty()) {
    // Check the repo for PDUs
    if (!pdsch_repository.pdus.empty()) {
      logger.warning("Sector#{}: Invalid TX_Data.request. Number of PDUs does not match repository size", sector_id);

      // Raise invalid format error.
      error_notifier->on_error_indication(fapi::build_msg_tx_error_indication(msg.slot));

      pdsch_repository.clear();
    }
    return;
  }

  // Skip message if there are no PDSCH PDUs inside the repository. This may be caused by an unsupported PDU in the
  // DL_TTI.request.
  if (pdsch_repository.empty()) {
    logger.warning("Sector#{}: Invalid TX_Data.request. Empty PDU repository", sector_id);

    // Raise invalid format error.
    error_notifier->on_error_indication(fapi::build_msg_tx_error_indication(msg.slot));
    return;
  }

  slot_based_upper_phy_controller& controller = slot_controller_mngr.get_controller(slot);
  // Check if the controller is valid.
  if (!controller.is_initialized()) {
    logger.warning("Sector#{}: Could not acquire downlink processor for slot {}", sector_id, msg.slot);
    // Raise out of sync error.
    error_notifier->on_error_indication(fapi::build_msg_tx_error_indication(msg.slot));

    return;
  }

  // Validate codeword ordering against the stored PDSCH PDUs before dispatching any of them.
  unsigned tb_idx = 0;
  for (const auto& pdsch : pdsch_repository.pdus) {
    for (unsigned cw = 0, nof_cws = pdsch.codewords.size(); cw != nof_cws; ++cw, ++tb_idx) {
      if (msg.pdus[tb_idx].cw_index != cw) {
        logger.warning("Sector#{}: Invalid TX_Data.request. Expected codeword '{}' at PDU '{}' but got '{}'",
                       sector_id,
                       cw,
                       tb_idx,
                       msg.pdus[tb_idx].cw_index);
        error_notifier->on_error_indication(fapi::build_msg_tx_error_indication(msg.slot));
        pdsch_repository.clear();
        return;
      }
    }
  }

  tb_idx = 0;
  for (const auto& pdsch : pdsch_repository.pdus) {
    static_vector<shared_transport_block, pdsch_processor::MAX_NOF_TRANSPORT_BLOCKS> tbs;
    for (unsigned cw = 0, nof_cws = pdsch.codewords.size(); cw != nof_cws; ++cw, ++tb_idx) {
      tbs.push_back(msg.pdus[tb_idx].pdu);
    }
    controller->process_pdsch(std::move(tbs), pdsch);
  }

  // All the PDSCH PDUs have been processed. Clear the repository.
  pdsch_repository.clear();

  l1_dl_tracer << trace_event("tx_data_request", tp);
}
void fapi_to_phy_fastpath_translator::on_last_message(slot_point slot)
{
  slot_controller_mngr.release_controller(slot);
}

void fapi_to_phy_fastpath_translator::handle_new_slot(slot_point slot)
{
  trace_point tp = l1_common_tracer.now();

  update_current_slot(slot);

  // Update the logger context.
  logger.set_context(slot.sfn(), slot.slot_index());

  l1_common_tracer << trace_event("handle_new_slot", tp);
}

template <typename T>
bool fapi_to_phy_fastpath_translator::is_message_in_time(const T& msg) const
{
  slot_point msg_slot(msg.slot);
  slot_point current_slot         = get_current_slot();
  slot_point last_allowed_message = current_slot - int(nof_slots_request_headroom);

  return last_allowed_message <= msg_slot && msg_slot <= current_slot;
}

fapi_to_phy_fastpath_translator::slot_based_upper_phy_controller&
fapi_to_phy_fastpath_translator::slot_based_upper_phy_controller_manager::get_controller(slot_point slot)
{
  if (auto& controller_slot = controller(slot); controller_slot.is_initialized()) {
    return controller_slot;
  }

  return acquire_controller(slot);
}

void fapi_to_phy_fastpath_translator::slot_based_upper_phy_controller_manager::release_controller(slot_point slot)
{
  controller(slot) = slot_based_upper_phy_controller();
}

fapi_to_phy_fastpath_translator::slot_based_upper_phy_controller&
fapi_to_phy_fastpath_translator::slot_based_upper_phy_controller_manager::acquire_controller(slot_point slot)
{
  controller(slot) = slot_based_upper_phy_controller(dl_processor_pool, rg_pool, slot, sector_id, logger);

  return controller(slot);
}

fapi_to_phy_fastpath_translator::slot_based_upper_phy_controller_manager::slot_based_upper_phy_controller_manager(
    downlink_processor_pool& dl_processor_pool_,
    resource_grid_pool&      rg_pool_,
    unsigned                 sector_id_,
    unsigned                 nof_slots_request_headroom,
    ocudulog::basic_logger&  logger_) :
  dl_processor_pool(dl_processor_pool_),
  rg_pool(rg_pool_),
  sector_id(sector_id_),
  // The manager should be able to manage the current slot plus the requests headroom size.
  controllers(nof_slots_request_headroom + 1U),
  logger(logger_)
{
}

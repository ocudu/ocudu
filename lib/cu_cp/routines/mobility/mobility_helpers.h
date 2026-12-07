// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "../../ue_manager/ue_manager_impl.h"
#include "../../up_resource_manager/up_resource_manager_impl.h"
#include "../../xnap_repository.h"
#include "ocudu/cu_cp/cu_cp_intra_cu_ho_types.h"
#include "ocudu/e1ap/cu_cp/e1ap_cu_cp_bearer_context_update.h"
#include "ocudu/f1ap/cu_cp/f1ap_cu_ue_context_update.h"

namespace ocudu {
namespace ocucp {

/// Merges the source DRB-to-QoS-flow mapping and PDCP SN lengths from AS-Config into the handover association,
/// as per TS 38.331, Section 11.2.3.
void merge_old_drb_association_from_as_config(up_old_drb_association&       old_drb_association,
                                              const byte_buffer&            rrc_handover_preparation_information,
                                              const ocudulog::basic_logger& logger);

/// Decodes capabilities forwarded in HandoverPreparationInformation, as per TS 38.331, Section 11.2.2.
std::optional<rrc_ue_capabilities_t> decode_handover_capabilities(const byte_buffer& container);

/// \brief Gets the masterCellGroup of the source's AS-Config, embedded in the RRC HandoverPreparationInformation. The
/// AS-Config carries the radio resource configuration as used in the source cell (TS 38.331 section 11.2.2).
/// \return The packed CellGroupConfig, or an empty buffer if the AS-Config does not contain it.
byte_buffer get_master_cell_group_from_as_config(const byte_buffer&            rrc_handover_preparation_information,
                                                 const ocudulog::basic_logger& logger);

/// \brief Gets the measConfig of the source's AS-Config, embedded in the RRC HandoverPreparationInformation.
///
/// The UE keeps its measurement configuration across a handover, so the target generates its measConfig as a delta to
/// it (TS 38.331 section 11.2.2). Only the parts needed for that are decoded: the measurement object, report config and
/// measurement ids, and the SSB frequency and cells of the NR measurement objects.
/// \return The measurement configuration of the source, or std::nullopt if the AS-Config does not contain it.
std::optional<rrc_meas_cfg> get_meas_config_from_as_config(const byte_buffer& rrc_handover_preparation_information,
                                                           const ocudulog::basic_logger& logger);

/// \brief Handle UE context setup response from target DU and prefills the Bearer context modification.
bool handle_context_setup_response(cu_cp_intra_cu_handover_response&         response_msg,
                                   e1ap_bearer_context_modification_request& bearer_context_modification_request,
                                   const f1ap_ue_context_setup_response&     target_ue_context_setup_response,
                                   up_config_update&                         next_config,
                                   const ocudulog::basic_logger&             logger,
                                   bool                                      reestablish_pdcp);

/// \brief Handler Bearer context modification response from CU-UP and prefill UE context modification for source DU.
bool handle_bearer_context_modification_response(
    cu_cp_intra_cu_handover_response&                response_msg,
    f1ap_ue_context_modification_request&            source_ue_context_mod_request,
    const e1ap_bearer_context_modification_response& bearer_context_modification_response,
    up_config_update&                                next_config,
    const ocudulog::basic_logger&                    logger);

/// \brief Gets T304 from the plain RRCReconfiguration prepared for a CHO candidate.
/// \return T304, or std::nullopt if the message has no reconfigurationWithSync.
std::optional<std::chrono::milliseconds> get_t304_from_cho_rrc_recfg(const byte_buffer& packed_rrc_recfg);

/// \brief Cancel each non-winning CHO candidate. Intra-CU candidates have their RRC reconfiguration transaction
/// cancelled so the waiting target routine self-releases. Inter-CU candidates are cancelled via Xn when xnap_db is
/// provided. Candidates with invalid ue_index and candidates aliasing the source UE are always skipped.
/// \param[in] source_ue              Source UE holding the CHO context with candidates.
/// \param[in] ue_mng                 UE manager for intra-CU candidate lookups.
/// \param[in] xnap_db                Xn repository for inter-CU cancel; pass nullptr to skip Xn cancellation.
/// \param[in] winner_ue_index        UE index of the intra-CU winner to exclude. Pass invalid to not skip by index.
/// \param[in] winner_cgi             Target cell of the inter-CU winner to exclude. Pass nullopt to not skip by cell.
/// Identified by cell rather than by peer XNAP UE ID, which is only unique per Xn interface: two candidates at
/// different peers commonly hold the same ID, and skipping by ID would then skip both.
/// \return Number of candidates cancelled.
unsigned cancel_cho_candidates(cu_cp_ue&                          source_ue,
                               ue_manager&                        ue_mng,
                               xnap_repository*                   xnap_db         = nullptr,
                               cu_cp_ue_index_t                   winner_ue_index = cu_cp_ue_index_t::invalid,
                               std::optional<nr_cell_global_id_t> winner_cgi      = std::nullopt);

/// Fills the source CU-UP Bearer Context Modification Request of an inter-CU handover, as per TS 38.300,
/// Section 9.2.3.2.3.
e1ap_bearer_context_modification_request fill_source_bearer_context_modification_request(
    cu_cp_ue_index_t           ue_index,
    const up_resource_manager& up_mng,
    const std::map<pdu_session_id_t, cu_cp_data_forwarding_info_from_target_ng_ran_node>&
                            data_forwarding_info_from_target,
    ocudulog::basic_logger& logger);

} // namespace ocucp
} // namespace ocudu

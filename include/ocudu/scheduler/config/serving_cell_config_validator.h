// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/dmrs/dmrs_uplink_config.h"
#include "ocudu/ran/tdd/tdd_ul_dl_config.h"
#include "ocudu/ran/uci/uci_configuration.h"
#include "ocudu/scheduler/config/bwp_configuration.h"
#include "ocudu/scheduler/config/pucch_resource_builder_params.h"
#include "ocudu/scheduler/config/serving_cell_config.h"
#include "ocudu/support/config/validator_result.h"

namespace ocudu {

struct cell_csi_rrm_config;

namespace config_validators {

/// \brief Validates PDCCH Config in \c sched_ue_creation_request_message used to create a UE.
/// \param[in] ue_cell_cfg UE serving cell configuration to be validated.
/// \param[in] dl_cfg_common Cell DL common configuration.
/// \return In case an invalid parameter is detected, returns a string containing an error message.
validator_result validate_pdcch_cfg(const serving_cell_config& ue_cell_cfg, const dl_config_common& dl_cfg_common);

/// \brief Validates PUSCH Config in \c sched_ue_creation_request_message used to create a UE.
/// \param[in] ul_config Uplink configuration to be validated.
/// \param[in] has_csi determines whether the cell configures CSI.
/// \return In case an invalid parameter is detected, returns a string containing an error message.
validator_result validate_pusch_cfg(const uplink_config&      ul_config,
                                    const uci_on_pusch&       uci_cfg,
                                    const dmrs_uplink_config& dmrs_cfg,
                                    bool                      has_csi);

/// \brief Validates SRS Config in \c sched_ue_creation_request_message used to create a UE.
/// \param[in] ue_cell_cfg UE serving cell configuration to be validated.
/// \param[in] ul_bwp_crbs UL BWP CRB interval.
/// \param[in] dl_data_to_ul_ack Cell list of k1 values.
/// \return In case an invalid parameter is detected, returns a string containing an error message.
validator_result validate_srs_cfg(const serving_cell_config& ue_cell_cfg,
                                  crb_interval               ul_bwp_crbs,
                                  span<const uint8_t>        dl_data_to_ul_ack);

/// Validates the NZP-CSI-RS Resource list in \c serving_cell_config passed to a UE.
validator_result validate_nzp_csi_rs_list(span<const nzp_csi_rs_resource>               nzp_csi_rs_list,
                                          const std::optional<tdd_ul_dl_config_common>& tdd_cfg_common);

/// \brief Validates the CSI-MeasConfig of a UE, and checks it against the ZP-CSI-RS resources of the cell.
///
/// The DU builds these from the cell configuration. Thus, the DU calls this function once per cell, with the default
/// UE configuration of the cell.
/// \param[in] ue_cell_cfg UE serving cell configuration, which holds the CSI-MeasConfig to be validated.
/// \param[in] cell_csi CSI-RS parameters of the cell, which hold the ZP-CSI-RS resources.
/// \param[in] tdd_cfg_common TDD configuration, if any.
/// \return In case an invalid parameter is detected, returns a string containing an error message.
validator_result validate_csi_meas_cfg(const serving_cell_config&                    ue_cell_cfg,
                                       const cell_csi_rrm_config&                    cell_csi,
                                       const std::optional<tdd_ul_dl_config_common>& tdd_cfg_common,
                                       const ul_config_common&                       ul_cfg_common);

} // namespace config_validators
} // namespace ocudu

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "ocudu/fapi_adaptor/precoding_codebook_mapper.h"
#include "ocudu/fapi_adaptor/precoding_codebook_repository.h"
#include "ocudu/ran/antenna_topology.h"
#include <memory>

namespace ocudu {
namespace fapi_adaptor {

/// \brief Gets the PMI codebook configuration of the precoding matrix tables for the given transmit antennas.
///
/// One and two ports use their own codebooks. Four or more ports use the Type I single-panel mode 1 codebook, with
/// the panel configuration given by \ref get_single_panel_config. Type II PMIs are sent as explicit weights and do not
/// use the tables.
///
/// \param[in] topology  Transmit antenna topology.
/// \param[in] nof_ports Number of transmit antenna ports.
/// \remark An error is reported if no codebook is defined for the antennas.
pmi_codebook_config get_pmi_codebook_config(antenna_topology topology, unsigned nof_ports);

/// \brief Generates the precoding codebook mapper and repository.
///
/// The codebook gives the precoding that the user equipment reports. The topology gives the antenna array that
/// transmits it. Both must describe the same number of antenna ports.
std::pair<std::unique_ptr<precoding_codebook_mapper>, std::unique_ptr<precoding_codebook_repository>>
generate_precoding_codebooks(const pmi_codebook_config& codebook_config, antenna_topology topology, unsigned sector_id);

} // namespace fapi_adaptor
} // namespace ocudu

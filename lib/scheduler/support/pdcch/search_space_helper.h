// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ran/pdcch/search_space.h"
#include "ocudu/scheduler/result/dci_info.h"

namespace ocudu {
namespace pdcch_helper {

/// Checks whether a DCI DL format is supported by the provided SearchSpace.
inline bool search_space_supports_dci_dl_format(const search_space_configuration& ss_cfg, dci_dl_format dci_fmt)
{
  if (ss_cfg.is_common_search_space()) {
    const auto& cmn_dci_fmt =
        std::get<search_space_configuration::common_dci_format>(ss_cfg.get_monitored_dci_formats());
    switch (dci_fmt) {
      case dci_dl_format::f1_0:
        return cmn_dci_fmt.f0_0_and_f1_0;
      case dci_dl_format::f1_1:
        return false;
      case dci_dl_format::f2_0:
        return cmn_dci_fmt.f2_0;
      default:
        report_fatal_error("DCI format {} not supported for common SearchSpace", fmt::underlying(dci_fmt));
    }
  }

  const auto& ue_dci_fmt =
      std::get<search_space_configuration::ue_specific_dci_format>(ss_cfg.get_monitored_dci_formats());
  switch (dci_fmt) {
    case dci_dl_format::f1_0:
      return ue_dci_fmt == search_space_configuration::ue_specific_dci_format::f0_0_and_f1_0;
    case dci_dl_format::f1_1:
      return ue_dci_fmt == search_space_configuration::ue_specific_dci_format::f0_1_and_1_1;
    default:
      report_fatal_error("DCI format {} not supported for UE-dedicated SearchSpace", fmt::underlying(dci_fmt));
  }
  return false;
}

/// \brief Gets DL DCI format type to use based on SearchSpace configuration.
/// \param[in] ss_cfg SearchSpace Configuration.
/// \return DL DCI format.
inline dci_dl_format get_dl_dci_format(const search_space_configuration& ss_cfg)
{
  if (ss_cfg.is_common_search_space()) {
    const auto& common_dci_fmt =
        std::get<search_space_configuration::common_dci_format>(ss_cfg.get_monitored_dci_formats());
    if (common_dci_fmt.f0_0_and_f1_0) {
      return dci_dl_format::f1_0;
    }
    // TODO: Handle DCI Formats 2_0, 2_1, 2_2, 2_3 under Common SearchSpace.
    report_fatal_error("Unsupported DL DCI format");
  }

  const auto& uss_dci_fmt =
      std::get<search_space_configuration::ue_specific_dci_format>(ss_cfg.get_monitored_dci_formats());
  switch (uss_dci_fmt) {
    case search_space_configuration::ue_specific_dci_format::f0_0_and_f1_0:
      return dci_dl_format::f1_0;
    case search_space_configuration::ue_specific_dci_format::f0_1_and_1_1:
      return dci_dl_format::f1_1;
  }
  report_fatal_error("Unsupported DL DCI format");
}

/// \brief Gets UL DCI format type to use based on SearchSpace configuration.
/// \param[in] ss_cfg SearchSpace Configuration.
/// \return UL DCI format.
inline dci_ul_format get_ul_dci_format(const search_space_configuration& ss_cfg)
{
  if (ss_cfg.is_common_search_space()) {
    const auto& common_dci_fmt =
        std::get<search_space_configuration::common_dci_format>(ss_cfg.get_monitored_dci_formats());
    if (common_dci_fmt.f0_0_and_f1_0) {
      return dci_ul_format::f0_0;
    }
    // TODO: Handle DCI Formats 2_0, 2_1, 2_2, 2_3 under Common SearchSpace.
    report_fatal_error("Unsupported UL DCI format");
  }

  const auto& uss_dci_fmt =
      std::get<search_space_configuration::ue_specific_dci_format>(ss_cfg.get_monitored_dci_formats());
  switch (uss_dci_fmt) {
    case search_space_configuration::ue_specific_dci_format::f0_0_and_f1_0:
      return dci_ul_format::f0_0;
    case search_space_configuration::ue_specific_dci_format::f0_1_and_1_1:
      return dci_ul_format::f0_1;
  }
  report_fatal_error("Unsupported UL DCI format");
}

/// \brief Helper function to check whether a SearchSpace PDCCH is monitored by the UE for a given slot, as per
/// TS 38.213, section 10.1.
///
/// \param sl Slot in which the SearchSpace is being monitored.
/// \param ss_cfg SearchSpace configuration.
/// \param ssb_idx SS/PBCH block index. This selects the SS/PBCH block whose monitoring occasion
/// is used for SearchSpace#0, which has one monitoring occasion per SS/PBCH block (TS 38.213,
/// clause 13); ignored for any other SearchSpace.
/// clause 13), and this selects it; ignored for any other SearchSpace.
/// \return true if the SearchSpace is being monitored. False, otherwise.
inline bool is_pdcch_monitoring_active(slot_point sl, const search_space_configuration& ss_cfg, unsigned ssb_idx = 0)
{
  const unsigned slot_offset = sl.count() % ss_cfg.get_monitoring_slot_periodicity();
  const unsigned window_start =
      ss_cfg.is_search_space0() ? ss_cfg.get_monitoring_slot_offset(ssb_idx) : ss_cfg.get_monitoring_slot_offset();
  const unsigned window_end = (window_start + ss_cfg.get_duration()) % ss_cfg.get_monitoring_slot_periodicity();

  // Checks whether slot_offset falls [window_start, window_end), taking into account the wrap-around of "window_end".
  if (window_start < window_end) {
    return slot_offset >= window_start and slot_offset < window_end;
  }
  return slot_offset >= window_start or slot_offset < window_end;
}

} // namespace pdcch_helper
} // namespace ocudu

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/ngap/ngap_metrics.h"
#include "ocudu/ran/gnb_du_id.h"
#include "ocudu/rrc/rrc_metrics.h"
#include "ocudu/rrc/rrc_ue.h"

namespace ocudu {

/// CU-CP Metrics report.
struct cu_cp_metrics_report {
  struct ue_info {
    /// Current C-RNTI of the UE.
    rnti_t rnti;
    /// ID of the DU the UE is connected to.
    gnb_du_id_t du_id;
    /// PCI of the UE's PCell.
    pci_t pci;
    /// RRC connection state of the UE.
    ocucp::rrc_state rrc_connection_state;
  };

  struct cell_info {
    nr_cell_global_id_t cgi;
    pci_t               pci;
  };

  struct du_info {
    /// ID of the DU connected to the CU-CP.
    gnb_du_id_t            id;
    std::vector<cell_info> cells;
    rrc_du_metrics         rrc_metrics;
  };

  std::vector<ue_info>        ues;
  std::vector<du_info>        dus;
  std::vector<ngap_info>      ngaps;
  mobility_management_metrics mobility;
};

/// Interface used by the CU-CP to report metrics.
class cu_cp_metrics_report_notifier
{
public:
  virtual ~cu_cp_metrics_report_notifier() = default;

  /// \brief Used to notify a new metrics report.
  virtual void notify_metrics_report_request(const cu_cp_metrics_report& report) = 0;
};

inline std::string format_rrc_metrics(const std::vector<cu_cp_metrics_report::du_info>& report,
                                      const mobility_management_metrics&                mobility_metrics)
{
  fmt::memory_buffer buffer;

  for (const auto& du_info : report) {
    // Log RRC metrics.
    fmt::format_to(std::back_inserter(buffer), "[");
    fmt::format_to(std::back_inserter(buffer), " gnb_du_id={}", to_underlying(du_info.id));

    fmt::format_to(std::back_inserter(buffer),
                   " mean_nof_rrc_connections={} max_nof_rrc_connections={} mean_nof_inactive_rrc_connections={} "
                   "max_nof_inactive_rrc_connections={}",
                   du_info.rrc_metrics.mean_nof_rrc_connections,
                   du_info.rrc_metrics.max_nof_rrc_connections,
                   du_info.rrc_metrics.mean_nof_inactive_rrc_connections,
                   du_info.rrc_metrics.max_nof_inactive_rrc_connections);

    fmt::format_to(std::back_inserter(buffer), " attempted_rrc_connection_establishments=[");
    unsigned cause_index = 0;
    for (const auto& cause_count : du_info.rrc_metrics.attempted_rrc_connection_establishments) {
      fmt::format_to(std::back_inserter(buffer),
                     " {}={}",
                     du_info.rrc_metrics.attempted_rrc_connection_establishments.get_cause(cause_index),
                     cause_count);

      ++cause_index;
    }
    fmt::format_to(std::back_inserter(buffer), " ]");

    fmt::format_to(std::back_inserter(buffer), " successful_rrc_connection_establishments=[");
    cause_index = 0;
    for (const auto& cause_count : du_info.rrc_metrics.successful_rrc_connection_establishments) {
      fmt::format_to(std::back_inserter(buffer),
                     " {}={}",
                     du_info.rrc_metrics.successful_rrc_connection_establishments.get_cause(cause_index),
                     cause_count);
      ++cause_index;
    }
    fmt::format_to(std::back_inserter(buffer), " ]");

    fmt::format_to(std::back_inserter(buffer), " failed_rrc_connection_establishments=[");
    cause_index = 0;
    for (const auto& cause_count : du_info.rrc_metrics.failed_rrc_connection_establishments) {
      fmt::format_to(std::back_inserter(buffer),
                     " {}={}",
                     du_info.rrc_metrics.failed_rrc_connection_establishments.get_cause(cause_index),
                     cause_count);
      ++cause_index;
    }
    fmt::format_to(std::back_inserter(buffer), " ]");

    fmt::format_to(std::back_inserter(buffer),
                   " idle_state_rrc_release_messages={}",
                   du_info.rrc_metrics.idle_state_rrc_release_messages);

    if (du_info.rrc_metrics.mean_rrc_connection_setup_time.has_value() and
        du_info.rrc_metrics.max_rrc_connection_setup_time.has_value()) {
      fmt::format_to(std::back_inserter(buffer),
                     " mean_rrc_connection_setup_time={}ms max_rrc_connection_setup_time={}ms",
                     du_info.rrc_metrics.mean_rrc_connection_setup_time->count(),
                     du_info.rrc_metrics.max_rrc_connection_setup_time->count());
    }

    fmt::format_to(
        std::back_inserter(buffer),
        " attempted_rrc_connection_reestablishments={} successful_rrc_connection_reestablishments_with_ue_context={} "
        "successful_rrc_connection_reestablishments_without_ue_context={} "
        "attempted_rrc_connection_reestablishments_followed_by_rrc_setup={}",
        du_info.rrc_metrics.attempted_rrc_connection_reestablishments,
        du_info.rrc_metrics.successful_rrc_connection_reestablishments_with_ue_context,
        du_info.rrc_metrics.successful_rrc_connection_reestablishments_without_ue_context,
        du_info.rrc_metrics.attempted_rrc_connection_reestablishments_followed_by_rrc_setup);

    fmt::format_to(std::back_inserter(buffer), " attempted_rrc_connection_resumes=[");
    cause_index = 0;
    for (const auto& cause_count : du_info.rrc_metrics.attempted_rrc_connection_resumes) {
      fmt::format_to(std::back_inserter(buffer),
                     " {}={}",
                     du_info.rrc_metrics.attempted_rrc_connection_resumes.get_cause(cause_index),
                     cause_count);

      ++cause_index;
    }
    fmt::format_to(std::back_inserter(buffer), " ]");

    fmt::format_to(std::back_inserter(buffer), " successful_rrc_connection_resumes=[");
    cause_index = 0;
    for (const auto& cause_count : du_info.rrc_metrics.successful_rrc_connection_resumes) {
      fmt::format_to(std::back_inserter(buffer),
                     " {}={}",
                     du_info.rrc_metrics.successful_rrc_connection_resumes.get_cause(cause_index),
                     cause_count);
      ++cause_index;
    }
    fmt::format_to(std::back_inserter(buffer), " ]");

    fmt::format_to(std::back_inserter(buffer), " successful_rrc_connection_resumes_with_fallback=[");
    cause_index = 0;
    for (const auto& cause_count : du_info.rrc_metrics.successful_rrc_connection_resumes_with_fallback) {
      fmt::format_to(std::back_inserter(buffer),
                     " {}={}",
                     du_info.rrc_metrics.successful_rrc_connection_resumes_with_fallback.get_cause(cause_index),
                     cause_count);
      ++cause_index;
    }
    fmt::format_to(std::back_inserter(buffer), " ]");

    fmt::format_to(std::back_inserter(buffer), " rrc_connection_resumes_followed_by_network_release=[");
    cause_index = 0;
    for (const auto& cause_count : du_info.rrc_metrics.rrc_connection_resumes_followed_by_network_release) {
      fmt::format_to(std::back_inserter(buffer),
                     " {}={}",
                     du_info.rrc_metrics.rrc_connection_resumes_followed_by_network_release.get_cause(cause_index),
                     cause_count);
      ++cause_index;
    }
    fmt::format_to(std::back_inserter(buffer), " ]");

    fmt::format_to(std::back_inserter(buffer), " rrc_connection_resumes_followed_by_suspension=[");
    cause_index = 0;
    for (const auto& cause_count : du_info.rrc_metrics.rrc_connection_resumes_followed_by_suspension) {
      fmt::format_to(std::back_inserter(buffer),
                     " {}={}",
                     du_info.rrc_metrics.rrc_connection_resumes_followed_by_suspension.get_cause(cause_index),
                     cause_count);
      ++cause_index;
    }
    fmt::format_to(std::back_inserter(buffer), " ]");

    fmt::format_to(std::back_inserter(buffer), " attempted_rrc_connection_resumes_followed_by_rrc_setup=[");
    cause_index = 0;
    for (const auto& cause_count : du_info.rrc_metrics.attempted_rrc_connection_resumes_followed_by_rrc_setup) {
      fmt::format_to(std::back_inserter(buffer),
                     " {}={}",
                     du_info.rrc_metrics.attempted_rrc_connection_resumes_followed_by_rrc_setup.get_cause(cause_index),
                     cause_count);
      ++cause_index;
    }
    fmt::format_to(std::back_inserter(buffer), " ]");

    fmt::format_to(std::back_inserter(buffer),
                   " nof_eps_fallback_redirections={}",
                   du_info.rrc_metrics.nof_eps_fallback_redirections);

    fmt::format_to(std::back_inserter(buffer), " ],");
  }

  fmt::format_to(std::back_inserter(buffer),
                 " nof_intra_gnb_handover_preparations_requested={} nof_successful_intra_gnb_handover_preparations={}",
                 mobility_metrics.nof_intra_gnb_handover_preparations_requested,
                 mobility_metrics.nof_successful_intra_gnb_handover_preparations);
  fmt::format_to(std::back_inserter(buffer),
                 " nof_handover_executions_requested={} nof_successful_handover_executions={}",
                 mobility_metrics.nof_handover_executions_requested,
                 mobility_metrics.nof_successful_handover_executions);
  if (mobility_metrics.mean_intra_gnb_handover_execution_time.has_value() and
      mobility_metrics.max_intra_gnb_handover_execution_time.has_value()) {
    fmt::format_to(std::back_inserter(buffer),
                   " mean_intra_gnb_handover_execution_time={}ms max_intra_gnb_handover_execution_time={}ms",
                   mobility_metrics.mean_intra_gnb_handover_execution_time->count(),
                   mobility_metrics.max_intra_gnb_handover_execution_time->count());
  }
  fmt::format_to(std::back_inserter(buffer),
                 " nof_ues_configured_with_intra_gnb_cho={} nof_successful_intra_gnb_cho_executions={}",
                 mobility_metrics.nof_ues_configured_with_intra_gnb_cho,
                 mobility_metrics.nof_successful_intra_gnb_cho_executions);

  return to_c_str(buffer);
}

} // namespace ocudu

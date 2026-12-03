// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ocudu/adt/stable_id_map.h"
#include "ocudu/scheduler/result/csi_rs_info.h"
#include "ocudu/scheduler/result/detail/sched_pdu_types.h"
#include "ocudu/scheduler/result/pdcch_info.h"
#include "ocudu/scheduler/result/pdsch_info.h"
#include "ocudu/scheduler/result/prach_info.h"
#include "ocudu/scheduler/result/prs_info.h"
#include "ocudu/scheduler/result/pucch_info.h"
#include "ocudu/scheduler/result/pusch_info.h"
#include "ocudu/scheduler/result/srs_info.h"

namespace ocudu {

/// Scheduler decision made for DL in a given slot.
struct dl_sched_result {
  /// Number of DL symbols active for this slot.
  unsigned nof_dl_symbols = 0;
  /// Allocated DL PDCCHs. Includes both SIB, RAR and Data PDCCHs.
  pooled_pdu_list<pdcch_dl_information> dl_pdcchs;
  /// Allocated UL PDCCHs.
  pooled_pdu_list<pdcch_ul_information> ul_pdcchs;
  /// Allocation of SSB and SIBs.
  dl_broadcast_allocation bc;
  /// Allocation of dedicated RARs.
  pooled_pdu_list<rar_information> rar_grants;
  /// Allocation of Paging messages.
  static_vector<dl_paging_allocation, MAX_PAGING_PDUS_PER_SLOT> paging_grants;
  /// Allocation of dedicated UE messages.
  pooled_pdu_list<dl_msg_alloc> ue_grants;
  /// Allocation of CSI-RS messages.
  pooled_pdu_list<csi_rs_info> csi_rs;
  /// Allocation of DL-PRS transmission occasions.
  static_vector<prs_info, MAX_PRS_PDUS_PER_SLOT> prs;
};

/// Scheduler decision made for UL in a given slot.
struct ul_sched_result {
  /// Number of UL symbols active for this slot.
  unsigned nof_ul_symbols = 0;
  /// PUSCH grants allocated in the current slot.
  pooled_pdu_list<ul_sched_info> puschs;
  /// PRACH occasions within the given slot.
  static_vector<prach_occasion_info, MAX_PRACH_OCCASIONS_PER_SLOT> prachs;
  /// PUCCH grants allocated in the current slot.
  stable_id_map<pucch_info> pucchs;
  /// SRS grants allocated in the current slot.
  static_vector<srs_info, MAX_SRS_PDUS_PER_SLOT> srss;
};

/// Failed allocation attempts in a given slot.
struct failed_alloc_attempts {
  /// Number of failed DL PDCCH allocation attempts (common and UE-dedicated SearchSpaces).
  uint16_t dl_pdcch = 0;
  /// Number of failed UL PDCCH allocation attempts (common and UE-dedicated SearchSpaces).
  uint16_t ul_pdcch = 0;
  /// Number of failed DL PDCCH allocation attempts in common SearchSpaces. Subset of \c dl_pdcch.
  uint16_t common_dl_pdcch = 0;
  /// Number of failed UL PDCCH allocation attempts in common SearchSpaces. Subset of \c ul_pdcch.
  uint16_t common_ul_pdcch = 0;
  /// Number of failed UCI allocation attempts.
  uint16_t uci = 0;
  /// Number of fallback DL grants dropped because the common HARQ-ACK PUCCH collided on every candidate k1.
  uint16_t fallback_uci_allocs = 0;
};

/// Scheduler decision made for DL and UL in a given slot.
struct sched_result {
  /// Whether the scheduling for the given slot was successful.
  bool success;
  /// DL allocations for the given slot.
  dl_sched_result dl;
  /// UL allocations for the given slot.
  ul_sched_result ul;
  /// Information about failed allocation attempts for the given slot.
  failed_alloc_attempts failed_attempts;
};

} // namespace ocudu

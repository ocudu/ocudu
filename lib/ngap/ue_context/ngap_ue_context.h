// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "ngap_ue_logger.h"
#include "ngap_ue_transaction_manager.h"
#include "ocudu/ngap/ngap.h"
#include "ocudu/ngap/ngap_ran_ue_id_allocator.h"
#include "ocudu/ngap/ngap_types.h"
#include "ocudu/support/timers.h"
#include <unordered_map>

namespace ocudu::ocucp {

struct ngap_ue_ids {
  cu_cp_ue_index_t  ue_index  = cu_cp_ue_index_t::invalid;
  const ran_ue_id_t ran_ue_id = ran_ue_id_t::invalid;
  amf_ue_id_t       amf_ue_id = amf_ue_id_t::invalid;
};

struct ngap_ue_context {
  ngap_ue_ids             ue_ids;
  ngap_cu_cp_ue_notifier* ue = nullptr;

  /// GUAMI of the AMF that serves the UE (TS 38.413 section 9.3.3.3).
  std::optional<guami_t> serving_guami;
  /// True while a new AMF can take over the UE association (TS 38.413 sections 8.6.2.2 and 8.3.1.2): this NGAP sent
  /// the INITIAL UE MESSAGE of the UE, and the UE got no INITIAL CONTEXT SETUP REQUEST yet.
  bool take_over_allowed = false;
  /// Allowed NSSAI of the UE (TS 38.413 section 9.3.1.31).
  std::vector<s_nssai_t> allowed_nssai;
  /// Maximum number of buffered UL NAS messages that wait for the AMF UE NGAP ID (implementation-defined).
  static constexpr size_t max_nof_pending_ul_nas_msgs = 8;
  /// UL NAS messages that the UE sent before the AMF sent the AMF UE NGAP ID (TS 38.413 sections 8.6.2.2 and 8.6.3.1).
  std::vector<cu_cp_ul_nas_transport> pending_ul_nas_msgs;

  unique_timer request_pdu_session_timer;
  /// Releases the UE locally if the AMF doesn't answer the UE CONTEXT RELEASE REQUEST (implementation-defined).
  unique_timer release_request_timer;
  /// Whether the pending UE CONTEXT RELEASE REQUEST has the cause user inactivity, for which the AMF can keep the UE.
  bool release_request_due_to_user_inactivity = false;

  bool                                                       release_requested                     = false;
  bool                                                       release_scheduled                     = false;
  std::optional<cu_cp_core_network_assist_info_for_inactive> core_network_assist_info_for_inactive = std::nullopt;
  /// Last Redirection for Voice EPS Fallback from the AMF (TS 38.413 section 9.3.1.116).
  std::optional<cu_cp_redirection_voice_fallback> redirection_voice_fallback;
  cu_cp_rrc_inactive_transition_report_request    rrc_inactive_transition_report_request =
      cu_cp_rrc_inactive_transition_report_request::cancel_report;
  byte_buffer last_pdu_session_resource_modify_request; // To check if a received modify request is a duplicate
  // Declare the logger before the transaction manager. Destroying "ev_mng" cancels its pending transactions, which
  // resumes the awaiting procedures from within the destructor, and those procedures log the cancellation.
  ngap_ue_logger              logger;
  ngap_ue_transaction_manager ev_mng;

  ngap_ue_context(cu_cp_ue_index_t        ue_index_,
                  ran_ue_id_t             ran_ue_id_,
                  ngap_cu_cp_ue_notifier& ue_notifier_,
                  timer_factory&          timers_) :
    ue_ids({ue_index_, ran_ue_id_}), ue(&ue_notifier_), logger("NGAP", {ue_index_, ran_ue_id_}), ev_mng(timers_)
  {
    request_pdu_session_timer = timers_.create_timer();
    release_request_timer     = timers_.create_timer();
  }

  [[nodiscard]] ngap_cu_cp_ue_notifier* get_cu_cp_ue() const { return ue; }
};

class ngap_ue_context_list
{
public:
  ngap_ue_context_list(timer_factory timers_, ngap_ran_ue_id_allocator& ran_ue_ids_, ocudulog::basic_logger& logger_) :
    timers(timers_), ran_ue_ids(ran_ue_ids_), logger(logger_)
  {
  }

  ~ngap_ue_context_list()
  {
    // Free the RAN UE NGAP IDs of the remaining UEs for the other NGAP instances.
    for (const auto& ue : ues) {
      ran_ue_ids.remove(ue.first);
    }
  }

  /// \brief Checks whether a UE with the given RAN UE ID exists.
  /// \param[in] ran_ue_id The RAN UE ID used to find the UE.
  /// \return True when a UE for the given RAN UE ID exists, false otherwise.
  bool contains(ran_ue_id_t ran_ue_id) const { return ues.find(ran_ue_id) != ues.end(); }

  /// \brief Checks whether a UE with the given UE index exists.
  /// \param[in] ue_index The UE index used to find the UE.
  /// \return True when a UE for the given UE index exists, false otherwise.
  bool contains(cu_cp_ue_index_t ue_index) const
  {
    if (ue_index_to_ran_ue_id.find(ue_index) == ue_index_to_ran_ue_id.end()) {
      return false;
    }
    if (ues.find(ue_index_to_ran_ue_id.at(ue_index)) == ues.end()) {
      return false;
    }
    return true;
  }

  /// \brief Checks whether a UE with the given AMF UE ID exists.
  /// \param[in] amf_ue_id The AMF UE ID used to find the UE.
  /// \return True when a UE for the given AMF UE ID exists, false otherwise.
  bool contains(amf_ue_id_t amf_ue_id) const
  {
    if (amf_ue_id_to_ran_ue_id.find(amf_ue_id) == amf_ue_id_to_ran_ue_id.end()) {
      return false;
    }
    if (ues.find(amf_ue_id_to_ran_ue_id.at(amf_ue_id)) == ues.end()) {
      return false;
    }
    return true;
  }

  ngap_ue_context& operator[](ran_ue_id_t ran_ue_id)
  {
    ocudu_assert(ues.find(ran_ue_id) != ues.end(), "ran_ue={}: NGAP UE context not found", fmt::underlying(ran_ue_id));
    return ues.at(ran_ue_id);
  }

  ngap_ue_context& operator[](cu_cp_ue_index_t ue_index)
  {
    ocudu_assert(
        ue_index_to_ran_ue_id.find(ue_index) != ue_index_to_ran_ue_id.end(), "ue={}: RAN-UE-ID not found", ue_index);
    ocudu_assert(ues.find(ue_index_to_ran_ue_id.at(ue_index)) != ues.end(),
                 "ran_ue={}: NGAP UE context not found",
                 fmt::underlying(ue_index_to_ran_ue_id.at(ue_index)));
    return ues.at(ue_index_to_ran_ue_id.at(ue_index));
  }

  ngap_ue_context& operator[](amf_ue_id_t amf_ue_id)
  {
    ocudu_assert(amf_ue_id_to_ran_ue_id.find(amf_ue_id) != amf_ue_id_to_ran_ue_id.end(),
                 "amf_ue={}: RAN-UE-ID not found",
                 amf_ue_id);
    ocudu_assert(ues.find(amf_ue_id_to_ran_ue_id.at(amf_ue_id)) != ues.end(),
                 "ran_ue={}: NGAP UE context not found",
                 fmt::underlying(amf_ue_id_to_ran_ue_id.at(amf_ue_id)));
    return ues.at(amf_ue_id_to_ran_ue_id.at(amf_ue_id));
  }

  ngap_ue_context* find(ran_ue_id_t ran_ue_id)
  {
    auto it = ues.find(ran_ue_id);
    if (it == ues.end()) {
      return nullptr;
    }
    return &it->second;
  }

  const ngap_ue_context* find(ran_ue_id_t ran_ue_id) const
  {
    auto it = ues.find(ran_ue_id);
    if (it == ues.end()) {
      return nullptr;
    }
    return &it->second;
  }

  ngap_ue_context* find(amf_ue_id_t amf_ue_id)
  {
    if (amf_ue_id_to_ran_ue_id.find(amf_ue_id) == amf_ue_id_to_ran_ue_id.end()) {
      return nullptr;
    }
    return find(amf_ue_id_to_ran_ue_id.at(amf_ue_id));
  }

  const ngap_ue_context* find(amf_ue_id_t amf_ue_id) const
  {
    if (amf_ue_id_to_ran_ue_id.find(amf_ue_id) == amf_ue_id_to_ran_ue_id.end()) {
      return nullptr;
    }
    return find(amf_ue_id_to_ran_ue_id.at(amf_ue_id));
  }

  ngap_ue_context& add_ue(cu_cp_ue_index_t ue_index, ran_ue_id_t ran_ue_id, ngap_cu_cp_ue_notifier& ue_notifier)
  {
    ocudu_assert(ue_index != cu_cp_ue_index_t::invalid, "Invalid ue_index={}", ue_index);
    ocudu_assert(ran_ue_id != ran_ue_id_t::invalid, "Invalid ran_ue={}", fmt::underlying(ran_ue_id));

    logger.debug("ue={} ran_ue={}: NGAP UE context created", ue_index, fmt::underlying(ran_ue_id));
    ues.emplace(std::piecewise_construct,
                std::forward_as_tuple(ran_ue_id),
                std::forward_as_tuple(ue_index, ran_ue_id, ue_notifier, timers));
    ue_index_to_ran_ue_id.emplace(ue_index, ran_ue_id);
    ran_ue_ids.add(ran_ue_id);
    return ues.at(ran_ue_id);
  }

  /// \brief Sets the AMF-UE-ID of a UE.
  /// \param[in] ran_ue_id The RAN-UE-ID of the UE to update.
  /// \param[in] amf_ue_id The AMF-UE-ID to set.
  /// \return False if another UE already holds the AMF-UE-ID, in which case the UE is left unchanged. True otherwise.
  bool update_amf_ue_id(ran_ue_id_t ran_ue_id, amf_ue_id_t amf_ue_id)
  {
    ocudu_assert(amf_ue_id != amf_ue_id_t::invalid, "Invalid amf_ue={}", amf_ue_id);
    ocudu_assert(ran_ue_id != ran_ue_id_t::invalid, "Invalid ran_ue={}", fmt::underlying(ran_ue_id));
    ocudu_assert(ues.find(ran_ue_id) != ues.end(), "ran_ue={}: NGAP UE context not found", fmt::underlying(ran_ue_id));

    auto& ue = ues.at(ran_ue_id);

    if (ue.ue_ids.amf_ue_id == amf_ue_id) {
      // If the AMF-UE-ID is already set, we don't want to change it.
      return true;
    }

    if (amf_ue_id_to_ran_ue_id.find(amf_ue_id) != amf_ue_id_to_ran_ue_id.end()) {
      // The lookup holds one UE per AMF-UE-ID, so two UEs must not share it.
      ue.logger.log_warning("Cannot set AMF-UE-NGAP-ID={}. Cause: Already in use by ran_ue={}",
                            amf_ue_id,
                            fmt::underlying(amf_ue_id_to_ran_ue_id.at(amf_ue_id)));
      return false;
    }

    if (ue.ue_ids.amf_ue_id == amf_ue_id_t::invalid) {
      // If it was not set before, we add it.
      ue.logger.log_debug("Setting AMF-UE-NGAP-ID={}", amf_ue_id);
      ue.ue_ids.amf_ue_id = amf_ue_id;
      amf_ue_id_to_ran_ue_id.emplace(amf_ue_id, ran_ue_id);
    } else if (ue.ue_ids.amf_ue_id != amf_ue_id) {
      // If it was set before, we update it.
      amf_ue_id_t old_amf_ue_id = ue.ue_ids.amf_ue_id;
      ue.logger.log_info("Updating AMF-UE-NGAP-ID={}", amf_ue_id);
      ue.ue_ids.amf_ue_id = amf_ue_id;
      amf_ue_id_to_ran_ue_id.emplace(amf_ue_id, ran_ue_id);
      amf_ue_id_to_ran_ue_id.erase(old_amf_ue_id);
    }

    ue.logger.set_prefix({ue.ue_ids.ue_index, ran_ue_id, amf_ue_id});
    return true;
  }

  void
  update_ue_index(cu_cp_ue_index_t new_ue_index, cu_cp_ue_index_t old_ue_index, ngap_cu_cp_ue_notifier& new_ue_notifier)
  {
    ocudu_assert(new_ue_index != cu_cp_ue_index_t::invalid, "Invalid new_ue_index={}", new_ue_index);
    ocudu_assert(old_ue_index != cu_cp_ue_index_t::invalid, "Invalid old_ue_index={}", old_ue_index);
    ocudu_assert(ue_index_to_ran_ue_id.find(old_ue_index) != ue_index_to_ran_ue_id.end(),
                 "ue={}: RAN-UE-ID not found",
                 old_ue_index);

    ran_ue_id_t ran_ue_id = ue_index_to_ran_ue_id.at(old_ue_index);

    ocudu_assert(ues.find(ran_ue_id) != ues.end(), "ran_ue={}: NGAP UE context not found", fmt::underlying(ran_ue_id));

    // Update UE context.
    ues.at(ran_ue_id).ue_ids.ue_index = new_ue_index;
    ues.at(ran_ue_id).ue              = &new_ue_notifier;

    // Update lookups.
    ue_index_to_ran_ue_id.emplace(new_ue_index, ran_ue_id);
    ue_index_to_ran_ue_id.erase(old_ue_index);

    ues.at(ran_ue_id).logger.set_prefix(
        {ues.at(ran_ue_id).ue_ids.ue_index, ran_ue_id, ues.at(ran_ue_id).ue_ids.amf_ue_id});

    ues.at(ran_ue_id).logger.log_debug("Updated UE index from ue_index={}", old_ue_index);
  }

  void remove_ue_context(cu_cp_ue_index_t ue_index)
  {
    ocudu_assert(ue_index != cu_cp_ue_index_t::invalid, "Invalid ue_index={}", ue_index);

    if (ue_index_to_ran_ue_id.find(ue_index) == ue_index_to_ran_ue_id.end()) {
      logger.warning("ue={}: RAN-UE-ID not found", ue_index);
      return;
    }

    // Remove UE from lookup.
    ran_ue_id_t ran_ue_id = ue_index_to_ran_ue_id.at(ue_index);
    ue_index_to_ran_ue_id.erase(ue_index);

    if (ues.find(ran_ue_id) == ues.end()) {
      logger.warning("ran_ue={}: NGAP UE context not found", fmt::underlying(ran_ue_id));
      return;
    }

    ues.at(ran_ue_id).logger.log_debug("Removing NGAP UE context");

    ues.at(ran_ue_id).request_pdu_session_timer.stop();
    ues.at(ran_ue_id).release_request_timer.stop();

    if (ues.at(ran_ue_id).ue_ids.amf_ue_id != amf_ue_id_t::invalid) {
      amf_ue_id_to_ran_ue_id.erase(ues.at(ran_ue_id).ue_ids.amf_ue_id);
    }
    ues.erase(ran_ue_id);
    ran_ue_ids.remove(ran_ue_id);
  }

  /// A UE context that is removed from the lookups, but not destroyed.
  using detached_ue_context = std::unordered_map<ran_ue_id_t, ngap_ue_context>::node_type;

  /// \brief Removes the UE context from the lookups without destroying it.
  ///
  /// Procedures of the UE can still refer to the UE context. The caller destroys the returned node after them.
  /// \return The node that holds the UE context, or an empty node if no UE context has the RAN UE NGAP ID.
  detached_ue_context detach_ue_context(ran_ue_id_t ran_ue_id)
  {
    auto it = ues.find(ran_ue_id);
    if (it == ues.end()) {
      return {};
    }

    it->second.logger.log_debug("Detaching NGAP UE context");
    it->second.request_pdu_session_timer.stop();
    it->second.release_request_timer.stop();
    ue_index_to_ran_ue_id.erase(it->second.ue_ids.ue_index);
    if (it->second.ue_ids.amf_ue_id != amf_ue_id_t::invalid) {
      amf_ue_id_to_ran_ue_id.erase(it->second.ue_ids.amf_ue_id);
    }
    ran_ue_ids.remove(ran_ue_id);
    return ues.extract(it);
  }

  size_t size() const { return ues.size(); }

  /// Returns the next RAN-UE-ID that no NGAP instance of the CU-CP uses.
  ran_ue_id_t allocate_ran_ue_id() { return ran_ue_ids.allocate(); }

private:
  timer_factory             timers;
  ngap_ran_ue_id_allocator& ran_ue_ids;
  ocudulog::basic_logger&   logger;

  // Note: Given that UEs will self-remove from the map, we don't want to destructor to clear the lookups beforehand.
  std::unordered_map<cu_cp_ue_index_t, ran_ue_id_t> ue_index_to_ran_ue_id;  // indexed by ue_index
  std::unordered_map<amf_ue_id_t, ran_ue_id_t>      amf_ue_id_to_ran_ue_id; // indexed by amf_ue_id_t
  std::unordered_map<ran_ue_id_t, ngap_ue_context>  ues;                    // indexed by ran_ue_id_t
};

} // namespace ocudu::ocucp

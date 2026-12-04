// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "cu_cp_ue_impl.h"
#include "ue_metrics_handler.h"
#include "ocudu/cu_cp/ue_configuration.h"
#include <set>

namespace ocudu::ocucp {

/// Configuration of the UE manager.
struct ue_manager_config {
  gnb_id_t                                        gnb_id;
  uint32_t                                        max_nof_ues;
  std::unordered_map<five_qi_t, cu_cp_qos_config> drb_config;
  uint8_t                                         max_nof_drbs_per_ue;
  security::preferred_integrity_algorithms        int_algo_pref_list;
  security::preferred_ciphering_algorithms        enc_algo_pref_list;
  bool                                            enable_rrc_metrics;
  ue_configuration                                ue;
};

/// Dependencies of the UE manager.
struct ue_manager_dependencies {
  timer_manager&          timers;
  task_executor&          cu_cp_executor;
  ocudulog::basic_logger& logger;
};

class ue_manager : public ue_metrics_handler
{
public:
  ue_manager(const ue_manager_config& cfg, const ue_manager_dependencies& dependencies);

  /// Stop UE activity.
  void stop();

  /// \brief Remove the UE context with the given UE index.
  /// \param[in] ue_index Index of the UE to be removed.
  void remove_ue(cu_cp_ue_index_t ue_index);

  /// \brief Sets the given PLMN.
  /// \param[in] ue_index Index of the UE to be removed.
  /// \param[in] plmn PLMN to set.
  bool set_plmn(cu_cp_ue_index_t ue_index, const plmn_identity& plmn);

  /// \brief Add PLMNs to block and reject new UE connections for these.
  /// \param[in] plmns PLMN identities of UEs to be rejected.
  void add_blocked_plmns(const std::vector<plmn_identity>& plmns);

  /// \brief Remove blocked PLMNs and re-allow new UE connections for these.
  /// \param[in] plmns PLMN identities of the UEs to be allowed again.
  void remove_blocked_plmns(const std::vector<plmn_identity>& plmns);

  /// \brief Find the UEs that the given AMF serves.
  /// \param[in] amf_index Index of the AMF that serves the UEs.
  /// \return Vector of pointers to the found UEs.
  std::vector<cu_cp_ue*> find_ues(cu_cp_amf_index_t amf_index);

  /// \brief Find the UEs that the given CU-UP serves.
  /// \param[in] cu_up_index Index of the CU-UP that serves the UEs.
  /// \return Vector of pointers to the found UEs.
  std::vector<cu_cp_ue*> find_ues(cu_cp_cu_up_index_t cu_up_index);

  /// \brief Find the UEs whose primary cell is the given cell (identified by serving DU and PCI).
  /// \param[in] du_index Index of the DU serving the cell.
  /// \param[in] pci PCI of the cell.
  /// \return Vector of pointers to the found UEs.
  std::vector<cu_cp_ue*> find_ues(cu_cp_du_index_t du_index, pci_t pci);

  /// \brief Get the UE index of the UE.
  /// \param[in] pci The PCI of the cell the UE is/was connected to.
  /// \param[in] c_rnti The RNTI of the UE.
  cu_cp_ue_index_t get_ue_index(pci_t pci, rnti_t c_rnti);

  /// \brief Get the UE index of the UE.
  /// \param[in] full_i_rnti The Full-I-RNTI of the UE.
  cu_cp_ue_index_t get_ue_index(full_i_rnti_t full_i_rnti);

  /// \brief Get the UE index of the UE.
  /// \param[in] short_i_rnti The Short-I-RNTI of the UE.
  cu_cp_ue_index_t get_ue_index(short_i_rnti_t short_i_rnti);

  /// \brief Set the UE with the given UE index to inactive state.
  /// \param[in] ue_index Index of the UE to be set to inactive.
  /// \return The Full- and Short-I-RNTI assigned to the UE for resumption, or std::nullopt if not applicable.
  std::optional<i_rntis_t> set_inactive(cu_cp_ue_index_t ue_index);

  /// \brief Set the UE with the given UE index to active state.
  /// \param[in] ue_index Index of the UE to be set to active.
  void set_active(cu_cp_ue_index_t ue_index);

  /// \brief Get the Full-I-RNTI assigned to the UE with the given UE index.
  /// \param[in] ue_index Index of the UE.
  /// \return The Full-I-RNTI assigned to the UE, or std::nullopt if not applicable.
  std::optional<full_i_rnti_t> get_full_i_rnti(cu_cp_ue_index_t ue_index);

  /// \brief Get the CU-CP UE configuration stored in the UE manager.
  /// \return The CU-CP UE configuration.
  const ue_configuration& get_ue_config() const { return ue_config; }

  /// \brief Get the number of UEs.
  /// \return Number of UEs.
  size_t get_nof_ues() const { return ues.size(); }

  /// Common methods.

  /// \brief Find the UE with the given UE index.
  /// \param[in] ue_index Index of the UE to be found.
  /// \return Pointer to the UE if found, nullptr otherwise.
  cu_cp_ue* find_ue(cu_cp_ue_index_t ue_index);

  /// \brief Get the UE task scheduler of the specified UE, even if the DU UE context is not created.
  /// \param[in] ue_index Index of the UE.
  /// \return Pointer to the UE task scheduler if found, nullptr otherwise.
  ue_task_scheduler* find_ue_task_scheduler(cu_cp_ue_index_t ue_index);

  /// DU processor methods.

  /// \brief Add a UE context to the CU-CP.
  /// \param[in] du_index Index of the DU the UE is connected to.
  /// \return The UE index of the added UE. If the UE context couldn't be created, cu_cp_ue_index_t::invalid is
  /// returned. Note: No admission control is performed in this function, so the returned UE index may be valid even if
  /// the UE cannot be served.
  cu_cp_ue_index_t add_ue(cu_cp_du_index_t du_index);

  /// \brief Check if the UE admission limit has been reached.
  /// \note Admission is split from add_ue(). Callers should evaluate this function in conjunction with add_ue(),
  /// typically before and immediately after add_ue().
  /// \return True if the UE admission limit has been reached, false otherwise.
  bool ue_admission_limit_reached() const;

  /// \brief Update the context of the UE.
  /// \param[in] ue_index Index of the UE.
  /// \param[in] du_id The gNB-DU ID of the DU the UE is connected to.
  /// \param[in] pci The PCI of the cell the UE is connected to.
  /// \param[in] rnti The RNTI of the UE.
  /// \param[in] pcell_index The index of the PCell the UE is connected to.
  /// \return True if the update was successful, false otherwise.
  bool update_ue_context(cu_cp_ue_index_t                   ue_index,
                         gnb_du_id_t                        du_id,
                         pci_t                              pci,
                         rnti_t                             rnti,
                         du_cell_index_t                    pcell_index,
                         std::optional<nr_cell_global_id_t> cgi = std::nullopt);

  /// \brief Find the UE with the given UE index, that DU context is set up.
  /// \param[in] ue_index Index of the UE to be found.
  /// \return Pointer to the DU UE if found, nullptr otherwise.
  cu_cp_ue* find_du_ue(cu_cp_ue_index_t ue_index);

  /// \brief Get the number of UEs connected to a specific DU.
  /// \return Number of UEs.
  size_t get_nof_du_ues(cu_cp_du_index_t du_index) const;

  // CU-CP UE manager methods.

  /// \brief Get the NGAP to RRC UE adapter of the UE.
  ngap_rrc_ue_adapter& get_ngap_rrc_ue_adapter(cu_cp_ue_index_t ue_index)
  {
    ocudu_assert(ue_index != cu_cp_ue_index_t::invalid, "Invalid ue_index={}", ue_index);
    ocudu_assert(ues.find(ue_index) != ues.end(), "UE with ue_index={} does not exist", ue_index);

    return ues.at(ue_index).get_ngap_rrc_ue_adapter();
  }

  /// Gets the RRC UE NGAP adapter for the given UE index.
  rrc_ue_ngap_adapter& get_rrc_ue_ngap_adapter(cu_cp_ue_index_t ue_index)
  {
    ocudu_assert(ue_index != cu_cp_ue_index_t::invalid, "Invalid ue_index={}", ue_index);
    ocudu_assert(ues.find(ue_index) != ues.end(), "UE with ue_index={} does not exist", ue_index);

    return ues.at(ue_index).get_rrc_ue_ngap_adapter();
  }

  /// Gets the RRC UE CU-CP adapter for the given UE index.
  rrc_ue_cu_cp_adapter& get_rrc_ue_cu_cp_adapter(cu_cp_ue_index_t ue_index)
  {
    ocudu_assert(ue_index != cu_cp_ue_index_t::invalid, "Invalid ue_index={}", ue_index);
    ocudu_assert(ues.find(ue_index) != ues.end(), "UE with ue_index={} does not exist", ue_index);

    return ues.at(ue_index).get_rrc_ue_cu_cp_adapter();
  }

  // See interface for documentation.
  std::vector<cu_cp_metrics_report::ue_info> handle_ue_metrics_report_request() const override;

  /// Returns the UE task scheduler manager.
  ue_task_scheduler_manager& get_task_sched() { return ue_task_scheds; }

  /// Gets the cell MEAS manager UE context for the given UE index.
  cell_meas_manager_ue_context& get_measurement_context(cu_cp_ue_index_t ue_index)
  {
    ocudu_assert(ue_index != cu_cp_ue_index_t::invalid, "Invalid ue_index={}", ue_index);
    ocudu_assert(ues.find(ue_index) != ues.end(), "UE with ue_index={} does not exist", ue_index);

    return ues.at(ue_index).get_meas_context();
  }

protected:
  cu_cp_ue_index_t next_ue_index = cu_cp_ue_index_t::min;
  i_rntis_t        next_i_rntis;

private:
  /// \brief Get the next available UE index.
  /// \return The UE index.
  cu_cp_ue_index_t allocate_ue_index();

  /// Increases the next UE index.
  void increase_next_ue_index()
  {
    next_ue_index = (next_ue_index == cu_cp_ue_index_t::max) ? cu_cp_ue_index_t::min
                                                             : uint_to_ue_index(to_underlying(next_ue_index) + 1);
  }

  /// \brief Get the next available Full- and Short-I-RNTI.
  /// \return The Full- and Short-I-RNTI if available, std::nullopt otherwise.
  std::optional<i_rntis_t> allocate_i_rntis();

  /// Increases the given full I-RNTI.
  void increase_full_i_rnti(full_i_rnti_t& full_i_rnti) const
  {
    // Count the UE reference up, wrapping around at the width the I-RNTI profile leaves for it and keeping the node
    // identifier.
    const uint32_t next_ue_ref =
        full_i_rnti.ue_ref() == full_i_rnti_t::max_ue_ref(full_i_rnti.profile()) ? 0 : full_i_rnti.ue_ref() + 1;
    full_i_rnti = full_i_rnti_t{full_i_rnti.profile(), full_i_rnti.node_id(), next_ue_ref};
  }

  /// Increases the given short I-RNTI.
  void increase_short_i_rnti(short_i_rnti_t& short_i_rnti) const
  {
    const uint32_t next_ue_ref =
        short_i_rnti.ue_ref() == short_i_rnti_t::max_ue_ref(short_i_rnti.profile()) ? 0 : short_i_rnti.ue_ref() + 1;
    short_i_rnti = short_i_rnti_t{short_i_rnti.profile(), short_i_rnti.node_id(), next_ue_ref};
  }

  const bool                    enable_rrc_metrics;
  const ue_configuration        ue_config;
  const up_resource_manager_cfg up_config;
  const security_manager_config sec_config;
  const uint32_t                max_nof_ues;

  timer_manager&          timers;
  task_executor&          cu_cp_executor;
  ocudulog::basic_logger& logger;

  /// Manager of UE task schedulers.
  ue_task_scheduler_manager ue_task_scheds;

  /// Container of UE contexts handled by the CU-CP.
  std::unordered_map<cu_cp_ue_index_t, cu_cp_ue> ues;

  /// UE index lookups.
  /// ue_indexes indexed by pci and rnti.
  std::map<std::tuple<pci_t, rnti_t>, cu_cp_ue_index_t> pci_rnti_to_ue_index;
  /// ue_indexes indexed by short_i_rnti.
  std::map<short_i_rnti_t, cu_cp_ue_index_t> short_i_rnti_to_ue_index;
  /// ue_indexes indexed by full_i_rnti.
  std::map<full_i_rnti_t, cu_cp_ue_index_t> full_i_rnti_to_ue_index;

  std::set<plmn_identity> blocked_plmns;
};

} // namespace ocudu::ocucp

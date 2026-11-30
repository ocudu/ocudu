# SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
# SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
# SPDX-License-Identifier: BSD-3-Clause-Open-MPI
# Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

add_library(sched_rrm STATIC
        cell_rrm_config.cpp
        configured_grant_type1_rrm.cpp
        configured_grant_type2_rrm.cpp
        configured_grant_rrm_factory.cpp
        csi_resource_manager.cpp
        pucch_resource_manager.cpp
        srs_resource_builder.cpp
        srs_resource_generator.cpp
        srs_resource_manager_helpers.cpp
        srs_cell_rrm_policy.cpp
        srs_cell_rrm_policy_aperiodic.cpp
        srs_cell_rrm_policy_periodic.cpp
        srs_resource_manager_factory.cpp
        srs_resource_manager_impl.cpp
)
target_link_libraries(sched_rrm ocudu_ran sched_config)

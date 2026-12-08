# SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
# SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
# SPDX-License-Identifier: BSD-3-Clause-Open-MPI
# Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

set_directory_properties(PROPERTIES LABELS "du_manager;du_high")

include_directories(../../..)

add_library(du_manager_test_helpers du_manager_test_helpers.cpp procedures/du_manager_procedure_test_helpers.cpp)
target_include_directories(du_manager_test_helpers PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(du_manager_test_helpers ocudu_du_manager ocudu_support ocudulog)

add_executable(du_bearer_test du_ue/du_bearer_test.cpp)
target_link_libraries(du_bearer_test du_manager_test_helpers ocudu_du_manager ocudu_support ocudulog gtest ocudu_gtest_main)
gtest_discover_tests(du_bearer_test)

add_executable(ue_manager_test du_ue/ue_manager_test.cpp)
target_link_libraries(ue_manager_test
        du_manager_test_helpers
        ocudu_du_manager
        ocudu_support
        ocudulog
        gtest
        ocudu_gtest_main)
target_include_directories(ue_manager_test PRIVATE ${CMAKE_SOURCE_DIR})
gtest_discover_tests(ue_manager_test)


add_executable(sib_test sib_test.cpp)
target_link_libraries(sib_test
        du_manager_test_helpers
        ocudu_du_manager
        ocudu_support
        ocudulog
        gtest
        ocudu_gtest_main)
target_include_directories(sib_test PRIVATE ${CMAKE_SOURCE_DIR})
gtest_discover_tests(sib_test)

add_executable(serving_cell_config_converter_test ../du_manager/serving_cell_config_converter_test.cpp)
target_link_libraries(serving_cell_config_converter_test ocudu_du_manager ocudu_support asn1_utils rrc_nr_asn1 ocudulog gtest ocudu_gtest_main)
gtest_discover_tests(serving_cell_config_converter_test)

add_executable(cell_group_config_release_test cell_group_config_release_test.cpp)
target_include_directories(cell_group_config_release_test PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(cell_group_config_release_test ocudu_du_manager ocudu_support asn1_utils rrc_nr_asn1 ocudulog gtest ocudu_gtest_main)
gtest_discover_tests(cell_group_config_release_test)

add_executable(mac_cell_group_config_converter_test ../du_manager/mac_cell_group_config_converter_test.cpp)
target_link_libraries(mac_cell_group_config_converter_test ocudu_du_manager ocudu_support asn1_utils rrc_nr_asn1 ocudulog gtest ocudu_gtest_main)
gtest_discover_tests(mac_cell_group_config_converter_test)

add_executable(du_manager_ue_creation_test procedures/ue_creation_test.cpp)
target_include_directories(du_manager_ue_creation_test PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(du_manager_ue_creation_test du_manager_test_helpers gtest ocudu_gtest_main)
gtest_discover_tests(du_manager_ue_creation_test)

add_executable(du_ue_config_test
        procedures/ue_configuration_test.cpp
        procedures/ue_deletion_test.cpp
        procedures/du_ue_ric_configuration_procedure_test.cpp)
target_include_directories(du_ue_config_test PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(du_ue_config_test du_manager_test_helpers rrc_test_doubles pdcp_test_doubles gtest ocudu_gtest_main)
gtest_discover_tests(du_ue_config_test)

add_executable(du_manager_procedure_test
        procedures/await_all_ues_test.cpp
        procedures/du_param_config_procedure_test.cpp
        procedures/du_pws_broadcast_procedure_test.cpp
        procedures/du_cell_stop_procedure_test.cpp
        procedures/du_positioning_measurement_procedure_test.cpp
        procedures/du_ue_e_cid_measurement_procedure_test.cpp
        procedures/du_ue_positioning_info_procedure_test.cpp
)
target_include_directories(du_manager_procedure_test PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(du_manager_procedure_test du_manager_test_helpers gtest ocudu_gtest_main)
gtest_discover_tests(du_manager_procedure_test)

add_executable(du_ran_resource_manager_test
        du_ran_resource_manager_test.cpp
        du_drx_resource_manager_test.cpp
        du_tar_config_test.cpp
        du_ue_koffset_config_test.cpp
        du_csi_codebook_config_test.cpp
        du_pdsch_mimo_layers_config_test.cpp
        du_pusch_mimo_config_test.cpp
        decode_ue_nr_cap_container_test.cpp
        du_meas_config_manager_test.cpp
        du_pxsch_repetition_resource_manager_test.cpp
        du_pdsch_res_alloc_resource_manager_test.cpp)
target_include_directories(du_ran_resource_manager_test PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(du_ran_resource_manager_test du_manager_test_helpers sched_test_doubles gtest ocudu_gtest_main)
gtest_discover_tests(du_ran_resource_manager_test)

add_executable(cbs_encoder_test cbs/cbs_encoder_test.cpp)
target_include_directories(cbs_encoder_test PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(cbs_encoder_test ocudu_cbs_encoder ocudu_support gtest ocudu_gtest_main)
gtest_discover_tests(cbs_encoder_test)

add_executable(sib19_ntn_test sib19_ntn_test.cpp)
target_include_directories(sib19_ntn_test PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(sib19_ntn_test du_manager_converters ocudu_du_manager ocudu_support ocudulog gtest gtest_main)
gtest_discover_tests(sib19_ntn_test)

add_executable(sib19_value_tag_test sib19_value_tag_test.cpp)
target_include_directories(sib19_value_tag_test PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(sib19_value_tag_test ocudu_du_high du_manager_converters ocudu_du_manager ocudu_support ocudulog gtest gtest_main)
gtest_discover_tests(sib19_value_tag_test)

add_executable(du_ntn_sib19_update_test du_ntn_sib19_update_test.cpp)
target_include_directories(du_ntn_sib19_update_test PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(du_ntn_sib19_update_test du_manager_test_helpers ocudu_du_high du_manager_converters ocudu_du_manager ocudu_support ocudulog gtest gtest_main)
gtest_discover_tests(du_ntn_sib19_update_test)

add_executable(asn1_sib1_sched_info_test asn1_sib1_sched_info_test.cpp)
target_include_directories(asn1_sib1_sched_info_test PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(asn1_sib1_sched_info_test du_manager_converters ocudu_du_manager ocudu_support ocudulog gtest gtest_main)
gtest_discover_tests(asn1_sib1_sched_info_test)

add_executable(du_cell_config_ssb_validation_test du_cell_config_ssb_validation_test.cpp)
target_include_directories(du_cell_config_ssb_validation_test PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(du_cell_config_ssb_validation_test ocudu_du_manager ocudu_support ocudulog gtest gtest_main)
gtest_discover_tests(du_cell_config_ssb_validation_test)

add_executable(du_cell_config_antenna_topology_validation_test du_cell_config_antenna_topology_validation_test.cpp)
target_link_libraries(du_cell_config_antenna_topology_validation_test ocudu_du_manager ocudu_support ocudulog gtest gtest_main)
gtest_discover_tests(du_cell_config_antenna_topology_validation_test)

add_executable(du_cell_config_pucch_validation_test du_cell_config_pucch_validation_test.cpp)
target_link_libraries(du_cell_config_pucch_validation_test ocudu_du_manager ocudu_support ocudulog gtest gtest_main)
gtest_discover_tests(du_cell_config_pucch_validation_test)

add_executable(du_cell_config_srs_validation_test du_cell_config_srs_validation_test.cpp)
target_include_directories(du_cell_config_srs_validation_test PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(du_cell_config_srs_validation_test ocudu_du_manager sched_test_doubles ocudu_support ocudulog gtest gtest_main)
gtest_discover_tests(du_cell_config_srs_validation_test)

add_executable(du_cell_config_prach_validation_test du_cell_config_prach_validation_test.cpp)
target_link_libraries(du_cell_config_prach_validation_test ocudu_du_manager ocudu_support ocudulog gtest gtest_main)
gtest_discover_tests(du_cell_config_prach_validation_test)

add_executable(asn1_sib1_tac_list_test asn1_sib1_tac_list_test.cpp)
target_include_directories(asn1_sib1_tac_list_test PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(asn1_sib1_tac_list_test du_manager_converters ocudu_du_manager ocudu_support ocudulog gtest gtest_main)
gtest_discover_tests(asn1_sib1_tac_list_test)

add_executable(allowed_harq_mode_converter_test allowed_harq_mode_converter_test.cpp)
target_link_libraries(allowed_harq_mode_converter_test ocudu_du_manager ocudu_support asn1_utils rrc_nr_asn1 ocudulog gtest ocudu_gtest_main)
gtest_discover_tests(allowed_harq_mode_converter_test)

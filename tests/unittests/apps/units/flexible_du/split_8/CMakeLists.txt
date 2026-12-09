# SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
# SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
# SPDX-License-Identifier: BSD-3-Clause-Open-MPI

set_directory_properties(PROPERTIES LABELS "sdr;apps")

add_executable(ru_sdr_config_cli11_schema_test ru_sdr_config_cli11_schema_test.cpp)
target_include_directories(ru_sdr_config_cli11_schema_test PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(ru_sdr_config_cli11_schema_test
        ocudu_split_8_app_unit_helpers
        ocudu_app_services
        ocudu_yaml_util
        ocudu_gtest_main
        gtest)
add_test(ru_sdr_config_cli11_schema_test ru_sdr_config_cli11_schema_test)

# SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
# SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
# SPDX-License-Identifier: BSD-3-Clause-Open-MPI

set_directory_properties(PROPERTIES LABELS "apps")

add_executable(worker_manager_appconfig_validator_test worker_manager_appconfig_validator_test.cpp)
target_include_directories(worker_manager_appconfig_validator_test PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(worker_manager_appconfig_validator_test
        ocudu_worker_manager_app_service
        ocudu_support
        GTest::gtest
        ocudu_gtest_main)
gtest_discover_tests(worker_manager_appconfig_validator_test)

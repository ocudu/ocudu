# SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
# SPDX-License-Identifier: BSD-3-Clause-Open-MPI
# Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

add_executable(resource_grid_device_stager_test resource_grid_device_stager_test.cpp)
target_link_libraries(resource_grid_device_stager_test
        ocudu_cuda_phy_support
        ocudu_cuda_adt
        ocudu_phy_support
        ocudulog
        GTest::gtest
        GTest::gtest_main)
add_cuda_test(resource_grid_device_stager_test resource_grid_device_stager_test)

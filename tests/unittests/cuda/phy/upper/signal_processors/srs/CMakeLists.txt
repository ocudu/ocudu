# SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
# SPDX-License-Identifier: BSD-3-Clause-Open-MPI
# Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

add_executable(srs_estimator_kernel_test srs_estimator_kernel_test.cpp)
target_link_libraries(srs_estimator_kernel_test
        ocudu_cuda_srs
        ocudu_cuda_adt
        ocudu_sequence_generators
        ocudu_ran
        ocudulog
        GTest::gtest
        GTest::gtest_main)
add_cuda_test(srs_estimator_kernel_test srs_estimator_kernel_test)

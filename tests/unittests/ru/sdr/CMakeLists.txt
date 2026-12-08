# SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
# SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
# SPDX-License-Identifier: BSD-3-Clause-Open-MPI
# Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

add_executable(ru_sdr_controller_test ru_sdr_controller_test.cpp)
target_link_libraries(ru_sdr_controller_test ocudu_ru_sdr GTest::gtest GTest::gtest_main)
add_test(ru_sdr_controller_test ru_sdr_controller_test)

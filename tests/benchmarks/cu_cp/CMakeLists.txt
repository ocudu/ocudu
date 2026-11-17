# SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
# SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
# SPDX-License-Identifier: BSD-3-Clause-Open-MPI
# Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.


set_directory_properties(PROPERTIES LABELS "cu_cp")

include_directories(../../..)

add_executable(cu_cp_attach_benchmark cu_cp_attach_benchmark.cpp)
target_link_libraries(cu_cp_attach_benchmark
  ocudu_cu_cp
  cu_cp_test_helpers
  e1ap_test_doubles
  f1ap_test_doubles
  ngap_test_helpers
  rrc_test_doubles
  ocudu_support
  ocudulog
)
add_test(cu_cp_attach_benchmark cu_cp_attach_benchmark -U 1000 -C 16)

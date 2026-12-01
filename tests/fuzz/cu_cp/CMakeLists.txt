# SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
# SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
# SPDX-License-Identifier: BSD-3-Clause-Open-MPI
# Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

set_directory_properties(PROPERTIES LABELS "fuzz|cu_cp")

# ---------------------------------------------------------------------------
# Full-stack CU-CP fuzzer
#
# Injects RRC messages from the UE, NGAP messages from the AMF and XnAP messages from a neighbour gNB
# into a complete CU-CP, so that the procedures of the CU-CP run on every input, also when several
# interfaces take part in one.
# ---------------------------------------------------------------------------
add_executable(cu_cp_fuzzer
    cu_cp_fuzzer.cpp
    ${CMAKE_SOURCE_DIR}/tests/unittests/ngap/ngap_test_messages.cpp
    ${CMAKE_SOURCE_DIR}/tests/unittests/xnap/xnap_test_messages.cpp
)
target_include_directories(cu_cp_fuzzer PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(cu_cp_fuzzer
    security_test_doubles
    e1ap_test_doubles
    f1ap_test_doubles
    rrc_test_doubles
    ocudu_cu_cp
    ocudu_rrc
    ocudu_f1ap_common
    f1ap_asn1
    ngap_asn1
    e1ap_asn1
    xnap_asn1
    rrc_nr_asn1
    ocudu_support
    ocudulog
    ${FUZZ_SANITIZER_FLAGS_LINK}
)
target_compile_options(cu_cp_fuzzer PRIVATE ${FUZZ_SANITIZER_FLAGS_COMPILE})

add_dependencies(fuzz_targets cu_cp_fuzzer)

# The seeds reuse the messages of the NGAP and RRC seeds.
add_fuzz_corpus(cu_cp_fuzz_corpus seeds.py ../ngap/seeds.py ../rrc/seeds.py)

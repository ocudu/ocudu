# SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
# SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
# SPDX-License-Identifier: BSD-3-Clause-Open-MPI
# Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.


set(SOURCES sctp_cli11_schema.cpp
	dtls_cli11_schema.cpp
 	sctp_config_yaml_writer.cpp
	udp_cli11_schema.cpp
	udp_config_yaml_writer.cpp
	udp_gateway_metrics.cpp
)

add_library(ocudu_network_app_helpers STATIC ${SOURCES})
target_include_directories(ocudu_network_app_helpers PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(ocudu_network_app_helpers PRIVATE ocudu_metrics_app_helpers ocudu::yaml-cpp)

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "radio_zmq_socket.h"
#include <cerrno>
#include <zmq.h>

using namespace ocudu;

/// Maximum number of trials for binding.
static constexpr unsigned BIND_MAX_TRIALS = 10;
/// Sleep time after a bind failure in seconds.
static constexpr unsigned BIND_FAILURE_SLEEP_SECONDS = 1;

bool ocudu::radio_zmq_bind_socket(void*                   sock,
                                  const std::string&      address,
                                  ocudulog::basic_logger& logger,
                                  const char*             kind)
{
  logger.info("Binding to address {}.", address);
  bool     bind_success     = false;
  unsigned bind_trial_count = 0;
  while (!bind_success && bind_trial_count != BIND_MAX_TRIALS) {
    // Sleep if it is not the first trial.
    if (bind_trial_count != 0) {
      ::zmq_sleep(BIND_FAILURE_SLEEP_SECONDS);
    }

    // Try to bind.
    bind_success = (::zmq_bind(sock, address.c_str()) == 0);
    if (!bind_success) {
      // Unhandled error.
      if (::zmq_errno() != EADDRINUSE) {
        break;
      }

      // Address already in use error.
      logger.warning(
          "Failed to bind {} socket ({}). {}. Trying in 1 seconds.", kind, address, ::zmq_strerror(::zmq_errno()));
      bind_trial_count++;
    }
  }

  if (!bind_success) {
    logger.error("Failed to bind {} socket ({}). {}.", kind, address, ::zmq_strerror(::zmq_errno()));
    return false;
  }

  return true;
}

bool ocudu::radio_zmq_connect_socket(void*                   sock,
                                     const std::string&      address,
                                     ocudulog::basic_logger& logger,
                                     const char*             kind)
{
  logger.info("Connecting to address {}.", address);
  if (::zmq_connect(sock, address.c_str()) == -1) {
    logger.error("Failed to connect {} socket ({}). {}.", kind, address, ::zmq_strerror(::zmq_errno()));
    return false;
  }

  return true;
}

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

namespace ocudu {

struct f1ap_message;

/// Notifier interface used to notify outgoing F1AP messages.
class f1ap_message_notifier
{
public:
  virtual ~f1ap_message_notifier() = default;

  /// This callback is invoked on each outgoing F1AP message.
  virtual void on_new_message(const f1ap_message& msg) = 0;

  /// \brief Aborts the connection to the peer, without waiting for the peer to agree to close it.
  ///
  /// Notifiers whose transport cannot abort a connection ignore the request.
  virtual void abort_connection() {}
};

} // namespace ocudu

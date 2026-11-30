// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "f1ap_cu_test_helpers.h"
#include "tests/test_doubles/f1ap/f1ap_test_messages.h"
#include "ocudu/adt/format.h"
#include "ocudu/asn1/f1ap/f1ap_pdu_contents.h"
#include "ocudu/support/async/async_test_utils.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace ocucp;
using namespace asn1::f1ap;

class f1ap_cu_trp_information_exchange_test : public f1ap_cu_test
{
protected:
  void start_procedure(const trp_information_request_t& req)
  {
    t = f1ap->handle_trp_information_request(req);
    t_launcher.emplace(t);
  }

  bool was_request_sent() const
  {
    if (f1ap_pdu_notifier.last_f1ap_msg.pdu.type().value != f1ap_pdu_c::types::init_msg) {
      return false;
    }
    return f1ap_pdu_notifier.last_f1ap_msg.pdu.init_msg().value.type().value ==
           f1ap_elem_procs_o::init_msg_c::types_opts::trp_info_request;
  }

  /// Builds a TRP Information Response for one TRP. It answers the last sent request and reports the given PLMN
  /// bytes in the NR CGI.
  f1ap_message generate_trp_information_response(const std::array<uint8_t, 3>& plmn_bytes) const
  {
    f1ap_message pdu     = test_helpers::generate_trp_information_response({uint_to_trp_id(1)});
    auto&        resp    = pdu.pdu.successful_outcome().value.trp_info_resp();
    resp->transaction_id = f1ap_pdu_notifier.last_f1ap_msg.pdu.init_msg().value.trp_info_request()->transaction_id;
    for (auto& asn1_resp_item : resp->trp_info_list_trp_resp[0]->trp_info_item().trp_info.trp_info_type_resp_list) {
      if (asn1_resp_item.type().value == trp_info_type_resp_item_c::types_opts::ng_ran_cgi) {
        asn1_resp_item.ng_ran_cgi().plmn_id = plmn_bytes;
      }
    }
    return pdu;
  }

  async_task<expected<trp_information_response_t, trp_information_failure_t>>                        t;
  std::optional<lazy_task_launcher<expected<trp_information_response_t, trp_information_failure_t>>> t_launcher;
};

/// If the F1AP is stopped (e.g. DU removal) before a TRP Information Exchange procedure starts, the request must
/// not be sent, since its transaction is cancelled before the procedure even gets to send it.
TEST_F(f1ap_cu_trp_information_exchange_test, when_f1ap_already_stopped_then_request_is_not_sent)
{
  async_task<void>         stop_task = f1ap->stop();
  lazy_task_launcher<void> stop_launcher(stop_task);
  ASSERT_TRUE(stop_task.ready());

  start_procedure(trp_information_request_t{});

  ASSERT_FALSE(was_request_sent());
  ASSERT_TRUE(t.ready());
  EXPECT_FALSE(t.get().has_value());
}

/// A TRP Information Response with a valid NR CGI completes the procedure with the reported CGI.
TEST_F(f1ap_cu_trp_information_exchange_test, when_response_has_valid_nr_cgi_then_procedure_succeeds)
{
  start_procedure(trp_information_request_t{});
  ASSERT_TRUE(was_request_sent());

  const plmn_identity plmn = plmn_identity::parse("20893").value();
  f1ap->handle_message(generate_trp_information_response(plmn.to_bytes()));

  ASSERT_TRUE(t.ready());
  ASSERT_TRUE(t.get().has_value());
  const trp_information_response_t& resp = t.get().value();
  ASSERT_EQ(resp.trp_info_list_trp_resp.size(), 1);
  const auto& trp_info_types = resp.trp_info_list_trp_resp[0].trp_info.trp_info_type_resp_list;
  auto        cgi_it         = std::find_if(trp_info_types.begin(), trp_info_types.end(), [](const auto& item) {
    return std::holds_alternative<nr_cell_global_id_t>(item);
  });
  ASSERT_NE(cgi_it, trp_info_types.end());
  EXPECT_EQ(std::get<nr_cell_global_id_t>(*cgi_it).plmn_id, plmn);
}

/// A TRP Information Response with an invalid PLMN in the NR CGI fails the procedure.
TEST_F(f1ap_cu_trp_information_exchange_test, when_response_has_invalid_nr_cgi_plmn_then_procedure_fails)
{
  start_procedure(trp_information_request_t{});
  ASSERT_TRUE(was_request_sent());

  // The PLMN holds non-BCD digits.
  f1ap->handle_message(generate_trp_information_response({0xaa, 0xaa, 0xaa}));

  ASSERT_TRUE(t.ready());
  EXPECT_FALSE(t.get().has_value());
}

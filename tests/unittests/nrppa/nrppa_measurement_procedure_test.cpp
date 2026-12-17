// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "lib/nrppa/procedures/measurement_procedure.h"
#include "ocudu/asn1/nrppa/nrppa_pdu_contents.h"
#include "ocudu/support/async/async_test_utils.h"
#include <gtest/gtest.h>

using namespace ocudu;
using namespace ocucp;

/// Fake CU-CP notifier that keeps the last UL NRPPa PDU.
class meas_proc_test_cu_cp_notifier : public nrppa_cu_cp_notifier
{
public:
  nrppa_cu_cp_ue_notifier* on_new_nrppa_ue(cu_cp_ue_index_t ue_index) override { return nullptr; }

  void on_ul_nrppa_pdu(const byte_buffer&                                nrppa_pdu,
                       std::variant<cu_cp_ue_index_t, cu_cp_amf_index_t> ue_or_amf_index) override
  {
    last_ul_nrppa_pdu = nrppa_pdu.copy();
  }

  async_task<trp_information_cu_cp_response_t>
  on_trp_information_request(const trp_information_request_t& request) override
  {
    return launch_no_op_task(trp_information_cu_cp_response_t{});
  }

  byte_buffer last_ul_nrppa_pdu;
};

class nrppa_measurement_procedure_test : public ::testing::Test
{
protected:
  nrppa_measurement_procedure_test()
  {
    logger.set_level(ocudulog::basic_levels::debug);
    ocudulog::init();
  }

  ~nrppa_measurement_procedure_test() override { ocudulog::flush(); }

  /// Runs a Measurement procedure for the given LMF Meas ID and TRP until it completes.
  void run_procedure(lmf_meas_id_t lmf_meas_id, trp_id_t trp_id)
  {
    measurement_request_t request;
    request.lmf_meas_id = lmf_meas_id;
    request.trp_meas_request_list.push_back(trp_meas_request_item_t{trp_id});
    request.report_characteristics = report_characteristics_t::on_demand;

    async_task<void> t = launch_async<measurement_procedure>(
        cu_cp_amf_index_t::min, request, 0, trp_registry, meas_ctxt_list, du_ctxt_list, cu_cp_notifier, logger);
    lazy_task_launcher<void> launcher(t);
    ASSERT_TRUE(t.ready());
  }

  /// Checks that the last UL NRPPa PDU is a Measurement Failure.
  bool was_measurement_failure_sent() const
  {
    asn1::nrppa::nr_ppa_pdu_c pdu;
    asn1::cbit_ref            bref(cu_cp_notifier.last_ul_nrppa_pdu);
    if (asn1::unpack(pdu, bref) != asn1::OCUDUASN_SUCCESS) {
      return false;
    }
    return pdu.type().value == asn1::nrppa::nr_ppa_pdu_c::types_opts::unsuccessful_outcome and
           pdu.unsuccessful_outcome().value.type().value ==
               asn1::nrppa::nr_ppa_elem_procs_o::unsuccessful_outcome_c::types_opts::meas_fail;
  }

  ocudulog::basic_logger&       logger = ocudulog::fetch_basic_logger("NRPPA");
  nrppa_trp_registry            trp_registry;
  nrppa_meas_context_list       meas_ctxt_list{logger};
  nrppa_du_context_list         du_ctxt_list{logger};
  meas_proc_test_cu_cp_notifier cu_cp_notifier;
};

TEST_F(nrppa_measurement_procedure_test, when_no_trp_information_is_available_then_no_measurement_context_is_left)
{
  run_procedure(uint_to_lmf_meas_id(1), uint_to_trp_id(1));

  ASSERT_TRUE(was_measurement_failure_sent());
  ASSERT_EQ(meas_ctxt_list.size(), 0);
}

TEST_F(nrppa_measurement_procedure_test, when_no_du_hosts_the_trp_then_no_measurement_context_is_left)
{
  trp_registry.add_trp(uint_to_trp_id(2), uint_to_cu_cp_du_index(0));

  run_procedure(uint_to_lmf_meas_id(1), uint_to_trp_id(1));

  ASSERT_TRUE(was_measurement_failure_sent());
  ASSERT_EQ(meas_ctxt_list.size(), 0);
}

TEST_F(nrppa_measurement_procedure_test,
       when_lmf_meas_id_is_in_use_then_request_fails_and_leaves_the_ongoing_measurement_untouched)
{
  // A measurement with LMF Meas ID 1 is ongoing.
  const ran_meas_id_t ongoing_ran_meas_id = meas_ctxt_list.allocate_ran_meas_id().value();
  meas_ctxt_list.add_measurement(cu_cp_amf_index_t::min, ongoing_ran_meas_id, uint_to_lmf_meas_id(1), {});

  run_procedure(uint_to_lmf_meas_id(1), uint_to_trp_id(1));

  // The request fails, the ongoing measurement keeps its context and no RAN Meas ID was used up.
  ASSERT_TRUE(was_measurement_failure_sent());
  ASSERT_EQ(meas_ctxt_list.size(), 1);
  ASSERT_EQ(meas_ctxt_list[uint_to_lmf_meas_id(1)].ran_meas_id, ongoing_ran_meas_id);
  ASSERT_EQ(to_underlying(meas_ctxt_list.allocate_ran_meas_id().value()), to_underlying(ongoing_ran_meas_id) + 1);
}

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "test_helpers.h"
#include "../rrc/rrc_ue_test_helpers.h"
#include "tests/test_doubles/f1ap/f1ap_test_message_validators.h"
#include "tests/test_doubles/f1ap/f1ap_test_messages.h"
#include "tests/test_doubles/rrc/rrc_test_messages.h"
#include "ocudu/adt/format.h"
#include "ocudu/asn1/f1ap/f1ap.h"
#include "ocudu/asn1/f1ap/f1ap_pdu_contents.h"
#include "ocudu/security/integrity.h"

using namespace ocudu;
using namespace ocucp;

byte_buffer ocudu::ocucp::generate_container_with_cell_group_config()
{
  asn1::unbounded_octstring<true> octet_str;
  octet_str.from_string(
      "5c00b001117aec701061e0007c20408d07810020a2090480ca8000f800000000008370842000088165000048200002069a06aa49880002"
      "00204000400d008013b64b1814400e468acf120000096070820f177e060870000000e25038000040bde802000400000000028201950300"
      "c400");
  return octet_str.to_byte_buffer();
}

byte_buffer ocudu::ocucp::generate_rrc_setup_complete()
{
  asn1::unbounded_octstring<true> octet_str;
  octet_str.from_string(
      "000010c01000082727e01c3ff100c047e004139000bf202f8998000410000000f2e04f070f0707100517e004139000bf202f899800041000"
      "0000f1001032e04f070f0702f1b08010027db00000000080101b669000000000801000001000000005202f8990000011707f070c0401980b"
      "018010174000090530101000000000");
  return octet_str.to_byte_buffer();
}

byte_buffer ocudu::ocucp::generate_authentication_response_pdu()
{
  asn1::unbounded_octstring<true> octet_str;
  octet_str.from_string("00013a0abf002b96882dac46355c4f34464ddaf7b43fde37ae8000000000");
  return octet_str.to_byte_buffer();
}

byte_buffer ocudu::ocucp::generate_nas_security_mode_complete_pdu()
{
  asn1::unbounded_octstring<true> octet_str;
  octet_str.from_string(
      "00023a1cbf0243241cb5003f002f3b80048290a1b283800000f8b880103f0020bc800680807888787f800008192a3b4"
      "c080080170170700c0080a980808000000000");
  return octet_str.to_byte_buffer();
}

byte_buffer ocudu::ocucp::generate_rrc_security_mode_complete_pdu()
{
  asn1::unbounded_octstring<true> octet_str;
  octet_str.from_string("00032a00fd5ec7ff");
  return octet_str.to_byte_buffer();
}

byte_buffer ocudu::ocucp::generate_registration_complete_pdu()
{
  asn1::unbounded_octstring<true> octet_str;
  octet_str.from_string("00053a053f015362c51680bf00218086b09a5b");
  return octet_str.to_byte_buffer();
}

byte_buffer ocudu::ocucp::generate_pdu_session_establishment_request_pdu()
{
  asn1::unbounded_octstring<true> octet_str;
  octet_str.from_string(
      "00063a253f011ffa9203013f0033808018970080e0ffffc9d8bd8013404010880080000840830000000041830000000"
      "00000800001800005000006000006800008800900c092838339b939b0b83700e03a21bb");
  return octet_str.to_byte_buffer();
}

byte_buffer ocudu::ocucp::generate_configuration_update_command_nas_pdu()
{
  asn1::unbounded_octstring<true> octet_str;
  octet_str.from_string("7e0205545bfc027e0054430f90004f00700065006e00350047005346004732800131235200490100");
  return octet_str.to_byte_buffer();
}

byte_buffer ocudu::ocucp::generate_protected_ul_dcch_pdu(const asn1::rrc_nr::ul_dcch_msg_s& msg, uint8_t count)
{
  return generate_protected_ul_dcch_pdu(
      msg,
      count,
      security::sec_128_key{
          0xf3, 0xd5, 0x99, 0x4a, 0x3b, 0x29, 0x06, 0xfb, 0x27, 0x00, 0x4a, 0x44, 0x90, 0x6c, 0x6b, 0xd1});
}

byte_buffer ocudu::ocucp::generate_protected_ul_dcch_pdu(const asn1::rrc_nr::ul_dcch_msg_s& msg,
                                                         uint8_t                            count,
                                                         const security::sec_128_key&       k_128_int)
{
  byte_buffer pdu_with_count = byte_buffer::create({0x00, count}).value();
  if (!pdu_with_count.append(test_helpers::pack_ul_dcch_msg(msg))) {
    return {};
  }

  security::sec_mac mac_exp = {};
  byte_buffer_view  buf     = pdu_with_count;

  security::security_nia2(
      mac_exp, k_128_int, count, srb_id_to_uint(srb_id_t::srb1) - 1, security::security_direction::uplink, buf);

  if (!pdu_with_count.append(mac_exp)) {
    return {};
  }

  return pdu_with_count;
}

byte_buffer ocudu::ocucp::generate_rrc_reconfiguration_complete_pdu(unsigned transaction_id, uint8_t count)
{
  return generate_protected_ul_dcch_pdu(test_helpers::create_rrc_reconfiguration_complete(transaction_id), count);
}

std::optional<asn1::rrc_nr::rrc_release_ies_s>
ocudu::ocucp::decode_rrc_release(const f1ap_message& ue_context_release_command)
{
  byte_buffer dl_dcch_bytes =
      test_helpers::extract_dl_dcch_msg(test_helpers::get_rrc_container(ue_context_release_command));
  asn1::cbit_ref              bref{dl_dcch_bytes};
  asn1::rrc_nr::dl_dcch_msg_s dl_dcch;
  if (asn1::unpack(dl_dcch, bref) != asn1::OCUDUASN_SUCCESS or
      dl_dcch.msg.type() != asn1::rrc_nr::dl_dcch_msg_type_c::types::c1 or
      dl_dcch.msg.c1().type() != asn1::rrc_nr::dl_dcch_msg_type_c::c1_c_::types::rrc_release or
      dl_dcch.msg.c1().rrc_release().crit_exts.type() !=
          asn1::rrc_nr::rrc_release_s::crit_exts_c_::types::rrc_release) {
    return std::nullopt;
  }
  return dl_dcch.msg.c1().rrc_release().crit_exts.rrc_release();
}

rrc_timers_t ocudu::ocucp::get_timers(const asn1::f1ap::f1_setup_request_s& f1_setup_req)
{
  rrc_timers_t timers;

  auto& sib1_container = f1_setup_req->gnb_du_served_cells_list[0]->gnb_du_served_cells_item().gnb_du_sys_info.sib1_msg;

  // Unpack SIB1 to store timers.
  asn1::rrc_nr::sib1_s sib1_msg;
  asn1::cbit_ref       bref2(sib1_container);
  if (asn1::unpack(sib1_msg, bref2) != asn1::OCUDUASN_SUCCESS) {
    report_fatal_error("Failed to unpack SIB1");
  }
  timers.t300 = std::chrono::milliseconds{sib1_msg.ue_timers_and_consts.t300.to_number()};
  timers.t301 = std::chrono::milliseconds{sib1_msg.ue_timers_and_consts.t301.to_number()};
  timers.t310 = std::chrono::milliseconds{sib1_msg.ue_timers_and_consts.t310.to_number()};
  timers.t311 = std::chrono::milliseconds{sib1_msg.ue_timers_and_consts.t311.to_number()};

  return timers;
}

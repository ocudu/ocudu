// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "e1ap_asn1_converters.h"
#include "ocudu/asn1/e1ap/e1ap_pdu_contents.h"
#include "ocudu/ran/qos/qos_prio_level.h"
#include "fmt/format.h"
#include <string>

namespace ocudu {

/// \brief Fills the common type CU-UP E1 setup request from the ASN.1 message.
/// \return An error that describes the invalid IE, if the conversion fails.
inline error_type<std::string>
fill_e1ap_cu_up_e1_setup_request(cu_up_e1_setup_request& req, const asn1::e1ap::gnb_cu_up_e1_setup_request_s& asn1_req)
{
  req.gnb_cu_up_id = asn1_req->gnb_cu_up_id;

  if (asn1_req->gnb_cu_up_name_present) {
    req.gnb_cu_up_name = asn1_req->gnb_cu_up_name.to_string();
  }

  req.cn_support = static_cast<cu_up_cn_support_t>(asn1_req->cn_support.value);

  for (const auto& asn1_plmn_item : asn1_req->supported_plmns) {
    supported_plmns_item_t plmn;
    plmn.plmn_id = asn1_plmn_item.plmn_id.to_string();

    for (const auto& asn1_slice_support_item : asn1_plmn_item.slice_support_list) {
      slice_support_item_t slice_support;
      slice_support.s_nssai.sst = slice_service_type{(uint8_t)asn1_slice_support_item.snssai.sst.to_number()};

      if (asn1_slice_support_item.snssai.sd_present) {
        slice_support.s_nssai.sd = slice_differentiator::create(asn1_slice_support_item.snssai.sd.to_number()).value();
      }

      plmn.slice_support_list.push_back(slice_support);
    }

    for (const auto& asn1_nr_cgi_support_item : asn1_plmn_item.nr_cgi_support_list) {
      expected<nr_cell_global_id_t> nr_cgi = e1ap_asn1_to_cgi(asn1_nr_cgi_support_item.nr_cgi);
      if (not nr_cgi.has_value()) {
        return make_unexpected(fmt::format("Invalid NR CGI in NR CGI support list. plmn={} nci={:#x}",
                                           asn1_nr_cgi_support_item.nr_cgi.plmn_id.to_string(),
                                           asn1_nr_cgi_support_item.nr_cgi.nr_cell_id.to_number()));
      }
      plmn.nr_cgi_support_list.push_back(nr_cgi_support_item_t{nr_cgi.value()});
    }

    if (asn1_plmn_item.qos_params_support_list_present) {
      // We only support ng ran qos support list
      for (const auto& asn1_qos_support_item : asn1_plmn_item.qos_params_support_list.ng_ran_qos_support_list) {
        ng_ran_qos_support_item_t qos_support_item;

        qos_support_item.non_dyn_5qi_desc.five_qi =
            uint_to_five_qi(asn1_qos_support_item.non_dyn_5qi_descriptor.five_qi);

        if (asn1_qos_support_item.non_dyn_5qi_descriptor.qos_prio_level_present) {
          qos_support_item.non_dyn_5qi_desc.qos_prio_level =
              qos_prio_level_t{static_cast<uint8_t>(asn1_qos_support_item.non_dyn_5qi_descriptor.qos_prio_level)};
        }
        if (asn1_qos_support_item.non_dyn_5qi_descriptor.averaging_win_present) {
          qos_support_item.non_dyn_5qi_desc.averaging_win = asn1_qos_support_item.non_dyn_5qi_descriptor.averaging_win;
        }
        if (asn1_qos_support_item.non_dyn_5qi_descriptor.max_data_burst_volume_present) {
          qos_support_item.non_dyn_5qi_desc.max_data_burst_volume =
              asn1_qos_support_item.non_dyn_5qi_descriptor.max_data_burst_volume;
        }

        plmn.ng_ran_qos_support_list.push_back(qos_support_item);
      }
    }

    req.supported_plmns.push_back(plmn);
  }

  if (asn1_req->gnb_cu_up_capacity_present) {
    req.gnb_cu_up_capacity = asn1_req->gnb_cu_up_capacity;
  }

  return {};
}

} // namespace ocudu

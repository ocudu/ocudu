// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "adapters/f1u_adapters.h"
#include "adapters/gtpu_adapters.h"
#include "adapters/gw_adapters.h"
#include "adapters/pdcp_adapters.h"
#include "drb_limiter.h"
#include "qos_flow_context.h"
#include "ocudu/f1u/cu_up/f1u_config.h"
#include "ocudu/gtpu/gtpu_teid_pool.h"
#include "ocudu/gtpu/gtpu_tunnel_pdcp.h"
#include "ocudu/pcap/dlt_pcap.h"
#include "ocudu/pdcp/pdcp_entity.h"
#include "ocudu/ran/rb_id.h"
#include "ocudu/ran/up_transport_layer_info.h"
#include <map>
#include <optional>

namespace ocudu {
namespace ocuup {

/// \brief DRB context with map to all QoS flows.
struct drb_context {
  /// \param drb_limit_ DRB limit of the CU-UP, which already counts this DRB until the DRB is destroyed.
  drb_context(const drb_id_t&  drb_id_,
              drb_limiter&     drb_limit_,
              gtpu_teid_pool&  dl_data_forwarding_teid_allocator_,
              gtpu_demux_ctrl& fwd_demux_) :
    drb_id(drb_id_),
    drb_limit(drb_limit_),
    dl_data_forwarding_teid_allocator(dl_data_forwarding_teid_allocator_),
    fwd_demux(fwd_demux_)
  {
  }
  ~drb_context()
  {
    stop();
    drb_limit.remove_drb();
  }

  void stop()
  {
    if (!stopped) {
      if (ingress_dl_data_forwarding_tnl_info.has_value()) {
        fwd_demux.remove_tunnel(ingress_dl_data_forwarding_tnl_info->gtp_teid);
        (void)dl_data_forwarding_teid_allocator.release_teid(ingress_dl_data_forwarding_tnl_info->gtp_teid);
      }
      if (pdcp) {
        pdcp->stop();
      }
      if (f1u) {
        f1u->stop();
      }
      if (f1u_gw_bearer) {
        f1u_gw_bearer->stop();
      }
      if (gtpu_fwd_source) {
        gtpu_fwd_source->stop();
      }
      if (gtpu_fwd_target) {
        gtpu_fwd_target->stop();
      }
      if (dispatch_queue) {
        dispatch_queue->stop();
      }
      stopped = true;
    }
  }

  bool stopped = false;

  drb_id_t drb_id;

  /// DRB limit of the CU-UP.
  drb_limiter& drb_limit;

  gtpu_teid_t f1u_ul_teid;
  f1u_config  f1u_cfg;

  /// Local endpoint of the DL data forwarding tunnel of this DRB, where the target receives the forwarded data.
  /// Allocated when the gNB-CU-CP requests DRB level data forwarding (TS 37.483 section 9.3.2.5).
  std::optional<up_transport_layer_info> ingress_dl_data_forwarding_tnl_info;

  /// Peer endpoint of the DL data forwarding tunnel of this DRB, where the source sends the data it still holds for
  /// the UE (TS 37.483 section 9.3.2.6).
  std::optional<up_transport_layer_info> egress_dl_data_forwarding_tnl_info;

  /// Pool that the TEID of the DL data forwarding tunnel came from: the Xn-U pool for a direct path, and
  /// the NG-U pool for an indirect one.
  gtpu_teid_pool& dl_data_forwarding_teid_allocator;

  /// Demux that the TEID of the DL data forwarding tunnel came from: the Xn-U demux for a direct path, and
  /// the NG-U demux for an indirect one.
  gtpu_demux_ctrl& fwd_demux;

  std::unique_ptr<f1u_cu_up_gateway_bearer>  f1u_gw_bearer;
  std::unique_ptr<f1u_bearer>                f1u;
  std::unique_ptr<pdcp_entity>               pdcp;
  std::unique_ptr<gtpu_tunnel_pdcp>          gtpu_fwd_source;
  std::unique_ptr<gtpu_tunnel_pdcp>          gtpu_fwd_target;
  std::unique_ptr<gtpu_demux_dispatch_queue> dispatch_queue;

  // Adapter PDCP->SDAP
  // FIXME: Currently, we assume only one DRB per PDU session and only one QoS flow per DRB.
  pdcp_sdap_adapter pdcp_to_sdap_adapter;
  pdcp_f1u_adapter  pdcp_to_f1u_adapter;
  f1u_pdcp_adapter  f1u_to_pdcp_adapter;

  // Adapter PDCP-> GTP-U forwarding tunnel.
  pdcp_gtpu_forwarding_adapter pdcp_to_gtpu_forwarding_adapter;

  // Adapter GTP-U forwarding tunnel -> PDCP.
  gtpu_forwarding_pdcp_adapter gtpu_forwarding_to_pdcp_adapter;

  // Adapter PDCP->CU-UP Manager.
  // Used for control events.
  pdcp_rx_cu_up_mngr_adapter pdcp_rx_to_cu_up_mngr_adapter;
  pdcp_tx_cu_up_mngr_adapter pdcp_tx_to_cu_up_mngr_adapter;

  // Adapter F1-U gateway -> NR-U
  f1u_gateway_rx_nru_adapter f1u_gateway_rx_to_nru_adapter;

  // Adapter GTP-U -> Xn-U gateway
  gtpu_network_gateway_adapter xnu_gtpu_to_udp_adapter;

  uint8_t cell_group_id; /// This can/should be a list of cell groups.

  std::map<qos_flow_id_t, std::unique_ptr<qos_flow_context>> qos_flows; // key is qos_flow_id
};

} // namespace ocuup
} // namespace ocudu

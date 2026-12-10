// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "srs_cell_rrm_policy.h"
#include "srs_cell_rrm_policy_aperiodic.h"
#include "srs_cell_rrm_policy_periodic.h"
#include "srs_resource_generator.h"
#include "srs_resource_manager_helpers.h"
#include "ocudu/scheduler/config/pucch_guardbands.h"
#include "ocudu/scheduler/config/serving_cell_config_factory.h"

using namespace ocudu;

namespace {

/// SRS policy of a cell with SRS disabled.
class srs_disabled_rrm_policy final : public srs_cell_rrm_policy
{
public:
  using srs_cell_rrm_policy::srs_cell_rrm_policy;

  // The UE keeps the default SRS configuration of the cell, with no SRS resource of its own.
  bool alloc(srs_config& /* ue_srs_cfg */) override { return true; }

  void dealloc(const srs_config& /* ue_srs_cfg */) override {}

  // SRS does not limit the number of UEs of the cell.
  unsigned nof_free() const override { return MAX_NOF_DU_UES; }
};

} // namespace

srs_policy_common ocudu::make_srs_policy_common(const ran_cell_config& cell_cfg)
{
  srs_policy_common common{.default_srs_cfg = config_helpers::make_default_ue_cell_config(cell_cfg)
                                                  .serv_cell_cfg.ul_config.value()
                                                  .init_ul_bwp.srs_cfg.value(),
                           .tx_comb = cell_cfg.init_bwp.srs_cfg.tx_comb};

  const srs_builder_params& srs_cfg = cell_cfg.init_bwp.srs_cfg;
  if (srs_cfg.srs_type_enabled == srs_type::disabled) {
    return common;
  }

  // If the C_SRS is not set as an input parameter, then we compute C_SRS so that the SRS uses the maximum allowed
  // number of RBs and is located at the center of the RB interval available for the SRS.
  if (srs_cfg.c_srs.has_value()) {
    common.c_srs      = srs_cfg.c_srs.value();
    common.freq_shift = srs_cfg.freq_domain_shift.value();
  } else {
    const crb_interval& bwp_crbs = cell_cfg.ul_cfg_common.init_ul_bwp.generic_params.crbs;
    // For periodic SRS, restrict the SRS bandwidth to the RBs in between the 2 common PUCCH resource blocks, so that
    // the SRS does not starve the common PUCCH resources of RBs. Aperiodic SRS spans the whole UL BWP.
    const crb_interval srs_avail_crbs =
        srs_cfg.srs_type_enabled == srs_type::periodic
            ? compute_available_crbs_without_common_pucch(
                  bwp_crbs, cell_cfg.ul_cfg_common.init_ul_bwp.pucch_cfg_common->pucch_resource_common)
            : bwp_crbs;
    // \c compute_c_srs() picks the C_SRS whose \f$m_{SRS,0}\f$ (i.e., the SRS bandwidth in RBs) is the largest value
    // that still fits within \c srs_avail_crbs.
    const std::optional<unsigned> c_srs = srs_res_mng_details::compute_c_srs(srs_avail_crbs.length());
    ocudu_assert(c_srs.has_value(), "SRS parameters didn't provide a valid C_SRS value");
    common.c_srs = c_srs.value();
    // When computed automatically, \c freqDomainShift places the SRS at the center of the available RB interval. As per
    // TS 38.211, Section 6.4.1.4.3, if \f$n_{shift} >= BWP_RB_start\f$, the reference point for the SRS subcarriers is
    // the CRB idx 0, else it's the BWP_RB_start; in here, we implicitly assume \f$n_{shift} >= BWP_RB_start\f$.
    common.freq_shift =
        srs_res_mng_details::compute_srs_rb_start(c_srs.value(), srs_avail_crbs.length()) + srs_avail_crbs.start();
  }

  common.p0 = srs_cfg.p0;

  // Aperiodic SRS uses only the special slot, when the TDD pattern has one.
  // NOTE: If there is pattern2, then we expect pattern 2 to have the same number of symbols in the special slot as
  // pattern1.
  const bool use_special_slot_only = srs_cfg.srs_type_enabled == srs_type::aperiodic and
                                     cell_cfg.tdd_cfg.has_value() and cell_cfg.tdd_cfg->pattern1.nof_ul_symbols != 0;
  common.cell_srs_res_list = generate_cell_srs_list(cell_cfg, use_special_slot_only);

  return common;
}

const du_srs_resource& srs_cell_rrm_policy::get_du_srs_res(unsigned cell_res_id) const
{
  ocudu_assert(cell_res_id < common.cell_srs_res_list.size() and
                   common.cell_srs_res_list[cell_res_id].cell_res_id == cell_res_id,
               "Cell resource ID={} out of range or invalid",
               cell_res_id);
  return common.cell_srs_res_list[cell_res_id];
}

void srs_cell_rrm_policy::fill_ue_srs_resource(srs_config::srs_resource& res_out, const du_srs_resource& du_res) const
{
  // Each UE has 1 SRS resource, with UE resource ID 0.
  res_out.id.cell_res_id               = du_res.cell_res_id;
  res_out.id.ue_res_id                 = static_cast<srs_config::srs_res_id>(0U);
  res_out.nof_ports                    = srs_config::srs_resource::nof_srs_ports::port1;
  res_out.tx_comb.size                 = common.tx_comb;
  res_out.tx_comb.tx_comb_offset       = du_res.tx_comb_offset.value();
  res_out.tx_comb.tx_comb_cyclic_shift = du_res.cs;
  res_out.freq_domain_pos              = du_res.freq_dom_position;
  res_out.res_mapping.start_pos        = NOF_OFDM_SYM_PER_SLOT_NORMAL_CP - du_res.symbols.start() - 1;
  res_out.res_mapping.nof_symb         = static_cast<srs_nof_symbols>(du_res.symbols.length());
  res_out.sequence_id                  = du_res.sequence_id;

  // Frequency hopping is disabled, as per TS 38.211, Section 6.4.1.4.3.
  res_out.freq_hop.c_srs    = common.c_srs;
  res_out.freq_hop.b_srs    = 0U;
  res_out.freq_hop.b_hop    = 0U;
  res_out.freq_domain_shift = common.freq_shift;
}

std::unique_ptr<srs_cell_rrm_policy> ocudu::create_srs_cell_rrm_policy(const ran_cell_config& cell_cfg)
{
  srs_policy_common common = make_srs_policy_common(cell_cfg);
  switch (cell_cfg.init_bwp.srs_cfg.srs_type_enabled) {
    case srs_type::disabled:
      return std::make_unique<srs_disabled_rrm_policy>(std::move(common));
    case srs_type::periodic:
      return std::make_unique<srs_periodic_rrm_policy>(std::move(common), cell_cfg);
    case srs_type::aperiodic:
      return std::make_unique<srs_aperiodic_rrm_policy>(std::move(common), cell_cfg);
  }
  ocudu_assertion_failure("Invalid SRS type");
  return nullptr;
}

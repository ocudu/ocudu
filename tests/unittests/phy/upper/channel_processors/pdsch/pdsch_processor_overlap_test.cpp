// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

/// \file
/// \brief Tests PDSCH transmissions with two codewords mapped onto overlapping resource grid ports.
///
/// The flexible PDSCH processor is checked against the generic PDSCH processor.

#include "compare_sequences.h"
#include "pdsch_processor_helpers.h"
#include "pdsch_processor_test_doubles.h"
#include "ocudu/phy/generic_functions/precoding/precoding_factories.h"
#include "ocudu/phy/support/resource_grid_reader.h"
#include "ocudu/phy/support/support_factories.h"
#include "ocudu/phy/upper/channel_processors/pdsch/factories.h"
#include "ocudu/ran/sch/tbs_calculator.h"
#include "ocudu/support/executors/task_worker_pool.h"
#include <gtest/gtest.h>
#include <random>

using namespace ocudu;

namespace {

/// Number of resource grid ports. Both codewords are precoded onto all of them.
constexpr unsigned nof_ports = 8;
/// Number of allocated PRB.
constexpr unsigned nof_prb = 52;
/// Number of subcarriers of the resource grid.
constexpr unsigned nof_subc = nof_prb * NOF_SUBCARRIERS_PER_RB;
/// Index of the first OFDM symbol of the transmission.
constexpr unsigned start_symbol = 2;
/// Number of OFDM symbols of the transmission.
constexpr unsigned nof_symbols = 12;
/// Number of DM-RS CDM groups without data.
constexpr unsigned nof_cdm_groups = 2;
/// Number of threads of the flexible PDSCH processor executor.
constexpr unsigned nof_threads = 4;
/// Task queue policy of the flexible PDSCH processor executor.
constexpr auto queue_policy = concurrent_queue_policy::locking_mpmc;
/// Sleep time of the idle executor threads.
constexpr auto worker_sleep_time = std::chrono::microseconds(10);
/// Relative difference of one unit in the last place of a brain floating point number, with 8 significand bits.
constexpr float bf16_ulp = 1.0F / 128.0F;

/// Codeword parameters: modulation and target code rate times 1024.
using codeword_params = std::pair<modulation_scheme, float>;

/// Test parameters: number of layers, parameters of both codewords and flexible processor codeblock batch length.
using test_params = std::tuple<unsigned, std::pair<codeword_params, codeword_params>, unsigned>;

std::mt19937 rgen(1234);

/// Creates a precoding matrix with random coefficients on all layers and ports.
precoding_weight_matrix make_dense_matrix(unsigned nof_layers)
{
  std::uniform_real_distribution<float> dist(-0.5F, 0.5F);
  precoding_weight_matrix               mimo(nof_layers, nof_ports);
  for (unsigned i_layer = 0; i_layer != nof_layers; ++i_layer) {
    for (unsigned i_port = 0; i_port != nof_ports; ++i_port) {
      mimo.set_coefficient({dist(rgen), dist(rgen)}, i_layer, i_port);
    }
  }
  return mimo;
}

class PdschProcessorOverlapFixture : public ::testing::TestWithParam<test_params>
{
protected:
  static void SetUpTestSuite()
  {
    // Create pseudo-random sequence generator factory.
    std::shared_ptr<pseudo_random_generator_factory> prg_factory = create_pseudo_random_generator_sw_factory();
    report_fatal_error_if_not(prg_factory, "Invalid pseudo-random generator factory.");

    // Create modulation mapper factory.
    std::shared_ptr<modulation_mapper_factory> modulator_factory = create_modulation_mapper_factory();
    report_fatal_error_if_not(modulator_factory, "Invalid modulation mapper factory.");

    // Create CRC calculator factory.
    std::shared_ptr<crc_calculator_factory> crc_factory = create_crc_calculator_factory_sw("auto");
    report_fatal_error_if_not(crc_factory, "Invalid CRC calculator factory.");

    // Create LDPC encoder factory.
    std::shared_ptr<ldpc_encoder_factory> ldpc_enc_factory = create_ldpc_encoder_factory_sw("auto");
    report_fatal_error_if_not(ldpc_enc_factory, "Invalid LDPC encoder factory.");

    // Create LDPC rate matcher factory.
    std::shared_ptr<ldpc_rate_matcher_factory> ldpc_rm_factory = create_ldpc_rate_matcher_factory_sw();
    report_fatal_error_if_not(ldpc_rm_factory, "Invalid LDPC rate matcher factory.");

    // Create LDPC segmenter factory.
    segmenter_factory = create_ldpc_segmenter_tx_factory_sw(crc_factory);
    report_fatal_error_if_not(segmenter_factory, "Invalid LDPC segmenter factory.");

    // Create channel precoder factory.
    std::shared_ptr<channel_precoder_factory> precoder_factory = create_channel_precoder_factory("auto");
    report_fatal_error_if_not(precoder_factory, "Invalid channel precoder factory.");

    // Create resource grid mapper factory.
    rg_mapper_factory = create_resource_grid_mapper_factory(precoder_factory);
    report_fatal_error_if_not(rg_mapper_factory, "Invalid resource grid mapper factory.");

    // Create DM-RS for PDSCH generator factory.
    dmrs_factory = create_dmrs_pdsch_processor_factory_sw(prg_factory, rg_mapper_factory);
    report_fatal_error_if_not(dmrs_factory, "Invalid DM-RS for PDSCH generator factory.");

    // Create PT-RS for PDSCH generator factory.
    ptrs_factory = create_ptrs_pdsch_generator_generic_factory(prg_factory, rg_mapper_factory);
    report_fatal_error_if_not(ptrs_factory, "Invalid PT-RS for PDSCH generator factory.");

    // Create PDSCH modulator factory.
    std::shared_ptr<pdsch_modulator_factory> pdsch_mod_factory =
        create_pdsch_modulator_factory_sw(modulator_factory, prg_factory, rg_mapper_factory);
    report_fatal_error_if_not(pdsch_mod_factory, "Invalid PDSCH modulator factory.");

    // Create PDSCH encoder factory.
    pdsch_encoder_factory_sw_configuration pdsch_enc_config;
    pdsch_enc_config.encoder_factory                         = ldpc_enc_factory;
    pdsch_enc_config.rate_matcher_factory                    = ldpc_rm_factory;
    pdsch_enc_config.segmenter_factory                       = segmenter_factory;
    std::shared_ptr<pdsch_encoder_factory> pdsch_enc_factory = create_pdsch_encoder_factory_sw(pdsch_enc_config);
    report_fatal_error_if_not(pdsch_enc_factory, "Invalid PDSCH encoder factory.");

    // Create generic PDSCH processor factory.
    generic_factory =
        create_pdsch_processor_factory_sw(pdsch_enc_factory, pdsch_mod_factory, dmrs_factory, ptrs_factory);
    report_fatal_error_if_not(generic_factory, "Invalid generic PDSCH processor factory.");

    // Create PDSCH block processor factory.
    block_processor_factory =
        create_pdsch_block_processor_factory_sw(ldpc_enc_factory, ldpc_rm_factory, prg_factory, modulator_factory);
    report_fatal_error_if_not(block_processor_factory, "Invalid PDSCH block processor factory.");

    // Create the executor of the flexible PDSCH processor.
    worker_pool = std::make_unique<task_worker_pool<queue_policy>>("pdsch_test", nof_threads, 1024, worker_sleep_time);
    executor    = std::make_unique<task_worker_pool_executor<queue_policy>>(*worker_pool);
  }

  static void TearDownTestSuite()
  {
    executor.reset();
    worker_pool->stop();
    worker_pool.reset();
    generic_factory.reset();
    block_processor_factory.reset();
    ptrs_factory.reset();
    dmrs_factory.reset();
    rg_mapper_factory.reset();
    segmenter_factory.reset();
  }

  void SetUp() override
  {
    // Each test case generates the same data, regardless of the other test cases that run.
    rgen.seed(1234);

    auto [nof_layers, cw_params, batch_length] = GetParam();

    // More than four layers require a double-symbol DM-RS.
    dmrs_symbol_mask dmrs_mask(MAX_NSYMB_PER_SLOT);
    dmrs_mask.set(2);
    dmrs_mask.set(3);

    // Each layer is carried by a different DM-RS port.
    dmrs_port_mask dmrs_ports(DMRS_MAX_NPORTS);
    dmrs_ports.fill(0, nof_layers);

    pdu = pdsch_processor::pdu_t{.context                     = std::nullopt,
                                 .slot                        = slot_point(subcarrier_spacing::kHz30, 0),
                                 .rnti                        = to_rnti(0x4601),
                                 .bwp_size_rb                 = nof_prb,
                                 .bwp_start_rb                = 0,
                                 .cp                          = cyclic_prefix::NORMAL,
                                 .codewords                   = {},
                                 .n_id                        = 77,
                                 .ref_point                   = pdsch_processor::pdu_t::CRB0,
                                 .dmrs_symbol_mask            = dmrs_mask,
                                 .dmrs                        = dmrs_config_type::type1,
                                 .scrambling_id               = 77,
                                 .n_scid                      = false,
                                 .nof_cdm_groups_without_data = nof_cdm_groups,
                                 .dmrs_ports                  = dmrs_ports,
                                 .freq_alloc                  = rb_allocation::make_type1(0, nof_prb),
                                 .start_symbol_index          = start_symbol,
                                 .nof_symbols                 = nof_symbols,
                                 .tbs_lbrm                    = units::bytes(ldpc::MAX_CODEBLOCK_SIZE / 8),
                                 .reserved                    = {},
                                 .ptrs                        = std::nullopt,
                                 .ratio_pdsch_dmrs_to_sss_dB  = 0.0F,
                                 .ratio_pdsch_data_to_sss_dB  = 3.0F,
                                 .precoding_and_beamforming =
                                     precoding_beamforming_configuration::make_wideband(make_dense_matrix(nof_layers))};

    add_codeword(cw_params.first, pdsch_get_codeword_layers(nof_layers, 0).length());
    add_codeword(cw_params.second, pdsch_get_codeword_layers(nof_layers, 1).length());
  }

  /// Adds a codeword and its random transport block, with the transport block size for its layers.
  void add_codeword(const codeword_params& cw, unsigned nof_layers_cw)
  {
    sch_mcs_description mcs = {cw.first, cw.second};

    tbs_calculator_configuration tbs_config = {};
    tbs_config.mcs_descr                    = mcs;
    tbs_config.n_prb                        = nof_prb;
    tbs_config.nof_layers                   = nof_layers_cw;
    tbs_config.nof_symb_sh                  = nof_symbols;
    tbs_config.nof_dmrs_prb =
        get_nof_re_per_prb(dmrs_config_type::type1) * pdu.dmrs_symbol_mask.count() * nof_cdm_groups;
    units::bytes tbs = tbs_calculator_calculate(tbs_config);

    unsigned i_cw = pdu.codewords.size();
    pdu.codewords.push_back(
        {mcs.modulation, i_cw, get_ldpc_base_graph(mcs.get_normalised_target_code_rate(), tbs.to_bits())});

    std::uniform_int_distribution<unsigned> dist(0, 255);
    data[i_cw].resize(tbs.value());
    std::generate(data[i_cw].begin(), data[i_cw].end(), [&dist]() { return static_cast<uint8_t>(dist(rgen)); });
  }

  /// Processes the PDSCH transmission and returns the resource grid.
  std::unique_ptr<resource_grid> run(pdsch_processor& processor) const
  {
    std::unique_ptr<resource_grid> grid =
        create_resource_grid_factory()->create(nof_ports, MAX_NSYMB_PER_SLOT, nof_subc);
    grid->set_all_zero();

    static_vector<shared_transport_block, pdsch_processor::MAX_NOF_TRANSPORT_BLOCKS> tbs;
    for (const std::vector<uint8_t>& tb : data) {
      tbs.emplace_back(tb);
    }

    pdsch_processor_notifier_spy notifier;
    processor.process(grid->get_writer(), notifier, tbs, pdu);
    notifier.wait_for_finished();
    return grid;
  }

  static std::shared_ptr<ldpc_segmenter_tx_factory>               segmenter_factory;
  static std::shared_ptr<resource_grid_mapper_factory>            rg_mapper_factory;
  static std::shared_ptr<dmrs_pdsch_processor_factory>            dmrs_factory;
  static std::shared_ptr<ptrs_pdsch_generator_factory>            ptrs_factory;
  static std::shared_ptr<pdsch_processor_factory>                 generic_factory;
  static std::shared_ptr<pdsch_block_processor_factory>           block_processor_factory;
  static std::unique_ptr<task_worker_pool<queue_policy>>          worker_pool;
  static std::unique_ptr<task_worker_pool_executor<queue_policy>> executor;

  /// PDSCH transmission with two codewords on overlapping ports.
  pdsch_processor::pdu_t pdu;
  /// Transport block of each codeword.
  std::array<std::vector<uint8_t>, pdsch_constants::MAX_NOF_CODEWORDS> data;
};

std::shared_ptr<ldpc_segmenter_tx_factory>               PdschProcessorOverlapFixture::segmenter_factory;
std::shared_ptr<resource_grid_mapper_factory>            PdschProcessorOverlapFixture::rg_mapper_factory;
std::shared_ptr<dmrs_pdsch_processor_factory>            PdschProcessorOverlapFixture::dmrs_factory;
std::shared_ptr<ptrs_pdsch_generator_factory>            PdschProcessorOverlapFixture::ptrs_factory;
std::shared_ptr<pdsch_processor_factory>                 PdschProcessorOverlapFixture::generic_factory;
std::shared_ptr<pdsch_block_processor_factory>           PdschProcessorOverlapFixture::block_processor_factory;
std::unique_ptr<task_worker_pool<queue_policy>>          PdschProcessorOverlapFixture::worker_pool;
std::unique_ptr<task_worker_pool_executor<queue_policy>> PdschProcessorOverlapFixture::executor;

} // namespace

// Checks that the flexible processor produces the same grid as the generic processor, up to the precoder rounding.
TEST_P(PdschProcessorOverlapFixture, FlexibleVsGeneric)
{
  unsigned batch_length = std::get<2>(GetParam());

  // The dense precoding matrix maps both codewords onto all ports.
  ASSERT_TRUE(pdsch_codewords_overlap(pdu.precoding_and_beamforming, 2));

  std::unique_ptr<pdsch_processor> generic = generic_factory->create();
  ASSERT_NE(generic, nullptr);

  // The thread that calls the processor also runs codeblock batches, so it counts as one more concurrent thread.
  std::shared_ptr<pdsch_processor_factory> flexible_factory =
      create_pdsch_flexible_processor_factory_sw(segmenter_factory,
                                                 block_processor_factory,
                                                 rg_mapper_factory,
                                                 dmrs_factory,
                                                 ptrs_factory,
                                                 *executor,
                                                 nof_threads + 1,
                                                 batch_length);
  ASSERT_NE(flexible_factory, nullptr);
  std::unique_ptr<pdsch_processor> flexible = flexible_factory->create();
  ASSERT_NE(flexible, nullptr);

  std::unique_ptr<resource_grid> expected = run(*generic);
  std::unique_ptr<resource_grid> actual   = run(*flexible);

  for (unsigned i_port = 0; i_port != nof_ports; ++i_port) {
    for (unsigned i_symbol = 0; i_symbol != MAX_NSYMB_PER_SLOT; ++i_symbol) {
      span<const cbf16_t> expected_view = expected->get_reader().get_view(i_port, i_symbol).first(nof_subc);
      span<const cbf16_t> actual_view   = actual->get_reader().get_view(i_port, i_symbol).first(nof_subc);

      // The processors split the resource elements in different blocks, and the precoder rounding depends on the
      // position of the resource element within the block. The error of each resource element is relative to one
      // brain floating point unit in the last place of the expected value, so the tolerance is one.
      error_type<std::string> result = compare_sequences(
          actual_view,
          expected_view,
          [](const cbf16_t& actual_re, const cbf16_t& expected_re) {
            return std::abs(to_cf(actual_re) - to_cf(expected_re)) / (bf16_ulp * std::abs(to_cf(expected_re)) + 1e-6F);
          },
          1.0F);
      ASSERT_TRUE(result.has_value()) << fmt::format("port={} symbol={}\n", i_port, i_symbol) << result.error();
    }
  }
}

// The batch lengths split the first codeword into batches of one or more codeblocks; the largest one processes it in a
// single batch.
INSTANTIATE_TEST_SUITE_P(
    PdschProcessorOverlap,
    PdschProcessorOverlapFixture,
    ::testing::Combine(::testing::Values(5, 6, 7, 8),
                       ::testing::Values(std::make_pair(codeword_params{modulation_scheme::QPSK, 120},
                                                        codeword_params{modulation_scheme::QAM256, 900}),
                                         std::make_pair(codeword_params{modulation_scheme::QAM64, 700},
                                                        codeword_params{modulation_scheme::QAM16, 300}),
                                         std::make_pair(codeword_params{modulation_scheme::QAM256, 600},
                                                        codeword_params{modulation_scheme::QAM256, 600})),
                       ::testing::Values(1, 2, 5, 1000)));

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/adt/format.h"
#include "ocudu/ran/csi_report/csi_report_configuration.h"
#include "ocudu/ran/csi_report/csi_report_data.h"
#include "ocudu/ran/csi_report/csi_report_formatters.h"
#include "ocudu/ran/csi_report/csi_report_on_pusch_helpers.h"
#include "ocudu/ran/precoding/precoding_codebook_type2_helpers.h"
#include "fmt/ostream.h"
#include <gtest/gtest.h>
#include <random>

using namespace ocudu;

namespace {

// Valid CSI configuration.
const csi_report_configuration base_csi_configuration = {
    // Number of CSI RS resources.
    1,
    // Number of reported Resource Sets.
    1,
    // PMI codebook.
    pmi_codebook_one_port{},
    // RI restriction.
    ~ri_restriction_type(1),
    // CSI report quantities.
    csi_report_quantities::cri_ri_cqi};

// Valid CSI Part 1 payload.
const csi_report_packed base_csi1_packed =
    csi_report_packed(get_csi_report_pusch_size(base_csi_configuration).part1_size.value());

// Type II codebook with four CSI-RS ports and two combined beams.
const pmi_codebook_config typeII_two_beams_codebook =
    pmi_codebook_typeII{pmi_codebook_single_panel_config::two_one, 2, pmi_codebook_typeII_phase_size::qpsk, false};

// Type II codebook with eight CSI-RS ports and three combined beams.
const pmi_codebook_config typeII_three_beams_codebook =
    pmi_codebook_typeII{pmi_codebook_single_panel_config::four_one, 3, pmi_codebook_typeII_phase_size::qpsk, false};

// CSI validator test case parameters.
struct csi_validator_test_params {
  csi_report_configuration config      = base_csi_configuration;
  csi_report_packed        csi1_packed = base_csi1_packed;
  csi_report_packed        csi2_packed = csi_report_packed(0);
  std::string              assert_message;
};

struct csi_validator_test_case {
  std::function<csi_validator_test_params()> get_test_params;
};

std::ostream& operator<<(std::ostream& os, const csi_validator_test_case& test_case)
{
  fmt::print(os, "{}", test_case.get_test_params().config);
  return os;
}

// Test cases are implemented as lambda functions that generate and return an invalid CSI payload, along with the
// expected assert message.
const std::vector<csi_validator_test_case> csi_pusch_validator_test_data = {
    {
        [] {
          csi_validator_test_params entry = {};
          entry.config.pmi_codebook       = pmi_codebook_two_port{};
          entry.config.ri_restriction.resize(1);
          entry.assert_message = fmt::format(
              R"(The RI restriction set size\, i\.e\.\, {}\, is smaller than the maximum rank\, i\.e\.\, 2\.)",
              entry.config.ri_restriction.size());
          return entry;
        },
    },
    {
        [] {
          csi_validator_test_params entry = {};
          entry.config.pmi_codebook       = pmi_codebook_two_port{};
          entry.config.ri_restriction.resize(3);
          entry.config.ri_restriction.set(2);
          entry.assert_message = fmt::format(
              R"(The RI restriction set\, i\.e\.\, {}\, allows higher rank values than the maximum rank\, i\.e\.\, 2\.)",
              entry.config.ri_restriction);
          return entry;
        },
    },
    {
        [] {
          csi_validator_test_params entry = {};
          entry.config.pmi_codebook       = std::monostate();
          entry.assert_message            = fmt::format(R"(Unsupported PMI codebook type\.)");
          return entry;
        },
    },
    {
        [] {
          csi_validator_test_params entry   = {};
          entry.config.nof_csi_rs_resources = 0;
          entry.assert_message              = fmt::format(
              R"(The number of CSI-RS resources in the resource set\, i\.e\.\, {} exceeds the valid range \[1\.\.64\]\.)",
              entry.config.nof_csi_rs_resources);
          return entry;
        },
    },
    {
        [] {
          csi_validator_test_params entry = {};
          entry.config.quantities         = csi_report_quantities::other;
          entry.assert_message            = fmt::format(R"(Invalid CSI report quantities\.)");
          return entry;
        },
    },
    {
        [] {
          csi_validator_test_params entry = {};
          entry.config.pmi_codebook       = pmi_codebook_two_port{};
          entry.config.quantities         = csi_report_quantities::cri_ri_li_pmi_cqi;
          entry.config.ri_restriction.resize(2);
          entry.assert_message =
              fmt::format(R"(PUSCH CSI Part 2 is required for more than one CSI-RS port when PMI is reported\.)");
          return entry;
        },
    },
    {
        [] {
          csi_validator_test_params entry = {};

          units::bits csi1_size         = get_csi_report_pusch_size(base_csi_configuration).part1_size;
          units::bits invalid_csi1_size = csi1_size + units::bits(1);
          entry.csi1_packed             = csi_report_packed(invalid_csi1_size.value());
          entry.assert_message          = fmt::format(
              R"(The number of packed bits for CSI Part 1 \(i\.e\.\, {}\) is not equal to the CSI Part 1 size \(i\.e\.\, {}\)\.)",
              invalid_csi1_size,
              csi1_size);
          return entry;
        },
    },
    {
        [] {
          csi_validator_test_params entry = {};

          // Enable CSI report Part 2.
          entry.config.pmi_codebook   = pmi_codebook_two_port{};
          entry.config.quantities     = csi_report_quantities::cri_ri_pmi_cqi;
          entry.config.ri_restriction = ~ri_restriction_type(2);

          // Resize CSI report Part 1 to the valid dimensions.
          units::bits csi1_size = get_csi_report_pusch_size(entry.config).part1_size;
          entry.csi1_packed     = csi_report_packed(csi1_size.value());

          // Resize CSI report Part 2 to an invalid value.
          units::bits csi2_size         = get_csi_report_pusch_size(entry.config).part2_max_size;
          units::bits invalid_csi2_size = csi2_size + units::bits(1);
          entry.csi2_packed             = csi_report_packed(invalid_csi2_size.value());
          entry.assert_message          = fmt::format(
              R"(The number of packed bits for CSI Part 2 \(i\.e\.\, {}\) is not equal to the CSI Part 2 size \(i\.e\.\, {})\.)",
              invalid_csi2_size,
              csi2_size);
          return entry;
        },
    },
    {
        [] {
          csi_validator_test_params entry = {};
          // This results in 4 CSI-RS ports and an RI size of 2 bit.
          entry.config.pmi_codebook =
              pmi_codebook_typeI_single_panel{pmi_codebook_single_panel_config::two_one, pmi_codebook_typeI_mode::one};
          entry.csi1_packed.resize(6);

          // Allow three different ranks, therefore RI can go from 0b00 to 0b10.
          entry.config.ri_restriction.resize(4);
          entry.config.ri_restriction.set(0);
          entry.config.ri_restriction.set(1);
          entry.config.ri_restriction.set(3);

          // Set the RI to a value of 0b11, which is not valid.
          entry.csi1_packed.set(0);
          entry.csi1_packed.set(1);

          entry.assert_message = fmt::format(
              R"(Packed RI\, i\.e\.\, 3\, is out of bounds given the number of allowed rank values\, i\.e\.\, 3\.)");
          return entry;
        },
    },
    {
        [] {
          csi_validator_test_params entry = {};

          // This results in six coefficients per layer and a strongest coefficient indicator size of 3 bit.
          entry.config.pmi_codebook   = typeII_three_beams_codebook;
          entry.config.quantities     = csi_report_quantities::cri_ri_pmi_cqi;
          entry.config.ri_restriction = ri_restriction_type({true, false});

          // Report a single non-zero wideband amplitude coefficient, which results in the smallest CSI Part 2.
          csi_report_size csi_size = get_csi_report_pusch_size(entry.config);
          entry.csi1_packed        = csi_report_packed(csi_size.part1_size.value());
          entry.csi2_packed        = csi_report_packed(csi_size.part2_min_size.value());

          // Set the strongest coefficient indicator, which comes after i_1_1 (2 bit) and i_1_2 (2 bit), to 0b111.
          entry.csi2_packed.fill(4, 7);

          entry.assert_message = fmt::format(
              R"(The strongest coefficient index \(i\.e\.\, 7\) exceeds the number of coefficients \(i\.e\.\, 6\)\.)");
          return entry;
        },
    },
    {
        [] {
          csi_validator_test_params entry = {};

          entry.config.pmi_codebook   = typeII_two_beams_codebook;
          entry.config.quantities     = csi_report_quantities::cri_ri_pmi_cqi;
          entry.config.ri_restriction = ri_restriction_type({true, false});

          // Report a single non-zero wideband amplitude coefficient in CSI Part 1.
          csi_report_size csi_size = get_csi_report_pusch_size(entry.config);
          entry.csi1_packed        = csi_report_packed(csi_size.part1_size.value());
          entry.csi2_packed        = csi_report_packed(csi_size.part2_min_size.value());

          // Set the last wideband amplitude to a non-zero value, in addition to the one of the strongest coefficient.
          entry.csi2_packed.set(entry.csi2_packed.size() - 1);

          entry.assert_message = fmt::format(
              R"(The number of unpacked non-zero wideband amplitudes \(i\.e\.\, 2\) does not match the number reported in CSI Part 1 \(i\.e\.\, 1\)\.)");
          return entry;
        },
    },
};

class CsiReportPuschValidatorFixture : public ::testing::TestWithParam<csi_validator_test_case>
{
protected:
  csi_report_configuration configuration;
  csi_report_packed        csi1_packed;
  csi_report_packed        csi2_packed;
  std::string              expected_assert_message;

  void SetUp() override
  {
    const csi_validator_test_params& test_params = GetParam().get_test_params();
    configuration                                = test_params.config;
    csi1_packed                                  = test_params.csi1_packed;
    csi2_packed                                  = test_params.csi2_packed;
    expected_assert_message                      = test_params.assert_message;
  }
};

TEST_P(CsiReportPuschValidatorFixture, csiReportPuschUnpackingDeathTest)
{
  // Use thread safe death test.
  ::testing::GTEST_FLAG(death_test_style) = "threadsafe";

  // Make sure the configuration is invalid.
  ASSERT_FALSE(validate_pusch_csi_payload(csi1_packed, csi2_packed, configuration));

  // Unpack CSI.
#ifdef ASSERTS_ENABLED
  ASSERT_DEATH({ csi_report_unpack_pusch(csi1_packed, csi2_packed, configuration); }, expected_assert_message);
#endif // ASSERTS_ENABLED
}

INSTANTIATE_TEST_SUITE_P(CsiReportPuschValidatorTest,
                         CsiReportPuschValidatorFixture,
                         ::testing::ValuesIn(csi_pusch_validator_test_data));

TEST(CsiReportPuschValidatorTest, onePortWithoutRiRestrictionIsValid)
{
  csi_report_configuration configuration = base_csi_configuration;
  configuration.ri_restriction           = {};

  ASSERT_TRUE(validate_pusch_csi_payload(base_csi1_packed, csi_report_packed(0), configuration));
}
TEST(CsiReportPuschValidatorTest, typeIIBeamGroupSelectionOutOfRangeIsInvalid)
{
  // With (N1, N2) = (2, 2) and two combined beams, there are C(4, 2) = 6 beam group combinations, and i_1_2 is 3 bit.
  const pmi_codebook_typeII codebook = {
      pmi_codebook_single_panel_config::two_two, 2, pmi_codebook_typeII_phase_size::qpsk, false};
  csi_report_configuration configuration = base_csi_configuration;
  configuration.pmi_codebook             = codebook;
  configuration.quantities               = csi_report_quantities::cri_ri_pmi_cqi;
  configuration.ri_restriction           = ri_restriction_type({true, false});

  // Report a single non-zero wideband amplitude coefficient, which results in the smallest CSI Part 2.
  const csi_report_size        csi_size    = get_csi_report_pusch_size(configuration);
  const csi_report_packed      csi1_packed = csi_report_packed(csi_size.part1_size.value());
  csi_report_packed            csi2_packed = csi_report_packed(csi_size.part2_min_size.value());
  const pmi_typeII_param_sizes sizes       = get_pmi_sizes_typeII(codebook, {1});
  ASSERT_EQ(sizes.i_1_2, 3);
  ASSERT_TRUE(validate_pusch_csi_payload(csi1_packed, csi2_packed, configuration));

  // Only the beam group combinations below six are valid.
  for (unsigned i_1_2 : {5U, 6U, 7U}) {
    for (unsigned i_bit = 0; i_bit != sizes.i_1_2; ++i_bit) {
      // The fields are packed MSB first.
      if ((i_1_2 >> (sizes.i_1_2 - 1 - i_bit)) & 1U) {
        csi2_packed.set(sizes.i_1_1 + i_bit);
      } else {
        csi2_packed.reset(sizes.i_1_1 + i_bit);
      }
    }
    ASSERT_EQ(validate_pusch_csi_payload(csi1_packed, csi2_packed, configuration), i_1_2 < 6) << "i_1_2=" << i_1_2;
  }
}

TEST(CsiReportPuschValidatorTest, rsrpReportIsValidatedAndUnpacked)
{
  for (csi_report_quantities quantities : {csi_report_quantities::cri_rsrp, csi_report_quantities::ssb_index_rsrp}) {
    csi_report_configuration configuration = base_csi_configuration;
    configuration.nof_csi_rs_resources     = 4;
    configuration.pmi_codebook             = std::monostate{};
    configuration.ri_restriction           = {};
    configuration.quantities               = quantities;

    const unsigned          csi1_size   = get_csi_report_pusch_size(configuration).part1_size.value();
    const csi_report_packed csi1_packed = csi_report_packed(csi1_size);

    // A report of the expected size is valid and unpacked.
    ASSERT_TRUE(validate_pusch_csi_payload(csi1_packed, csi_report_packed(0), configuration));
    const csi_report_data data = csi_report_unpack_pusch(csi1_packed, csi_report_packed(0), configuration);
    ASSERT_EQ(data.rsrp_dBm.size(), 1);

    // A report of another size, or with a CSI Part 2, is invalid.
    ASSERT_FALSE(validate_pusch_csi_payload(csi_report_packed(csi1_size + 1), csi_report_packed(0), configuration));
    ASSERT_FALSE(validate_pusch_csi_payload(csi1_packed, csi_report_packed(1), configuration));
  }
}
} // namespace

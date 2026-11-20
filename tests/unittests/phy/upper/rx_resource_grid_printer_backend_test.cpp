// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "../support/resource_grid_test_doubles.h"
#include "rx_resource_grid_printer_backend.h"
#include "upper_phy_rx_results_notifier_test_doubles.h"
#include "ocudu/ocudulog/ocudulog.h"
#include "ocudu/ocuduvec/zero.h"
#include <filesystem>
#include <gtest/gtest.h>

using namespace ocudu;

namespace {

/// Resource grid reader that returns zeros. Only the methods used by the printer backend are implemented.
class zero_resource_grid_reader : public resource_grid_reader
{
public:
  explicit zero_resource_grid_reader(unsigned nof_rb_) : nof_rb(nof_rb_) {}

  unsigned get_nof_ports() const override { return 1; }

  unsigned get_nof_subc() const override { return nof_rb * NOF_SUBCARRIERS_PER_RB; }

  unsigned get_nof_symbols() const override { return MAX_NSYMB_PER_SLOT; }

  bool is_empty(unsigned /* port */) const override { return false; }

  bool is_empty() const override { return false; }

  crb_interval get_allocation_range(unsigned /* port */, unsigned /* symbol */) const override { return {}; }

  span<cf_t> get(span<cf_t> symbols,
                 unsigned /* port */,
                 unsigned /* l */,
                 unsigned /* k_init */,
                 const bounded_bitset<MAX_NOF_SUBCARRIERS>& /* mask */) const override
  {
    return symbols;
  }

  span<cbf16_t> get(span<cbf16_t> symbols,
                    unsigned /* port */,
                    unsigned /* l */,
                    unsigned /* k_init */,
                    const bounded_bitset<MAX_NOF_SUBCARRIERS>& /* mask */) const override
  {
    return symbols;
  }

  void get(span<cf_t> symbols,
           unsigned /* port */,
           unsigned /* l */,
           unsigned /* k_init */,
           unsigned /* stride */) const override
  {
    ocuduvec::zero(symbols);
  }

  void get(span<cbf16_t> /* symbols */, unsigned /* port */, unsigned /* l */, unsigned /* k_init */) const override {}

  span<const cbf16_t> get_view(unsigned /* port */, unsigned /* l */) const override { return {}; }

  span<const cbf16_t> get_buffer() const override { return {}; }

private:
  unsigned nof_rb;
};

class RxResourceGridPrinterBackendFixture : public ::testing::Test
{
protected:
  static constexpr unsigned nof_rb = 1;
  /// Size in bytes of one written resource grid (one port, all OFDM symbols, all subcarriers).
  static constexpr size_t grid_size_bytes = nof_rb * NOF_SUBCARRIERS_PER_RB * MAX_NSYMB_PER_SLOT * sizeof(cf_t);
  /// Slot used by the tests. Since the slot point wraps around with the hyperframe, reusing it after other slots
  /// emulates a slot with the same identity after the SFN wraps around.
  static constexpr slot_point test_slot = {0, 10, 1};

  void SetUp() override
  {
    ocudulog::basic_logger& logger = ocudulog::fetch_basic_logger("RX_PRINTER_TEST", false);
    logger.set_level(ocudulog::basic_levels::info);

    grid    = shared_rg.get_grid();
    backend = std::make_unique<rx_resource_grid_printer_backend>(logger, filename, nof_rb, interval<unsigned>(0, 1));
    backend->on_new_sector(0, std::make_unique<upper_phy_rx_results_notifier_spy>());
  }

  void TearDown() override
  {
    backend.reset();
    grid = {};
    std::filesystem::remove(filename);
  }

  /// Buffers the grid for the given slot, as done when the last OFDM symbol of the slot is received.
  void buffer_grid(slot_point slot)
  {
    backend->handle_rx_symbol({.sector = 0, .slot = slot, .symbol = MAX_NSYMB_PER_SLOT - 1}, grid);
  }

  /// Triggers writing the grid for the given slot.
  void trigger(slot_point slot) { backend->on_grid_trigger(0, slot); }

  /// Waits for the pending tasks, closes the file and returns the number of grids written in it.
  size_t stop_and_count_written_grids()
  {
    backend->stop();
    size_t file_size = std::filesystem::file_size(filename);
    EXPECT_EQ(file_size % grid_size_bytes, 0) << "The file size is not a multiple of the grid size.";
    return file_size / grid_size_bytes;
  }

  /// Output file, unique for each test so that tests can run in parallel.
  std::string filename = ::testing::TempDir() + "rx_grid_printer_backend_test_" +
                         ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".bin";
  zero_resource_grid_reader                         reader{nof_rb};
  resource_grid_writer_spy                          writer{0, 0, 0};
  resource_grid_spy                                 rg{reader, writer};
  shared_resource_grid_spy                          shared_rg{rg};
  shared_resource_grid                              grid;
  std::unique_ptr<rx_resource_grid_printer_backend> backend;
};

} // namespace

/// Catches a grid that is not written, or written more than once, when triggers arrive after the grid is buffered.
TEST_F(RxResourceGridPrinterBackendFixture, TriggerAfterGridIsWrittenOnce)
{
  buffer_grid(test_slot);
  trigger(test_slot);
  trigger(test_slot);

  ASSERT_EQ(stop_and_count_written_grids(), 1);
}

/// Catches triggers from PDUs ending before the last OFDM symbol being dropped because they arrive before the grid is
/// buffered.
TEST_F(RxResourceGridPrinterBackendFixture, TriggerBeforeGridIsWrittenOnce)
{
  trigger(test_slot);
  trigger(test_slot);
  buffer_grid(test_slot);

  ASSERT_EQ(stop_and_count_written_grids(), 1);
}

/// Catches grids written without any trigger.
TEST_F(RxResourceGridPrinterBackendFixture, NoTriggerNoWrite)
{
  buffer_grid(test_slot);
  buffer_grid(test_slot + 1);

  ASSERT_EQ(stop_and_count_written_grids(), 0);
}

/// Catches late triggers being kept pending and writing an unrelated grid with the same slot identity after the SFN
/// wraps around.
TEST_F(RxResourceGridPrinterBackendFixture, LateTriggerIsDropped)
{
  // The grid of the triggered slot has already been replaced by a newer grid with the same index.
  buffer_grid(test_slot);
  buffer_grid(test_slot + 5);
  trigger(test_slot);

  // A grid with the same slot identity after the SFN wraps around must not be written.
  buffer_grid(test_slot);

  ASSERT_EQ(stop_and_count_written_grids(), 0);
}

/// Catches pending triggers whose grid is never buffered surviving until the SFN wraps around and writing an unrelated
/// grid with the same slot identity.
TEST_F(RxResourceGridPrinterBackendFixture, PendingTriggerExpiresWhenGridIsMissed)
{
  // The trigger arrives before the grid, but the grid of the triggered slot is never buffered (e.g., because the
  // worker queue was full). The next grid with the same index expires the pending trigger.
  trigger(test_slot);
  buffer_grid(test_slot + 5);

  // A grid with the same slot identity after the SFN wraps around must not be written.
  buffer_grid(test_slot);

  ASSERT_EQ(stop_and_count_written_grids(), 0);
}

/// Catches pending triggers being expired by grids with a different index, which would drop them too early.
TEST_F(RxResourceGridPrinterBackendFixture, PendingTriggerOfOtherIndexIsKept)
{
  trigger(test_slot);
  buffer_grid(test_slot + 1);
  buffer_grid(test_slot + 2);
  buffer_grid(test_slot);

  ASSERT_EQ(stop_and_count_written_grids(), 1);
}

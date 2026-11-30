// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "../../../../lib/ofh/support/prach_context_repository.h"
#include "../../phy/support/resource_grid_test_doubles.h"
#include "ocudu/phy/support/prach_buffer.h"
#include "ocudu/phy/support/shared_prach_buffer.h"
#include "ocudu/ran/cyclic_prefix.h"
#include "ocudu/ran/prach/prach_format_type.h"
#include "ocudu/ran/resource_block.h"
#include "ocudu/support/memory_pool/bounded_object_pool.h"

namespace ocudu {
namespace ofh {
namespace testing {

/// Returns the mappings of the given number of time-domain occasions of the given length, one every stride symbols.
inline prach_occasion_mappings make_prach_occasion_mappings(unsigned start_symbol,
                                                            unsigned nof_symbols,
                                                            unsigned stride        = 0,
                                                            unsigned nof_occasions = 1)
{
  prach_occasion_mappings occasions;
  for (unsigned i_occasion = 0; i_occasion != nof_occasions; ++i_occasion) {
    unsigned start = start_symbol + i_occasion * stride;
    occasions.push_back({.metadata    = {.td_occasion = static_cast<uint8_t>(i_occasion), .fd_occasion = 0},
                         .ofh_symbols = {static_cast<uint8_t>(start), static_cast<uint8_t>(start + nof_symbols)}});
  }
  return occasions;
}

/// PRACH buffer dummy implementation.
class prach_buffer_dummy : public prach_buffer
{
  unsigned                    nof_symbols;
  static_vector<cbf16_t, 839> buffer;
  mutable bool                symbol_out_of_bounds;

public:
  prach_buffer_dummy(unsigned nof_symbols_, bool long_format = true) :
    nof_symbols((nof_symbols_ == 0) ? 1 : nof_symbols_), buffer(long_format ? 839 : 139), symbol_out_of_bounds(false)
  {
  }

  unsigned get_max_nof_ports() const override { return 1; }

  unsigned get_max_nof_td_occasions() const override { return 1; }

  unsigned get_max_nof_fd_occasions() const override { return 1; }

  unsigned get_max_nof_symbols() const override { return nof_symbols; }

  unsigned get_sequence_length() const override { return buffer.size(); }

  // See interface for documentation.
  span<const cbf16_t> get_buffer() const override { return buffer; }

  // \brief See interface for documentation.
  ///
  /// Every symbol of this dummy shares one sequence, so each of them starts at the beginning.
  unsigned get_symbol_offset(unsigned, unsigned, unsigned, unsigned) const override { return 0; }

  span<cbf16_t> get_symbol(unsigned i_port, unsigned i_td_occasion, unsigned i_fd_occasion, unsigned i_symbol) override
  {
    return buffer;
  }

  span<const cbf16_t>
  get_symbol(unsigned i_port, unsigned i_td_occasion, unsigned i_fd_occasion, unsigned i_symbol) const override
  {
    if (i_symbol >= nof_symbols) {
      symbol_out_of_bounds = true;
    }
    return buffer;
  }

  bool correct_symbols_requested() const { return !symbol_out_of_bounds; }
};

inline std::unique_ptr<prach_buffer_pool> create_prach_buffer_pool(prach_format_type format)
{
  std::vector<std::unique_ptr<prach_buffer>> prach_buffers;
  std::unique_ptr<prach_buffer>              buffer =
      std::make_unique<prach_buffer_dummy>(get_preamble_duration(format), is_long_preamble(format));
  prach_buffers.push_back(std::move(buffer));

  return std::make_unique<prach_buffer_pool>(prach_buffers);
}

inline std::unique_ptr<prach_buffer_pool> create_prach_buffer_pool(unsigned nof_symbols)
{
  std::vector<std::unique_ptr<prach_buffer>> prach_buffers;
  std::unique_ptr<prach_buffer>              buffer = std::make_unique<prach_buffer_dummy>(nof_symbols);
  prach_buffers.push_back(std::move(buffer));

  return std::make_unique<prach_buffer_pool>(prach_buffers);
}

inline std::unique_ptr<prach_buffer_pool> create_prach_buffer_pool(unsigned nof_symbols, prach_format_type format)
{
  std::vector<std::unique_ptr<prach_buffer>> prach_buffers;
  std::unique_ptr<prach_buffer> buffer = std::make_unique<prach_buffer_dummy>(nof_symbols, is_long_preamble(format));
  prach_buffers.push_back(std::move(buffer));

  return std::make_unique<prach_buffer_pool>(prach_buffers);
}

/// Spy implementation of the resource grid writer that returns if the functions were called.
class resource_grid_writer_bool_spy : public resource_grid_writer
{
  static inline const cbf16_t init_value{-1.0, +1.0};

  bool                 grid_written     = false;
  unsigned             nof_prbs_written = 0;
  std::vector<cbf16_t> grid_data;

public:
  resource_grid_writer_bool_spy() = default;
  explicit resource_grid_writer_bool_spy(unsigned nof_prbs) : grid_data(nof_prbs * NOF_SUBCARRIERS_PER_RB)
  {
    for (auto& sample : grid_data) {
      sample = init_value;
    }
  }

  unsigned get_nof_ports() const override { return 1; }
  unsigned get_nof_subc() const override { return grid_data.size(); }
  unsigned get_nof_symbols() const override { return MAX_NSYMB_PER_SLOT; }

  span<const cf_t> put(unsigned                                   port,
                       unsigned                                   l,
                       unsigned                                   k_init,
                       const bounded_bitset<MAX_NOF_SUBCARRIERS>& mask,
                       span<const cf_t>                           symbols) override
  {
    grid_written = true;
    nof_prbs_written += symbols.size() / NOF_SUBCARRIERS_PER_RB;
    return {};
  }

  span<const cbf16_t> put(unsigned                                   port,
                          unsigned                                   l,
                          unsigned                                   k_init,
                          const bounded_bitset<MAX_NOF_SUBCARRIERS>& mask,
                          span<const cbf16_t>                        symbols) override
  {
    grid_written = true;
    nof_prbs_written += symbols.size() / NOF_SUBCARRIERS_PER_RB;
    return {};
  }

  void put(unsigned port, unsigned l, unsigned k_init, span<const cf_t> symbols) override
  {
    grid_written = true;
    nof_prbs_written += symbols.size() / NOF_SUBCARRIERS_PER_RB;
  }

  void put(unsigned port, unsigned l, unsigned k_init, unsigned stride, span<const cbf16_t> symbols) override
  {
    grid_written = true;
    nof_prbs_written += divide_ceil(symbols.size() * stride, NOF_SUBCARRIERS_PER_RB);
  }

  // See interface for documentation.
  span<cbf16_t> get_buffer() override { return grid_data; }

  span<cbf16_t> get_view(unsigned port, unsigned l) override
  {
    grid_written = true;
    return grid_data;
  }

  /// Returns true if the gris has been written, otherise false.
  bool has_grid_been_written() const { return grid_written; }

  /// Returns the number of PRBs written.
  unsigned get_nof_prbs_written() const
  {
    if (!nof_prbs_written && grid_written) {
      // Check how many REs are storing a value different from the initial one.
      unsigned written_re_count = 0;
      for (auto sample : grid_data) {
        if (sample != init_value) {
          ++written_re_count;
        }
      }
      return written_re_count / NOF_SUBCARRIERS_PER_RB;
    }
    return nof_prbs_written;
  }
};

} // namespace testing
} // namespace ofh
} // namespace ocudu

// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "context_repository_helpers.h"
#include "ocudu/adt/bounded_bitset.h"
#include "ocudu/adt/expected.h"
#include "ocudu/adt/mpmc_queue.h"
#include "ocudu/adt/slotted_array.h"
#include "ocudu/adt/static_vector.h"
#include "ocudu/adt/unique_function.h"
#include "ocudu/ocudulog/logger.h"
#include "ocudu/ocuduvec/copy.h"
#include "ocudu/ocuduvec/zero.h"
#include "ocudu/ofh/ofh_constants.h"
#include "ocudu/phy/support/prach_buffer.h"
#include "ocudu/phy/support/prach_buffer_context.h"
#include "ocudu/phy/support/shared_prach_buffer.h"
#include "ocudu/ran/cyclic_prefix.h"
#include "ocudu/ran/prach/prach_constants.h"
#include "ocudu/ran/prach/prach_format_type.h"
#include "ocudu/ran/prach/prach_frequency_mapping.h"
#include "ocudu/ran/prach/prach_preamble_information.h"
#include "ocudu/ran/resource_allocation/ofdm_symbol_range.h"
#include <algorithm>
#include <mutex>

namespace ocudu {
namespace ofh {

/// PRACH buffer occasion filled by one PRACH Control-Plane section.
struct prach_context_metadata {
  /// PRACH buffer time-domain occasion.
  uint8_t td_occasion = 0;
  /// PRACH buffer frequency-domain occasion.
  uint8_t fd_occasion = 0;
};

/// Maps the symbols requested by one PRACH Control-Plane section to the PRACH buffer occasion they fill.
struct prach_occasion_mapping {
  /// PRACH buffer occasion.
  prach_context_metadata metadata;
  /// Symbols of the slot requested in the section, from startSymbolId for numSymbol symbols.
  ofdm_symbol_range ofh_symbols;
};

/// PRACH occasion mappings of a slot, one per PRACH Control-Plane section.
using prach_occasion_mappings = static_vector<prach_occasion_mapping, prach_constants::MAX_NOF_PRACH_TD_OCCASIONS>;

/// Reception state of one requested symbol of a PRACH slot.
class prach_symbol_context
{
public:
  prach_symbol_context(const prach_context_metadata& metadata_,
                       uint8_t                       buffer_symbol_,
                       unsigned                      nof_ports,
                       unsigned                      nof_res) :
    metadata(metadata_),
    buffer_symbol(buffer_symbol_),
    re_written(nof_ports, bounded_bitset<prach_constants::LONG_SEQUENCE_LENGTH>(nof_res))
  {
  }

  /// Zeroes the PRACH buffer symbol of every port, as the detector reads unwritten symbols.
  void zero(prach_buffer& buffer) const
  {
    for (unsigned i_port = 0, e = re_written.size(); i_port != e; ++i_port) {
      ocuduvec::zero(get_buffer_symbol(buffer, i_port));
    }
  }

  /// \brief Writes the given IQ data in the PRACH buffer symbol of the given port.
  /// \return \c false if the port or the IQ data does not fit in the PRACH buffer, otherwise \c true.
  [[nodiscard]] bool write_iq(prach_buffer& buffer, unsigned port, unsigned re_start, span<const cbf16_t> iq_buffer)
  {
    if (port >= re_written.size()) {
      return false;
    }

    span<cbf16_t> out = get_buffer_symbol(buffer, port);
    if (re_start > out.size() || iq_buffer.size() > out.size() - re_start) {
      return false;
    }

    ocuduvec::copy(out.subspan(re_start, iq_buffer.size()), iq_buffer);
    re_written[port].fill(re_start, re_start + iq_buffer.size());
    return true;
  }

  /// Returns true when every RE of every port has been written.
  bool has_all_data_been_written() const
  {
    return std::all_of(re_written.begin(), re_written.end(), [](const auto& port) { return port.all(); });
  }

  /// Returns the REs written, indexed by port.
  span<const bounded_bitset<prach_constants::LONG_SEQUENCE_LENGTH>> get_re_written() const { return re_written; }

private:
  span<cbf16_t> get_buffer_symbol(prach_buffer& buffer, unsigned port) const
  {
    return buffer.get_symbol(port, metadata.td_occasion, metadata.fd_occasion, buffer_symbol);
  }

  /// PRACH buffer occasion.
  prach_context_metadata metadata;
  /// Symbol index within the PRACH buffer occasion.
  uint8_t buffer_symbol = 0;
  /// REs written, indexed by port.
  static_vector<bounded_bitset<prach_constants::LONG_SEQUENCE_LENGTH>, MAX_NOF_SUPPORTED_EAXC> re_written;
};

/// PRACH reception parameters of a slot, needed to place the received PRBs in the PRACH buffer.
struct prach_reception_info {
  /// Number of REs of one PRACH symbol, zero if the slot has no PRACH buffer.
  unsigned nof_re = 0;
  /// Offset to the first PRACH RE.
  unsigned offset_to_first_re = 0;
  /// Number of PRACH buffer ports.
  unsigned nof_ports = 0;
  /// First requested symbol of the slot.
  unsigned first_ofh_symbol = 0;
  /// True for long preamble formats.
  bool is_long_format = false;
};

/// PRACH reception context of a slot.
class prach_slot_context
{
public:
  struct prach_context_information {
    /// PRACH buffer context.
    prach_buffer_context context;
    /// PRACH buffer.
    shared_prach_buffer buffer;
  };

  /// Default constructor.
  prach_slot_context() = default;

  /// Builds one symbol context per symbol of the given occasion mappings and zeroes their PRACH buffer symbols.
  prach_slot_context(span<const prach_occasion_mapping> occasions_,
                     const prach_buffer_context&        context,
                     shared_prach_buffer                buffer) :
    context_info({.context = context, .buffer = std::move(buffer)}), occasions(occasions_.begin(), occasions_.end())
  {
    prach_preamble_information preamble_info =
        is_long_preamble(context.format)
            ? get_prach_preamble_long_info(context.format)
            : get_prach_preamble_short_info(context.format, to_ra_subcarrier_spacing(context.pusch_scs), true);

    nof_re             = preamble_info.sequence_length;
    offset_to_first_re = prach_frequency_mapping_get(preamble_info.scs, context.pusch_scs).k_bar;

    prach_buffer& prach_buff = *context_info.buffer;
    unsigned      nof_ports  = prach_buff.get_max_nof_ports();

    // Build the mapping between received OFH symbols and the respective PRACH buffer context.
    for (const prach_occasion_mapping& occasion : occasions) {
      uint8_t buffer_symbol = 0;
      for (uint8_t ofh_symbol = occasion.ofh_symbols.start(), end = occasion.ofh_symbols.stop(); ofh_symbol != end;
           ++ofh_symbol) {
        ocudu_assert(!symbols.contains(ofh_symbol), "Symbol {} is mapped more than once", ofh_symbol);
        auto& symbol_context = symbols.emplace(ofh_symbol, occasion.metadata, buffer_symbol++, nof_ports, nof_re);
        symbol_context.zero(prach_buff);
      }
    }
  }

  prach_slot_context(const prach_slot_context& other) { *this = other; }

  prach_slot_context& operator=(const prach_slot_context& other)
  {
    context_info.context = other.context_info.context;
    context_info.buffer  = other.context_info.buffer.clone();
    occasions            = other.occasions;
    symbols              = other.symbols;
    nof_re               = other.nof_re;
    offset_to_first_re   = other.offset_to_first_re;
    return *this;
  }

  prach_slot_context(prach_slot_context&& other)            = default;
  prach_slot_context& operator=(prach_slot_context&& other) = default;

  /// Returns true if this context holds no PRACH buffer.
  bool empty() const { return context_info.buffer == nullptr; }

  /// Returns the PRACH buffer context.
  const prach_buffer_context& get_context() const { return context_info.context; }

  /// Returns the occasion mappings filled by this context.
  span<const prach_occasion_mapping> get_occasion_mappings() const { return occasions; }

  /// Returns the parameters needed to place the received PRBs, or an empty result if there is no PRACH buffer.
  prach_reception_info get_reception_info() const
  {
    if (empty() || occasions.empty()) {
      return {};
    }

    return {.nof_re             = nof_re,
            .offset_to_first_re = offset_to_first_re,
            .nof_ports          = context_info.buffer->get_max_nof_ports(),
            .first_ofh_symbol   = occasions.front().ofh_symbols.start(),
            .is_long_format     = is_long_preamble(context_info.context.format)};
  }

  /// Returns the REs written in the given symbol of the slot, indexed by port.
  span<const bounded_bitset<prach_constants::LONG_SEQUENCE_LENGTH>> get_symbol_re_written(unsigned ofh_symbol) const
  {
    return symbols[ofh_symbol].get_re_written();
  }

  /// \brief Writes the given IQ data in the given symbol of the slot and port.
  /// \return \c false if the context holds no PRACH buffer, the symbol was not requested, or the port or the IQ data
  /// do not fit in the PRACH buffer. Otherwise \c true.
  [[nodiscard]] bool write_iq(unsigned port, unsigned ofh_symbol, unsigned re_start, span<const cbf16_t> iq_buffer)
  {
    // The closed reception window handler pops PRACH buffers concurrently, so the context may be empty by now.
    if (empty()) {
      return false;
    }

    // The symbol comes from the received User-Plane message, so it may not have been requested.
    if (!symbols.contains(ofh_symbol)) {
      return false;
    }

    return symbols[ofh_symbol].write_iq(*context_info.buffer, port, re_start, iq_buffer);
  }

  /// Returns the PRACH buffer if every requested symbol has been completely written.
  expected<prach_context_information> try_getting_complete_prach_buffer()
  {
    if (empty()) {
      return make_unexpected(default_error_t{});
    }

    if (!std::all_of(symbols.begin(), symbols.end(), [](const prach_symbol_context& symbol) {
          return symbol.has_all_data_been_written();
        })) {
      return make_unexpected(default_error_t{});
    }

    return pop_context_information();
  }

  /// Returns the PRACH buffer and its context.
  prach_context_information pop_context_information() { return {context_info.context, std::move(context_info.buffer)}; }

private:
  /// PRACH buffer and its context.
  prach_context_information context_info;
  /// Occasion mappings filled by this context.
  prach_occasion_mappings occasions;
  /// Reception context of each requested OFH symbol of the slot, indexed by that symbol.
  slotted_array<prach_symbol_context, MAX_NSYMB_PER_SLOT> symbols;
  /// Number of REs of one PRACH symbol.
  unsigned nof_re = 0;
  /// Offset to the first PRACH RE.
  unsigned offset_to_first_re = 0;
};

/// PRACH context repository.
class prach_context_repository
{
  /// Task that adds a context to the repository. Its capture holds the occasion mappings and never allocates.
  static constexpr size_t add_task_buffer_size = 128;
  using task_type                              = unique_function<void(), add_task_buffer_size, true>;
  using queue_type =
      concurrent_queue<task_type, concurrent_queue_policy::lockfree_mpmc, concurrent_queue_wait_policy::non_blocking>;

  queue_type                      pending_context_to_add;
  std::vector<prach_slot_context> buffer;
  //: TODO: make this lock free
  mutable std::mutex mutex;

  /// Returns the entry of the repository for the given slot.
  prach_slot_context& entry(slot_point slot)
  {
    unsigned index = calculate_repository_index(slot, buffer.size());
    return buffer[index];
  }

  /// Returns the entry of the repository for the given slot.
  const prach_slot_context& entry(slot_point slot) const
  {
    unsigned index = calculate_repository_index(slot, buffer.size());
    return buffer[index];
  }

public:
  explicit prach_context_repository(unsigned size_) : pending_context_to_add(size_), buffer(size_) {}

  /// Adds the given PRACH buffer to the repository, filled by the given occasion mappings.
  void add(const prach_buffer_context&    context,
           shared_prach_buffer            buffer_,
           ocudulog::basic_logger&        logger,
           const prach_occasion_mappings& occasions)
  {
    if (!pending_context_to_add.try_push([context, prach_buff = std::move(buffer_), occasions, this]() mutable {
          // The context zeroes the PRACH buffer, which is not yet visible to the writers, outside of the lock.
          prach_slot_context          new_context(occasions, context, std::move(prach_buff));
          std::lock_guard<std::mutex> lock(mutex);
          entry(context.slot) = std::move(new_context);
        })) {
      logger.warning("Failed to enqueue task to add the uplink context to the repository");
    }
  }

  /// Process the enqueued contexts to the repository.
  void process_pending_contexts()
  {
    task_type task;
    while (pending_context_to_add.try_pop(task)) {
      task();
    }
  }

  /// \brief Writes the uplink PRACH buffer of the given slot.
  /// \return \c false if nothing was written, as described in \ref prach_slot_context::write_iq, otherwise \c true.
  [[nodiscard]] bool
  write_iq(slot_point slot, unsigned port, unsigned symbol, unsigned re_start, span<const cbf16_t> iq_buffer)
  {
    std::lock_guard<std::mutex> lock(mutex);
    return entry(slot).write_iq(port, symbol, re_start, iq_buffer);
  }

  /// Returns the parameters needed to place the received PRBs of the given slot.
  prach_reception_info get_reception_info(slot_point slot) const
  {
    std::lock_guard<std::mutex> lock(mutex);
    return entry(slot).get_reception_info();
  }

  /// Returns a copy of the entry of the repository for the given slot.
  prach_slot_context get(slot_point slot) const
  {
    std::lock_guard<std::mutex> lock(mutex);
    return entry(slot);
  }

  /// \brief Tries to pop a complete PRACH buffer from the repository.
  ///
  /// A PRACH buffer is considered completed when all the PRBs for all the ports have been written. If the pop is
  /// successful it clears the entry of the repository for that slot.
  expected<prach_slot_context::prach_context_information> try_popping_complete_prach_buffer(slot_point slot)
  {
    std::lock_guard<std::mutex> lock(mutex);
    auto                        result = entry(slot).try_getting_complete_prach_buffer();

    // Clear the entry if the pop was a success.
    if (result) {
      entry(slot) = {};
    }

    return result;
  }

  /// Pops a PRACH buffer from the repository.
  expected<prach_slot_context::prach_context_information> pop_prach_buffer(slot_point slot)
  {
    std::lock_guard<std::mutex> lock(mutex);
    auto&                       context = entry(slot);

    if (context.empty()) {
      return make_unexpected(default_error_t());
    }

    auto result = context.pop_context_information();
    context     = {};

    return result;
  }

  /// Clears the given slot entry.
  void clear(slot_point slot)
  {
    std::lock_guard<std::mutex> lock(mutex);
    entry(slot) = {};
  }

  /// Clears the whole repository.
  void clear()
  {
    for (auto& entry : buffer) {
      entry = {};
    }
  }
};

} // namespace ofh
} // namespace ocudu

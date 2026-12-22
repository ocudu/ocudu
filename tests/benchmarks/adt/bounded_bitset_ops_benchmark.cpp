// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/adt/bounded_bitset.h"
#include "ocudu/adt/format.h"
#include "ocudu/support/benchmark_utils.h"
#include <array>
#include <getopt.h>
#include <iterator>
#include <random>

using namespace ocudu;

static unsigned nof_repetitions = 10000;
// Operations per timed measurement, so that the clock overhead is amortized.
static constexpr unsigned batch = 100;

static void parse_args(int argc, char** argv)
{
  int opt = 0;
  while ((opt = getopt(argc, argv, "R:h")) != -1) {
    switch (opt) {
      case 'R':
        nof_repetitions = std::strtol(optarg, nullptr, 10);
        break;
      case 'h':
      default:
        fmt::print("Usage: {} [-R repetitions]\n", argv[0]);
        std::exit(0);
    }
  }
}

static std::unique_ptr<benchmarker> bm;

// Times batch calls of func.
template <typename Func>
static void measure(const std::string& name, Func&& func)
{
  bm->new_measure(name, batch, [&func]() {
    for (unsigned i = 0; i != batch; ++i) {
      func();
    }
  });
}

enum class pattern { contiguous, fragmented, random, sparse };

static const char* to_string(pattern p)
{
  switch (p) {
    case pattern::contiguous:
      return "contiguous";
    case pattern::fragmented:
      return "fragmented";
    case pattern::random:
      return "random";
    case pattern::sparse:
    default:
      return "sparse";
  }
}

template <size_t N, bool LowestInfoBitIsMSB = false>
static bounded_bitset<N, LowestInfoBitIsMSB> make_bitset(size_t size, pattern p)
{
  static std::mt19937                   rgen(0);
  bounded_bitset<N, LowestInfoBitIsMSB> bset(size);
  switch (p) {
    case pattern::contiguous:
      bset.fill(size / 4, 3 * size / 4);
      break;
    case pattern::fragmented:
      // Runs of 4 set bits every 8, like an RBG allocation.
      for (size_t i = 0; i < size; i += 8) {
        bset.fill(i, std::min(i + 4, size));
      }
      break;
    case pattern::random:
      for (size_t i = 0; i != size; ++i) {
        bset.set(i, std::bernoulli_distribution(0.5)(rgen));
      }
      break;
    case pattern::sparse:
      for (size_t i = 0; i != size; ++i) {
        bset.set(i, std::bernoulli_distribution(0.05)(rgen));
      }
      break;
  }
  return bset;
}

template <size_t N, bool LowestInfoBitIsMSB>
static void run_generic(const std::string& prefix, size_t size, pattern p)
{
  using bitset_t              = bounded_bitset<N, LowestInfoBitIsMSB>;
  const std::string      name = fmt::format("{}{}:{}:", prefix, LowestInfoBitIsMSB ? "_msb" : "", to_string(p));
  bitset_t               a    = make_bitset<N, LowestInfoBitIsMSB>(size, p);
  bitset_t               b    = make_bitset<N, LowestInfoBitIsMSB>(size, pattern::random);
  std::array<uint8_t, N> unpacked;
  fmt::memory_buffer     fmt_buffer;

  measure(name + "count", [&]() {
    do_not_optimize(a);
    do_not_optimize(a.count());
  });
  measure(name + "any_range", [&]() {
    do_not_optimize(a);
    do_not_optimize(a.any(size / 3, size - 1));
  });
  measure(name + "find_lowest", [&]() {
    do_not_optimize(a);
    do_not_optimize(a.find_lowest(size / 3, size, true));
  });
  measure(name + "find_lowest_false", [&]() {
    do_not_optimize(a);
    do_not_optimize(a.find_lowest(size / 3, size, false));
  });
  measure(name + "find_highest", [&]() {
    do_not_optimize(a);
    do_not_optimize(a.find_highest(0, size, true));
  });
  measure(name + "is_contiguous", [&]() {
    do_not_optimize(a);
    do_not_optimize(a.is_contiguous());
  });
  measure(name + "for_each", [&]() {
    do_not_optimize(a);
    size_t sum = 0;
    a.for_each(0, size, [&sum](size_t pos) { sum += pos; });
    do_not_optimize(sum);
  });
  measure(name + "for_each_interval", [&]() {
    do_not_optimize(a);
    size_t sum = 0;
    for_each_interval(a, [&sum](size_t start, size_t stop) { sum += stop - start; });
    do_not_optimize(sum);
  });
  measure(name + "find_lowest_loop", [&]() {
    do_not_optimize(a);
    size_t sum = 0;
    for (int pos = a.find_lowest(0, size, true); pos >= 0; pos = a.find_lowest(pos + 1, size, true)) {
      sum += pos;
    }
    do_not_optimize(sum);
  });
  measure(name + "copy", [&]() {
    bitset_t c = b;
    do_not_optimize(c);
  });
  measure(name + "copy_and_fill_range", [&]() {
    bitset_t c = b;
    do_not_optimize(c);
    c.fill(size / 5, 4 * size / 5);
    do_not_optimize(c);
  });
  measure(name + "find_first", [&]() {
    do_not_optimize(a);
    do_not_optimize(find_first(a, [size](size_t pos) { return pos >= size / 2; }));
  });
  measure(name + "extract_aligned", [&]() {
    do_not_optimize(a);
    do_not_optimize(a.template extract<uint64_t>(64, 64));
  });
  measure(name + "extract_unaligned", [&]() {
    do_not_optimize(a);
    do_not_optimize(a.template extract<uint64_t>(37, 64));
  });
  measure(name + "to_unpacked_bits", [&]() {
    do_not_optimize(a);
    a.to_unpacked_bits(span<uint8_t>(unpacked.data(), size));
    do_not_optimize(unpacked);
  });
  measure(name + "format_bin", [&]() {
    do_not_optimize(a);
    fmt_buffer.clear();
    fmt::format_to(std::back_inserter(fmt_buffer), "{}", a);
    do_not_optimize(fmt_buffer);
  });
  measure(name + "or", [&]() {
    do_not_optimize(a);
    bitset_t c = a | b;
    do_not_optimize(c);
  });
  measure(name + "not", [&]() {
    do_not_optimize(a);
    bitset_t c = ~a;
    do_not_optimize(c);
  });
  measure(name + "equal", [&]() {
    do_not_optimize(a);
    do_not_optimize(a == b);
  });
  measure(name + "slice", [&]() {
    do_not_optimize(a);
    auto c = a.slice(size / 7, size - size / 9);
    do_not_optimize(c);
  });
  measure(name + "shifted", [&]() {
    do_not_optimize(a);
    auto c = a.shifted(13, size);
    do_not_optimize(c);
  });
  measure(name + "fliplr", [&]() {
    do_not_optimize(a);
    auto c = fliplr(a);
    do_not_optimize(c);
  });
}

template <bool LowestInfoBitIsMSB>
static void run_kronecker(pattern p)
{
  static constexpr size_t N  = 275;
  const std::string       nm = fmt::format("{}:{}:", LowestInfoBitIsMSB ? "kron_msb" : "kron", to_string(p));
  bounded_bitset<N, LowestInfoBitIsMSB> prb_mask = make_bitset<N, LowestInfoBitIsMSB>(N, p);
  bounded_bitset<12>                    all_re(12);
  all_re.fill();
  bounded_bitset<12> dmrs_re = {true, false, true, false, true, false, true, false, true, false, true, false};

  measure(nm + "all_re", [&]() {
    do_not_optimize(prb_mask);
    auto c = prb_mask.kronecker_product(all_re);
    do_not_optimize(c);
  });
  measure(nm + "dmrs_re", [&]() {
    do_not_optimize(prb_mask);
    auto c = prb_mask.kronecker_product(dmrs_re);
    do_not_optimize(c);
  });
}

template <bool LowestInfoBitIsMSB>
static void run_fold(pattern p)
{
  // Resource grid of a slot: 14 symbols of 275 PRBs.
  static constexpr size_t nof_prbs = 275;
  static constexpr size_t nof_syms = 14;
  const std::string       nm       = fmt::format("{}:{}:", LowestInfoBitIsMSB ? "fold_msb" : "fold", to_string(p));
  const auto              grid     = make_bitset<nof_prbs * nof_syms, LowestInfoBitIsMSB>(nof_prbs * nof_syms, p);

  measure(nm + "full", [&]() {
    do_not_optimize(grid);
    auto c = fold_and_accumulate<nof_prbs>(grid, nof_prbs);
    do_not_optimize(c);
  });
  measure(nm + "slice", [&]() {
    do_not_optimize(grid);
    auto c = fold_and_accumulate<nof_prbs>(grid, nof_prbs, 10, 200);
    do_not_optimize(c);
  });
}

static void run_construct()
{
  std::array<bool, 275> values{};
  for (size_t i = 0; i < values.size(); i += 3) {
    values[i] = true;
  }
  measure("construct:iterator_275", [&]() {
    do_not_optimize(values);
    bounded_bitset<275> c(values.begin(), values.end());
    do_not_optimize(c);
  });
  measure("construct:push_back_bits_64", [&]() {
    bounded_bitset<64> c;
    for (unsigned i = 0; i != 8; ++i) {
      uint8_t v = i * 37;
      do_not_optimize(v);
      c.push_back(v, 8);
    }
    do_not_optimize(c);
  });
  bounded_bitset<64> src = make_bitset<64>(64, pattern::random);
  measure("construct:extract_8x8", [&]() {
    do_not_optimize(src);
    unsigned sum = 0;
    for (unsigned i = 0; i != 8; ++i) {
      sum += src.extract<uint8_t>(i * 8, 8);
    }
    do_not_optimize(sum);
  });
}

int main(int argc, char** argv)
{
  parse_args(argc, argv);
  bm = std::make_unique<benchmarker>("bounded_bitset operations", nof_repetitions);

  for (pattern p : {pattern::contiguous, pattern::fragmented, pattern::random, pattern::sparse}) {
    // PRB mask.
    run_generic<275, false>("prb275", 275, p);
    run_generic<275, true>("prb275", 275, p);
    // RE mask of a 275 PRB carrier.
    run_generic<3300, false>("re3300", 3300, p);
    run_generic<3300, true>("re3300", 3300, p);
    run_kronecker<false>(p);
    run_kronecker<true>(p);
    run_fold<false>(p);
    run_fold<true>(p);
  }
  run_construct();

  bm->print_percentiles_time();
}

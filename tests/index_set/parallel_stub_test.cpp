// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Parallel traversal: parallel_for_each (index_set/parallel.hpp, index_map/parallel.hpp) on sets,
// expressions and both map layouts. Built twice: against the sequential TBB stand-in in
// support/stub (index_set.parallel_stub_test.stub, always), and against real oneTBB on many
// threads when it is installed (index_set.parallel_stub_test.tbb). The heavier oneTBB-only checks
// are in parallel_tbb_test.
//
// f may run on many threads at once ([res.on.data.races]: different elements may be modified
// concurrently), so every accumulation below is atomic.
//
// Sections
//   1. Sets and expressions
//   2. Maps (both layouts): writes through the values, then a const pass that sums them
#include <mmj/containers/index_map/parallel.hpp>  // also the index_set version

#include <gtest/gtest.h>

#include <atomic>

using namespace mmj::containers;
// Short names for the two layouts with 32-bit keys.
template <class V> using dense_map  = mmj::containers::index_map<std::uint32_t, V, mmj::containers::index_map_layout::dense>;
template <class V> using packed_map = mmj::containers::index_map<std::uint32_t, V, mmj::containers::index_map_layout::packed>;

template <class M>
double run() {
    M w(50000);
    for (std::uint32_t k = 0; k < 50000; k += 5) {
        w[k] = k;
    }
    parallel_for_each(w, [](std::uint32_t k, double& v) { v = v * 2 + (k % 2); });

    // f runs on many threads at once, so the sum must be atomic. (A plain double += here is a
    // data race, and gives wrong totals with real oneTBB.)
    const M& cw = w;
    std::atomic<double> s{0};
    parallel_for_each(cw, [&](std::uint32_t, const double& v) { s.fetch_add(v, std::memory_order_relaxed); });
    return s.load();
}

// =============================================================================================
// 1. Sets and expressions
// =============================================================================================

TEST(ParallelForEach, SetsAndExpressions) {
    index_set a(10);
    a.insert(3);
    std::atomic<int> n{0};
    parallel_for_each(a, [&](std::uint32_t) { ++n; });
    parallel_for_each(a & a, [&](std::uint32_t) { ++n; });
    EXPECT_EQ(n.load(), 2);
}

// =============================================================================================
// 2. Maps
// =============================================================================================

// Every value is a whole number below 2^53, so the sum is exact in any order.
TEST(ParallelForEach, DenseMap) { EXPECT_EQ(run<dense_map<double>>(), 499955000.0); }
TEST(ParallelForEach, PackedMap) { EXPECT_EQ(run<packed_map<double>>(), 499955000.0); }

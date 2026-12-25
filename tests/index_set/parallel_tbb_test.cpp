// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Parallel traversal and concurrent insertion on real oneTBB threads. Built only when oneTBB is
// found (index_set.parallel_tbb_test, CTest label tbb).
//
// Sections
//   1. Maps          parallel_for_each writes disjoint values, both layouts
//   2. Expressions   every member of a - b and a & b visited exactly once, at several grains
//   3. Concurrent insert   insert<concurrent> from tbb::parallel_for leaves a valid set
#include <mmj/containers/index_map/parallel.hpp>  // also the index_set version

#include <gtest/gtest.h>
#include <oneapi/tbb/blocked_range.h>

#include <atomic>
#include <random>
#include <vector>

using namespace mmj::containers;
// Short names for the two layouts with 32-bit keys.
template <class V> using dense_map  = mmj::containers::index_map<std::uint32_t, V, mmj::containers::index_map_layout::dense>;
template <class V> using packed_map = mmj::containers::index_map<std::uint32_t, V, mmj::containers::index_map_layout::packed>;

// =============================================================================================
// 1. Maps
// =============================================================================================

template <class M>
void map_run() {
    M w(50000);
    for (std::uint32_t k = 0; k < 50000; k += 5) {
        w[k] = k;
    }
    parallel_for_each(w, [](std::uint32_t k, double& v) { v = v * 2 + (k % 2); });

    const M& cw = w;
    std::atomic<long long> sum{0};
    std::atomic<long long> count{0};
    parallel_for_each(cw, [&](std::uint32_t, const double& v) {
        sum += static_cast<long long>(v);
        ++count;
    });
    EXPECT_EQ(sum.load(), 499955000LL);
    EXPECT_EQ(count.load(), 10000);
    for (std::uint32_t k = 0; k < 50000; k += 5) {
        EXPECT_EQ(w.at(k), k * 2.0 + (k % 2)) << "key " << k;
    }
}

TEST(ParallelTbb, DenseMap) { map_run<dense_map<double>>(); }
TEST(ParallelTbb, PackedMap) { map_run<packed_map<double>>(); }

// =============================================================================================
// 2. Expressions
// =============================================================================================

TEST(ParallelTbb, Expressions) {
    std::mt19937 rng(1);
    for (int trial = 0; trial < 20; ++trial) {
        const std::uint32_t cap = 1u << (10 + trial % 12);
        index_set a(cap);
        index_set b(cap);
        for (std::uint32_t i = 0; i < cap / 3; ++i) {
            a.insert(rng() % cap);
            b.insert(rng() % cap);
        }
        for (std::size_t grain : {1, 4, 16, 1000}) {
            std::vector<std::atomic<int>> hits(cap);
            parallel_for_each(a - b, [&](std::uint32_t i) { hits[i] += 1; }, grain);
            parallel_for_each(a & b, [&](std::uint32_t i) { hits[i] += 10; }, grain);
            for (std::uint32_t i = 0; i < cap; ++i) {
                int want = 0;
                if (a.contains(i)) {
                    want = b.contains(i) ? 10 : 1;
                }
                if (hits[i] != want) {
                    ADD_FAILURE() << "index " << i << " visited " << hits[i].load() << ", want " << want
                                  << " (capacity " << cap << ", grain " << grain << ")";
                    break;
                }
            }
        }
    }
}

// =============================================================================================
// 3. Concurrent insert
// =============================================================================================

TEST(ParallelTbb, ConcurrentInsert) {
    const std::uint32_t n = 1u << 22;
    index_set c(n);
    tbb::parallel_for(tbb::blocked_range<std::uint32_t>(0, n), [&](const auto& r) {
        for (auto i = r.begin(); i != r.end(); ++i) {
            if (i % 3 == 0) {
                c.insert<concurrent>(i);
            }
        }
    });
    EXPECT_TRUE(c.validate());
    long count = 0;
    c.for_each([&](std::uint32_t) { ++count; });
    EXPECT_EQ(count, long((n + 2) / 3));
}

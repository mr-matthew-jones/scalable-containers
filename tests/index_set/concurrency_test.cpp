// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_set: thread safety. insert<concurrent> from many std::threads at once, and concurrent
// const calls (THREAD SAFETY in index_set.hpp). Run under ThreadSanitizer by the tsan preset.
// (parallel_for_each and real oneTBB threads are in parallel_stub_test and parallel_tbb_test.)
//
// Clause labels (C++23, N4950):
//   [res.on.data.races]               const member functions may be called concurrently
//   [container.requirements.dataraces] the standard containers' data-race rules, which index_set
//                                     follows, plus its one exception: insert<concurrent>
//   [thread.thread.member]            join() synchronises with the thread's completion, which is
//                                     the barrier that ends a concurrent phase
//
// Sections
//   1. insert<concurrent>     random indices, the same indices, and one shared word
//   2. Concurrent readers     const calls overlapping each other
#include "support/set_test_support.hpp"

#include <atomic>
#include <cstdint>
#include <numeric>
#include <random>
#include <thread>
#include <vector>

using namespace mmj::containers;
using namespace set_test;

// =============================================================================================
// 1. insert<concurrent>
// =============================================================================================

TEST(ConcurrentInsert, FromManyThreadsGivesTheUnionOfTheirIndices) {
    const std::size_t cap = std::size_t{1} << 20;
    const unsigned threads = 8;
    const std::size_t perThread = 40000;

    index_set s(cap);
    {
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < threads; ++t) {
            pool.emplace_back([&s, t] {
                std::mt19937 rng(t);
                for (std::size_t k = 0; k < perThread; ++k) s.insert<concurrent>(rng() % cap);
            });
        }
        for (auto& th : pool) th.join();         // the barrier that ends the concurrent phase
    }

    Ref ref;
    for (unsigned t = 0; t < threads; ++t) {
        std::mt19937 rng(t);
        for (std::size_t k = 0; k < perThread; ++k) ref.insert(std::uint32_t(rng() % cap));
    }
    expect_same(s, ref);
}

TEST(ConcurrentInsert, OfTheSameIndicesFromEveryThreadKeepsOneOfEach) {
    const std::size_t cap = 10000;
    index_set s(cap);
    {
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < 8; ++t)
            pool.emplace_back([&s] { for (std::size_t i = 0; i < cap; ++i) s.insert<concurrent>(i); });
        for (auto& th : pool) th.join();
    }
    EXPECT_EQ(s.size(), cap);
    EXPECT_TRUE(s.validate());
}

TEST(ConcurrentInsert, IntoOneSharedWordLosesNoBits) {
    index_set s(64);                             // every thread hits the same word and the same empty-to-occupied change
    {
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < 8; ++t)
            pool.emplace_back([&s, t] { for (std::size_t i = t; i < 64; i += 8) s.insert<concurrent>(i); });
        for (auto& th : pool) th.join();
    }
    EXPECT_EQ(s.size(), 64u);
    List all(64);
    std::iota(all.begin(), all.end(), 0u);
    EXPECT_EQ(members(s), all);
    EXPECT_TRUE(s.validate());
}

TEST(ConcurrentInsert, SummaryIsConsistentAcrossLevelsAfterTheBarrier) {
    const std::size_t cap = 300000;              // four levels: every level sees concurrent first inserts
    index_set s(cap);
    {
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < 8; ++t)
            pool.emplace_back([&s, t] { for (std::size_t i = t * 64; i < cap; i += 8 * 4096) s.insert<concurrent>(i); });
        for (auto& th : pool) th.join();
    }
    EXPECT_TRUE(s.validate());
    Ref ref;
    for (unsigned t = 0; t < 8; ++t)
        for (std::size_t i = t * 64; i < cap; i += 8 * 4096) ref.insert(std::uint32_t(i));
    expect_same(s, ref);
}

// =============================================================================================
// 2. Concurrent readers
// =============================================================================================

TEST(ConcurrentReaders, ConstCallsMayOverlap) {
    Ref ref;
    const index_set s = random_set(200000, 5000, 17, ref);
    const List expected = list_of(ref);
    std::atomic<int> mismatches{0};
    {
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < 8; ++t) {
            pool.emplace_back([&, t] {
                List seen;
                if (t % 2) s.for_each([&](std::uint32_t v) { seen.push_back(v); });
                else seen.assign(s.begin(), s.end());
                if (seen != expected) ++mismatches;
                for (std::uint32_t v : expected)
                    if (!s.contains(v) || s.lower_bound(v) == s.end() || *s.lower_bound(v) != v) ++mismatches;
                if (s.size() != expected.size() || *s.min() != expected.front() || *s.max() != expected.back()) ++mismatches;
            });
        }
        for (auto& th : pool) th.join();
    }
    EXPECT_EQ(mismatches.load(), 0);
}

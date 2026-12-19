// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_set: integration. Longer scenarios that combine many operations, each compared with a
// plain std::set (or a known answer), rather than checking one promise at a time:
//
//   1. Random operations     insert, erase, contains, lower_bound and clear in random order,
//                            against std::set, at capacities across the level boundaries
//   2. Large capacity        five levels: members at every level boundary
//   3. Worklist rounds       the "mark, extract, process" loop the container was built for
//   4. Frontier search       breadth-first search with set expressions (next = touched - seen)
//   5. Sieve                 erase while iterating, with a known answer
//   6. Growing set           reserve as ids arrive, then shrink_to_fit and clone
#include "support/set_test_support.hpp"

#include <cstdint>
#include <iterator>
#include <queue>
#include <random>
#include <vector>

using namespace mmj::containers;
using namespace set_test;

// =============================================================================================
// 1. Random operations
// =============================================================================================

class RandomOperations : public ::testing::TestWithParam<std::size_t> {};

TEST_P(RandomOperations, MatchStdSet) {
    const std::size_t cap = GetParam();
    std::mt19937 rng(unsigned(cap) * 7 + 1);
    index_set s(cap);
    Ref ref;
    for (int step = 0; step < 20000; ++step) {
        const std::uint32_t v = std::uint32_t(rng() % cap);
        switch (rng() % 8) {
        case 0: case 1: case 2:
            s.insert(v);
            ref.insert(v);
            break;
        case 3: case 4:
            ASSERT_EQ(s.erase(v), ref.erase(v)) << "step " << step;
            break;
        case 5:
            ASSERT_EQ(s.contains(v), ref.count(v) == 1) << "step " << step;
            break;
        case 6: {
            const auto expected = ref.lower_bound(v);
            const auto got = s.lower_bound(v);
            if (expected == ref.end()) {
                ASSERT_TRUE(got == s.end()) << "step " << step;
            } else {
                ASSERT_FALSE(got == s.end()) << "step " << step;
                ASSERT_EQ(*got, *expected) << "step " << step;
            }
            break;
        }
        default:
            if (rng() % 200 == 0) { s.clear(); ref.clear(); }
            break;
        }
        if (step % 2500 == 0) { ASSERT_TRUE(s.validate()) << "step " << step; }
    }
    expect_same(s, ref);
}

INSTANTIATE_TEST_SUITE_P(Capacities, RandomOperations,
                         ::testing::Values(std::size_t{1}, std::size_t{64}, std::size_t{65}, std::size_t{5000},
                                           std::size_t{70000}));

// =============================================================================================
// 2. Large capacity
// =============================================================================================

TEST(LargeCapacity, FiveLevelsWithMembersAtEveryLevelBoundary) {
    const std::size_t cap = std::size_t{1} << 26;        // 8 MB of words
    index_set s(cap);
    EXPECT_EQ(s.levels(), 5u);
    const std::uint32_t at[] = {0, 63, 64, 4095, 4096, 262143, 262144, 16777215, 16777216, std::uint32_t(cap - 1)};
    for (std::uint32_t i : at) s.insert(i);
    EXPECT_TRUE(s.validate());
    EXPECT_EQ(members(s), List(std::begin(at), std::end(at)));
    EXPECT_EQ(*s.min(), 0u);
    EXPECT_EQ(*s.max(), cap - 1);
    EXPECT_EQ(s.size(), std::size(at));
    for (std::uint32_t i : at) EXPECT_EQ(s.erase(i), 1u);
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(s.validate());
}

// =============================================================================================
// 3. Worklist rounds
// =============================================================================================
// Each round processes the pending items in ascending order; processing item v marks
// (v * 7 + 3) % n and (v / 2) as pending for the next round unless they were done already. The
// same loop on std::set gives the reference. Duplicate marks are the common case.

TEST(Worklist, MarkExtractProcessRoundsMatchStdSet) {
    const std::uint32_t n = 50000;
    index_set pending(n), done(n);
    Ref refPending, refDone;
    for (std::uint32_t v : {1u, 777u, 49999u}) { pending.insert(v); refPending.insert(v); }

    int rounds = 0;
    while (!pending.empty()) {
        ASSERT_LT(++rounds, 1000);
        const List work = pending.extract();
        const List refWork(refPending.begin(), refPending.end());
        refPending.clear();
        ASSERT_EQ(work, refWork) << "round " << rounds;
        EXPECT_TRUE(pending.empty());
        for (std::uint32_t v : work) {
            done.insert(v);
            refDone.insert(v);
            for (std::uint32_t next : {(v * 7 + 3) % n, v / 2}) {
                if (!done.contains(next)) pending.insert(next);
                if (!refDone.count(next)) refPending.insert(next);
            }
        }
    }
    expect_same(done, refDone);
    EXPECT_GT(rounds, 2);
}

// =============================================================================================
// 4. Frontier search
// =============================================================================================
// Breadth-first search on a random graph, written with set expressions: each level's frontier is
// (touched - seen), built with to_set(), and seen |= frontier. The levels must match a queue-based
// BFS.

TEST(FrontierSearch, BreadthFirstLevelsWithExpressionsMatchAQueue) {
    const std::uint32_t n = 20000;
    std::mt19937 rng(99);
    std::vector<std::vector<std::uint32_t>> adj(n);
    for (std::uint32_t e = 0; e < 3 * n; ++e) {
        const std::uint32_t a = rng() % n, b = rng() % n;
        adj[a].push_back(b);
        adj[b].push_back(a);
    }

    // reference: queue BFS from 0
    std::vector<int> refLevel(n, -1);
    std::queue<std::uint32_t> q;
    refLevel[0] = 0;
    q.push(0);
    while (!q.empty()) {
        const std::uint32_t v = q.front();
        q.pop();
        for (std::uint32_t w : adj[v]) if (refLevel[w] < 0) { refLevel[w] = refLevel[v] + 1; q.push(w); }
    }

    // index_set BFS
    std::vector<int> level(n, -1);
    index_set seen(n), frontier(n), touched(n);
    seen.insert(0);
    frontier.insert(0);
    for (int depth = 0; !frontier.empty(); ++depth) {
        frontier.for_each([&](std::uint32_t v) { level[v] = depth; });
        touched.clear();
        frontier.for_each([&](std::uint32_t v) { for (std::uint32_t w : adj[v]) touched.insert(w); });
        frontier = (touched - seen).to_set();
        seen |= frontier;
    }
    EXPECT_EQ(level, refLevel);
    EXPECT_TRUE(seen.validate());
}

// =============================================================================================
// 5. Sieve
// =============================================================================================
// Sieve of Eratosthenes by erasing while iterating. There are 1229 primes below 10000.

TEST(Sieve, EraseWhileIteratingLeavesThePrimes) {
    const std::uint32_t n = 10000;
    index_set s(n);
    for (std::uint32_t i = 2; i < n; ++i) s.insert(i);
    for (auto p = s.begin(); p != s.end() && std::size_t{*p} * *p < n; ++p)
        for (std::size_t m = std::size_t{*p} * *p; m < n; m += *p) s.erase(m);
    EXPECT_EQ(s.size(), 1229u);
    EXPECT_EQ(*s.min(), 2u);
    EXPECT_EQ(*s.max(), 9973u);
    EXPECT_TRUE(s.validate());
    for (std::uint32_t c : {4u, 9u, 91u, 9999u}) EXPECT_FALSE(s.contains(c)) << c;
}

// =============================================================================================
// 6. Growing set
// =============================================================================================
// Ids arrive in increasing order beyond the capacity; the set doubles its capacity with reserve()
// as needed, some ids are retired, and at the end it is shrunk and cloned.

TEST(GrowingSet, ReserveAsIdsArriveThenShrinkAndClone) {
    index_set s(16);
    Ref ref;
    std::mt19937 rng(3);
    std::uint32_t id = 0;
    for (int k = 0; k < 20000; ++k) {
        id += 1 + rng() % 9;
        if (id >= s.capacity()) s.reserve(s.capacity() * 2 > id ? s.capacity() * 2 : std::size_t{id} + 1);
        s.insert(id);
        ref.insert(id);
        if (rng() % 4 == 0) {                   // retire an older id
            const std::uint32_t old = std::uint32_t(rng() % (id + 1));
            EXPECT_EQ(s.erase(old), ref.erase(old));
        }
    }
    expect_same(s, ref);
    s.shrink_to_fit();
    EXPECT_EQ(s.capacity(), std::size_t{*ref.rbegin()} + 1);
    expect_same(s, ref);
    const index_set c = s.clone(s.capacity() / 2);
    Ref lowerHalf(ref.begin(), ref.lower_bound(std::uint32_t(s.capacity() / 2)));
    expect_same(c, lowerHalf);
}

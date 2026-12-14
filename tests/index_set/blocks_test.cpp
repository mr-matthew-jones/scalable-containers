// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
#include "index_set/index_set.hpp"
#include <gtest/gtest.h>
#include <atomic>
#include <random>
#include <set>
#include <thread>
#include <mutex>
using namespace mmj::containers;

struct split {};                       // stands in for tbb::split
struct proportional_split { size_t l = 1, r = 3; };

// Recursive splitter like tbb::parallel_for: split while divisible, run right halves on threads.
template <class Split, class Body>
void run_serial(index_set::block_range_t r, Body& body, int& splits) {
    if (!r.is_divisible()) { body(r); return; }
    index_set::block_range_t right(r, Split{}); ++splits;
    run_serial<Split>(r, body, splits); run_serial<Split>(right, body, splits);
}
template <class Body>
void run_threads(index_set::block_range_t r, Body& body, int depth) {
    while (r.is_divisible()) {
        index_set::block_range_t right(r, split{});
        if (depth < 4) { std::thread t([&] { run_threads(right, body, depth + 1); }); run_threads(r, body, depth + 1); t.join(); return; }
        run_threads(right, body, depth + 1);
    }
    body(r);
}

void check(const index_set& s, size_t grain) {
    std::vector<uint32_t> ref(s.begin(), s.end());
    // for_each
    std::vector<uint32_t> a; s.for_each([&](uint32_t v) { a.push_back(v); }); EXPECT_EQ(a, ref);
    // for_each_block + block_t
    std::vector<uint32_t> b; size_t words = 0;
    s.for_each_block([&](index_set::block_t w) {
        ++words; EXPECT_TRUE(w.size() >= 1 && w.size() <= 64);
        EXPECT_TRUE(w.front() / 64 == w.back() / 64);
        size_t n = 0; uint32_t first = *w.begin(), last = 0;
        for (uint32_t v : w) { b.push_back(v); ++n; last = v; }
        EXPECT_TRUE(n == w.size() && first == w.front() && last == w.back());
        std::vector<uint32_t> c; w.for_each([&](uint32_t v) { c.push_back(v); });
        EXPECT_TRUE(std::equal(c.begin(), c.end(), b.end() - n));
    });
    EXPECT_EQ(b, ref);
    // a loop over blocks() gives the same blocks, each non-empty
    std::vector<uint32_t> l; size_t blocks = 0;
    for (index_set::block_t w : s.blocks()) { ++blocks; EXPECT_TRUE(w.size() >= 1); for (auto v : w) l.push_back(v); }
    EXPECT_TRUE(l == ref && blocks == words);
    // serial splitter with both split tags
    for (int tag = 0; tag < 2; ++tag) {
        std::vector<std::vector<uint32_t>> pieces; int splits = 0, emptyTasks = 0;
        auto body = [&](const index_set::block_range_t& r) {
            if (r.empty()) { ++emptyTasks; return; }
            std::vector<uint32_t> p; r.for_each([&](uint32_t v) { p.push_back(v); });
            std::vector<uint32_t> q; r.for_each_block([&](index_set::block_t w) { for (auto v : w) q.push_back(v); });
            EXPECT_EQ(p, q); EXPECT_TRUE(!p.empty());
            std::vector<uint32_t> l; for (index_set::block_t w : r) for (auto v : w) l.push_back(v);
            EXPECT_EQ(p, l);
            pieces.push_back(p);
        };
        auto r = s.blocks(grain);
        EXPECT_EQ(r.empty(), s.empty());
        if (tag == 0) run_serial<split>(r, body, splits); else run_serial<proportional_split>(r, body, splits);
        std::vector<uint32_t> all;
        for (size_t i = 0; i < pieces.size(); ++i) {
            if (i) { EXPECT_TRUE(pieces[i - 1].back() / 64 < pieces[i].front() / 64); }  // no shared word, ordered
            all.insert(all.end(), pieces[i].begin(), pieces[i].end());
        }
        EXPECT_EQ(all, ref);
        EXPECT_TRUE(splits <= 64 * 2 + int(2 * words));      // loose sanity bound on wasted splits
    }
    // threaded run: each member exactly once
    std::vector<std::atomic<int>> hits(s.capacity());
    auto tb = [&](const index_set::block_range_t& r) { r.for_each([&](uint32_t v) { hits[v].fetch_add(1, std::memory_order_relaxed); }); };
    run_threads(s.blocks(grain), tb, 0);
    for (size_t i = 0; i < s.capacity(); ++i) EXPECT_EQ(hits[i].load(), s.contains(i) ? 1 : 0) << "index " << i;
}

// Random sets at each capacity, at several densities and grains.
class BlocksTest : public ::testing::TestWithParam<size_t> {};

TEST_P(BlocksTest, RandomDensities) {
    const size_t C = GetParam();
    std::mt19937_64 rng(42 + C);
    for (double d : {0.0, 1e-4, 0.01, 0.3, 1.0}) for (size_t g : {1, 2, 16}) {
        SCOPED_TRACE(::testing::Message() << "density " << d << ", grain " << g);
        index_set s(C);
        std::bernoulli_distribution keep(d);
        for (size_t i = 0; i < C; ++i) if (keep(rng)) s.insert(i);
        check(s, g);
    }
}
INSTANTIATE_TEST_SUITE_P(Capacities, BlocksTest,
    ::testing::Values(size_t{0}, size_t{1}, size_t{63}, size_t{64}, size_t{65}, size_t{128}, size_t{4095},
                      size_t{4096}, size_t{4097}, size_t{262144}, size_t{262145}, size_t{1} << 20));

// Clustered: all members at the bottom of a big range, and at the very top.
TEST(Blocks, ClusteredAtBottom) { index_set s(1 << 22); for (int i = 0; i < 500; ++i) s.insert(i * 3); check(s, 1); }
TEST(Blocks, ClusteredAtTop) { index_set s(1 << 22); for (int i = 0; i < 500; ++i) s.insert((1 << 22) - 1 - i * 5); check(s, 1); }
TEST(Blocks, FirstAndLast) { index_set s(1 << 22); s.insert(0); s.insert((1 << 22) - 1); check(s, 1); }
TEST(Blocks, SingleMember) { index_set s(1 << 22); s.insert(123456); check(s, 1); }
// Single-word set (no summary).
TEST(Blocks, SingleWord) { index_set s(64); s.insert(0); s.insert(63); check(s, 1); }

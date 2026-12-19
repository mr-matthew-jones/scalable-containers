// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_map: integration. Longer scenarios that combine many operations rather than checking one
// promise at a time:
//
//   1. Random operations      every modifier, lookup, capacity change, clone, move and extract in
//                             random order, against std::map, for both layouts, with values whose
//                             move is noexcept or may throw; live values are counted throughout
//   2. Threaded writes        tasks on std::threads write disjoint values through pieces of
//                             keys().blocks(), as parallel_for_each does
#include "support/map_test_support.hpp"

#include <functional>
#include <iterator>
#include <random>
#include <thread>
#include <vector>

using namespace mmj::containers;
using namespace map_test;

// =============================================================================================
// 1. Random operations
// =============================================================================================

namespace {

template <template <class> class Map, class T>
void random_ops(std::uint64_t seed) {
    LeakCheck<T> leaks;
    std::mt19937_64 rng(seed);
    const std::size_t cap = std::uniform_int_distribution<std::size_t>(1, 20000)(rng);
    Map<T> m(cap);
    std::map<std::uint32_t, int> ref;
    auto key = [&] { return std::uint32_t(std::uniform_int_distribution<std::size_t>(0, m.capacity() - 1)(rng)); };
    for (int step = 0; step < 4000; ++step) {
        const int op = int(rng() % 100);
        const std::uint32_t k = key();
        const int v = int(rng() % 1000);
        if (op < 25) {                                   // try_emplace
            auto [it, ins] = m.try_emplace(k, v);
            const bool rins = ref.try_emplace(k, v).second;
            EXPECT_EQ(ins, rins);
            EXPECT_EQ(it.key(), k);
            EXPECT_EQ((*it).second.v, ref[k]);
        } else if (op < 35) {                            // insert_or_assign
            m.insert_or_assign(k, T(v));
            ref[k] = v;
        } else if (op < 45) {                            // operator[]
            m[k].v += v;
            ref[k] += v;
        } else if (op < 60) {                            // erase(key)
            EXPECT_EQ(m.erase(k), ref.erase(k));
        } else if (op < 70) {                            // find, and write through it
            auto it = m.find(k);
            EXPECT_EQ(it != m.end(), ref.count(k) == 1);
            if (it != m.end()) {
                EXPECT_EQ(it->first, k);
                EXPECT_EQ(it->second.v, ref[k]);
                it->second.v = v;
                ref[k] = v;
            }
        } else if (op < 75) {                            // at
            bool threw = false;
            try { EXPECT_EQ(m.at(k).v, ref.at(k)); } catch (const std::out_of_range&) { threw = true; }
            EXPECT_EQ(threw, ref.count(k) == 0);
        } else if (op < 80) {                            // lower_bound
            auto it = m.lower_bound(k);
            auto rit = ref.lower_bound(k);
            EXPECT_EQ(it == m.end(), rit == ref.end());
            if (rit != ref.end()) { EXPECT_EQ(it.key(), rit->first); }
        } else if (op < 83) {                            // erase-while-iterating idiom
            const int mod = 3 + int(rng() % 5);
            for (auto it = m.begin(); it != m.end();) it = (it->second.v % mod == 0) ? m.erase(it) : std::next(it);
            std::erase_if(ref, [&](auto& p) { return p.second % mod == 0; });
        } else if (op < 86) {                            // erase_if
            const int mod = 3 + int(rng() % 5);
            const std::size_t n = m.erase_if([&](std::uint32_t, T& x) { return x.v % mod == 1; });
            EXPECT_EQ(n, std::erase_if(ref, [&](auto& p) { return p.second % mod == 1; }));
        } else if (op < 88) {                            // reserve
            m.reserve(m.capacity() + 1 + rng() % 5000);
        } else if (op < 89) {                            // shrink_to_fit
            m.shrink_to_fit();
            if (m.capacity() == 0) m.reserve(100);
        } else if (op < 91) {                            // clone, then move it back
            Map<T> c = m.clone();
            EXPECT_TRUE(same(c, ref));
            m = std::move(c);
        } else if (op < 92) {                            // move out and back
            Map<T> moved(std::move(m));
            m = std::move(moved);
        } else if (op < 93) {                            // extract and reinsert
            auto out = m.extract();
            EXPECT_TRUE(m.empty());
            EXPECT_EQ(out.size(), ref.size());
            std::size_t i = 0;
            for (auto& [rk, rv] : ref) {
                EXPECT_EQ(out[i].first, rk);
                EXPECT_EQ(out[i].second.v, rv);
                ++i;
            }
            for (auto& [ok, ov] : out) m.try_emplace(ok, ov);
        } else if (op < 94) {                            // clear
            m.clear();
            ref.clear();
        } else {                                         // structured binding writes through
            for (auto [kk, vv] : m) { vv.v += 1; ref[kk] += 1; }
        }
        if (step % 97 == 0) { EXPECT_TRUE(same(m, ref)) << "step " << step; }
        ASSERT_EQ(T::live, int(ref.size())) << "step " << step;
    }
    EXPECT_TRUE(same(m, ref));
}

}  // namespace

// One test per seed.
class RandomOperations : public ::testing::TestWithParam<std::uint64_t> {};
TEST_P(RandomOperations, DenseNoexceptMove) { random_ops<dense_map, Tracked<true>>(GetParam()); }
TEST_P(RandomOperations, DenseThrowingMove) { random_ops<dense_map, Tracked<false>>(GetParam() + 1000); }
TEST_P(RandomOperations, PackedNoexceptMove) { random_ops<packed_map, Tracked<true>>(GetParam()); }
TEST_P(RandomOperations, PackedThrowingMove) { random_ops<packed_map, Tracked<false>>(GetParam() + 1000); }
INSTANTIATE_TEST_SUITE_P(Seeds, RandomOperations, ::testing::Range(std::uint64_t{1}, std::uint64_t{31}));

// =============================================================================================
// 2. Threaded writes
// =============================================================================================


LAYOUT_TEST(ThreadedWrites, TasksWriteDisjointValuesThroughBlockRanges) {
    using M = map_of<TestLayout, long>;
    M m(200000);
    for (std::uint32_t k = 0; k < 200000; k += 3) m[k] = k;
    std::vector<index_set::block_range_t> pieces;
    std::function<void(index_set::block_range_t, int)> divide = [&](index_set::block_range_t r, int depth) {
        if (depth == 3 || !r.is_divisible()) { pieces.push_back(r); return; }
        struct S {};
        index_set::block_range_t right(r, S{});
        divide(r, depth + 1);
        divide(right, depth + 1);
    };
    divide(m.keys().blocks(1), 0);
    ASSERT_GT(pieces.size(), 1u);
    {
        std::vector<std::thread> threads;
        for (auto& r : pieces)
            threads.emplace_back([&m, r] { m.for_each(r, [](std::uint32_t k, long& v) { v = 2 * long(k) + 1; }); });
        for (auto& t : threads) t.join();
    }
    bool ok = true;
    std::size_t n = 0;
    std::as_const(m).for_each([&](std::uint32_t k, const long& v) { ok = ok && v == 2 * long(k) + 1; ++n; });
    EXPECT_TRUE(ok);
    EXPECT_EQ(n, 66667u);
}

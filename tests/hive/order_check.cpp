// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Checks iterator ordering against iteration order, across many blocks, splices,
// block reuse and (with a small MMJ_HIVE_SKIPFIELD_NUMBER_LIMIT) renumbering.
#include <gtest/gtest.h>
#include <random>
#include <vector>
#include <mmj/containers/hive/detail/skipfield/container.hpp>
template <class T>
void check(unsigned seed) {
    using H = mmj::containers::detail::hive_skipfield<T>;
    std::mt19937 rng(seed);
    H h(mmj::containers::hive_limits{8, 16});
    int bad = 0;
    for (int round = 0; round < 40; ++round) {
        for (int i = 0; i < 200; ++i) h.insert(T(i));
        // churn: empty the front blocks (to reserved), refill (relinked at the
        // tail with new numbers), so numbers grow while few blocks are alive
        for (int c = 0; c < 30; ++c) {
            for (int i = 0; i < 48 && !h.empty(); ++i) h.erase(h.begin());
            for (int i = 0; i < 48; ++i) h.insert(T(i));
        }
        // erase a scattered share, sometimes whole blocks (moves them to reserved)
        for (auto it = h.begin(); it != h.end();) it = (rng() % 3 == 0) ? h.erase(it) : std::next(it);
        if (round % 5 == 4) {  // splice another hive in
            H x(mmj::containers::hive_limits{8, 16});
            for (int i = 0; i < 100; ++i) x.insert(T(i));
            h.splice(x);
        }
        std::vector<typename H::iterator> its;
        for (auto it = h.begin(); it != h.end(); ++it) its.push_back(it);
        its.push_back(h.end());
        for (int k = 0; k < 2000; ++k) {
            size_t i = rng() % its.size(), j = rng() % its.size();
            bool lt = its[i] < its[j], eq = its[i] == its[j], gt = its[i] > its[j];
            if (lt != (i < j) || eq != (i == j) || gt != (i > j)) ++bad;
        }
        EXPECT_EQ(bad, 0) << "round " << round << ": iterator comparisons disagree with iteration order";
    }
}
struct Twelve { int a, b, c; Twelve(int v = 0) : a(v), b(v), c(v) {} };
class OrderCheck : public ::testing::TestWithParam<unsigned> {};
TEST_P(OrderCheck, Int) { check<int>(GetParam()); }
TEST_P(OrderCheck, Long) { check<long>(GetParam()); }
TEST_P(OrderCheck, Twelve) { check<Twelve>(GetParam()); }
INSTANTIATE_TEST_SUITE_P(Seeds, OrderCheck, ::testing::Values(1u, 2u, 3u));

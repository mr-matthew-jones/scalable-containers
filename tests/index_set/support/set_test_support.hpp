// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Helpers shared by the index_set test files: a std::set reference model, a checker that compares
// every query of an index_set against it, random sets, the capacities where the number of levels
// changes, and two splitters that drive a TBB-style Range without TBB (serially, and on threads).
#pragma once

#include <mmj/containers/index_set.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <random>
#include <set>
#include <thread>
#include <vector>

namespace set_test {

using mmj::containers::index_set;
using Ref  = std::set<std::uint32_t>;
using List = std::vector<std::uint32_t>;

// The members in iteration order.
inline List members(const index_set& s) { return List(s.begin(), s.end()); }

inline List list_of(const Ref& r) { return List(r.begin(), r.end()); }

// Checks every query of `s` against the reference model, and the internal levels with validate().
inline void expect_same(const index_set& s, const Ref& ref) {
    EXPECT_TRUE(s.validate());
    EXPECT_EQ(members(s), list_of(ref));
    EXPECT_EQ(s.size(), ref.size());
    EXPECT_EQ(s.empty(), ref.empty());
    if (ref.empty()) {
        EXPECT_FALSE(s.min().has_value());
        EXPECT_FALSE(s.max().has_value());
    } else {
        ASSERT_TRUE(s.min().has_value());
        ASSERT_TRUE(s.max().has_value());
        EXPECT_EQ(*s.min(), *ref.begin());
        EXPECT_EQ(*s.max(), *ref.rbegin());
    }
    if (s.capacity() <= (std::size_t{1} << 16)) {       // small enough to test every index
        for (std::size_t i = 0; i < s.capacity(); ++i) {
            ASSERT_EQ(s.contains(i), ref.count(std::uint32_t(i)) == 1) << "index " << i;
            ASSERT_EQ(s[i], s.contains(i)) << "index " << i;
        }
    } else {
        for (std::uint32_t m : ref) EXPECT_TRUE(s.contains(m)) << "member " << m;
    }
    EXPECT_FALSE(s.contains(s.capacity()));
    EXPECT_FALSE(s.contains(s.capacity() + 1000));
}

// A set of the given capacity with `n` pseudo-random members, mirrored into `ref`.
inline index_set random_set(std::size_t capacity, std::size_t n, unsigned seed, Ref& ref) {
    std::mt19937 rng(seed);
    index_set s(capacity);
    for (std::size_t k = 0; k < n; ++k) {
        const std::uint32_t v = std::uint32_t(rng() % capacity);
        s.insert(v);
        ref.insert(v);
    }
    return s;
}

// A set of the given capacity where each index is a member with probability `density`.
// Very sparse densities draw (capacity * density + 1) random indices instead of testing each one.
inline index_set random_set_with_density(std::mt19937_64& rng, std::size_t cap, double density) {
    index_set s(cap);
    if (density < 0.01) {
        std::uniform_int_distribution<std::size_t> u(0, cap ? cap - 1 : 0);
        for (std::size_t n = std::size_t(double(cap) * density) + 1; cap && n--;) s.insert(u(rng));
    } else {
        std::bernoulli_distribution keep(density);
        for (std::size_t i = 0; i < cap; ++i)
            if (keep(rng)) s.insert(i);
    }
    return s;
}

// Capacities around the points where the number of levels changes: 64, 4096, 262144 (64^3).
inline constexpr std::size_t kCapacities[] = {1,    2,    63,   64,    65,     127,   128,
                                              129,  4095, 4096, 4097, 70000, 262144, 262145};

// ---- TBB-style Range drivers -----------------------------------------------------------------
// block_range_t and the expression ranges model the TBB Range concept (is_divisible(), a
// splitting constructor R(R&, split)). These drivers split them the way tbb::parallel_for does,
// so the tests need no TBB.

struct split {};                                   // stands in for tbb::split
struct proportional_split { std::size_t l = 1, r = 3; };   // stands in for tbb::proportional_split

// Splits while divisible and runs every piece on the calling thread, left to right. Counts the splits.
template <class Split = split, class R, class Body>
void run_serial(R r, Body& body, int& splits) {
    if (!r.is_divisible()) { body(r); return; }
    R right(r, Split{});
    ++splits;
    run_serial<Split>(r, body, splits);
    run_serial<Split>(right, body, splits);
}
template <class Split = split, class R, class Body>
void run_serial(R r, Body& body) {
    int splits = 0;
    run_serial<Split>(r, body, splits);
}

// Splits while divisible and runs right halves on new threads down to depth 4 (16 threads).
template <class R, class Body>
void run_threads(R r, Body& body, int depth = 0) {
    if (!r.is_divisible()) { body(r); return; }
    R right(r, split{});
    if (depth < 4) {
        std::thread t([&] { run_threads(right, body, depth + 1); });
        run_threads(r, body, depth + 1);
        t.join();
    } else {
        run_threads(r, body, depth + 1);
        run_threads(right, body, depth + 1);
    }
}

}  // namespace set_test

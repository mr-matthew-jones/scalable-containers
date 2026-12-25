// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// White-box stress test for hive_bitmap: random inserts, erases,
// splices, reserves and shrinks, checking after every few steps that the live
// and free bitmaps, both summary words, the free list and every marker are
// consistent. It reads private state, so it is built against a copy of the
// headers with private members made public, which the CMake build makes: build the target
// hive.stress_bitmap and run it (or make stress in this folder).
#include <mmj/containers/hive/detail/bitmap/container.hpp>
#include <gtest/gtest.h>
#include <cstdio>
#include <cstring>
#include <random>
#include <set>
#include <map>
#include <array>
#include <cassert>
// The checks stop the test at the first failure (ASSERT_TRUE): later steps would only repeat it.
using namespace mmj::containers;
using mmj::containers::detail::hive_bitmap;
template <class H> void invariants(H& h) {
    std::size_t size = 0, cap = 0, prevnum = 0; bool first = true;
    for (auto* g = h.head_; g; g = g->next) {
        ASSERT_TRUE(g->size > 0);
        if (!first) { ASSERT_TRUE(g->number > prevnum); }
        first = false; prevnum = g->number;
        std::size_t cnt = 0; std::uint64_t ls = 0, fs = 0;
        for (std::size_t w = 0; w < H::word_count(g->n); ++w) {
            auto bits = g->words[w];
            ASSERT_TRUE((bits & ~H::valid_bits(g->n, w)) == 0);
            ASSERT_TRUE((bits & H::DEAD[w]) == 0);
            cnt += std::popcount(bits);
            if (w * 64 < g->n) { if (bits) ls |= 1ull << w; if (g->frees[w]) fs |= 1ull << w; }
        }
        ASSERT_TRUE(cnt == g->size && ls == g->live_summary && fs == g->free_summary);
        bool listed = false; for (auto* f = h.free_; f; f = f->next_free) listed |= f == g;
        ASSERT_TRUE(listed == (fs != 0));
        size += g->size; cap += g->capacity;
        // markers
        for (std::uintptr_t b = std::uintptr_t(g->slots); b <= std::uintptr_t(g->slots + g->n - 1); b += H::M) {
            void* m; std::memcpy(&m, (void*)(b - 8), 8); ASSERT_TRUE(m == g);
        }
    }
    for (auto* g = h.reserved_; g; g = g->next) cap += g->capacity;
    ASSERT_TRUE(size == h.size() && cap == h.capacity());
}
template <class T> void run(unsigned seed, hive_limits lim, int steps) {
    using H = hive_bitmap<T>;
    std::mt19937 rng(seed);
    H h(lim);
    std::multiset<long> ref;
    for (int s = 0; s < steps; ++s) {
        int op = rng() % 100;
        if (op < 47 || h.empty()) { long v = rng() % 100; h.insert(T(v)); ref.insert(v); }
        else if (op < 90) { auto it = h.begin(); std::advance(it, rng() % h.size()); ref.erase(ref.find(long(*it))); auto nx = std::next(it); bool nend = nx == h.end(); auto gi = h.get_iterator(&*it); ASSERT_TRUE(gi == it) << "get_iterator mismatch, step " << s; auto r = h.erase(gi); ASSERT_TRUE(r == nx || (nend && r == h.end())) << "erase result, step " << s << ", at end " << nend; }
        else if (op < 92) { H o(lim); int n = rng() % 600; for (int i = 0; i < n; ++i) { long v = rng() % 100; o.insert(T(v)); ref.insert(v); } for (auto it = o.begin(); it != o.end();) it = rng() % 3 ? std::next(it) : (ref.erase(ref.find(long(*it))), o.erase(it)); h.splice(o); }
        else if (op < 93) { h.shrink_to_fit(); }
        else if (op < 94) { h.trim_capacity(); }
        else if (op < 95) { h.reserve(h.size() + rng() % 5000); }
        else { // bulk insert
            int n = rng() % 400; for (int i = 0; i < n; ++i) { long v = rng() % 100; h.insert(T(v)); ref.insert(v); } }
        if (s % 97 == 0) {
            ASSERT_NO_FATAL_FAILURE(invariants(h));
            std::multiset<long> got; std::size_t k = 0;
            for (auto it = h.begin(); it != h.end(); ++it, ++k) { got.insert(long(*it)); ASSERT_TRUE(h.get_iterator(&*it) == it); }
            ASSERT_TRUE(got == ref && k == h.size());
            // reverse
            k = 0; for (auto it = h.end(); it != h.begin();) { --it; ++k; } ASSERT_TRUE(k == h.size());
            // advance / distance
            if (h.size() > 2) for (int t = 0; t < 5; ++t) {
                std::size_t a = rng() % h.size(), b = rng() % (h.size() + 1);
                auto ia = std::next(h.begin(), a), ib = std::next(h.begin(), b);
                ASSERT_TRUE(distance(ia, ib) == (long)b - (long)a);
                auto ja = h.begin(); for (std::size_t q = 0; q < a; ++q) ++ja; ASSERT_TRUE(ja == ia);
                ASSERT_TRUE(prev(h.end(), h.size() - a) == ia && next(h.begin(), a) == ia);
                ASSERT_TRUE((ia < ib) == (a < b));
            }
        }
    }
    ASSERT_NO_FATAL_FAILURE(invariants(h));
}
struct Ten { char c[10]; Ten(long v = 0) { std::memcpy(c, &v, 8); c[8] = c[9] = 0; } explicit operator long() const { long v; std::memcpy(&v, c, 8); return v; } };
struct Big { long v; char pad[56]; Big(long x = 0) : v(x) {} explicit operator long() const { return v; } };
// Six element types and block limits, three seeds each.
TEST(StressBitmapLayout, Print) {
    std::printf("M: long %zu char %zu Ten %zu Big %zu; hard max long %zu char %zu Ten %zu Big %zu\n",
            hive_bitmap<long>::marker_spacing(), hive_bitmap<char>::marker_spacing(), hive_bitmap<Ten>::marker_spacing(), hive_bitmap<Big>::marker_spacing(), hive_bitmap<long>::block_capacity_hard_limits().max, hive_bitmap<char>::block_capacity_hard_limits().max, hive_bitmap<Ten>::block_capacity_hard_limits().max, hive_bitmap<Big>::block_capacity_hard_limits().max);
}
class StressBitmap : public ::testing::TestWithParam<unsigned> {};
TEST_P(StressBitmap, LongHardLimits) { run<long>(GetParam(), hive_bitmap<long>::block_capacity_hard_limits(), 4000); }
TEST_P(StressBitmap, Long8To4000) { run<long>(GetParam(), {8, 4000}, 4000); }
TEST_P(StressBitmap, Long1To70) { run<long>(GetParam(), {1, 70}, 4000); }
TEST_P(StressBitmap, CharHardMax) { run<char>(GetParam(), {1, hive_bitmap<char>::block_capacity_hard_limits().max}, 4000); }
TEST_P(StressBitmap, Ten5To3000) { run<Ten>(GetParam(), {5, 3000}, 4000); }
TEST_P(StressBitmap, BigHardMax) { run<Big>(GetParam(), {1, hive_bitmap<Big>::block_capacity_hard_limits().max}, 3000); }
INSTANTIATE_TEST_SUITE_P(Seeds, StressBitmap, ::testing::Values(1u, 2u, 3u));

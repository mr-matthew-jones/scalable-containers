// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Extensions beyond std::hive (marked EXTENSION in the headers, on when MMJ_HIVE_EXTENSIONS is
// 1): blocks() and hive_block, block(pos), blockwise_elements(), h.for_each(f), and marker
// spacing. None of this is in the standard; the contracts are the ones documented in hive_common.hpp and hive.hpp.
//
// Built only with HIVE_EXTENSIONS. The aborts when f or pred modify the hive are death tests in
// contract_check.cpp.
#include "support/hive_test.hpp"

#ifdef HIVE_EXTENSIONS

#include <cstdio>
#include <numeric>
#include <random>
#include <type_traits>
#include <utility>
#include <ranges>

namespace {

using HiveBlocks = HiveTest;
using HiveBlockOf = HiveTest;
using HiveElements = HiveTest;
using HiveForEach = HiveTest;
using HiveMarkers = HiveTest;

template <class H>
std::size_t walked_blocks(const H& h) {
    std::size_t n = 0;
    for (auto blk : h.blocks()) { (void)blk; ++n; }
    return n;
}

// A hive with every shape a block can have: full, holey, sparse, spliced in, reshaped.
hive<int> varied_hive(std::mt19937_64& r, int round) {
    hive<int> h(hive_limits(1 + r() % 8, 16 + r() % 200));
    for (int i = 0; i < 3000; ++i) h.insert(i);
    const int keep = 2 + int(r() % 5);
    for (auto it = h.begin(); it != h.end();) it = (r() % keep == 0) ? h.erase(it) : std::next(it);
    if (round % 3 == 0) { hive<int> o(h.block_capacity_limits()); for (int i = 0; i < 500; ++i) o.insert(-i); h.splice(o); }
    if (round % 7 == 0) h.reshape(hive_limits(4, 64));
    return h;
}

}  // namespace

// ================================================================================================
// blocks(): a forward, sized range of hive_block views over the active blocks
// ================================================================================================

// The range categories that blocks() and its block views promise, for the mutable and const
// forms. blocks() is forward only (blocks are singly linked); a block view is as bidirectional
// as the hive's iterators. Both are cheap non-owning handles: views and borrowed ranges.
template <class R>
constexpr bool is_block_range_v = std::ranges::forward_range<R> && !std::ranges::bidirectional_range<R> &&
                                  std::ranges::sized_range<R> && std::ranges::common_range<R> &&
                                  std::ranges::view<R> && std::ranges::borrowed_range<R>;
template <class B>
constexpr bool is_block_view_v = std::ranges::bidirectional_range<B> && std::ranges::sized_range<B> &&
                                 std::ranges::common_range<B> && std::ranges::view<B> &&
                                 std::ranges::borrowed_range<B> && std::is_trivially_copyable_v<B>;
using MutableBlocks = decltype(std::declval<hive<int>&>().blocks());
using ConstBlocks = decltype(std::declval<const hive<int>&>().blocks());
static_assert(is_block_range_v<MutableBlocks> && is_block_range_v<ConstBlocks>);
static_assert(is_block_view_v<std::ranges::range_value_t<MutableBlocks>> &&
              is_block_view_v<std::ranges::range_value_t<ConstBlocks>>);
static_assert(std::is_same_v<std::ranges::range_value_t<MutableBlocks>,
                             decltype(std::declval<hive<int>&>().block(std::declval<hive<int>&>().cbegin()))>);

TEST_F(HiveBlocks, IsASizedForwardRange) {
    hive<int> empty;
    static_assert(std::forward_iterator<decltype(empty.blocks().begin())>);
    EXPECT_TRUE(empty.blocks().empty());
    EXPECT_EQ(empty.blocks().size(), 0u);
    EXPECT_TRUE(empty.blocks().begin() == empty.blocks().end());
}

// The blocks together visit exactly begin()..end(), in order; each is non-empty, and its size is
// what it visits and at most its capacity, which is within the limits.
TEST_F(HiveBlocks, VisitTheWholeHiveInOrder) {
    std::mt19937_64 r(7);
    for (int round = 0; round < 40; ++round) {
        hive<int> h = varied_hive(r, round);
        std::vector<int> a(h.begin(), h.end()), b;
        std::size_t total = 0;
        const hive_limits lim = h.block_capacity_limits();
        for (auto blk : h.blocks()) {
            std::size_t n = 0;
            for (int& x : blk) { b.push_back(x); ++n; }
            EXPECT_TRUE(n == blk.size() && !blk.empty());
            EXPECT_TRUE(blk.size() <= blk.capacity() && blk.capacity() <= lim.max);
            total += blk.size();
        }
        EXPECT_EQ(a, b);
        EXPECT_EQ(total, h.size());
    }
}

// Iteration is block by block, in the order blocks() lists them, and within a block in slot
// order (ascending element address). Iterator comparison agrees: block order first, then
// address within the block. Across blocks, address order means nothing: a reused or spliced
// block can sit anywhere in memory.
TEST_F(HiveBlocks, OrderIsBlockThenElement) {
    for (auto& [name, h] : ordering_scenarios()) {
        SCOPED_TRACE(name);
        struct Pos { hive<int>::iterator it; std::size_t block; const int* addr; };
        std::vector<Pos> pos;
        std::size_t b = 0;
        for (auto blk : h.blocks()) {
            const int* prev = nullptr;
            for (auto it = blk.begin(); it != blk.end(); ++it) {
                if (prev) { EXPECT_LT(prev, &*it) << "slot order within block " << b; }
                prev = &*it;
                pos.push_back({it, b, &*it});
            }
            ++b;
        }
        std::size_t i = 0;
        for (auto it = h.begin(); it != h.end(); ++it, ++i) ASSERT_TRUE(i < pos.size() && pos[i].it == it);
        EXPECT_EQ(i, pos.size());
        for (const Pos& x : pos)
            for (std::size_t j = 0; j < pos.size(); j += 3) {
                const Pos& y = pos[j];
                const bool before = x.block != y.block ? x.block < y.block : x.addr < y.addr;
                ASSERT_EQ(x.it < y.it, before) << "blocks " << x.block << " and " << y.block;
            }
    }
}

// Spliced blocks follow the destination's blocks, in the source's order, and compare after
// every element that was already in the destination.
TEST_F(HiveBlocks, SplicedBlocksFollowTheDestinationsBlocks) {
    hive<int> a(hive_limits(4, 8)), src(hive_limits(4, 8));
    for (int i = 0; i < 40; ++i) a.insert(i);
    for (int i = 0; i < 40; ++i) src.insert(100 + i);
    std::vector<int> want(a.begin(), a.end());
    want.insert(want.end(), src.begin(), src.end());
    const auto last_own = std::prev(a.end());
    const std::size_t own_blocks = a.blocks().size(), src_blocks = src.blocks().size();
    a.splice(src);
    EXPECT_EQ(a.blocks().size(), own_blocks + src_blocks);
    std::vector<int> got;
    for (auto blk : a.blocks()) for (int x : blk) got.push_back(x);
    EXPECT_EQ(got, want);
    for (auto it = std::next(last_own); it != a.end(); ++it) EXPECT_TRUE(last_own < it);
}

// Block capacities sum to capacity() less the reserved blocks: equal once those are trimmed.
TEST_F(HiveBlocks, CapacitiesSumToCapacityWithoutReservedBlocks) {
    std::mt19937_64 r(8);
    for (int round = 0; round < 20; ++round) {
        hive<int> h = varied_hive(r, round);
        std::size_t cap = 0;
        for (auto blk : h.blocks()) cap += blk.capacity();
        EXPECT_LE(cap, h.capacity());
        h.trim_capacity();
        cap = 0;
        for (auto blk : h.blocks()) cap += blk.capacity();
        EXPECT_EQ(cap, h.capacity());
    }
}

// Mutable through blocks() of a mutable hive; const through a const one.
TEST_F(HiveBlocks, ConstnessFollowsTheHive) {
    hive<int> h(hive_limits(4, 8));
    for (int i = 0; i < 50; ++i) h.insert(i);
    for (auto blk : h.blocks()) for (int& x : blk) x += 1;
    EXPECT_EQ(*h.begin(), 1);
    const hive<int>& c = h;
    std::size_t n = 0;
    for (auto blk : c.blocks()) for (const int& x : blk) { (void)x; ++n; }
    EXPECT_EQ(n, h.size());
}

// blocks().size() is the number of active blocks, kept in O(1) through every operation that adds,
// removes or moves blocks.
TEST_F(HiveBlocks, SizeMatchesAWalkAfterEveryOperation) {
    std::mt19937_64 r(13);
#define CHECK_BLOCKS(h) EXPECT_TRUE((h).blocks().size() == walked_blocks(h) && (h).blocks().empty() == ((h).blocks().size() == 0))
    for (int round = 0; round < 60; ++round) {
        hive<int> h(hive_limits(4, 16 + r() % 48));
        for (int i = 0; i < 2000; ++i) h.insert(int(r() % 500));
        CHECK_BLOCKS(h);
        for (auto it = h.begin(); it != h.end();) it = (r() % 3 == 0) ? h.erase(it) : std::next(it);
        CHECK_BLOCKS(h);
        erase_if(h, [&](int x) { return x % 5 == 0; });
        CHECK_BLOCKS(h);
        { auto first = std::next(h.begin(), long(h.size()) / 4), last = std::next(first, long(h.size()) / 2); h.erase(first, last); }
        CHECK_BLOCKS(h);
        for (int i = 0; i < 300; ++i) h.insert(i);
        CHECK_BLOCKS(h);
        hive<int> o(h.block_capacity_limits());
        for (int i = 0; i < 400; ++i) o.insert(-i);
        h.splice(o);
        CHECK_BLOCKS(h); CHECK_BLOCKS(o); EXPECT_EQ(o.blocks().size(), 0u);
        switch (round % 6) {
            case 0: h.reshape(hive_limits(8, 8)); break;
            case 1: h.shrink_to_fit(); break;
            case 2: h.sort(); h.unique(); break;
            case 3: h.trim_capacity(); break;
            case 4: { hive<int> c(h); CHECK_BLOCKS(c); hive<int> m(std::move(c)); CHECK_BLOCKS(m); CHECK_BLOCKS(c);
                      hive<int> t; t = m; CHECK_BLOCKS(t); t.swap(h); CHECK_BLOCKS(t); CHECK_BLOCKS(h);
                      hive<int> u; u = std::move(t); CHECK_BLOCKS(u); CHECK_BLOCKS(t); break; }
            case 5: h.assign(std::size_t(r() % 3000), 7); break;
        }
        CHECK_BLOCKS(h);
        h.clear();
        CHECK_BLOCKS(h);
        EXPECT_TRUE(h.blocks().empty());
        h.insert(1);
        EXPECT_EQ(h.blocks().size(), 1u);
    }
#undef CHECK_BLOCKS
}

// ================================================================================================
// block(pos): the view of the block holding pos, in O(1)
// ================================================================================================

TEST_F(HiveBlockOf, MatchesTheViewFromBlocks) {
    std::mt19937_64 r(9);
    for (int round = 0; round < 20; ++round) {
        hive<int> h = varied_hive(r, round);
        for (auto blk : h.blocks())
            for (auto it = blk.begin(); it != blk.end(); ++it) {
                auto mine = h.block(it);
                EXPECT_TRUE(mine.begin() == blk.begin() && mine.end() == blk.end() &&
                            mine.size() == blk.size() && mine.capacity() == blk.capacity());
            }
    }
}

TEST_F(HiveBlockOf, ConstnessFollowsTheHive) {
    hive<int> h{1, 2, 3};
    auto cb = std::as_const(h).block(h.begin());
    static_assert(std::is_same_v<decltype(cb.begin()), hive<int>::const_iterator>);
    static_assert(std::is_same_v<decltype(h.block(h.begin()).begin()), hive<int>::iterator>);
    EXPECT_TRUE(cb.begin() == h.block(h.begin()).begin());
}

// ================================================================================================
// blockwise_elements(): the elements as a random-access range
// ================================================================================================

template <class R, class Ref>
constexpr bool is_element_range_v =
    std::ranges::random_access_range<R> && std::ranges::sized_range<R> && std::ranges::common_range<R> &&
    std::is_same_v<std::ranges::range_reference_t<R>, Ref> &&
    // What the standard library's parallel algorithms look at.
    std::is_same_v<typename std::iterator_traits<std::ranges::iterator_t<R>>::iterator_category,
                   std::random_access_iterator_tag>;
static_assert(is_element_range_v<decltype(std::declval<hive<int>&>().blockwise_elements()), int&>);
static_assert(is_element_range_v<decltype(std::declval<const hive<int>&>().blockwise_elements()), const int&>);

// Every way of moving the iterators agrees with the same indices into a vector of pointers to the
// elements in iteration order.
template <class H>
void check_elements(H& h, std::mt19937_64& r) {
    std::vector<int*> a;
    for (int& x : h) a.push_back(&x);
    const auto n = std::ptrdiff_t(a.size());
    auto e = h.blockwise_elements();
    ASSERT_EQ(e.size(), a.size());
    ASSERT_EQ(e.empty(), a.empty());
    ASSERT_EQ(e.end() - e.begin(), n);

    std::ptrdiff_t k = 0;
    for (int& x : e) { ASSERT_TRUE(k < n && &x == a[std::size_t(k)]) << k; ++k; }
    ASSERT_EQ(k, n);
    for (auto it = e.end(); it != e.begin();) { --it; --k; ASSERT_EQ(&*it, a[std::size_t(k)]) << k; }
    ASSERT_EQ(k, 0);
    if (n == 0) return;

    // it[k] in order from several places, which takes the short cut, and at random, which cannot.
    for (std::ptrdiff_t from : {std::ptrdiff_t(0), n / 3, n - 1}) {
        const auto it = e.begin() + from;
        for (k = 0; k < n - from; ++k) ASSERT_EQ(&it[k], a[std::size_t(from + k)]) << from << '+' << k;
        for (int j = 0; j < 50; ++j) {
            k = std::ptrdiff_t(r() % std::size_t(n));
            ASSERT_EQ(&it[k - from], a[std::size_t(k)]);
        }
    }
    // A walk of jumps and single steps in both directions, short and long.
    auto it = e.begin();
    std::ptrdiff_t at = 0;
    for (int j = 0; j < 2000; ++j) {
        const std::ptrdiff_t reach = j % 3 == 0 ? n : j % 3 == 1 ? 100 : 1;
        const std::ptrdiff_t to =
            std::clamp<std::ptrdiff_t>(at + std::ptrdiff_t(r() % std::size_t(2 * reach + 1)) - reach, 0, n);
        if (to == at + 1) ++it;
        else if (to == at - 1) --it;
        else it += to - at;
        at = to;
        ASSERT_EQ(it - e.begin(), at);
        ASSERT_EQ(e.end() - it, n - at);
        ASSERT_EQ(it == e.end(), at == n);
        if (at < n) { ASSERT_EQ(&*it, a[std::size_t(at)]) << at; }
        if (at + 1 < n) { auto after = it; ASSERT_EQ(&*++after, a[std::size_t(at + 1)]) << at; }
    }
}

TEST_F(HiveElements, AgreesWithIteration) {
    std::mt19937_64 r(13);
    for (int round = 0; round < 40; ++round) {
        hive<int> h = varied_hive(r, round);
        ASSERT_NO_FATAL_FAILURE(check_elements(h, r)) << "round " << round;
    }
    // Larger blocks, from full to nearly empty, erased one by one and in long runs.
    for (int percent : {0, 2, 30, 60, 90, 99}) {
        for (int run : {1, 150}) {
            hive<int> h;
            for (int i = 0; i < 20000; ++i) h.insert(i);
            for (auto it = h.begin(); it != h.end();) {
                const bool erase = int(r() % 100) < percent;
                for (int j = 0; j < run && it != h.end(); ++j) it = erase ? h.erase(it) : std::next(it);
            }
            ASSERT_NO_FATAL_FAILURE(check_elements(h, r)) << percent << "% in runs of " << run;
            hive<int> o;
            for (int i = 0; i < 700; ++i) o.insert(i);
            h.splice(o);  // seals the unused end of a block
            ASSERT_NO_FATAL_FAILURE(check_elements(h, r)) << percent << "% spliced";
        }
    }
    hive<int> empty;
    check_elements(empty, r);
    empty.reserve(100);
    check_elements(empty, r);
}

// Iterators from two calls are comparable, and survive moving the range that made them.
TEST_F(HiveElements, SeparateAndMovedRanges) {
    hive<int> h;
    for (int i = 0; i < 1000; ++i) h.insert(1);
    int sum = 0;
    std::for_each(h.blockwise_elements().begin(), h.blockwise_elements().end(), [&](int& x) { sum += x; });
    EXPECT_EQ(sum, 1000);
    auto e = h.blockwise_elements();
    auto it = e.begin() + 500;
    auto moved = std::move(e);
    EXPECT_EQ(moved.end() - it, 500);
    EXPECT_EQ(std::accumulate(it, moved.end(), 0), 500);
    std::ranges::for_each(moved, [](int& x) { x = 2; });
    EXPECT_EQ(std::accumulate(h.begin(), h.end(), 0), 2000);
}

// ================================================================================================
// h.for_each(f) and hive_block::for_each(f): every element, in iteration order, returning f
// ================================================================================================

// The same elements in the same order as plain iteration, through erasure patterns that the bulk
// visit treats differently (dense, a few runs, sparse), random-order erasure, splice and reshape.
TEST_F(HiveForEach, VisitsLikeIteration) {
    std::mt19937_64 r(11);
    for (int round = 0; round < 120; ++round) {
        const std::size_t hard_max = hive<int>::block_capacity_hard_limits().max;
        hive<int> h(hive_limits(1 + r() % 8, (round % 3 == 0) ? 64 : std::min<std::size_t>(16 + r() % 4000, hard_max)));
        const int n = int(r() % 6000);
        for (int i = 0; i < n; ++i) h.insert(i);
        const int keep = round % 4 == 0 ? 0 : round % 4 == 1 ? 64 : 2 + int(r() % 5);
        for (auto it = h.begin(); it != h.end();) it = (keep != 0 && r() % keep == 0) ? h.erase(it) : std::next(it);
        if (round % 8 == 3) {   // erase half in random order, so runs merge from both sides
            std::vector<int*> ps;
            for (int& x : h) ps.push_back(&x);
            std::shuffle(ps.begin(), ps.end(), r);
            for (std::size_t j = 0; j < ps.size() / 2; ++j) h.erase(h.get_iterator(ps[j]));
        }
        if (round % 5 == 0) { hive<int> o(h.block_capacity_limits()); for (int i = 0; i < 300; ++i) o.insert(-1 - i); h.splice(o); }
        if (round % 7 == 0) h.reshape(hive_limits(4, 64));

        const std::vector<int> a(h.begin(), h.end());
        std::vector<int> b;
        h.for_each([&](int& x) { b.push_back(x); });
        EXPECT_EQ(a, b);
        b.clear();
        const hive<int>& ch = h;
        ch.for_each([&](const int& x) { b.push_back(x); });
        EXPECT_EQ(a, b);
        b.clear();
        for (auto blk : h.blocks()) blk.for_each([&](int& x) { b.push_back(x); });
        EXPECT_EQ(a, b);
    }
}

// Like std::for_each, it returns f (moved), carrying any state it built up.
TEST_F(HiveForEach, ReturnsTheFunctionObject) {
    hive<int> h(hive_limits(4, 8));
    for (int i = 0; i < 100; ++i) h.insert(i);
    for (auto it = h.begin(); it != h.end();) it = (*it % 3 == 0) ? h.erase(it) : std::next(it);
    struct Counter { int n = 0; void operator()(int&) { ++n; } };
    EXPECT_EQ(h.for_each(Counter{}).n, int(h.size()));
}

// f may modify the elements (not the hive).
TEST_F(HiveForEach, MayModifyElements) {
    hive<int> h{1, 2, 3};
    h.for_each([](int& x) { x *= 10; });
    EXPECT_EQ(std::multiset<int>(h.begin(), h.end()), (std::multiset<int>{10, 20, 30}));
}

TEST_F(HiveForEach, OnAnEmptyHiveCallsNothing) {
    hive<int> h;
    int calls = 0;
    h.for_each([&](int&) { ++calls; });
    h.reserve(100);
    h.for_each([&](int&) { ++calls; });
    EXPECT_EQ(calls, 0);
}

// ================================================================================================
// Marker spacing (hive<T, Layout> only): the per-type setting is reported
// ================================================================================================

#ifdef HIVE_MARKERS
// marker_spacing() reports the spacing in effect, in bytes: a power of two (hive_common.hpp:
// "rounded up to a valid power of two"). Printed so a run's log records the values.
TEST_F(HiveMarkers, SpacingIsAPowerOfTwo) {
    const std::size_t s[] = {hive<int>::marker_spacing(), hive<Twelve>::marker_spacing(), hive<Obj>::marker_spacing(),
                             hive<long>::marker_spacing(), hive<std::array<char, 64>>::marker_spacing()};
    for (std::size_t v : s) EXPECT_TRUE(v != 0 && (v & (v - 1)) == 0) << v;
    std::printf("marker spacing: int %zu, Twelve %zu, Obj %zu (default for long: %zu, 64B: %zu)\n", s[0], s[1], s[2], s[3], s[4]);
}
#endif

#endif  // HIVE_EXTENSIONS

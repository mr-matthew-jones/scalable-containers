// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// hive_checked<H> used correctly: it behaves exactly as H, for both layouts and hive_simple, and
// raises no false alarms on what the standard allows (iterators kept across inserts, erases of
// other elements, moves, swaps and splices). Misuse is in hive_checked_death_test.cpp.
#include "hive/hive.hpp"
#include "hive/hive_checked.hpp"
#include "hive/hive_simple.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <iterator>
#include <numeric>
#include <ranges>
#include <type_traits>
#include <vector>

namespace mc = mmj::containers;

// Without MMJ_HIVE_CHECKED, maybe_hive_checked is the hive itself.
static_assert(std::is_same_v<mc::maybe_hive_checked<mc::hive<int>>,
                             mc::hive<int>>);
static_assert(mc::hive_type<mc::hive<int>>);
static_assert(mc::hive_type<mc::hive<int, std::allocator<int>, mc::hive_layout::skipfield>>);
static_assert(mc::hive_type<mc::hive_simple<int>>);
static_assert(!mc::hive_type<std::vector<int>>);

template <class H>
class DebugHive : public ::testing::Test {};
using Hives = ::testing::Types<mc::hive_checked<mc::hive<int>>,
                               mc::hive_checked<mc::hive<int, std::allocator<int>, mc::hive_layout::skipfield>>,
                               mc::hive_checked<mc::hive_simple<int>>>;
TYPED_TEST_SUITE(DebugHive, Hives);

template <class D>
std::vector<int> contents(const D& h) {  // sorted
    std::vector<int> v(h.begin(), h.end());
    std::sort(v.begin(), v.end());
    return v;
}
std::vector<int> iota_vec(int first, int last) {
    std::vector<int> v(std::size_t(last - first));
    std::iota(v.begin(), v.end(), first);
    return v;
}

TYPED_TEST(DebugHive, IteratorConcepts) {
    using D = TypeParam;
    static_assert(std::bidirectional_iterator<typename D::iterator>);
    static_assert(std::bidirectional_iterator<typename D::const_iterator>);
    static_assert(std::three_way_comparable<typename D::iterator, std::strong_ordering>);
    static_assert(std::convertible_to<typename D::iterator, typename D::const_iterator>);
    static_assert(!std::convertible_to<typename D::const_iterator, typename D::iterator>);
    static_assert(std::ranges::bidirectional_range<D>);
    static_assert(std::ranges::bidirectional_range<const D>);
    static_assert(std::is_same_v<typename D::base_type::value_type, int>);
    static_assert(mc::is_hive_checked_v<D>);
    static_assert(!mc::is_hive_checked_v<typename D::base_type>);
    // Value-initialised iterators compare equal (forward iterator requirement).
    EXPECT_TRUE(typename D::iterator() == typename D::iterator());
}

TYPED_TEST(DebugHive, Constructors) {
    using D = TypeParam;
    const std::vector<int> v = iota_vec(0, 50);
    EXPECT_TRUE(D().empty());
    EXPECT_EQ(D(typename D::allocator_type()).size(), 0u);
    EXPECT_EQ(D(mc::hive_limits(8, 16)).block_capacity_limits().max, 16u);
    EXPECT_EQ(D(5).size(), 5u);
    EXPECT_EQ(contents(D(3, 7)), (std::vector<int>{7, 7, 7}));
    EXPECT_EQ(contents(D(3, 7, mc::hive_limits(8, 16))), (std::vector<int>{7, 7, 7}));
    EXPECT_EQ(contents(D(v.begin(), v.end())), v);
    EXPECT_EQ(contents(D(mc::from_range, v)), v);
    EXPECT_EQ(contents(D(mc::from_range, v, mc::hive_limits(8, 16))), v);
    D il = {1, 2, 3};
    EXPECT_EQ(contents(il), (std::vector<int>{1, 2, 3}));
    D copy(il);
    EXPECT_EQ(contents(copy), contents(il));
    D moved(std::move(copy));
    EXPECT_EQ(contents(moved), (std::vector<int>{1, 2, 3}));
    D moved_alloc(std::move(moved), typename D::allocator_type());
    EXPECT_EQ(contents(moved_alloc), (std::vector<int>{1, 2, 3}));
}

TYPED_TEST(DebugHive, InsertEraseIterateLikeTheHive) {
    TypeParam h;
    typename TypeParam::base_type ref;
    for (int i = 0; i < 1000; ++i) { h.insert(i); ref.insert(i); }
    // Erase every third element, keeping the returned iterator: allowed, so no alarms.
    for (auto it = h.begin(); it != h.end();) it = (*it % 3 == 0) ? h.erase(it) : std::next(it);
    for (auto it = ref.begin(); it != ref.end();) it = (*it % 3 == 0) ? ref.erase(it) : std::next(it);
    EXPECT_EQ(h.size(), ref.size());
    EXPECT_TRUE(std::equal(h.begin(), h.end(), ref.begin(), ref.end()));
    EXPECT_TRUE(std::equal(h.rbegin(), h.rend(), ref.rbegin(), ref.rend()));
    EXPECT_TRUE(std::equal(h.base().begin(), h.base().end(), ref.begin(), ref.end()));
    // Refill the holes. (Block sizes depend on where the allocator puts each block, so the
    // order can differ between two hives; compare contents.)
    for (int i = 0; i < 400; ++i) { h.insert(-i); ref.insert(-i); }
    EXPECT_EQ(contents(h), contents(ref));
    EXPECT_EQ(h.capacity(), h.base().capacity());
}

TYPED_TEST(DebugHive, IteratorsSurviveOtherInsertsAndErases) {
    TypeParam h;
    for (int i = 0; i < 300; ++i) h.insert(i);
    auto kept = h.get_iterator(&*std::next(h.begin(), 100));
    typename TypeParam::const_iterator ckept = kept;
    const int value = *kept;
    for (auto it = h.begin(); it != h.end();) it = (it != kept && *it % 2 == 0) ? h.erase(it) : std::next(it);
    for (int i = 0; i < 500; ++i) h.insert(1000 + i);
    EXPECT_EQ(*kept, value);
    EXPECT_EQ(*ckept, value);
    EXPECT_TRUE(ckept == kept);
    EXPECT_EQ(&*h.get_iterator(&*kept), &*kept);
    // Stepping from a kept iterator matches stepping from a fresh one.
    auto fresh = h.get_iterator(&*kept);
    for (; fresh != h.end(); ++fresh, ++kept) ASSERT_TRUE(fresh == kept);
}

TYPED_TEST(DebugHive, HintsComparisonsAndRanges) {
    TypeParam h = {5, 6, 7};
    auto it = h.insert(h.end(), 8);
    EXPECT_EQ(*it, 8);
    it = h.insert(h.begin(), 9);
    it = h.emplace_hint(it, 10);
    EXPECT_EQ(*it, 10);
    EXPECT_EQ(h.size(), 6u);
    auto b = h.begin();
    auto e = h.end();
    EXPECT_TRUE(b < e);
    EXPECT_TRUE(b <= b);
    EXPECT_TRUE(std::prev(e) > b);
    EXPECT_EQ(std::distance(b, e), 6);
    // erase(first, last) of the first two, then of the rest.
    auto next = h.erase(h.begin(), std::next(h.begin(), 2));
    EXPECT_TRUE(next == h.begin());
    EXPECT_EQ(h.size(), 4u);
    next = h.erase(h.begin(), h.end());
    EXPECT_TRUE(next == h.end());
    EXPECT_TRUE(h.empty());
    h.insert({1, 2});
    const std::vector<int> v = {3, 4};
    h.insert(v.begin(), v.end());
    h.insert_range(std::vector<int>{5});
    h.insert(2, 6);
    EXPECT_EQ(contents(h), (std::vector<int>{1, 2, 3, 4, 5, 6, 6}));
    h.assign({9, 9});
    EXPECT_EQ(contents(h), (std::vector<int>{9, 9}));
    h.assign(3, 1);
    h.assign(v.begin(), v.end());
    h.assign_range(v);
    EXPECT_EQ(contents(h), v);
    h = {4, 5};
    EXPECT_EQ(contents(h), (std::vector<int>{4, 5}));
}

TYPED_TEST(DebugHive, MoveSwapAndSpliceKeepIterators) {
    TypeParam a = {1, 2, 3};
    TypeParam b = {10, 20};
    auto ia = std::next(a.begin());
    auto ib = b.begin();
    const int va = *ia, vb = *ib;

    a.swap(b);  // ia now refers into b, ib into a
    EXPECT_EQ(*ia, va);
    EXPECT_EQ(*ib, vb);
    b.erase(ia);  // allowed: ia is now an iterator of b
    EXPECT_EQ(b.size(), 2u);
    swap(a, b);

    TypeParam c(std::move(b));  // ib, now into b, follows its element to c
    EXPECT_EQ(*ib, vb);
    c.erase(ib);
    EXPECT_EQ(c.size(), 1u);

    TypeParam d = {100, 200};
    auto id = d.begin();
    const int vd = *id;
    TypeParam e;
    e = std::move(d);  // equal allocators: the blocks move, and iterators with them
    EXPECT_EQ(*id, vd);
    e.erase(id);

    TypeParam x = {7, 8, 9};
    auto ix = x.begin();
    const int vx = *ix;
    TypeParam y = {1};
    y.splice(x);  // ix now behaves as an iterator into y
    EXPECT_TRUE(x.empty());
    EXPECT_EQ(*ix, vx);
    EXPECT_EQ(y.size(), 4u);
    auto after = y.erase(ix);
    EXPECT_EQ(y.size(), 3u);
    (void)after;
    // x can be used again.
    x.insert(5);
    EXPECT_EQ(*x.begin(), 5);
}

TYPED_TEST(DebugHive, OperationsAndErasure) {
    TypeParam h = {3, 3, 1, 1, 1, 2, 3};
    EXPECT_EQ(h.unique(), 3u);
    EXPECT_EQ(h.size(), 4u);
    h.sort();
    EXPECT_TRUE(std::is_sorted(h.begin(), h.end()));
    EXPECT_EQ(contents(h), (std::vector<int>{1, 2, 3, 3}));
    EXPECT_EQ(erase(h, 3), 2u);
    for (int i = 0; i < 50; ++i) h.insert(i);
    EXPECT_EQ(erase_if(h, [](int v) { return v % 2 == 1; }), 26u);
    for (int v : h) EXPECT_EQ(v % 2, 0);
    // Iterate fully after each operation: every iterator is fresh, so no alarms.
    EXPECT_EQ(std::distance(h.begin(), h.end()), std::ptrdiff_t(h.size()));
    h.reserve(1000);
    h.trim_capacity();
    h.shrink_to_fit();
    h.reshape(mc::hive_limits(8, 32));
    EXPECT_EQ(h.block_capacity_limits().max, 32u);
    EXPECT_EQ(std::distance(h.begin(), h.end()), std::ptrdiff_t(h.size()));
    h.clear();
    EXPECT_TRUE(h.empty());
    EXPECT_TRUE(h.begin() == h.end());
}

#if MMJ_HIVE_EXTENSIONS
TYPED_TEST(DebugHive, Extensions) {
    // blocks() keeps the categories of the wrapped hive's: a sized, common forward range of
    // bidirectional block views, all views and borrowed ranges.
    using R = decltype(std::declval<TypeParam&>().blocks());
    using CR = decltype(std::declval<const TypeParam&>().blocks());
    static_assert(std::ranges::forward_range<R> && std::ranges::sized_range<R> &&
                  std::ranges::common_range<R> && std::ranges::view<R> && std::ranges::borrowed_range<R>);
    static_assert(std::ranges::forward_range<CR> && std::ranges::sized_range<CR> &&
                  std::ranges::view<CR> && std::ranges::borrowed_range<CR>);
    static_assert(std::ranges::bidirectional_range<std::ranges::range_value_t<R>> &&
                  std::ranges::view<std::ranges::range_value_t<R>> &&
                  std::ranges::borrowed_range<std::ranges::range_value_t<R>>);
    TypeParam h(mc::hive_limits(8, 16));
    for (int i = 0; i < 200; ++i) h.insert(i);
    long sum = 0;
    h.for_each([&](int& v) { sum += v; });
    EXPECT_EQ(sum, 199 * 200 / 2);
    long by_blocks = 0;
    std::size_t blocks = 0;
    for (auto b : h.blocks()) {
        ++blocks;
        for (int v : b) by_blocks += v;
        long via_for_each = 0;
        b.for_each([&](int v) { via_for_each += v; });
        EXPECT_EQ(via_for_each, std::accumulate(b.begin(), b.end(), 0L));
    }
    EXPECT_EQ(by_blocks, sum);
    EXPECT_TRUE(std::ranges::equal(h.blockwise_elements(), h));
    EXPECT_TRUE(std::ranges::equal(std::as_const(h).blockwise_elements(), h));
    EXPECT_EQ(blocks, h.blocks().size());
    auto it = std::next(h.begin(), 50);
    auto blk = h.block(it);
    EXPECT_LE(blk.begin(), it);
    EXPECT_GT(blk.end(), it);
    // ADL advance, next, prev, distance: the hive's fast versions, checked.
    auto a = h.begin();
    advance(a, 120);
    EXPECT_EQ(distance(h.begin(), a), 120);
    EXPECT_EQ(distance(a, h.begin()), -120);
    EXPECT_TRUE(next(a, 10) == prev(a, -10));
    EXPECT_TRUE(next(h.begin(), std::ptrdiff_t(h.size())) == h.end());
    EXPECT_TRUE(prev(h.end(), std::ptrdiff_t(h.size())) == h.begin());
    const TypeParam& ch = h;
    long csum = 0;
    ch.for_each([&](const int& v) { csum += v; });
    EXPECT_EQ(csum, sum);
    EXPECT_EQ(ch.blocks().size(), blocks);
}

TEST(DebugHiveExtensions, MarkerSpacingForwarded) {
    using H = mc::hive<int>;
    EXPECT_EQ(mc::hive_checked<H>::marker_spacing(), H::marker_spacing());
}
#endif

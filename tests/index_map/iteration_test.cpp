// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_map (both layouts): iteration. The iterator types and what *it returns, ascending key
// order, writing through iterators and structured bindings, iterator and reference stability
// (GUARANTEES in index_map/detail/dense.hpp, DIFFERENCES in index_map/detail/packed.hpp), for_each(), and the
// packed layout's unordered traversal.
//
// Clause labels name the analogous promise of the standard (C++23, N4950).
//
// Sections
//   1. Iterator types        [iterator.concept.forward]; [container.reqmts] iterator converts to
//                            const_iterator; *it is pair<const K, V&> by value (differs from std::map)
//   2. Order                 [associative.reqmts.general]  ascending keys
//   3. Writing through       it->second and auto [k, v] bind to the stored value
//   4. Stability             iterators survive every modification (stronger than std::map);
//                            dense: references survive inserts and erases of other keys, as
//                            [associative.reqmts.general] promises for std::map
//   5. for_each()            same entries as iteration; values writable unless the map is const
//   6. Packed traversal      for_each_unordered() and packed_values()
#include "support/map_test_support.hpp"

#include <iterator>
#include <string>
#include <type_traits>

using namespace mmj::containers;
using namespace map_test;


// =============================================================================================
// 1. Iterator types
// =============================================================================================

LAYOUT_TEST(Iteration, IteratorTypesModelForwardIterator) {
    using M = map_of<TestLayout, double>;
    static_assert(std::forward_iterator<typename M::iterator>);
    static_assert(std::forward_iterator<typename M::const_iterator>);
    static_assert(std::is_convertible_v<typename M::iterator, typename M::const_iterator>);
    static_assert(!std::is_convertible_v<typename M::const_iterator, typename M::iterator>);
    static_assert(std::is_same_v<std::iter_reference_t<typename M::iterator>, std::pair<const std::uint32_t, double&>>);
    static_assert(std::is_same_v<std::iter_reference_t<typename M::const_iterator>, std::pair<const std::uint32_t, const double&>>);
}

LAYOUT_TEST(Iteration, ValueInitialisedIteratorsCompareEqual) {
    using M = map_of<TestLayout, int>;
    EXPECT_TRUE(typename M::iterator() == typename M::iterator());
    EXPECT_TRUE(typename M::const_iterator() == typename M::const_iterator());
}

LAYOUT_TEST(Iteration, CbeginAndCendAreConstIterators) {
    using M = map_of<TestLayout, int>;
    M m(10);
    m.try_emplace(4, 40);
    static_assert(std::is_same_v<decltype(m.cbegin()), typename M::const_iterator>);
    EXPECT_EQ(m.cbegin().key(), 4u);
    EXPECT_TRUE(std::next(m.cbegin()) == m.cend());
    typename M::const_iterator ci = m.begin();  // iterator -> const_iterator
    EXPECT_TRUE(ci == m.cbegin());
}

// =============================================================================================
// 2. Order
// =============================================================================================

LAYOUT_TEST(Iteration, VisitsKeysInAscendingOrder) {
    using M = map_of<TestLayout, int>;
    M m(100000);
    for (std::uint32_t k : {70000u, 3u, 99999u, 64u, 500u}) m.try_emplace(k, int(k));
    std::vector<std::uint32_t> keys;
    for (auto [k, v] : m) { keys.push_back(k); EXPECT_EQ(v, int(k)); }
    EXPECT_EQ(keys, (std::vector<std::uint32_t>{3, 64, 500, 70000, 99999}));
}

TEST(IterationKeyType, SixteenBitKeysComeBackAsTheKeyType) {
    auto check = []<index_map_layout S>() {
        using M = index_map<std::uint16_t, int, S>;
        static_assert(std::same_as<typename M::key_type, std::uint16_t>);
        M m(65536);
        m.try_emplace(65535, 1);
        m.try_emplace(3, 2);
        std::uint16_t sum = 0;
        for (auto [k, v] : m) {
            static_assert(std::same_as<decltype(k), const std::uint16_t>);
            sum = std::uint16_t(sum + k);
        }
        EXPECT_EQ(sum, std::uint16_t(65535 + 3));
        EXPECT_EQ(m.begin().key(), 3u);
    };
    check.template operator()<index_map_layout::dense>();
    check.template operator()<index_map_layout::packed>();
}

// =============================================================================================
// 3. Writing through
// =============================================================================================

LAYOUT_TEST(Iteration, StructuredBindingWritesThrough) {
    using M = map_of<TestLayout, int>;
    M m(10);
    for (std::uint32_t k = 0; k < 10; ++k) m.try_emplace(k, 0);
    for (auto [k, v] : m) v = int(k) * 2;       // v is a reference to the stored value
    for (std::uint32_t k = 0; k < 10; ++k) EXPECT_EQ(m.at(k), int(k) * 2);
}

LAYOUT_TEST(Iteration, ArrowSecondWritesThrough) {
    using M = map_of<TestLayout, std::string>;
    M m(10);
    m.try_emplace(1, "a");
    m.begin()->second += "b";
    EXPECT_EQ(m.at(1), "ab");
}

// =============================================================================================
// 4. Stability
// =============================================================================================

LAYOUT_TEST(Iteration, IteratorsSurviveInsertsAndErasesOfOtherKeys) {
    using M = map_of<TestLayout, int>;
    M m(5000);
    for (std::uint32_t k = 0; k < 5000; k += 2) m.try_emplace(k, int(k));
    auto it = m.find(4998);                     // in packed, its value moves when others are erased
    m.erase(10);
    m.erase(20);
    m.erase(0);
    for (std::uint32_t k = 1; k < 100; k += 2) m.try_emplace(k, -1);
    EXPECT_EQ(it->first, 4998u);
    EXPECT_EQ(it->second, 4998);
    EXPECT_TRUE(valid(m));
}

LAYOUT_TEST(Iteration, IteratorsSurviveReserve) {
    using M = map_of<TestLayout, int>;
    M m(1000);
    m.try_emplace(999, 999);
    auto it = m.find(999);
    m.reserve(100000);
    EXPECT_EQ(it.key(), 999u);
    EXPECT_EQ(it->second, 999);
    EXPECT_TRUE(m.try_emplace(99999, 1).second);
}

LAYOUT_TEST(Iteration, EraseWhileIteratingIdiom) {
    using M = map_of<TestLayout, int>;
    M m(1000);
    for (std::uint32_t k = 0; k < 1000; ++k) m.try_emplace(k, int(k));
    for (auto it = m.begin(); it != m.end();) it = (it->second % 3 == 0) ? m.erase(it) : std::next(it);
    EXPECT_EQ(m.size(), 666u);
    for (auto [k, v] : m) EXPECT_NE(v % 3, 0) << k;
    EXPECT_TRUE(valid(m));
}

TEST(IterationDense, ReferencesSurviveInsertsAndErasesOfOtherKeys) {
    dense_map<int> m(1000);
    for (std::uint32_t k = 0; k < 1000; k += 3) m.try_emplace(k, int(k));
    int* p = &m.at(3);
    for (std::uint32_t k = 1; k < 1000; k += 3) m.try_emplace(k, 0);
    m.erase(6);
    EXPECT_EQ(p, &m.at(3));
    EXPECT_EQ(*p, 3);
}

TEST(IterationPacked, ReserveLeavesReferencesValid) {
    packed_map<int> m(100);
    m.try_emplace(5, 5);
    int* p = &m.at(5);
    m.reserve(100000);
    EXPECT_EQ(p, &m.at(5));
}

// =============================================================================================
// 5. for_each()
// =============================================================================================

LAYOUT_TEST(Iteration, ForEachVisitsTheSameEntriesAsIteration) {
    using M = map_of<TestLayout, int>;
    M m(70000);
    for (std::uint32_t k = 0; k < 70000; k += 37) m.try_emplace(k, int(k) + 1);
    std::vector<std::pair<std::uint32_t, int>> a, b;
    for (auto [k, v] : m) a.emplace_back(k, v);
    m.for_each([&](std::uint32_t k, int& v) { b.emplace_back(k, v); });
    EXPECT_EQ(a, b);
}

LAYOUT_TEST(Iteration, ForEachMayModifyValuesOfANonConstMap) {
    using M = map_of<TestLayout, int>;
    M m(100);
    for (std::uint32_t k = 0; k < 100; k += 10) m.try_emplace(k, 1);
    m.for_each([](std::uint32_t k, int& v) { v = int(k); });
    long sum = 0;
    std::as_const(m).for_each([&](std::uint32_t, const int& v) { sum += v; });
    EXPECT_EQ(sum, 450);
}

LAYOUT_TEST(Iteration, ForEachOverABlockRangeVisitsOnlyThatRange) {
    using M = map_of<TestLayout, int>;
    M m(1000);
    for (std::uint32_t k = 0; k < 1000; ++k) m.try_emplace(k, 1);
    auto whole = m.keys().blocks(1);
    ASSERT_TRUE(whole.is_divisible());
    struct S {};
    index_set::block_range_t right(whole, S{});
    std::size_t left = 0, rightCount = 0;
    m.for_each(whole, [&](std::uint32_t, int& v) { ++left; v = 2; });
    std::as_const(m).for_each(right, [&](std::uint32_t, const int&) { ++rightCount; });
    EXPECT_EQ(left + rightCount, 1000u);
    EXPECT_GT(left, 0u);
    EXPECT_GT(rightCount, 0u);
}

// =============================================================================================
// 6. Packed traversal
// =============================================================================================

TEST(IterationPacked, ForEachUnorderedVisitsEveryEntryOnce) {
    packed_map<int> m(5000);
    for (std::uint32_t k = 0; k < 5000; k += 2) m.try_emplace(k, int(k));
    m.erase(10);
    m.erase(0);
    std::size_t n = 0;
    bool ok = true;
    m.for_each_unordered([&](std::uint32_t k, int& v) { ok = ok && v == int(k) && m.contains(k); ++n; });
    EXPECT_TRUE(ok);
    EXPECT_EQ(n, m.size());
}

TEST(IterationPacked, PackedValuesHoldExactlyTheValues) {
    packed_map<int> m(5000);
    for (std::uint32_t k = 0; k < 5000; k += 2) m.try_emplace(k, int(k));
    m.erase(20);
    long sum = 0;
    for (int v : m.packed_values()) sum += v;
    long ref = 0;
    m.for_each([&](std::uint32_t k, const int&) { ref += k; });
    EXPECT_EQ(sum, ref);
    EXPECT_EQ(m.packed_values().size(), m.size());
    EXPECT_EQ(m.packed_keys().size(), m.size());
}

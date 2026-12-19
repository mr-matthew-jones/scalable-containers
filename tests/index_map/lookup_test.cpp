// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_map (both layouts): lookup and element access. find(), contains(), count(), at(),
// lower_bound() and keys(). None of them changes the map. (operator[], which inserts, is in
// modifiers_test.)
//
// Clause labels name the analogous promise of std::map (C++23, N4950).
//
// Sections
//   1. find()                   [associative.reqmts.general]  a.find(k): the element, or end()
//   2. contains() and count()   [associative.reqmts.general]; total for keys past capacity()
//   3. at()                     [map.access]  at(x): the value; throws out_of_range if absent
//   4. lower_bound()            [associative.reqmts.general]  first key not less than k, or end()
//   5. keys()                   the keys as a read-only index_set, with its set algebra
#include "support/map_test_support.hpp"

#include <stdexcept>
#include <string>
#include <type_traits>

using namespace mmj::containers;
using namespace map_test;

// keys 3, 64 and 200 in a map of capacity 256
template <class L>
map_of<L, std::string> sample() {
    map_of<L, std::string> m(256);
    m.try_emplace(3, "three");
    m.try_emplace(64, "sixty-four");
    m.try_emplace(200, "two hundred");
    return m;
}

// =============================================================================================
// 1. find()
// =============================================================================================

LAYOUT_TEST(Lookup, FindReturnsTheEntryForAKey) {
    auto m = sample<TestLayout>();
    auto it = m.find(64);
    ASSERT_TRUE(it != m.end());
    EXPECT_EQ(it.key(), 64u);
    EXPECT_EQ(it->first, 64u);
    EXPECT_EQ(it->second, "sixty-four");
}

LAYOUT_TEST(Lookup, FindReturnsEndForAMissingOrOutOfRangeKey) {
    auto m = sample<TestLayout>();
    EXPECT_TRUE(m.find(4) == m.end());
    EXPECT_TRUE(m.find(256) == m.end());
    EXPECT_TRUE(m.find(1u << 30) == m.end());
}

LAYOUT_TEST(Lookup, FindOnAConstMapGivesAConstIterator) {
    const auto m = sample<TestLayout>();
    auto it = m.find(3);
    static_assert(std::is_same_v<decltype(it), typename decltype(m)::const_iterator>);
    static_assert(std::is_same_v<decltype(it->second), const std::string&>);
    EXPECT_EQ(it->second, "three");
}

LAYOUT_TEST(Lookup, ValueReachedThroughFindCanBeModified) {
    auto m = sample<TestLayout>();
    m.find(200)->second = "changed";
    EXPECT_EQ(m.at(200), "changed");
}

// =============================================================================================
// 2. contains() and count()
// =============================================================================================

LAYOUT_TEST(Lookup, ContainsAndCountForKeysAndNonKeys) {
    const auto m = sample<TestLayout>();
    EXPECT_TRUE(m.contains(3));
    EXPECT_EQ(m.count(3), 1u);
    EXPECT_FALSE(m.contains(4));
    EXPECT_EQ(m.count(4), 0u);
}

LAYOUT_TEST(Lookup, ContainsAndCountAreFalseOutOfRange) {
    const auto m = sample<TestLayout>();
    EXPECT_FALSE(m.contains(256));
    EXPECT_EQ(m.count(256), 0u);
    EXPECT_FALSE(m.contains(1u << 31));
}

// =============================================================================================
// 3. at()
// =============================================================================================

LAYOUT_TEST(Lookup, AtReturnsAReferenceToTheValue) {
    auto m = sample<TestLayout>();
    m.at(3) += "!";
    EXPECT_EQ(m.at(3), "three!");
    const auto& cm = m;
    static_assert(std::is_same_v<decltype(cm.at(3)), const std::string&>);
    EXPECT_EQ(cm.at(3), "three!");
}

LAYOUT_TEST(Lookup, AtThrowsOutOfRangeForAMissingKey) {
    auto m = sample<TestLayout>();
    EXPECT_THROW(m.at(4), std::out_of_range);
    EXPECT_THROW(std::as_const(m).at(4), std::out_of_range);
    EXPECT_THROW(m.at(256), std::out_of_range);           // past the capacity too
    EXPECT_EQ(m.size(), 3u);                              // and nothing was inserted
}

// =============================================================================================
// 4. lower_bound()
// =============================================================================================

LAYOUT_TEST(Lookup, LowerBoundReturnsTheFirstKeyNotLessThanK) {
    auto m = sample<TestLayout>();
    EXPECT_EQ(m.lower_bound(0).key(), 3u);
    EXPECT_EQ(m.lower_bound(3).key(), 3u);
    EXPECT_EQ(m.lower_bound(4).key(), 64u);
    EXPECT_EQ(m.lower_bound(65)->second, "two hundred");
    EXPECT_TRUE(m.lower_bound(201) == m.end());
    EXPECT_TRUE(std::as_const(m).lower_bound(1000) == std::as_const(m).end());
}

// =============================================================================================
// 5. keys()
// =============================================================================================

LAYOUT_TEST(Lookup, KeysAreTheMapsKeysInAnIndexSet) {
    const auto m = sample<TestLayout>();
    const index_set& k = m.keys();
    EXPECT_EQ(std::vector<std::uint32_t>(k.begin(), k.end()), (std::vector<std::uint32_t>{3, 64, 200}));
    EXPECT_EQ(k.capacity(), m.capacity());
    EXPECT_EQ(*k.min(), 3u);
    EXPECT_EQ(*k.max(), 200u);
}

LAYOUT_TEST(Lookup, KeysTakePartInSetExpressions) {
    const auto m = sample<TestLayout>();
    index_set done(256);
    done.insert(64);
    std::vector<std::uint32_t> todo;
    (m.keys() - done).for_each([&](std::uint32_t k) { todo.push_back(k); });
    EXPECT_EQ(todo, (std::vector<std::uint32_t>{3, 200}));
}

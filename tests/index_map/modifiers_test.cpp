// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_map (both layouts): modifiers. try_emplace(), emplace(), insert(), insert_or_assign(),
// operator[], erase() by key and by iterator, erase_if(), clear() and extract(), and the value
// types they accept (move-only, not default-constructible). Values are counted with Tracked, so
// every test also checks that each value is constructed and destroyed exactly once.
// (What happens when a value's constructor throws is in exception_safety_test.)
//
// Clause labels name the analogous promise of std::map (C++23, N4950).
//
// Sections
//   1. try_emplace() / emplace()   [map.modifiers]  inserts if absent; if present, no effect and
//                                  the arguments are not moved from; returns (iterator, inserted)
//   2. insert(pair)                [associative.reqmts.general]  a_uniq.insert(t)
//   3. insert_or_assign()          [map.modifiers]  inserts, or assigns to the existing value
//   4. operator[]                  [map.access]  default-inserts if absent; needs a default ctor
//   5. erase(key), erase(it)       [associative.reqmts.general]  count erased / iterator following
//   6. erase_if()                  [map.erasure]
//   7. clear()                     [associative.reqmts.general]  postcondition a.empty()
//   8. extract()                   no node handles: every entry, moved out, ascending by key
//   9. Value types                 move-only and non-default-constructible values
#include "support/map_test_support.hpp"

#include <memory>
#include <string>
#include <utility>

using namespace mmj::containers;
using namespace map_test;

// Most tests use Tracked values, and check that each one is destroyed exactly once.
using T = Tracked<true>;
template <class L> using TrackedMap = map_of<L, T>;

template <class M> concept CanSubscript = requires(M& m) { m[0]; };

// =============================================================================================
// 1. try_emplace() / emplace()
// =============================================================================================

LAYOUT_TEST(Modifiers, TryEmplaceInsertsWhenAbsent) {
    LeakCheck<T> leaks;
    TrackedMap<TestLayout> m(100);
    auto [it, inserted] = m.try_emplace(42, 7);
    EXPECT_TRUE(inserted);
    EXPECT_EQ(it.key(), 42u);
    EXPECT_EQ(it->second.v, 7);
    EXPECT_EQ(m.size(), 1u);
    EXPECT_EQ(T::live, 1);
}

LAYOUT_TEST(Modifiers, TryEmplaceDoesNothingWhenPresent) {
    LeakCheck<T> leaks;
    TrackedMap<TestLayout> m(100);
    m.try_emplace(42, 7);
    auto [it, inserted] = m.try_emplace(42, 8);
    EXPECT_FALSE(inserted);
    EXPECT_EQ(it.key(), 42u);                   // the existing entry
    EXPECT_EQ(it->second.v, 7);                 // its value is unchanged
    EXPECT_EQ(T::live, 1);         // and no value was constructed
}

LAYOUT_TEST(Modifiers, TryEmplaceDoesNotMoveFromItsArgumentsWhenPresent) {
    LeakCheck<T> leaks;
    using M = map_of<TestLayout, std::unique_ptr<int>>;
    M m(10);
    m.try_emplace(1, std::make_unique<int>(1));
    auto p = std::make_unique<int>(2);
    EXPECT_FALSE(m.try_emplace(1, std::move(p)).second);
    ASSERT_TRUE(p != nullptr);                  // [map.modifiers]: no effect, p keeps its object
    EXPECT_EQ(*p, 2);
}

LAYOUT_TEST(Modifiers, EmplaceBehavesAsTryEmplace) {
    LeakCheck<T> leaks;
    TrackedMap<TestLayout> m(100);
    EXPECT_TRUE(m.emplace(5, 50).second);
    EXPECT_FALSE(m.emplace(5, 51).second);
    EXPECT_EQ(m.at(5).v, 50);
}

// =============================================================================================
// 2. insert(pair)
// =============================================================================================

LAYOUT_TEST(Modifiers, InsertPairInsertsOnlyWhenAbsent) {
    LeakCheck<T> leaks;
    using M = map_of<TestLayout, std::string>;
    M m(100);
    auto [it, inserted] = m.insert(std::pair<std::uint32_t, std::string>{9, "nine"});
    EXPECT_TRUE(inserted);
    EXPECT_EQ(it->second, "nine");
    EXPECT_FALSE(m.insert(std::pair<std::uint32_t, std::string>{9, "NINE"}).second);
    EXPECT_EQ(m.at(9), "nine");
}

// =============================================================================================
// 3. insert_or_assign()
// =============================================================================================

LAYOUT_TEST(Modifiers, InsertOrAssignInsertsWhenAbsent) {
    LeakCheck<T> leaks;
    TrackedMap<TestLayout> m(100);
    auto [it, inserted] = m.insert_or_assign(3, T(30));
    EXPECT_TRUE(inserted);
    EXPECT_EQ(it->second.v, 30);
}

LAYOUT_TEST(Modifiers, InsertOrAssignAssignsWhenPresent) {
    LeakCheck<T> leaks;
    TrackedMap<TestLayout> m(100);
    m.try_emplace(3, 30);
    auto [it, inserted] = m.insert_or_assign(3, T(31));
    EXPECT_FALSE(inserted);
    EXPECT_EQ(it.key(), 3u);
    EXPECT_EQ(m.at(3).v, 31);
    EXPECT_EQ(m.size(), 1u);
}

// =============================================================================================
// 4. operator[]
// =============================================================================================

LAYOUT_TEST(Modifiers, SubscriptDefaultConstructsAMissingValue) {
    LeakCheck<T> leaks;
    TrackedMap<TestLayout> m(100);
    EXPECT_EQ(m[8].v, 0);                       // Tracked() holds 0
    EXPECT_TRUE(m.contains(8));
    EXPECT_EQ(T::live, 1);
}

LAYOUT_TEST(Modifiers, SubscriptReturnsTheExistingValue) {
    LeakCheck<T> leaks;
    TrackedMap<TestLayout> m(100);
    m.try_emplace(8, 80);
    m[8].v += 1;
    EXPECT_EQ(m.at(8).v, 81);
    EXPECT_EQ(m.size(), 1u);
}

LAYOUT_TEST(Modifiers, SubscriptNeedsADefaultConstructibleValue) {
    LeakCheck<T> leaks;
    static_assert(!CanSubscript<map_of<TestLayout, NoDefault>>);
    static_assert(CanSubscript<map_of<TestLayout, int>>);
}

// =============================================================================================
// 5. erase(key) and erase(iterator)
// =============================================================================================

LAYOUT_TEST(Modifiers, EraseKeyRemovesTheEntryAndDestroysItsValue) {
    LeakCheck<T> leaks;
    TrackedMap<TestLayout> m(100);
    m.try_emplace(1, 1);
    m.try_emplace(2, 2);
    EXPECT_EQ(m.erase(1), 1u);
    EXPECT_FALSE(m.contains(1));
    EXPECT_EQ(m.size(), 1u);
    EXPECT_EQ(T::live, 1);
    EXPECT_TRUE(valid(m));
}

LAYOUT_TEST(Modifiers, EraseKeyOfAMissingOrOutOfRangeKeyReturnsZero) {
    LeakCheck<T> leaks;
    TrackedMap<TestLayout> m(100);
    m.try_emplace(1, 1);
    EXPECT_EQ(m.erase(2), 0u);
    EXPECT_EQ(m.erase(100), 0u);
    EXPECT_EQ(m.erase(1u << 31), 0u);
    EXPECT_EQ(m.size(), 1u);
}

LAYOUT_TEST(Modifiers, EraseIteratorReturnsTheNextEntry) {
    LeakCheck<T> leaks;
    TrackedMap<TestLayout> m(500);
    for (std::uint32_t k : {1u, 64u, 300u}) m.try_emplace(k, int(k));
    auto next = m.erase(m.begin());
    EXPECT_EQ(next.key(), 64u);
    next = m.erase(next);
    EXPECT_EQ(next->second.v, 300);
    next = m.erase(next);
    EXPECT_TRUE(next == m.end());
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(T::live, 0);
}

// =============================================================================================
// 6. erase_if()
// =============================================================================================

LAYOUT_TEST(Modifiers, EraseIfRemovesMatchingEntriesAndReturnsHowMany) {
    LeakCheck<T> leaks;
    TrackedMap<TestLayout> m(1000);
    for (std::uint32_t k = 0; k < 1000; ++k) m.try_emplace(k, int(k));
    const std::size_t n = m.erase_if([](std::uint32_t, T& v) { return v.v % 3 == 0; });
    EXPECT_EQ(n, 334u);
    EXPECT_EQ(m.size(), 666u);
    EXPECT_EQ(T::live, 666);
    for (auto [k, v] : m) EXPECT_NE(v.v % 3, 0) << k;
    EXPECT_TRUE(valid(m));
}

LAYOUT_TEST(Modifiers, EraseIfVisitsEntriesInAscendingKeyOrder) {
    LeakCheck<T> leaks;
    TrackedMap<TestLayout> m(1000);
    for (std::uint32_t k : {900u, 5u, 64u, 300u}) m.try_emplace(k, 0);
    std::vector<std::uint32_t> seen;
    EXPECT_EQ(m.erase_if([&](std::uint32_t k, T&) { seen.push_back(k); return false; }), 0u);
    EXPECT_EQ(seen, (std::vector<std::uint32_t>{5, 64, 300, 900}));
}

LAYOUT_TEST(Modifiers, EraseIfPredicateMayModifyTheKeptValues) {
    LeakCheck<T> leaks;
    TrackedMap<TestLayout> m(10);
    for (std::uint32_t k = 0; k < 10; ++k) m.try_emplace(k, int(k));
    m.erase_if([](std::uint32_t k, T& v) { v.v *= 10; return k % 2 == 0; });
    EXPECT_EQ(m.at(3).v, 30);
    EXPECT_FALSE(m.contains(4));
}

// =============================================================================================
// 7. clear()
// =============================================================================================

LAYOUT_TEST(Modifiers, ClearEmptiesTheMapAndDestroysEveryValue) {
    LeakCheck<T> leaks;
    TrackedMap<TestLayout> m(5000);
    for (std::uint32_t k = 0; k < 5000; k += 7) m.try_emplace(k, int(k));
    m.clear();
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(m.size(), 0u);
    EXPECT_TRUE(m.begin() == m.end());
    EXPECT_FALSE(m.contains(0));
    EXPECT_EQ(T::live, 0);
    EXPECT_TRUE(valid(m));
}

LAYOUT_TEST(Modifiers, ClearKeepsTheCapacityAndTheMapReusable) {
    LeakCheck<T> leaks;
    TrackedMap<TestLayout> m(5000);
    m.try_emplace(4999, 1);
    m.clear();
    EXPECT_EQ(m.capacity(), 5000u);
    m.try_emplace(4999, 2);
    EXPECT_EQ(m.at(4999).v, 2);
}

// =============================================================================================
// 8. extract()
// =============================================================================================

LAYOUT_TEST(Modifiers, ExtractReturnsEveryEntryInAscendingKeyOrderAndEmptiesTheMap) {
    LeakCheck<T> leaks;
    TrackedMap<TestLayout> m(1000);
    for (std::uint32_t k : {900u, 5u, 64u}) m.try_emplace(k, int(k) * 2);
    auto out = m.extract();
    ASSERT_EQ(out.size(), 3u);
    EXPECT_EQ(out[0].first, 5u);
    EXPECT_EQ(out[0].second.v, 10);
    EXPECT_EQ(out[1].first, 64u);
    EXPECT_EQ(out[2].first, 900u);
    EXPECT_EQ(out[2].second.v, 1800);
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(T::live, 3);         // the values now live only in `out`
    EXPECT_TRUE(valid(m));
}

// =============================================================================================
// 9. Value types
// =============================================================================================

LAYOUT_TEST(Modifiers, MoveOnlyValuesInsertEraseAndExtract) {
    LeakCheck<T> leaks;
    using M = map_of<TestLayout, std::unique_ptr<int>>;
    M m(300);
    for (std::uint32_t k = 0; k < 300; ++k) m.try_emplace(k, std::make_unique<int>(int(k)));
    for (std::uint32_t k = 0; k < 300; k += 3) m.erase(k);
    bool ok = true;
    m.for_each([&](std::uint32_t k, const std::unique_ptr<int>& p) { ok = ok && *p == int(k); });
    EXPECT_TRUE(ok);
    EXPECT_EQ(m.size(), 200u);
    EXPECT_TRUE(valid(m));
    m.reserve(1000);
    EXPECT_EQ(*m.at(298), 298);
    auto out = m.extract();
    EXPECT_EQ(out.size(), 200u);
    EXPECT_EQ(*out[1].second, 2);
    EXPECT_TRUE(m.empty());
}

LAYOUT_TEST(Modifiers, NonDefaultConstructibleValuesWorkThroughTryEmplace) {
    LeakCheck<T> leaks;
    using M = map_of<TestLayout, NoDefault>;
    M m(10);
    EXPECT_TRUE(m.try_emplace(3, 1).second);
    EXPECT_TRUE(m.contains(3));
}

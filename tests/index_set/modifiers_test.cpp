// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_set: modifiers. insert() in both modes, erase() by index and by iterator, erase_if(),
// clear() and extract(). (In-place set algebra, |= &= -=, is in set_algebra_test; concurrent
// inserts from many threads are in concurrency_test.)
//
// Each test checks one promise. Clause labels name the analogous promise of a standard container
// (C++23, N4950).
//
// Sections
//   1. insert()          [associative.reqmts.general]  a_uniq.insert(t): inserts t if and only if
//                        there is no equivalent key (index_set's insert returns void)
//   2. erase(key)        [associative.reqmts.general]  a.erase(k): returns the number erased
//   3. erase(iterator)   [associative.reqmts.general]  a.erase(q): returns the iterator following q
//   4. erase_if()        [set.erasure]  erases every element for which pred is true, returns the count
//   5. clear()           [associative.reqmts.general]  a.clear(): postcondition a.empty();
//                        here also: capacity() is kept
//   6. extract()         unlike [associative.reqmts.general] (no node handles): removes every
//                        member and returns them as a sorted vector
#include "support/set_test_support.hpp"

#include <cstdint>
#include <iterator>
#include <numeric>

using namespace mmj::containers;
using namespace set_test;

// =============================================================================================
// 1. insert()
// =============================================================================================

TEST(Insert, MakesTheIndexAMember) {
    index_set s(200);
    const std::uint32_t at[] = {0, 1, 62, 63, 64, 65, 127, 128, 198, 199};     // word edges and both ends
    for (std::uint32_t i : at) {
        EXPECT_FALSE(s.contains(i));
        s.insert(i);
        EXPECT_TRUE(s.contains(i));
        EXPECT_TRUE(s[i]);
        EXPECT_EQ(s.count(i), 1u);
        EXPECT_TRUE(s.validate());
    }
    EXPECT_EQ(s.size(), std::size(at));
}

TEST(Insert, ADuplicateChangesNothingInAnyMode) {
    index_set s(1000);
    s.insert(500);
    s.insert(500);
    s.insert<exclusive>(500);
    s.insert<concurrent>(500);
    EXPECT_EQ(s.size(), 1u);
    EXPECT_EQ(s.erase(500), 1u);
    EXPECT_TRUE(s.empty());                 // one erase is enough: there was only ever one member
    EXPECT_TRUE(s.validate());
}

TEST(Insert, LeavesOtherMembersUnchanged) {
    Ref ref;
    index_set s = random_set(5000, 400, 7, ref);
    s.insert(4321);
    ref.insert(4321);
    expect_same(s, ref);
}

TEST(Insert, ExplicitModesAgreeWithTheDefault) {
    index_set a(5000), b(5000), c(5000);
    for (std::uint32_t i = 0; i < 5000; i += 7) {
        a.insert(i);
        b.insert<exclusive>(i);
        c.insert<concurrent>(i);
    }
    EXPECT_EQ(members(a), members(b));
    EXPECT_EQ(members(a), members(c));
    EXPECT_TRUE(c.validate());
}

TEST(Insert, EveryIndexFillsTheSet) {
    const std::uint32_t n = 5000;
    index_set s(n);
    for (std::uint32_t i = 0; i < n; ++i) s.insert(i);
    EXPECT_EQ(s.size(), n);
    EXPECT_EQ(*s.min(), 0u);
    EXPECT_EQ(*s.max(), n - 1);
    EXPECT_TRUE(s.validate());
    List all(n);
    std::iota(all.begin(), all.end(), 0u);
    EXPECT_EQ(members(s), all);
}

// =============================================================================================
// 2. erase(key)
// =============================================================================================

TEST(EraseKey, RemovesAMemberAndReturnsOne) {
    index_set s(200);
    const std::uint32_t at[] = {0, 1, 62, 63, 64, 65, 127, 128, 198, 199};
    for (std::uint32_t i : at) s.insert(i);
    for (std::uint32_t i : at) {
        EXPECT_EQ(s.erase(i), 1u);
        EXPECT_FALSE(s.contains(i));
        EXPECT_EQ(s.count(i), 0u);
        EXPECT_TRUE(s.validate());
    }
    EXPECT_TRUE(s.empty());
}

TEST(EraseKey, OfANonMemberReturnsZeroAndChangesNothing) {
    index_set s(300);
    s.insert(10);
    EXPECT_EQ(s.erase(11), 0u);             // same word, not a member
    EXPECT_EQ(s.erase(200), 0u);            // empty word
    EXPECT_EQ(members(s), (List{10}));
    EXPECT_TRUE(s.validate());
}

TEST(EraseKey, OutOfRangeReturnsZero) {
    index_set s(100);
    s.insert(99);
    EXPECT_EQ(s.erase(100), 0u);
    EXPECT_EQ(s.erase(1u << 31), 0u);
    EXPECT_EQ(members(s), (List{99}));
}

TEST(EraseKey, EveryMemberDrainsTheSet) {
    const std::uint32_t n = 5000;
    index_set s(n);
    for (std::uint32_t i = 0; i < n; ++i) s.insert(i);
    for (std::uint32_t i = 0; i < n; ++i) ASSERT_EQ(s.erase(i), 1u);
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(s.validate());
}

// =============================================================================================
// 3. erase(iterator)
// =============================================================================================

TEST(EraseIterator, ReturnsTheNextMember) {
    index_set s(500);
    for (std::uint32_t i : {1u, 64u, 300u}) s.insert(i);
    auto next = s.erase(s.begin());
    EXPECT_EQ(*next, 64u);
    EXPECT_FALSE(s.contains(1));
    next = s.erase(next);
    EXPECT_EQ(*next, 300u);
    next = s.erase(next);
    EXPECT_TRUE(next == s.end());
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(s.validate());
}

// =============================================================================================
// 4. erase_if()
// =============================================================================================

TEST(EraseIf, RemovesMatchingMembersAndReturnsHowMany) {
    Ref ref;
    index_set s = random_set(70000, 4000, 81, ref);
    std::size_t expectedErased = 0;
    for (auto it = ref.begin(); it != ref.end();) {
        if (*it % 2) { it = ref.erase(it); ++expectedErased; } else ++it;
    }
    EXPECT_EQ(s.erase_if([](std::uint32_t v) { return v % 2 != 0; }), expectedErased);
    expect_same(s, ref);
}

TEST(EraseIf, CallsThePredicateOncePerMemberInAscendingOrder) {
    Ref ref;
    index_set s = random_set(5000, 300, 91, ref);
    List called;
    EXPECT_EQ(s.erase_if([&](std::uint32_t v) { called.push_back(v); return false; }), 0u);
    EXPECT_EQ(called, list_of(ref));
    expect_same(s, ref);
}

// The predicate may read the set, and sees the erasures already made (erase_if erases as it goes).
TEST(EraseIf, PredicateSeesEarlierErasures) {
    index_set s(200);
    for (std::uint32_t i : {1u, 2u, 3u, 70u, 71u}) s.insert(i);
    // Erase a member when its predecessor is absent. Each erasure makes the next member's
    // predecessor absent, so the whole chain goes, one at a time.
    const std::size_t n = s.erase_if([&](std::uint32_t v) { return v == 1 || v == 70 || !s.contains(v - 1); });
    EXPECT_EQ(n, 5u);
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(s.validate());
}

TEST(EraseIf, CanKeepEverything) {
    Ref ref;
    index_set s = random_set(10000, 800, 101, ref);
    EXPECT_EQ(s.erase_if([](std::uint32_t) { return false; }), 0u);
    expect_same(s, ref);
}

TEST(EraseIf, CanRemoveEverything) {
    Ref ref;
    index_set s = random_set(10000, 800, 102, ref);
    EXPECT_EQ(s.erase_if([](std::uint32_t) { return true; }), ref.size());
    expect_same(s, Ref{});
}

// =============================================================================================
// 5. clear()
// =============================================================================================

TEST(Clear, EmptiesTheSet) {
    Ref ref;
    index_set s = random_set(300000, 500, 61, ref);
    s.insert(0);
    s.insert(299999);
    s.clear();
    EXPECT_TRUE(s.empty());                 // [associative.reqmts.general] postcondition
    EXPECT_EQ(s.size(), 0u);
    EXPECT_TRUE(s.begin() == s.end());
    EXPECT_FALSE(s.min().has_value());
    EXPECT_FALSE(s.max().has_value());
    EXPECT_FALSE(s.contains(0));
    EXPECT_FALSE(s.contains(299999));
    EXPECT_TRUE(s.validate());
}

TEST(Clear, KeepsTheCapacity) {
    Ref ref;
    index_set s = random_set(300000, 500, 62, ref);
    s.clear();
    EXPECT_EQ(s.capacity(), 300000u);
    EXPECT_EQ(s.levels(), index_set::levels(300000));
}

TEST(Clear, LeavesTheSetReusable) {
    Ref ref;
    index_set s = random_set(300000, 500, 63, ref);
    s.clear();
    s.insert(12345);
    EXPECT_EQ(members(s), (List{12345}));
    EXPECT_TRUE(s.validate());
}

TEST(Clear, OnAnEmptySetIsHarmless) {
    index_set s(1000);
    s.clear();
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(s.validate());
    index_set t;
    t.clear();
    EXPECT_TRUE(t.empty());
}

// =============================================================================================
// 6. extract()
// =============================================================================================

TEST(Extract, ReturnsTheMembersInAscendingOrder) {
    Ref ref;
    index_set s = random_set(100000, 1500, 71, ref);
    EXPECT_EQ(s.extract(), list_of(ref));
}

TEST(Extract, EmptiesTheSetAndKeepsTheCapacity) {
    Ref ref;
    index_set s = random_set(100000, 1500, 72, ref);
    (void)s.extract();
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(s.validate());
    EXPECT_EQ(s.capacity(), 100000u);
    EXPECT_TRUE(s.extract().empty());       // a second extract has nothing to return
}

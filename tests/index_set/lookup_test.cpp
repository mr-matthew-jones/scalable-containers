// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_set: lookup and element access. contains(), count(), operator[], min(), max() and
// lower_bound(). None of them changes the set.
//
// Clause labels name the analogous promise of a standard container (C++23, N4950).
//
// Sections
//   1. contains() and count()   [associative.reqmts.general]  a.contains(k), a.count(k);
//                               total: false / 0 for any index, including ones past capacity()
//   2. operator[]               [bitset.members]  operator[](pos) const returns bool; no proxy
//   3. min() and max()          no std::set equivalent (*begin(), *rbegin()); nullopt when empty
//   4. lower_bound()            [associative.reqmts.general]  a.lower_bound(k): first element
//                               not less than k, or end()
#include "support/set_test_support.hpp"

#include <cstdint>
#include <random>
#include <type_traits>

using namespace mmj::containers;
using namespace set_test;

// =============================================================================================
// 1. contains() and count()
// =============================================================================================

TEST(Contains, IsTrueExactlyForMembers) {
    Ref ref;
    const index_set s = random_set(5000, 700, 3, ref);
    for (std::size_t i = 0; i < s.capacity(); ++i) ASSERT_EQ(s.contains(i), ref.count(std::uint32_t(i)) == 1) << i;
}

TEST(Contains, IsFalseOutOfRange) {
    index_set s(100);
    s.insert(99);
    EXPECT_TRUE(s.contains(99));
    EXPECT_FALSE(s.contains(100));
    EXPECT_FALSE(s.contains(127));          // inside the last word, beyond the capacity
    EXPECT_FALSE(s.contains(1000000));
}

TEST(Count, IsOneForAMemberAndZeroOtherwise) {
    index_set s(300);
    s.insert(64);
    EXPECT_EQ(s.count(64), 1u);
    EXPECT_EQ(s.count(63), 0u);
    EXPECT_EQ(s.count(65), 0u);
}

TEST(Count, IsZeroOutOfRange) {
    index_set s(100);
    s.insert(99);
    EXPECT_EQ(s.count(100), 0u);
    EXPECT_EQ(s.count(1000000), 0u);
}

// =============================================================================================
// 2. operator[]
// =============================================================================================

template <class S> concept CanAssignThroughSubscript = requires(S& s) { s[0] = true; };
static_assert(std::is_same_v<decltype(std::declval<const index_set&>()[0]), bool>);   // a plain bool
static_assert(!CanAssignThroughSubscript<index_set>);   // membership changes only through insert/erase

TEST(Subscript, AgreesWithContainsForEveryIndexInRange) {
    Ref ref;
    const index_set s = random_set(4097, 900, 4, ref);
    for (std::size_t i = 0; i < s.capacity(); ++i) ASSERT_EQ(s[i], s.contains(i)) << i;
}

// =============================================================================================
// 3. min() and max()
// =============================================================================================

TEST(MinMax, AreNulloptForAnEmptySet) {
    const index_set s(100000);
    EXPECT_FALSE(s.min().has_value());
    EXPECT_FALSE(s.max().has_value());
}

TEST(MinMax, TrackInsertsAndErases) {
    index_set s(100000);
    s.insert(500);
    EXPECT_EQ(*s.min(), 500u);
    EXPECT_EQ(*s.max(), 500u);
    s.insert(70000);
    s.insert(3);
    EXPECT_EQ(*s.min(), 3u);
    EXPECT_EQ(*s.max(), 70000u);
    s.erase(3);
    EXPECT_EQ(*s.min(), 500u);
    s.erase(70000);
    EXPECT_EQ(*s.max(), 500u);
    s.erase(500);
    EXPECT_FALSE(s.min().has_value());
    EXPECT_FALSE(s.max().has_value());
}

TEST(MinMax, AtTheLastIndexOfAWord) {
    index_set s(256);
    s.insert(63);
    EXPECT_EQ(*s.min(), 63u);
    EXPECT_EQ(*s.max(), 63u);
    s.insert(64);
    EXPECT_EQ(*s.max(), 64u);
    s.insert(255);
    EXPECT_EQ(*s.max(), 255u);
}

TEST(MinMax, EqualTheFirstAndLastMembersVisited) {
    for (std::size_t cap : kCapacities) {
        Ref ref;
        const index_set s = random_set(cap, std::min<std::size_t>(cap, 200), unsigned(cap) + 9, ref);
        const List m = members(s);
        ASSERT_FALSE(m.empty());
        EXPECT_EQ(*s.min(), m.front()) << cap;
        EXPECT_EQ(*s.max(), m.back()) << cap;
    }
}

// =============================================================================================
// 4. lower_bound()
// =============================================================================================

TEST(LowerBound, ReturnsTheFirstMemberNotLessThanTheKey) {
    index_set s(256);
    for (std::uint32_t i : {3u, 64u, 200u}) s.insert(i);
    EXPECT_EQ(*s.lower_bound(0), 3u);
    EXPECT_EQ(*s.lower_bound(3), 3u);
    EXPECT_EQ(*s.lower_bound(4), 64u);
    EXPECT_EQ(*s.lower_bound(64), 64u);
    EXPECT_EQ(*s.lower_bound(65), 200u);
    EXPECT_EQ(*s.lower_bound(200), 200u);
}

TEST(LowerBound, ReturnsEndPastTheLastMemberAndPastTheCapacity) {
    index_set s(256);
    for (std::uint32_t i : {3u, 64u, 200u}) s.insert(i);
    EXPECT_TRUE(s.lower_bound(201) == s.end());
    EXPECT_TRUE(s.lower_bound(255) == s.end());
    EXPECT_TRUE(s.lower_bound(256) == s.end());        // at the capacity
    EXPECT_TRUE(s.lower_bound(100000) == s.end());     // far beyond it
}

TEST(LowerBound, MatchesStdSet) {
    Ref ref;
    const index_set s = random_set(70000, 400, 11, ref);
    std::mt19937 rng(5);
    for (int k = 0; k < 2000; ++k) {
        const std::uint32_t q = std::uint32_t(rng() % 71000);
        const auto expected = ref.lower_bound(q);
        const auto got = s.lower_bound(q);
        if (expected == ref.end()) {
            EXPECT_TRUE(got == s.end()) << q;
        } else {
            ASSERT_FALSE(got == s.end()) << q;
            EXPECT_EQ(*got, *expected) << q;
        }
    }
}

// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_set: iteration. The iterator's concept and basic operations, ascending order, the
// iterator guarantees under modification (documented under ITERATOR GUARANTEES in
// index_set.hpp), and for_each(). (Block traversal and splitting are in blocks_test.)
//
// Clause labels name the analogous promise of the standard (C++23, N4950).
//
// Sections
//   1. Iterator concept       [iterator.concept.forward], [range.refinements]; value-initialised
//                             iterators compare equal [forward.iterators]
//   2. Order                  [associative.reqmts.general]  iterators visit keys in ascending order
//   3. Basic operations       ++it, it++, *it, ==; equal iff at the same index
//   4. Stability under change stronger than [associative.reqmts.general]: no member function
//                             invalidates an iterator, and an iterator to an erased member still
//                             advances to the next member
//   5. for_each()             visits the same members, in the same order, as iteration
#include "support/set_test_support.hpp"

#include <cstdint>
#include <iterator>
#include <ranges>
#include <type_traits>

using namespace mmj::containers;
using namespace set_test;

// =============================================================================================
// 1. Iterator concept
// =============================================================================================

using It = index_set::const_iterator;
static_assert(std::forward_iterator<It>);
static_assert(std::is_same_v<std::iter_value_t<It>, std::uint32_t>);
static_assert(std::is_same_v<std::iter_reference_t<It>, std::uint32_t>);   // members come by value
static_assert(std::ranges::forward_range<const index_set>);
static_assert(std::is_same_v<std::ranges::range_value_t<const index_set>, std::uint32_t>);

TEST(IteratorConcept, ValueInitialisedIteratorsCompareEqual) {
    EXPECT_TRUE(It() == It());
    EXPECT_TRUE(It{} == index_set().end());     // and they are end()
}

TEST(IteratorConcept, WorksWithStdAlgorithmsAndRanges) {
    index_set s(1000);
    for (std::uint32_t i : {4u, 70u, 999u}) s.insert(i);
    EXPECT_EQ(std::ranges::distance(s), 3);
    EXPECT_EQ(*std::ranges::find(s, 70u), 70u);
    EXPECT_TRUE(std::ranges::is_sorted(s));
    List viaView;
    for (std::uint32_t v : s | std::views::filter([](std::uint32_t x) { return x > 10; })) viaView.push_back(v);
    EXPECT_EQ(viaView, (List{70, 999}));
}

// =============================================================================================
// 2. Order
// =============================================================================================

TEST(Order, IterationIsAscendingAtEveryCapacity) {
    for (std::size_t cap : kCapacities) {
        SCOPED_TRACE(cap);
        Ref ref;
        index_set s = random_set(cap, std::min<std::size_t>(cap, 300), unsigned(cap), ref);
        expect_same(s, ref);            // members(s) == the std::set's ascending order, and more
    }
}

// =============================================================================================
// 3. Basic operations
// =============================================================================================

TEST(IteratorOps, PreAndPostIncrementAndDereference) {
    index_set s(1000);
    for (std::uint32_t i : {7u, 64u, 900u}) s.insert(i);
    auto it = s.begin();
    EXPECT_EQ(*it, 7u);
    EXPECT_EQ(*it++, 7u);                   // post-increment returns the old position
    EXPECT_EQ(*it, 64u);
    EXPECT_EQ(*++it, 900u);                 // pre-increment returns the new one
    ++it;
    EXPECT_TRUE(it == s.end());
    EXPECT_TRUE(s.begin() != s.end());
}

TEST(IteratorOps, IteratorsAreEqualIffAtTheSameIndex) {
    index_set s(300);
    for (std::uint32_t i : {10u, 200u}) s.insert(i);
    EXPECT_TRUE(s.lower_bound(0) == s.begin());
    EXPECT_TRUE(s.lower_bound(5) == s.lower_bound(10));        // both at 10
    EXPECT_FALSE(s.lower_bound(10) == s.lower_bound(11));      // 10 and 200
    EXPECT_TRUE(s.lower_bound(201) == s.end());                // end() is a single sentinel
}

// =============================================================================================
// 4. Stability under modification
// =============================================================================================

TEST(IteratorStability, AnIteratorToAnErasedMemberStillReadsAndAdvances) {
    index_set s(1000);
    for (std::uint32_t i : {10u, 20u, 30u}) s.insert(i);
    auto it = s.begin();                    // at 10
    s.erase(10);                            // erasing the member under the iterator
    EXPECT_EQ(*it, 10u);                    // still reads its index
    ++it;
    EXPECT_EQ(*it, 20u);
}

TEST(IteratorStability, AMemberInsertedAheadIsVisitedAndOneBehindIsNot) {
    index_set s(1000);
    for (std::uint32_t i : {10u, 20u, 30u}) s.insert(i);
    auto it = s.lower_bound(20);
    s.insert(25);                           // ahead of the iterator: visited
    s.insert(5);                            // behind it: not visited
    ++it;
    EXPECT_EQ(*it, 25u);
    ++it;
    EXPECT_EQ(*it, 30u);
}

TEST(IteratorStability, AMemberErasedAheadIsNotVisited) {
    index_set s(1000);
    for (std::uint32_t i : {10u, 20u, 30u}) s.insert(i);
    auto it = s.lower_bound(20);
    s.erase(30);
    ++it;
    EXPECT_TRUE(it == s.end());
}

TEST(IteratorStability, SurvivesReserveAndClear) {
    index_set s(100);
    s.insert(40);
    s.insert(60);
    auto it = s.begin();                    // at 40
    s.reserve(100000);
    s.insert(90000);
    ++it;
    EXPECT_EQ(*it, 60u);
    ++it;
    EXPECT_EQ(*it, 90000u);
    s.clear();
    ++it;
    EXPECT_TRUE(it == s.end());
}

TEST(IteratorStability, SurvivesShrinkToFitAndInPlaceAlgebra) {
    index_set s(100000);
    for (std::uint32_t i : {5u, 50u, 500u}) s.insert(i);
    auto it = s.begin();                    // at 5
    s.shrink_to_fit();
    index_set other(501);
    other.insert(50);
    other.insert(500);
    s &= other;                             // 5 goes; the iterator still sits at 5
    ++it;
    EXPECT_EQ(*it, 50u);
    s -= other;
    ++it;
    EXPECT_TRUE(it == s.end());
}

// The standard idiom: for (it = begin; it != end;) it = pred(*it) ? s.erase(it) : std::next(it);
TEST(IteratorStability, EraseWhileIteratingIdiomMatchesStdSet) {
    Ref ref;
    index_set s = random_set(20000, 3000, 21, ref);
    for (auto it = s.begin(); it != s.end();) it = (*it % 3 == 0) ? s.erase(it) : std::next(it);
    for (auto it = ref.begin(); it != ref.end();) it = (*it % 3 == 0) ? ref.erase(it) : std::next(it);
    expect_same(s, ref);
}

TEST(IteratorStability, InsertingDuringALoopIsVisitedAhead) {
    index_set s(1000);
    s.insert(0);
    List seen;
    for (auto it = s.begin(); it != s.end(); ++it) {
        seen.push_back(*it);
        if (*it < 5) s.insert(*it + 1);     // each member adds the next, so the loop walks 0..5
    }
    EXPECT_EQ(seen, (List{0, 1, 2, 3, 4, 5}));
}

// =============================================================================================
// 5. for_each()
// =============================================================================================

TEST(ForEach, VisitsTheMembersInAscendingOrder) {
    Ref ref;
    const index_set s = random_set(70000, 2000, 31, ref);
    List seen;
    s.for_each([&](std::uint32_t v) { seen.push_back(v); });
    EXPECT_EQ(seen, list_of(ref));
}

TEST(ForEach, OnAnEmptySetCallsNothing) {
    const index_set s(70000);
    int calls = 0;
    s.for_each([&](std::uint32_t) { ++calls; });
    EXPECT_EQ(calls, 0);
}
